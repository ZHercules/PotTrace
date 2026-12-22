#pragma once
#include "GraphTimeline.h"

namespace pottrace {
// A Time callback names a file and a media position, but its delivery time
// is unrelated to presentation. Keep measured graph clocks until two named
// positions corroborate the same traversal. A confirmed stationary pause
// can straddle a missing heartbeat, which remains an explicit interruption.
class PlaybackWarmup {
 std::vector<GraphFact> pending;
 uint64_t epoch=0,matchedAt=0,pausedAt=0,lastReady=0;
 uint64_t readyGeneration=0,readyEpoch=0;GraphState readyState=GraphState::Unknown;
 bool namedStart=false;

 void forwardConfirmed(std::vector<GraphFact>& out){
  // A fallback can start after the interruption. Do not silently turn it
  // into a clean, publishable open when earlier clocks cannot be credited.
  bool interrupted=false;uint64_t last=0;
  for(auto& fact:pending){
   if(last && fact.at>last+1500)interrupted=true;
   last=fact.at;
   if(!fact.identityEpoch)continue;
   fact.openingGap=interrupted;
   out.push_back(std::move(fact));
  }
  reset();
 }
 static void withdraw(const GraphFact& f,std::vector<GraphFact>& out){
  if(f.kind!=GraphFactKind::Ready)return;
  auto ended=f;ended.kind=GraphFactKind::Withdrawn;ended.path.clear();out.push_back(std::move(ended));
 }
 bool recover(const GraphFact& confirmation,std::vector<GraphFact>& out){
  if(confirmation.witnessFirst<0||confirmation.witnessNext-confirmation.witnessFirst<250)return false;
  size_t first=pending.size(),lastOutage=0;int64_t nearest=66;bool second=false;const GraphFact* previous=nullptr;
  for(size_t i=0;i<pending.size();++i){
   const auto& f=pending[i];
   if(f.kind!=GraphFactKind::Sample)continue;
   if(!f.position||!f.duration||std::abs(*f.duration-confirmation.witnessDuration)>50)return false;
   const auto position=*f.position;
   if(previous){
    if(f.at<previous->at||f.positionDiscontinuity)return false;
    if(f.at-previous->at>150){
     // A paused graph may have been suspended before the player named it.
     // Require the same stationary clock AND a real heartbeat gap. Replay
     // both sides with their original timestamps so GraphTimeline emits Gap.
     if(previous->state!=GraphState::Paused||f.state!=GraphState::Paused||
        f.generation!=previous->generation||f.position!=previous->position||
        confirmation.witnessStartDuration!=confirmation.witnessDuration)return false;
     bool missing=false;
     for(size_t j=i;j>0 && pending[j].at>=previous->at;--j){
      if(pending[j].at>pending[j-1].at+1500){missing=true;lastOutage=j;break;}
     }
     if(!missing)return false;
    }
    const auto delta=position-*previous->position;
    if(previous->state==GraphState::Paused&&f.state==GraphState::Playing){
     // The renderer can correct its clock slightly at resume. A seek
     // cannot corroborate the earlier traversal.
     if(delta < -30||delta>100)return false;
    }else if(f.state==GraphState::Paused?std::abs(delta)>100:delta<0||delta>500)return false;
   }
   previous=&f;
   if(f.state!=GraphState::Playing)continue;
   auto distance=std::abs(position-confirmation.witnessFirst);
   if(distance<nearest){nearest=distance;first=i;}
   if(first!=pending.size()&&position>=confirmation.witnessNext&&position-confirmation.witnessNext<=65)second=true;
  }
  if(!second)return false;
  // Start names this traversal. Extend its first Time anchor only to an
  // actual near-zero sample also observed running by the main player.
  // The entire bounded buffer above has passed the continuity checks.
  if(confirmation.witnessStartDuration==confirmation.witnessDuration){
   for(size_t i=0;i<first;++i){
    const auto& point=pending[i];
    if(point.kind==GraphFactKind::Sample&&point.state==GraphState::Playing&&
       point.foregroundStart&&*point.position>=0&&*point.position<=100){first=i;break;}
   }
  }
  auto open=pending[first];open.kind=GraphFactKind::Ready;open.identityEpoch=epoch;
  open.openingGap=lastOutage && first>=lastOutage;
  out.push_back(std::move(open));
  for(size_t j=first;j<pending.size();++j){pending[j].identityEpoch=epoch;out.push_back(std::move(pending[j]));}
  reset();return true;
 }
public:
 void reset(){pending.clear();epoch=matchedAt=pausedAt=lastReady=0;namedStart=false;}
 std::vector<GraphFact> accept(const GraphFact& f){
  std::vector<GraphFact> out;
  bool eligible=f.confirmationRequired&&(f.state==GraphState::Playing||(f.state==GraphState::Paused&&!pending.empty()))&&f.path.size()<=2048&&
    (f.kind==GraphFactKind::Ready||f.kind==GraphFactKind::Sample);
  if(!pending.empty()){
   const auto& start=pending.front();
   const auto& last=pending.back();
   const bool pausing=last.state==GraphState::Playing&&f.state==GraphState::Paused;
   const bool resuming=last.state==GraphState::Paused&&f.state==GraphState::Playing;
   // Time callbacks stop advancing while paused. The absolute retention
   // limits still apply even if the player never resumes.
   if(!eligible||start.binding!=f.binding||start.opening!=f.opening||start.path!=f.path||
      f.generation<last.generation||(last.generation!=f.generation&&!pausing&&!resuming)||
      start.policyEpoch!=f.policyEpoch||f.at<start.at||f.at-start.at>20000||pending.size()>=2048||
      (epoch&&!pausedAt&&f.at>matchedAt+(namedStart?4000:1800))||
      (epoch&&f.identityEpoch!=epoch)){
    if(start.policyEpoch!=f.policyEpoch&&f.confirmationRequired)reset();else forwardConfirmed(out);
   }
  }
  if(!eligible||(pending.empty()&&(f.identityEpoch||f.state==GraphState::Paused))){
   if(!f.confirmationRequired||f.identityEpoch)out.push_back(f);else withdraw(f,out);
   return out;
  }
  if(!f.identityEpoch)withdraw(f,out);
  if(f.kind==GraphFactKind::Sample||!pending.empty()){
   // Concurrent state and metadata workers can finish in either order.
   if(pending.empty()||f.at>=pending.back().at){
    bool save=f.kind!=GraphFactKind::Ready||pending.empty()||lastReady==0||f.at-lastReady>=100||
     readyState!=f.state||readyGeneration!=f.generation||readyEpoch!=f.identityEpoch;
    if(save){
     if(f.kind==GraphFactKind::Ready){lastReady=f.at;readyState=f.state;readyGeneration=f.generation;readyEpoch=f.identityEpoch;}
     pending.push_back(f);
    }
   }
   if(f.identityEpoch){
    if(!epoch)matchedAt=f.at;
    // Open/Start may precede the first Time or two Times may arrive
    // together. Only a measured foreground start merits waiting through
    // a missed tick. No progress callback can reset this deadline.
    if(!namedStart&&f.witnessStartDuration>0){
     namedStart=std::any_of(pending.begin(),pending.end(),[&](const GraphFact& point){
      return point.kind==GraphFactKind::Sample&&point.foregroundStart&&point.state==GraphState::Playing&&
       point.position&&*point.position>=0&&*point.position<=100&&point.duration&&
       std::abs(*point.duration-f.witnessStartDuration)<=50;
     });
    }
    if(f.state==GraphState::Paused&&!pausedAt)pausedAt=f.at;
    if(f.state==GraphState::Playing&&pausedAt&&f.at>=pausedAt){
     matchedAt+=f.at-pausedAt;pausedAt=0;
    }
    epoch=f.identityEpoch;recover(f,out);
   }
  }
  return out;
 }
};
}
