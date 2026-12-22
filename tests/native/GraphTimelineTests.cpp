#include "GraphTimeline.h"
#include "TerminalDelivery.h"
#include "PlaybackWarmup.h"
#include <iostream>
#include <stdexcept>
#include <string_view>
using namespace pottrace;
void check(bool v,const char* m){if(!v)throw std::runtime_error(m);}
GraphFact ready(uint64_t binding,std::string path,uint64_t at,GraphState state=GraphState::Paused){
 GraphFact f;f.binding=binding;f.path=std::move(path);f.at=f.begin=at;f.state=state;f.qualified=true;return f;
}
int main(){try{
 // Time since resume and backwards offset from real DirectShow samples.
 auto resumePoint=[](uint64_t elapsed,int64_t position,bool resume=true){
  GraphTimeline timeline;
  auto fact=ready(1,"C:/resume.mp4",4000,resume?GraphState::Paused:GraphState::Playing);
  timeline.apply(fact);
  fact.kind=GraphFactKind::Sample;fact.position=2100;fact.duration=14966;
  timeline.apply(fact);
  fact.state=GraphState::Playing;fact.begin=fact.at=4130;
  if(resume){
   fact.kind=GraphFactKind::Ready;fact.generation=1;
   check(timeline.apply(fact).at(0).kind=="Resumed","missing resume");
  }
  fact.kind=GraphFactKind::Sample;fact.begin=fact.at=4130+elapsed;fact.position=position;
  return timeline.apply(fact).at(0);
 };
 for(auto [dt,offset]:std::vector<std::pair<int,int>>{{8,1},{2,7},{4,6},{7,2}}){
  auto jitter=resumePoint(dt,2100-offset);
  check(!jitter.gap&&jitter.kind=="PositionDiscontinuity"&&jitter.position==2100-offset,"resume clock adjustment caused a false gap");
 }
 check(resumePoint(8,2069).gap,"larger retreat after resume lost its gap");
 check(resumePoint(80,2099).gap,"late retreat lost its gap");
 check(resumePoint(8,2099,false).gap,"mid-playback retreat lost its gap");
 check(resumePoint(1800,2099).gap,"missing heartbeat at resume ignored");
 PlaybackWarmup warm;
 auto observePoint=[&](uint64_t at,int64_t pos,uint64_t epoch){
  auto f=ready(1,"C:/one/episode.mp4",at,GraphState::Playing);f.kind=GraphFactKind::Sample;
  f.position=pos;f.duration=40000;f.identityEpoch=epoch;f.confirmationRequired=true;
  if(epoch){f.witnessFirst=10;f.witnessNext=1010;f.witnessDuration=40000;}
  return warm.accept(f);
 };
 for(int ms=10;ms<1010;ms+=25)check(observePoint(1000+ms,ms,0).empty(),"unconfirmed preload published");
 auto recovered=observePoint(2010,1010,1);
 check(recovered.size()>2&&recovered[0].kind==GraphFactKind::Ready&&recovered[0].at==1010&&recovered.back().at==2010,"two named playback positions did not recover measured interval");
 warm.reset();
 for(int ms=10;ms<1010;ms+=25)observePoint(1000+ms,ms,0);
 auto seek=ready(1,"",2009);seek.kind=GraphFactKind::Segment;seek.confirmationRequired=true;warm.accept(seek);
 check(observePoint(2010,1010,1).size()<=1,"history spanned a seek");
 for(auto interruption:{GraphFactKind::Closed,GraphFactKind::Gap}){
  warm.reset();
  for(int ms=10;ms<1010;ms+=25)observePoint(1000+ms,ms,0);
  auto barrier=ready(1,"C:/one/episode.mp4",2009,GraphState::Paused);
  barrier.kind=interruption;barrier.confirmationRequired=true;warm.accept(barrier);
  check(observePoint(2010,1010,1).size()<=1,"paused or retired graph recovered as playing");
 }
 warm.reset();
 for(int ms=10;ms<1010;ms+=25)observePoint(1000+ms,ms,0);
 auto sameName=ready(2,"C:/two/episode.mp4",2010,GraphState::Playing);
 sameName.confirmationRequired=true;sameName.identityEpoch=2;sameName.witnessFirst=10;sameName.witnessNext=1010;sameName.witnessDuration=40000;
 auto other=warm.accept(sameName);
 check(other.size()==1&&other.front().path==sameName.path,"same-name confirmed file inherited queued graph history");
 warm.reset();
 for(int ms=10;ms<7010;ms+=25)observePoint(1000+ms,ms,0);
 auto paused=ready(1,"C:/one/episode.mp4",8010,GraphState::Paused);paused.confirmationRequired=true;paused.generation=1;
 for(int ms=0;ms<4400;ms+=25){
  paused.at=paused.begin=8010+ms;paused.kind=GraphFactKind::Ready;warm.accept(paused);
  paused.kind=GraphFactKind::Sample;paused.position=7010;paused.duration=40000;warm.accept(paused);
 }
 paused.at=paused.begin=12410;paused.identityEpoch=1;paused.witnessFirst=10;paused.witnessNext=1010;paused.witnessDuration=40000;
 auto duringPause=warm.accept(paused);
 check(duringPause.size()>2&&duringPause.front().at==1010&&duringPause.back().state==GraphState::Paused,"callback delivered during pause lost earlier measured play");
 for(bool playerRunning:{false,true}){
  warm.reset();
  std::vector<GraphFact> recoveredStart;
  for(int ms=0;ms<=1150;ms+=25){
   auto p=ready(8,"D:/one/film.mp4",1000+ms,GraphState::Playing);p.kind=GraphFactKind::Sample;
   p.confirmationRequired=true;p.duration=40000;p.position=ms;p.foregroundStart=playerRunning&&ms==0;
   if(ms==1150){p.identityEpoch=2;p.witnessFirst=150;p.witnessNext=1150;p.witnessDuration=p.witnessStartDuration=40000;}
   recoveredStart=warm.accept(p);
  }
  check(recoveredStart.front().at==(playerRunning?1000:1150),"unverified or omitted foreground opening observation");
 }
 for(int shift:{-8,0,600}){
  warm.reset();
  std::vector<GraphFact> trace;
  for(int ms=0;ms<=5100;ms+=25){
   auto state=ms>=2000&&ms<4000?GraphState::Paused:GraphState::Playing;
   auto p=ready(8,"D:/film.mp4",1000+ms,state);p.opening=42;p.generation=ms<2000?7:ms<4000?9:11;
   p.confirmationRequired=true;p.foregroundStart=ms==0;
   if(ms>=1875){p.identityEpoch=2;p.witnessFirst=1489;p.witnessDuration=p.witnessStartDuration=14966;}
   if(ms==5100)p.witnessNext=2976;
   auto append=[&]{auto events=warm.accept(p);trace.insert(trace.end(),events.begin(),events.end());};
   append();
   p.kind=GraphFactKind::Sample;p.duration=14966;p.position=ms<2000?ms:ms<4000?2000:ms-2000+shift;
   append();
  }
  if(shift==600){
   check(trace.empty()||std::none_of(trace.begin(),trace.end(),[](auto& e){return e.identityEpoch&&e.at<2875;}),
         "seek during pause credited earlier playback");
   continue;
  }
  GraphTimeline timeline;std::vector<GraphTransition> boundaries;
  for(auto& fact:trace)for(auto& e:timeline.apply(fact)){
   if(e.kind=="MediaOpened"||e.kind=="Paused"||e.kind=="Resumed")boundaries.push_back(e);
  }
  check(boundaries.size()==3&&boundaries[0].at==1000&&boundaries[1].at==3000&&boundaries[2].at==5000,
        "early pause expired the opening or lost pause boundaries");
 }
 // Confirmation was held until after a four-second suspension during an
 // early pause. Keep the observed opening and the hole, never fill the gap.
 for(bool stable:{false,true}){
  warm.reset();GraphTimeline timeline;std::vector<GraphTransition> events;
  for(int ms=0;ms<=11000;ms+=25){
   if(ms>=3000&&ms<7000)continue;
   bool pausedNow=ms>=2000&&ms<8000;
   auto p=ready(8,"D:/film.mp4",1000+ms,pausedNow?GraphState::Paused:GraphState::Playing);
   p.opening=42;p.generation=ms<2000?7:ms<8000?9:11;
   p.confirmationRequired=true;p.foregroundStart=ms==0;
   if(ms>=8250){p.identityEpoch=2;p.witnessFirst=2225;p.witnessDuration=p.witnessStartDuration=14966;}
   if(ms>=9250)p.witnessNext=3225;
   auto append=[&]{for(auto& f:warm.accept(p))for(auto& e:timeline.apply(f))events.push_back(e);};
   append();p.kind=GraphFactKind::Sample;p.duration=14966;
   p.position=(ms<2000?ms:pausedNow?2000:ms-6000)+(!stable&&ms>=7000?600:0);append();
  }
  auto closed=ready(8,"D:/film.mp4",12100);closed.kind=GraphFactKind::Closed;
  for(auto& f:warm.accept(closed))for(auto& e:timeline.apply(f))events.push_back(e);
  check(!events.empty()&&std::any_of(events.begin(),events.end(),[](const auto& e){return e.gap;}),
        "confirmation after suspension allowed publication");
  check(stable?events.front().at==1000:events.front().at>=9250,"unconfirmed early playback or missing verified start");
 }
 for(int first:{375,1375,5375})for(bool foreground:{false,true})for(bool started:{false,true}){
  warm.reset();
  std::vector<GraphFact> result;
  for(int ms=0;ms<=first+1400;ms+=25){
   auto p=ready(8,"D:/film.mp4",1000+ms,GraphState::Playing);p.kind=GraphFactKind::Sample;
   p.confirmationRequired=true;p.duration=14966;p.position=ms;p.foregroundStart=foreground&&ms==0;
   p.positionDiscontinuity=ms==0;
   if(ms>=first+400){
    p.identityEpoch=2;p.witnessFirst=first;p.witnessDuration=14966;
    if(started)p.witnessStartDuration=14966;
    if(ms==first+1400)p.witnessNext=first+1000;
   }
   result=warm.accept(p);
  }
  auto expected=foreground&&started?0:first;
  check(!result.empty()&&result.front().at==uint64_t(1000+expected)&&result.front().position==expected,
        "delayed callback lost a verified opening or credited unobserved playback");
 }
 for(int delay:{1800,1825,2000,3000,4050})for(bool missingFirst:{false,true}){
  warm.reset();GraphTimeline clock;std::vector<uint64_t> opens;
  for(int ms=0;ms<=6200;ms+=25){
   auto p=ready(8,"D:/film.mp4",1000+ms,GraphState::Playing);p.confirmationRequired=true;
   if(ms>=2000){
    p.identityEpoch=2;p.witnessDuration=p.witnessStartDuration=14966;
    if(!missingFirst||ms>=3000)p.witnessFirst=missingFirst?2500:1500;
    if(ms>=2000+delay)p.witnessNext=missingFirst?3500:2500;
   }
   auto apply=[&]{for(auto& fact:warm.accept(p))for(auto& e:clock.apply(fact))
    if(e.kind=="MediaOpened")opens.push_back(e.at);};
   apply();
   p.kind=GraphFactKind::Sample;p.position=ms;p.duration=14966;p.foregroundStart=ms==0;
   apply();
  }
  check(opens.size()==1&&opens.front()==(delay>4000?3000:1000),"split Time delivery lost verified start or exceeded deadline");
 }
 for(auto barrier:{"opening","policy","jump","missing","discontinuity"}){
  warm.reset();
  for(int ms=0;ms<=2500;ms+=25){
   auto p=ready(8,"D:/film.mp4",1000+ms,GraphState::Playing);p.kind=GraphFactKind::Sample;
   p.confirmationRequired=true;p.duration=14966;p.position=ms;p.foregroundStart=ms==0;
   auto reason=std::string_view(barrier);
   p.opening=reason=="opening"&&ms>=500?2:1;
   p.policyEpoch=reason=="policy"&&ms>=500?2:1;
   if(reason=="jump"&&ms==500)p.position=2000;
   if(reason=="missing"&&ms>=500&&ms<700)continue;
   p.positionDiscontinuity=reason=="discontinuity"&&ms==500;
   if(ms>=1500){p.identityEpoch=2;p.witnessFirst=1375;p.witnessDuration=p.witnessStartDuration=14966;}
   if(ms==2500)p.witnessNext=2375;
   auto events=warm.accept(p);
   check(events.empty()||events.front().at>=1500,"startup crossed a break in the evidence");
  }
 }
 GraphTimeline t;
 check(t.apply(ready(1,"C:/not-ready.mp4",90,GraphState::Stopped)).empty(),"stopped connected renderer must not admit a movie");
 auto f=ready(1,"C:/a/movie.mp4",100);f.qualified=false;
 check(t.apply(f).empty(),"unqualified renderer admitted");f.qualified=true;f.state=GraphState::Unknown;
 check(t.apply(f).empty(),"unready media admitted");f.state=GraphState::Paused;
 auto opened=t.apply(f);check(opened.size()==1&&opened[0].kind=="MediaOpened"&&opened[0].at==100,"paused readiness not admitted at original timestamp");
 check(!opened[0].position,"position fabricated at open");auto epoch=opened[0].epoch;
 check(t.apply(ready(1,f.path,110)).empty(),"duplicate state emitted/reopened");
 auto sample=ready(1,f.path,120);sample.kind=GraphFactKind::Sample;sample.position=0;sample.duration=30000;sample.generation=2;
 check(t.apply(sample).size()==1,"initial paused position absent");
 auto running=ready(1,f.path,200,GraphState::Playing);running.generation=3;
 check(t.apply(running).at(0).kind=="Resumed","resume not emitted");
 sample.state=GraphState::Playing;sample.at=sample.begin=220;sample.position=20;sample.generation=2;
 check(t.apply(sample).empty(),"stale generation accepted");
 sample.generation=3;check(t.apply(sample).size()==1,"position progress absent");
 sample.at=sample.begin=230;check(t.apply(sample).empty(),"unchanged playing position fragments segment");
 auto boundary=ready(1,f.path,240);boundary.kind=GraphFactKind::Segment;boundary.generation=4;
 auto cut=t.apply(boundary);check(cut.size()==1&&cut[0].kind=="Seeked"&&cut[0].epoch==epoch,"seek changed media epoch");
 check(!cut[0].gap,"known seek discarded valid paused dwell before its boundary");
 auto next=t.apply(ready(1,"C:/b/movie.mp4",300));
 check(next.size()==2&&next[0].kind=="MediaClosed"&&next[1].epoch!=epoch,"reused graph merged distinct full paths");
 sample.at=sample.begin=310;sample.generation=5;check(t.apply(sample).empty(),"old path sample entered new media");
 auto close=ready(1,"",400);close.kind=GraphFactKind::Closed;check(t.apply(close).size()==1,"close lost");
 check(t.apply(ready(1,"C:/a/movie.mp4",410)).empty(),"retired binding reactivated");
 auto reopened=t.apply(ready(2,"C:/b/movie.mp4",500));check(reopened.size()==1&&reopened[0].epoch!=next[1].epoch,"same-path reopen merged");
 auto ambiguous=t.apply(ready(3,"C:/preview.mp4",510));check(ambiguous.size()==1&&ambiguous[0].gap,"competing renderer not rejected");
 check(t.apply(ready(2,"C:/b/movie.mp4",520)).empty(),"ambiguous ownership resumed without retirement");
 GraphTimeline ordered;ordered.apply(ready(9,"C:/a.mp4",1000));
 check(ordered.apply(ready(9,"C:/b.mp4",999)).empty(),"late state observation reversed identity");
 GraphTimeline dwell;dwell.apply(ready(10,"C:/a.mp4",0));
 auto beat=dwell.apply(ready(10,"C:/a.mp4",10001));check(beat.size()==1&&beat[0].gap,"unobserved long pause gap silently counted");
 GraphTimeline disconnected;disconnected.apply(ready(11,"C:/a.mp4",0));
 auto lostClose=ready(11,"",12000);lostClose.kind=GraphFactKind::Closed;
 check(disconnected.apply(lostClose).at(0).gap,"unknown 12 seconds before close became valid dwell");
 GraphTimeline replaced;replaced.apply(ready(12,"C:/a.mp4",0));
 check(replaced.apply(ready(12,"C:/b.mp4",12000)).at(0).gap,"unknown interval before source replacement counted as dwell");
 GraphTimeline stopped;stopped.apply(ready(13,"C:/a.mp4",0));
 check(stopped.apply(ready(13,"C:/a.mp4",12000,GraphState::Stopped)).at(0).gap,"unknown interval before stopped state counted as dwell");
 GraphTimeline pressure;pressure.apply(ready(20,"C:/a.mp4",100));TerminalDelivery terminal;terminal.mark(200);terminal.mark(900);
 check(!terminal.attempt([](uint64_t){return 1;}),"terminal rejection forgotten");
 check(pressure.apply(ready(21,"C:/b.mp4",300)).at(0).gap,"lost terminal did not expose ambiguity");
 check(terminal.attempt([&](uint64_t at){check(at==200,"terminal retry fabricated close time");auto end=ready(20,"",at);end.kind=GraphFactKind::Closed;pressure.apply(end);return 0;}),"terminal retry rejected");
 check(pressure.apply(ready(21,"C:/b.mp4",400)).at(0).kind=="MediaOpened","terminal retry failed to retire old binding");
 GraphTimeline tail;tail.apply(ready(30,"C:/a.mp4",0,GraphState::Playing));
 for(uint64_t at=250;at<=5000;at+=250){tail.apply(ready(30,"C:/a.mp4",at,GraphState::Playing));auto point=ready(30,"C:/a.mp4",at,GraphState::Playing);point.kind=GraphFactKind::Sample;point.position=at;point.duration=30000;tail.apply(point);}
 check(tail.apply(ready(30,"C:/a.mp4",5010)).empty(),"pause emitted stale position before final paused sample");
 auto finalPoint=ready(30,"C:/a.mp4",5030);finalPoint.kind=GraphFactKind::Sample;finalPoint.position=5010;finalPoint.duration=30000;
 auto finalTail=tail.apply(finalPoint);check(finalTail.size()>=1&&finalTail[0].kind=="Paused"&&finalTail[0].at==5010&&finalTail[0].position==5010,"pause tail not reconciled at captured state boundary");
 GraphTimeline initialAnchor;auto initialSegment=ready(40,"",10);initialSegment.kind=GraphFactKind::Segment;initialSegment.position=0;initialSegment.generation=2;
 check(initialAnchor.apply(initialSegment).empty(),"segment alone admitted a source");
 auto initialReady=ready(40,"C:/a.mp4",20);initialReady.generation=3;
 check(initialAnchor.apply(initialReady).at(0).position==0,"verified initial stream origin lost before first position query");
 GraphTimeline corroboratedOrigin;initialSegment.identityEpoch=3;initialReady.identityEpoch=3;
 corroboratedOrigin.apply(initialSegment);
 check(corroboratedOrigin.apply(initialReady).at(0).position==0,"confirmed graph lost matching native origin");
 GraphTimeline differentOrigin;initialReady.identityEpoch=4;differentOrigin.apply(initialSegment);
 check(!differentOrigin.apply(initialReady).at(0).position,"queued source inherited another selection's origin");
 auto waitingPause=[](){GraphTimeline t;t.apply(ready(50,"C:/a.mp4",0,GraphState::Playing));auto p=ready(50,"C:/a.mp4",0,GraphState::Playing);p.kind=GraphFactKind::Sample;p.position=0;p.duration=30000;t.apply(p);t.apply(ready(50,p.path,100));return t;};
 auto changed=waitingPause();auto late=ready(50,"C:/a.mp4",120,GraphState::Playing);late.kind=GraphFactKind::Sample;late.position=120;late.duration=30000;late.generation=1;
 auto changedEvents=changed.apply(late);auto resumed=ready(50,late.path,130,GraphState::Playing);resumed.generation=1;auto later=changed.apply(resumed);changedEvents.insert(changedEvents.end(),later.begin(),later.end());
 for(size_t i=1;i<changedEvents.size();++i)check(changedEvents[i-1].at<=changedEvents[i].at,"new-generation sample overtook deferred pause");
 auto repaused=waitingPause();late.state=GraphState::Paused;auto crossGeneration=repaused.apply(late);
 check(!crossGeneration.empty()&&!crossGeneration[0].position,"new generation position backfilled old pause");
 auto clockInvalidPause=waitingPause();auto invalidTail=late;invalidTail.generation=0;invalidTail.position=225;invalidTail.positionDiscontinuity=true;
 auto invalidTailEvents=clockInvalidPause.apply(invalidTail);
 check(invalidTailEvents.size()==2&&invalidTailEvents[0].kind=="Paused"&&!invalidTailEvents[0].position&&invalidTailEvents[0].at==100,
       "invalid clock position backfilled pending pause");
 check(invalidTailEvents[1].kind=="PositionDiscontinuity"&&!invalidTailEvents[1].gap&&invalidTailEvents[1].state=="Paused",
       "invalid pause tail lost position boundary or confirmed dwell");
 auto expired=waitingPause();late.generation=0;late.begin=late.at=12100;auto afterOutage=expired.apply(late);
 check(afterOutage.size()==2&&afterOutage.back().gap,"expired paused position manufactured 12 seconds of dwell");
 GraphTimeline staleOrigin;staleOrigin.apply(ready(60,"C:/a.mp4",0));staleOrigin.apply(ready(60,"C:/a.mp4",250));
 auto oldOrigin=ready(60,"",100);oldOrigin.kind=GraphFactKind::Segment;oldOrigin.position=4000;staleOrigin.apply(oldOrigin);
 check(!staleOrigin.apply(ready(60,"C:/b.mp4",300)).back().position,"late previous stream origin assigned to new source");
 GraphTimeline consumedOrigin;consumedOrigin.apply(ready(61,"C:/a.mp4",0));oldOrigin.binding=61;consumedOrigin.apply(oldOrigin);
 auto oldSourceSample=ready(61,"C:/a.mp4",200);oldSourceSample.kind=GraphFactKind::Sample;oldSourceSample.position=4000;oldSourceSample.duration=30000;consumedOrigin.apply(oldSourceSample);
 check(!consumedOrigin.apply(ready(61,"C:/b.mp4",300)).back().position,"already observed old source origin assigned to new source");
 GraphTimeline preOpenLoss;oldOrigin.binding=62;preOpenLoss.apply(oldOrigin);preOpenLoss.interrupt(200);
 check(!preOpenLoss.apply(ready(62,"C:/b.mp4",300)).at(0).position,"pre-admission queue loss retained an untrusted origin");
 GraphTimeline longLived;
 for(uint64_t i=1;i<=5000;++i){auto item=ready(i,"C:/a.mp4",i*10);check(longLived.apply(item).size()==1,"normal long-lived playback exhausted retired bindings");item.kind=GraphFactKind::Closed;item.at=item.begin=i*10+1;longLived.apply(item);}
 check(longLived.apply(ready(1,"C:/a.mp4",60000)).empty(),"compacted retirement admitted old binding");
 GraphTimeline speed;auto speedReady=ready(6000,"C:/rate.mp4",0,GraphState::Playing);speedReady.estimatedRate=true;speedReady.rateKnown=false;
 check(!speed.apply(speedReady).at(0).rateKnown,"graph open invented normal playback rate");
 auto point=speedReady;point.kind=GraphFactKind::Sample;point.at=point.begin=25;point.position=25;point.duration=30000;speed.apply(point);
 point.at=point.begin=50;point.position=50;point.rateKnown=true;point.rate=1;
 check(speed.apply(point).at(0).kind=="Snapshot","initial rate confirmation split a segment");
 point.at=point.begin=75;point.position=90;point.rateKnown=false;point.rateChange=true;point.rateWindowFrom=25;
 auto speedBoundary=speed.apply(point).at(0);check(speedBoundary.kind=="RateChanged"&&speedBoundary.estimatedRate&&!speedBoundary.rateKnown&&speedBoundary.rateWindowFrom==25,"unknown-speed transition or evidence window lost");
 point.at=point.begin=100;point.position=140;point.rateKnown=true;point.rate=2;point.rateChange=false;point.rateWindowFrom=0;
 check(speed.apply(point).at(0).kind=="Snapshot","settling rate generated a duplicate boundary");
 point.at=point.begin=125;point.position=365;point.positionDiscontinuity=true;
 auto invalidClock=speed.apply(point).at(0);
 check(invalidClock.kind=="PositionDiscontinuity"&&!invalidClock.gap,"clock mismatch failed to cut playing interval or discarded confirmed dwell");
 std::cout<<"Graph timeline identity, readiness, epochs, retirement, ambiguity and ordering passed\n";
 return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
