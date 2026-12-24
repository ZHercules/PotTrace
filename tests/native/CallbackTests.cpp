// Exercise the production callback state machine with only the host query boundary replaced.
#include "../../native/PotTrace.Bridge/src/Bridge.cpp"
#include <iostream>
#include <stdexcept>
#include "PrivacyFixture.h"
#include "MotionSourceFixture.h"
namespace {
long long hostState=1,hostPosition=0,hostDuration=120000;
bool hostAvailable=true;
bool query(HWND,WPARAM key,long long& value){
 if(!hostAvailable)return false;
 switch(key){case 0x5006:value=hostState;break;case 0x5004:value=hostPosition;break;
 case 0x5002:value=hostDuration;break;default:return false;}return true;
}
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void deliver(State& s,const char* kind){callback(s,{std::string(kind)+"\t120000\t0\tC:\\movie.avi",GetTickCount64(),utc()});}
}
int main(){int failures=0;
 auto test=[&](const char* name,auto body){
  hostAvailable=true;hostState=1;hostPosition=0;hostDuration=120000;
  try{body();std::cout<<"PASS "<<name<<'\n';}
  catch(const std::exception& e){++failures;std::cerr<<"FAIL "<<name<<": "<<e.what()<<'\n';}
 };
 test("Late clock samples cannot rewind the active segment or masquerade as seeks",[]{
  mpv::Surface screen{1,1,0,1};
  motion::PlaybackClock clock;
  const auto segment=clock.segment(&screen,1);
  clock.sample(&screen,1,segment,2500,1000,1);
  clock.sample(&screen,1,segment,2200,700,1);
  motion::Clock now{};
  check(clock.read(&screen,1,&now)&&now.segment==segment&&now.sampledAt==1000&&now.positionMs==2500,
        "late observation replaced the active clock");
  clock.sample(&screen,1,segment,2200,1001,1);
  check(clock.segment(&screen,1)!=segment,"real backward seek suppressed");
 });
 test("Delayed position callbacks cannot evict a new DirectShow queue twice",[]{
  mpv::Surface screen{1,1,0,1};
  motion::PlaybackClock clock;
  auto old=clock.graphSegment(&screen,1);
  clock.change();
  auto graph=clock.graphSegment(&screen,1);
  auto live=clock.segment(&screen,1);
  check(graph && graph!=old,"explicit graph boundary ignored");
  clock.sample(&screen,1,live,10800,1000,1,true);
  clock.sample(&screen,1,live,2300,2310,1,true);
  check(live!=clock.segment(&screen,1),"live player missed the inferred seek");
  check(graph==clock.graphSegment(&screen,1),"inferred callback reset the decoded queue");
  clock.change(2);
  check(graph!=clock.graphSegment(&screen,1),"new graph rate did not invalidate the queue");
  check(!clock.graphSegment(&screen,2) && !clock.graphSegment(nullptr,1),"invalid surface accepted");
 });
 test("Initial Studio wait never binds before a real callback and cannot survive close",[]{
  privacy_fixture::Fixture f;f.protect(1,{{128,{}}});f.update(1,true);
  State s;s.graphMode=true;s.policyFile=f.policy;updateCapture(s);
  struct Restore {State* previous=state;~Restore(){state=previous;}} restore;
  state=&s;
  auto send=[&](std::string kind){
   const auto text=kind+"\t-1\t-1\t";
   PotTrace_Enqueue(reinterpret_cast<const uint8_t*>(text.data()),uint32_t(text.size()));
  };
  auto screen=s.surface.view;
  send("Ready");
  check(screen->redraw==-1&&!screen->current&&!screen->bound,"missing initial wait or synthetic token");
  send("Open");
  check(screen->redraw==-1&&!screen->current,"Open alone activated Studio");
  send("Time");
  check(screen->current==1&&screen->redraw==-1,"first real callback lost");
  send("Pause");check(screen->current==-1,"paused startup token lost");
  send("Close");
  check(!screen->redraw&&!screen->current,"close left startup armed");
  send("Ready");send("Open");send("Start");
  check(!screen->redraw&&screen->current==2,"startup rearmed on a different movie");
 });
 test("Only the first PotPlayer opening can complete an initial wait",[]{
  State s;s.graphMode=true;updateCapture(s);
  struct Restore {State* previous=state;~Restore(){state=previous;}} restore;
  state=&s;
  auto send=[](std::string text){text+="\t-1\t-1\t";
   PotTrace_Enqueue(reinterpret_cast<const uint8_t*>(text.data()),uint32_t(text.size()));};
  send("Ready");send("Open");send("Open");
  check(!s.surface.view->redraw&&!s.surface.view->current,"replacement retained startup authorization");
  send("Start");check(s.surface.view->current==2,"replacement lost ordinary playback");
 });
 test("A policy change between callback dispatch and delivery keeps Studio lifecycle events",[]{
  privacy_fixture::Fixture f;f.protect(1,{});
  State s;s.policyFile=f.policy;updateCapture(s);
  auto before=s.published.load();
  const auto path=utf8(f.ordinary.native());
  currentCallback(s,"Start",path,before);
  const LONG film=s.surface.view->current;
  check(film>0,"missing initial film");
  s.surface.view->bound=film;
  f.protect(2,{{11,f.hidden}});f.update(2,true);updateCapture(s);
  check(before!=s.published.load(),"fixture did not replace capture rules");
  auto late=[&](std::string_view event){
   check(!currentCallback(s,event,path,before,300),"stale callback accepted for history");
   check(s.current.pending.empty()&&s.current.approved.empty(),"stale history path retained");
  };
  late("Pause");check(s.surface.view->current==-film,"pause discarded with history");
  late("Resume");check(s.surface.view->current==film,"resume discarded with history");
  late("Time");motion::Clock time{};
  check(s.studioClock.read(s.surface.view,film,&time)&&time.positionMs==300,"playback time discarded with history");
  late("Close");check(!s.surface.view->current&&!s.surface.view->bound,"old film survived close");
  late("Open");late("Start");
  check(s.surface.view->current>0&&s.surface.view->current!=film,"next film reused old Studio token");
  late("Complete");check(!s.surface.view->current,"film survived completion");
 });
 test("Coarse PotPlayer time correction keeps continuous tracking but cannot mask seeks",[]{
  mpv::Surface screen{1,1,0,1};
  motion::PlaybackClock clock;
  const auto first=clock.segment(&screen,1);
  clock.sample(&screen,1,4824,1000);
  clock.sample(&screen,1,6326,2046); // Real 1x PlaybackTime correction
  check(clock.segment(&screen,1)==first,"continuous playback lost its tracking segment");
  clock.sample(&screen,1,7828,3092);
  const auto second=clock.segment(&screen,1);
  check(second!=first,"repeated excess advance hid a seek");
  clock.sample(&screen,1,9428,4092);
  const auto third=clock.segment(&screen,1);
  check(third!=second,"forward seek hidden by callback tolerance");
  clock.sample(&screen,1,9310,5092);
  const auto fourth=clock.segment(&screen,1);
  check(fourth!=third,"backward seek ignored");
  clock.sample(&screen,1,fourth,10812,6138,1);
  check(clock.segment(&screen,1)!=fourth,"precise clock inherited PotPlayer tolerance");
 });
 test("A scaled reference clock is not a periodic PotPlayer seek",[]{
  mpv::Surface screen{1,1,0,1};
  motion::PlaybackClock clock;
  clock.change(1.);
  const auto start=clock.segment(&screen,1);
  clock.setFps(60.,2.);
  clock.sample(&screen,1,1000,1000);
  for(int i=1;i<=6;++i){
   clock.setFps(60.,i==2?1.9:2.);
   clock.sample(&screen,1,1000+2200*i,1000+1100*i);
   check(clock.segment(&screen,1)==start,"2x callback repeatedly reset the body tracker");
  }
  clock.sample(&screen,1,18900,8700);
  check(clock.segment(&screen,1)!=start,"2x callback hid a real seek");
  clock.change();
  auto next=clock.segment(&screen,1);
  clock.sample(&screen,1,1000,9000);
  clock.sample(&screen,1,3200,10100);
  check(clock.segment(&screen,1)!=next,"clock multiplier survived a segment change");
 });
 test("Studio uses PotPlayer time and segment boundaries while history is paused",[]{
  privacy_fixture::Fixture f;f.protect(1,{{128,{}}});f.update(1,true);
  State s;s.graphMode=true;s.policyFile=f.policy;updateCapture(s);
  struct Restore {State* previous=state;~Restore(){state=previous;}} restore;
  state=&s;
  auto send=[&](std::string action,int position=-1){
   auto text=action+"\t10000\t"+std::to_string(position)+"\t"+utf8(f.ordinary.native());
   PotTrace_Enqueue(reinterpret_cast<const uint8_t*>(text.data()),uint32_t(text.size()));
  };
  const auto& api=motion_fixture::api();
  motion_fixture::Clock info{};
  send("Open");send("Start");
  const LONG film=s.surface.view->current;
  check(film>0&&!api.segment(film),"unbound screen accepted");
  auto metadata=GetProcAddress(GetModuleHandleW(nullptr),"PotTrace_MotionRateV1");
  check(metadata!=nullptr,"DirectShow cannot supply the connected frame rate");
  auto publish=reinterpret_cast<void(*)(double,double) noexcept>(metadata);
  publish(120,0.5);
  check(motion_fixture::fps(film)==0,"unbound screen received the frame rate");
  s.surface.view->bound=film;
  publish(120,0.5);
  check(motion_fixture::fps(film)==60 && motion_fixture::fps(film+1)==0,"wrong film or speed for PotPlayer");
  send("Time",250);
  const auto initial=api.segment(film);
  check(initial && api.clock(film,&info) && info.segment==initial && info.positionMs==250 && !info.paused,
        "missing independent playback time");
  check(!api.segment(film+1)&&!api.clock(film+1,&info),"wrong film accepted");
  check(api.acquire(film,initial,0,motion_fixture::allowed,nullptr)==INVALID_HANDLE_VALUE &&
        api.acquire(film,initial,7,motion_fixture::allowed,nullptr)==INVALID_HANDLE_VALUE,
        "path without a trusted player file was opened");
  forgetCapture(s);
  check(motion_fixture::fps(film)==60,"history reset removed the video frame rate");
  publish(60,-1);
  check(!motion_fixture::fps(film),"reverse playback used a forward frame rate");
  publish(59.94,2);
  check(motion_fixture::fps(film)==119.88,"high frame rate was rounded or capped");
  check(api.segment(film)==initial && s.path.empty()&&s.outgoing.empty(),"history reset interrupted Studio");
  auto changed=GetProcAddress(GetModuleHandleW(nullptr),"PotTrace_MotionSegmentV1");
  check(changed!=nullptr,"DirectShow cannot report seeks");
  reinterpret_cast<void(*)(double)>(changed)(1.5);
  check(api.segment(film)!=initial && !api.clock(film,&info),"old time survived a DirectShow seek");
  send("Time",4000);
  check(api.clock(film,&info)&&info.positionMs==4000&&info.rate==1.5,"post-seek clock or rate lost");
  send("Pause");send("Time",4010);
  check(api.clock(film,&info)&&info.paused,"pause absent");
  send("Close");
  check(!motion_fixture::fps(film),"closed PotPlayer film still has a frame rate");
  check(!api.segment(film)&&!api.clock(film,&info)&&s.outgoing.empty()&&s.path.empty(),"close left access or history");
 });
 test("Pause arrives before delayed Start",[]{State s;deliver(s,"Open");deliver(s,"Pause");deliver(s,"Start");
  check(s.active&&s.playState=="Paused","Start must observe paused state, never invent Playing");
  for(auto& event:s.outgoing)check(event.json.find("\"state\":\"Playing\"")==std::string::npos,"no fictitious playing event");});
 test("Start after playback has stopped",[]{State s;hostState=-1;deliver(s,"Open");deliver(s,"Start");
  check(!s.active,"stale Start must not activate a stopped movie");});
 test("Start query timeout",[]{State s;hostAvailable=false;deliver(s,"Open");deliver(s,"Start");
  check(!s.active&&s.playState=="Unknown","missing observation must not create playing time");
  hostAvailable=true;sample(s,GetTickCount64());check(s.active&&s.playState=="Paused","later successful observation can activate");});
 test("New Open clears old duration",[]{State s;s.duration=999999;deliver(s,"Open");
  check(s.duration==0,"old movie duration must not leak into new Open");});
 test("Playing Start uses actual position",[]{State s;hostState=2;hostPosition=5432;deliver(s,"Start");
  check(s.active&&s.playState=="Playing"&&s.pos==5432,"observed playing state and position are preserved");});
 test("Graph mode ignores delayed script and window samples",[]{State s;s.graphMode=true;deliver(s,"Open");deliver(s,"Start");sample(s,100);
  check(s.outgoing.empty()&&s.path.empty(),"legacy observations mutated graph mode");});
 test("Graph serialization preserves source capture and unknown position",[]{State s;s.graphMode=true;
  GraphFact f;f.binding=1;f.qualified=true;f.at=f.begin=100;f.path="C:/a.mp4";f.state=GraphState::Paused;
  graphCallback(s,f,"2026-11-17T00:00:00.100Z");check(s.outgoing.size()==1,"graph open absent");
  auto j=s.outgoing.front().json;check(j.find("\"monotonicMs\":100")!=std::string::npos&&j.find("\"positionMs\":null")!=std::string::npos&&j.find("\"quality\":\"Observed\"")!=std::string::npos,"graph payload fabricated position/time/quality");});
 test("Deferred pause preserves UTC as well as monotonic capture",[]{State s;s.graphMode=true;
  GraphFact f;f.binding=1;f.qualified=true;f.at=f.begin=100;f.path="C:/a.mp4";f.state=GraphState::Playing;
  graphCallback(s,f,"2026-11-17T00:00:00.100Z");
  f.kind=GraphFactKind::Sample;f.at=f.begin=200;f.position=100;f.duration=30000;graphCallback(s,f,"2026-11-17T00:00:00.200Z");
  f.kind=GraphFactKind::Ready;f.at=f.begin=210;f.state=GraphState::Paused;graphCallback(s,f,"2026-11-17T00:00:00.210Z");
  f.kind=GraphFactKind::Sample;f.at=f.begin=230;f.position=110;graphCallback(s,f,"2026-11-17T00:00:00.230Z");
  bool found=false;for(auto& e:s.outgoing)if(e.json.find("\"kind\":\"Paused\"")!=std::string::npos){found=true;check(e.json.find("2026-11-17T00:00:00.210Z")!=std::string::npos,"pause UTC used late position timestamp");}
  check(found,"deferred pause absent");});
 test("Estimated rate transition preserves unknown value and window",[]{State s;s.graphMode=true;
  GraphTransition e;e.epoch=1;e.path="C:/a.mp4";e.at=1000;e.kind="RateChanged";e.state="Playing";e.estimatedRate=true;e.rateKnown=false;e.rateWindowFrom=200;
  graphTransitions(s,{e},"2026-11-17T00:00:01.000Z",1000);auto j=s.outgoing.front().json;
  check(j.find("\"rate\":null")!=std::string::npos&&j.find("\"rateIsEstimated\":true")!=std::string::npos&&j.find("\"rateWindowStartMs\":200")!=std::string::npos,"unknown rate converted to 1 or window dropped");
 });
 test("Graph disable preserves workers for later re-enable",[]{State s;s.graphMode=true;auto previous=state;state=&s;PotTrace_Shutdown();state=previous;
  check(!s.stop,"script finalization killed graph workers permanently");});
 test("Protected graph limits smooth progress but preserves edges and the last point",[]{
  privacy_fixture::Fixture f;f.protect(1,{});State s;s.graphMode=true;s.policyFile=f.policy;updateCapture(s);
  GraphTransition e;e.epoch=1;e.path="C:/a.mp4";e.state="Playing";e.duration=50000;
  auto push=[&](uint64_t at,const char* kind){
   e.kind=kind;e.at=at;e.position=at;graphTransitions(s,{e},"2026-11-17T00:00:01.000Z",at);
  };
  push(1000,"MediaOpened");
  for(uint64_t t=1010;t<=1990;t+=10)push(t,"Snapshot");
  e.state="Paused";push(2000,"Paused");
  check(s.outgoing.size()>=6&&s.outgoing.size()<=8,"expected bounded protected snapshot frequency");
  check(s.outgoing.front().json.find("MediaOpened")!=std::string::npos,"lost opening");
  check(s.outgoing[s.outgoing.size()-2].json.find("\"positionMs\":1990")!=std::string::npos,"lost last position");
  check(s.outgoing.back().json.find("Paused")!=std::string::npos,"lost pause");
  e.state="Playing";push(2100,"Resumed");push(2110,"Snapshot");
  e.gap=true;push(2120,"Seeked");
  check(s.outgoing.back().json.find("\"quality\":\"Gap\"")!=std::string::npos,"lost seek gap");
  check(s.outgoing[s.outgoing.size()-2].json.find("\"positionMs\":2110")!=std::string::npos,"lost position before seek");
  for(size_t i=0;i<s.outgoing.size();i++)check(s.outgoing[i].seq==static_cast<long long>(i+1),"coalescing created a sequence gap");
 });
 test("Plain and protected graph bound steady and stationary progress",[]{
  for(bool protect:{false,true}){
   privacy_fixture::Fixture f;State s;s.graphMode=true;
   if(protect){f.protect(1,{});s.policyFile=f.policy;updateCapture(s);}
   GraphTransition e;e.epoch=1;e.path="C:/a.mp4";e.state="Playing";e.duration=50000;
   auto push=[&](uint64_t at,long long pos,const char* kind){
    e.kind=kind;e.at=at;e.position=pos;graphTransitions(s,{e},utc(),at);
   };
   e.privacyLock=protect;
   push(1000,0,"MediaOpened");
   for(int t=20;t<=2000;t+=20){
    // Two real measurements can share a Windows timer tick.
    push(t+1000,t-1,"Snapshot");
    push(t+1000,t,"Snapshot");
   }
   e.state="Paused";push(3010,2000,"Paused");
   check(s.outgoing.size()<=13,"too many smooth writes");
   auto count=s.outgoing.size();
   for(int t=100;t<=3000;t+=100)push(t+3010,2000,"Snapshot");
   check(s.outgoing.size()-count<=4&&s.outgoing.size()-count>=2,"stationary heartbeat cadence");
   push(6030,3000,"Snapshot");
   check(s.outgoing.back().json.find("\"positionMs\":3000")!=std::string::npos,"paused seek held back");
  }
 });
 test("A policy change revokes pending protected progress before a later boundary",[]{
  privacy_fixture::Fixture f;f.protect(1,{});State s;s.graphMode=true;s.policyFile=f.policy;updateCapture(s);
  GraphTransition e;e.epoch=7;e.path="C:/private.mp4";e.state="Playing";e.duration=50000;
  e.at=1000;e.position=1000;e.kind="MediaOpened";graphTransitions(s,{e},utc(),e.at);
  e.at=1025;e.position=1025;e.kind="Snapshot";graphTransitions(s,{e},utc(),e.at);
  check(s.outgoing.size()==1,"sample was not held");
  f.update(2);f.protect(2,{});updateCapture(s);
  e.epoch=8;e.path="C:/other.mp4";e.at=1200;e.position=0;e.kind="MediaOpened";
  graphTransitions(s,{e},utc(),e.at);
  check(s.outgoing.size()==1&&s.outgoing.front().json.find("other.mp4")!=std::string::npos,
        "old path escaped during a policy change");
 });
 test("Privacy protocol stamps even the first callback",[]{State s;deliver(s,"Open");
  check(s.outgoing.front().json.find("\"captureRevision\":0")!=std::string::npos,"missing revision");
  check(s.outgoing.front().json.find("\"privacyLock\":false")!=std::string::npos,"missing privacy decision");});
 test("Protected recording requires a matching, intact local rule set",[]{
  privacy_fixture::Fixture f; State s;s.policyFile=f.policy;
  refreshPolicy(s);
  check(!s.rules->capture(),"missing rules permitted capture");
  f.protect(2,{});refreshPolicy(s);
  check(!s.rules->capture(),"mismatched revision permitted capture");
  f.protect(1,{{11,f.hidden},{16,f.allowed.parent_path()}});
  refreshPolicy(s);check(s.rules->capture(),"valid protected policy rejected");
  auto privateResult=s.rules->decide(utf8(f.blocked.native()));
  check(privateResult.block&&privateResult.lock,"private child did not inherit restrictions");
  check(!s.rules->decide(utf8(f.ordinary.native())).block,"matched sibling with common prefix");
  check(!s.rules->decide(utf8(f.allowed.native())).block,"confirmed child exception ignored");
  check(s.rules->decide("C:\\definitely-absent\\file.mp4").block,"unresolved target accepted");
  check(s.rules->decide("\\\\share\\x.mp4").block,"network path accepted");
  check(s.rules->decide("C:\\movie.mp4:stream").block,"alternate stream accepted");
  s.path=utf8(f.ordinary.native());emit(s,"MediaOpened",10,utc());
  check(!s.outgoing.empty(),"ordinary movie not captured");
  auto old=s.rules;f.update(2,true);
  check(!old->current(f.policy),"stale retry remained authorized");
  refreshPolicy(s);check(s.outgoing.empty()&&s.path.empty(),"pause retained media");
  f.update(3);f.protect(3,{{32,{}}});refreshPolicy(s);
  check(s.rules->capture(),"legacy global bit stopped recording");
  std::ofstream(f.rules).put('!');refreshPolicy(s);
  check(!s.rules->capture(),"damaged package permitted capture");
  f.update(4);f.protect(4,{{128,{}}});refreshPolicy(s);
  check(s.rules->trusted()&&!s.rules->capture(),"protected stop failed");
  f.update(5);f.protect(5,{{160,{}}});refreshPolicy(s);
  check(s.rules->trusted()&&!s.rules->capture(),"legacy combined stop flag invalid");
  f.update(6);f.protect(6,{{67,f.hidden},{16,f.allowed.parent_path()}});refreshPolicy(s);
  check(s.rules->decide(utf8(f.allowed.native())).block,"child exception bypassed legacy exclusion");
  f.update(7,true);f.protect(7,{{161,{}}});refreshPolicy(s);
  check(!s.rules->capture()&&s.rules->permitsTiming(false),"manual no-record grant rejected");
  std::ofstream(f.policy)<<"{\"Enabled\":false,\"RecordingPaused\":true,\"Revision\":7}";
  refreshPolicy(s);
  check(!s.rules->permitsTiming(false)&&!s.rules->permitsTiming(true),"disabled statistics allowed a timer");
  f.update(8,true);f.protect(8,{{128,{}}});refreshPolicy(s);
  check(!s.rules->permitsTiming(true),"owner stop overrode a guest pause");
 });
 test("Conceal immediately closes both gates and discards queued protected media",[]{
  privacy_fixture::Fixture f;f.protect(1,{});
  State s;s.policyFile=f.policy;s.graphMode=s.collectorMode=true;updateCapture(s);
  struct Restore {State* previous=state;~Restore(){state=previous;}} restore;
  state=&s;
  auto original=s.rules;
  s.epoch=guid();s.path=utf8(f.ordinary.native());emit(s,"MediaOpened",1,utc());
  check(!s.outgoing.empty()&&original->capture(),"missing live media");
  auto name=wide("Local\\PotTrace.Conceal."+s.instance+".1");
  OpenStop signal(OpenEventW(EVENT_MODIFY_STATE,FALSE,name.c_str()),CloseHandle);
  check(signal&&SetEvent(signal.get()),"no signal for this active capture revision");
  check((PotTrace_CollectorState()&32)&&!original->capture()&&!original->current(f.policy),
        "old snapshots can still admit or send data before the policy file changes");
  updateCapture(s);
  check(s.outgoing.empty()&&!s.outBytes&&s.path.empty()&&s.epoch.empty(),"queue survived concealment");
  GraphFact late;late.binding=1;late.opening=1;late.qualified=true;late.begin=late.at=101;
  late.path=utf8(f.ordinary.native());late.state=GraphState::Playing;
  graphCallback(s,late,utc());
  check(s.path.empty()&&!s.active&&!s.progress,"late graph callback reacquired concealed media");
  f.update(2);updateCapture(s);
  f.update(1);updateCapture(s);
  check(!s.rules->capture(),"transient policy replacement cleared the stop");
  check(ResetEvent(signal.get())&&!original->capture(),"reset resumed a revoked revision");
  f.update(2,true);f.protect(2,{{128,{}}});updateCapture(s);
  check(!s.rules->capture(),"persisted pause permitted playback");
  f.update(3);f.protect(3,{});updateCapture(s);
  check(s.rules->capture()&&SetEvent(signal.get())&&s.rules->capture(),"stale signal affected fresh revision");
 });
 test("Per-open withdrawal drops queued events and expires on a real open",[]{
  privacy_fixture::Fixture f; State s;s.policyFile=f.policy;f.protect(1,{});refreshPolicy(s);
  s.epoch=guid();s.path=utf8(f.ordinary.native());emit(s,"MediaOpened",1,utc());
  auto name=wide("Local\\PotTrace.Stop."+s.instance+"."+s.epoch);
  auto signal=OpenEventW(EVENT_MODIFY_STATE,FALSE,name.c_str());
  check(signal&&SetEvent(signal),"unable to stop a protected open");
  CloseHandle(signal);
  emit(s,"Snapshot",2,utc());
  check(s.outgoing.empty()&&!s.outBytes,"old media survived an owner stop");
  f.update(2);f.protect(2,{});refreshPolicy(s);s.epoch=s.signalEpoch;
  emit(s,"Snapshot",3,utc());check(s.outgoing.empty(),"policy change resumed a stopped film");
  s.epoch=guid();s.path=utf8(f.ordinary.native());emit(s,"MediaOpened",4,utc());
  check(s.outgoing.size()==1,"reopening a movie did not reset the stop signal");
 });
 test("Withdrawn graph workers lose permission before querying a renderer",[]{
  privacy_fixture::Fixture f;f.protect(1,{});
  State s;s.policyFile=f.policy;s.graphMode=true;updateCapture(s);
  struct Restore {State* previous=state;~Restore(){state=previous;}} restore;
  state=&s;
  GraphFact fact;fact.binding=1;fact.opening=92;fact.qualified=true;
  fact.begin=fact.at=GetTickCount64();fact.state=GraphState::Playing;fact.path=utf8(f.ordinary.native());
  graphCallback(s,fact,utc());
  check(s.stopSignal && SetEvent(s.stopSignal.get()),"no stop signal");
  withdrawCapture(s);
  check(s.path.empty()&&s.outgoing.empty()&&PotTrace_OpeningWithdrawn(92),"worker retained a stopped movie");
  check(!PotTrace_OpeningWithdrawn(93),"different worker stopped");
  graphCallback(s,fact,utc());
  check(s.path.empty()&&s.outgoing.empty(),"late graph callback reacquired media");
  fact.opening=93;fact.binding=2;graphCallback(s,fact,utc());
  check(!s.path.empty()&&!s.outgoing.empty(),"fresh open did not resume");
 });
 test("Approved source retains a burst of named startup observations",[]{
  privacy_fixture::Fixture f;f.protect(1,{{13,f.hidden}});
  State s;s.graphMode=s.collectorMode=s.confirmCallbackPath=true;s.policyFile=f.policy;
  struct Restore {State* previous=state;~Restore(){state=previous;}} restore;
  state=&s;updateCapture(s);s.item.enable(true);
  auto path=utf8(f.blocked.native());
  auto send=[&](const std::string& fields){
   auto line=fields+"\t"+path;
   PotTrace_Enqueue(reinterpret_cast<const uint8_t*>(line.data()),uint32_t(line.size()));
  };
  auto burst=[&]{
   send("Open\t-1\t-1");send("Start\t14966\t-1");send("Time\t14966\t375");
  };
  auto other=utf8(f.ordinary.native());
  check(PotTrace_AllowSource(other.data(),uint32_t(other.size()),1,2)>0,"other source refused");
  burst();
  check(!s.item.current(GetTickCount64()+1),"another graph authorized this callback");
  check(PotTrace_AllowSource(path.data(),uint32_t(path.size()),1,1)>0,"directory approval failed");
  burst();resolveCurrent(s);
  send("Time\t14966\t400");send("Time\t14966\t1375");
  auto proof=s.item.observation(path,GetTickCount64()+1);
  check(proof.epoch&&proof.first==375&&proof.next==1375&&proof.startDuration==14966,"startup witnesses lost during directory resolution");
  check(s.surface.view->current>0&&s.current.restrictions.lock,"legacy effect bit interfered with Studio or lock");
  f.protect(2,{{11,f.hidden}});f.update(2);updateCapture(s);s.item.enable(true);
  burst();resolveCurrent(s);
  check(!s.item.current(GetTickCount64()+1),"revoked approval authorized a callback");
 });
 test("Directory decisions precede graph queue and never expose the lock target",[]{
  privacy_fixture::Fixture f;f.protect(1,{{11,f.hidden}});
  State s;s.graphMode=s.collectorMode=s.confirmCallbackPath=true;s.policyFile=f.policy;
  struct Restore {State* previous=state;~Restore(){state=previous;}} restore;
  state=&s;
  updateCapture(s);
  auto path=utf8(f.blocked.native());
  auto script=[&](const std::string& action){
   auto line=action+"\t12345\t123\t"+path;
   PotTrace_Enqueue(reinterpret_cast<const uint8_t*>(line.data()),uint32_t(line.size()));
   resolveCurrent(s);
  };
  script("Open");check(s.outgoing.empty(),"preload locked the owner window");
  script("Start");script("Time");
  check(s.outgoing.size()==1 && s.outgoing.front().json.find("\"privacyLock\":true")!=std::string::npos,
        "directory did not issue exactly one anonymous lock event");
  check(s.outgoing.front().json.find("hidden-token")==std::string::npos &&
        s.outgoing.front().json.find("\"positionMs\":null")!=std::string::npos && !s.item.current(GetTickCount64()+1),
        "blocked callback retained media");
  check(PotTrace_AllowSource(path.data(),uint32_t(path.size()),1,1)==0,"blocked graph source authorized");
  PotTraceGraphPacket packet;packet.path=path.data();packet.pathLength=uint32_t(path.size());
  packet.binding=1;packet.qualified=1;packet.state=2;packet.captureRevision=1;packet.begin=packet.at=GetTickCount64();
  check(PotTrace_Graph(&packet)==2 && s.graphBytes==0,"unapproved observation reached warmup");
  auto segment=packet;segment.kind=2;segment.path=nullptr;segment.pathLength=0;segment.position=456;
  check(PotTrace_Graph(&segment)==2 && s.graphBytes==0,"unapproved progress reached the stream origin cache");
  auto token=s.surface.view->current;
  check(token>0,"Studio unavailable during directory block");
  script("Pause");check(s.surface.view->current==-token,"pause changed Studio media token");
  script("Resume");check(s.surface.view->current==token,"resume changed Studio media token");
  script("Close");check(s.surface.view->current==0,"old Studio token survived close");
  path=utf8(f.ordinary.native());script("Open");script("Start");
  check(s.surface.view->current!=token && s.surface.view->current!=0,"new video reused the old Studio token");
  check(PotTrace_AllowSource(path.data(),uint32_t(path.size()),1,1)>0,"ordinary source rejected");
  packet.path=path.data();packet.pathLength=uint32_t(path.size());packet.captureRevision=1;
  Sleep(20);packet.begin=packet.at=GetTickCount64();
  check(PotTrace_Graph(&packet)==0 && s.graphBytes>0,"allowed observation rejected");
  GraphFact fact;fact.binding=1;fact.qualified=true;fact.begin=fact.at=packet.at;
  fact.state=GraphState::Playing;fact.path=path;graphCallback(s,fact,utc());
  auto recording=s.epoch;check(!recording.empty(),"ordinary open did not supply a token");
  token=s.surface.view->current;
  f.protect(2,{{32,{}}});f.update(2,true);updateCapture(s);
  check(s.surface.view->current==token && !s.graphBytes && s.outgoing.empty() && s.path.empty(),"old buffers survived pause");
  f.protect(3,{});f.update(3);updateCapture(s);
  check(PotTrace_Graph(&packet)==2,"late result crossed revision");
  fact.binding=2;fact.begin=fact.at=GetTickCount64();graphCallback(s,fact,utc());
  check(s.epoch==recording,"changing policy invented a new film");
  script("Close");script("Open");script("Start");
  fact.kind=GraphFactKind::Closed;graphCallback(s,fact,utc());
  fact.kind=GraphFactKind::Ready;fact.binding=3;graphCallback(s,fact,utc());
  check(s.epoch!=recording,"actual reopen reused a media epoch");
 });
 test("A graph-only open and transient invalid rules survive a policy refresh",[]{
  privacy_fixture::Fixture f;f.protect(1,{});
  State s;s.graphMode=true;s.policyFile=f.policy;updateCapture(s);
  GraphFact fact;fact.binding=1;fact.opening=110;fact.qualified=true;fact.begin=fact.at=500;
  fact.state=GraphState::Playing;fact.path=utf8(f.ordinary.native());fact.privacyLock=true;
  graphCallback(s,fact,utc());
  check(s.outgoing.back().json.find("\"privacyLock\":true")!=std::string::npos,"missing open lock");
  auto recording=s.epoch;
  f.protect(2,{});updateCapture(s);
  check(!s.rules->capture()&&s.path.empty(),"mixed policy files failed open");
  f.update(2);updateCapture(s);
  fact.binding=2;fact.begin=fact.at=600;graphCallback(s,fact,utc());
  check(recording==s.epoch&&s.outgoing.back().json.find("\"privacyLock\":false")!=std::string::npos,"same graph re-locked");
  f.protect(3,{});f.update(3);updateCapture(s);
  fact.binding=3;fact.opening=111;fact.begin=fact.at=700;graphCallback(s,fact,utc());
  check(recording!=s.epoch,"new graph reused a previous epoch");
 });
 test("Changing an idle policy does not mark the next open as interrupted",[]{
  privacy_fixture::Fixture f;f.protect(1,{});
  State s;s.graphMode=true;s.policyFile=f.policy;updateCapture(s);
  emit(s,"InstanceStarted",1,utc());
  f.update(2);f.protect(2,{});updateCapture(s);
  GraphFact fact;fact.binding=1;fact.qualified=true;fact.begin=fact.at=2;
  fact.state=GraphState::Playing;fact.path=utf8(f.ordinary.native());graphCallback(s,fact,utc());
  check(s.outgoing.size()==1&&s.outgoing.front().json.find("\"quality\":\"Observed\"")!=std::string::npos,
        "idle switch prevented publication of the next session");
 });
 test("A same-user pipe from a different installation cannot receive protected frames",[]{
  auto name=L"\\\\.\\pipe\\PotTrace.Tests."+wide(guid());
  HANDLE server=CreateNamedPipeW(name.c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_FIRST_PIPE_INSTANCE,
      PIPE_TYPE_BYTE|PIPE_REJECT_REMOTE_CLIENTS,1,1024,1024,0,nullptr);
  check(server!=INVALID_HANDLE_VALUE,"cannot create isolated pipe");
  std::unique_ptr<void,decltype(&CloseHandle)> listener(server,CloseHandle);
  HANDLE client=CreateFileW(name.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
  check(client!=INVALID_HANDLE_VALUE,"cannot connect to isolated pipe");
  std::unique_ptr<void,decltype(&CloseHandle)> peer(client,CloseHandle);
  DWORD session=0;ProcessIdToSessionId(GetCurrentProcessId(),&session);
  wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);
  check(expectedHost(client,executable,session),"wrongly rejected the matching host");
  check(!expectedHost(client,L"C:\\other-copy\\PotTrace.exe",session),"accepted a different executable");
  check(!expectedHost(client,executable,session+1),"accepted a different login session");
 });
 test("Terminal close survives a full sample queue",[]{State s;s.graphMode=true;auto previous=state;state=&s;
  GraphFact open;open.binding=1;open.qualified=true;open.at=open.begin=100;open.path="C:/movie.mp4";open.state=GraphState::Paused;
  graphCallback(s,open,"2026-11-18T00:00:00.100Z");
  GraphRaw queued;while(s.graphRaw.push(queued)){}
  const auto result=PotTrace_RetireGraph(1,200);drainGraphRetirements(s);state=previous;
  check(result==0,"terminal close was rejected by sample backpressure");
  check(s.outgoing.back().json.find("MediaClosed")!=std::string::npos,"close not delivered");});
 return failures?1:0;
}
