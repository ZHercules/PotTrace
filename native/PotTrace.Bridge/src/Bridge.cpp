#include <windows.h>
#include <sddl.h>
#include <objbase.h>
#include <string>
#include <vector>
#include <deque>
#include <mutex>
#include <atomic>
#include "../include/PipeTransport.h"
#include "../include/GraphTimeline.h"
#include "../include/GraphPacket.h"
#include "../include/PlaybackIdentity.h"
#include "../include/PlaybackWarmup.h"
#include "../../PotTrace.Collector/include/CollectorConfig.h"
#include "../include/MpscQueue.h"
#include "../include/MotionClock.h"
#include "../../PotTrace.Mpv/Surface.h"

namespace {
using namespace pottrace;
std::string shiftedUtc(const std::string& stamp,int64_t deltaMs){
 if(!deltaMs)return stamp;SYSTEMTIME t{};
 if(sscanf_s(stamp.c_str(),"%hu-%hu-%huT%hu:%hu:%hu.%huZ",&t.wYear,&t.wMonth,&t.wDay,&t.wHour,&t.wMinute,&t.wSecond,&t.wMilliseconds)!=7)return stamp;
 FILETIME ft{};if(!SystemTimeToFileTime(&t,&ft))return stamp;ULARGE_INTEGER ticks;ticks.LowPart=ft.dwLowDateTime;ticks.HighPart=ft.dwHighDateTime;ticks.QuadPart+=deltaMs*10000;
 ft.dwLowDateTime=ticks.LowPart;ft.dwHighDateTime=ticks.HighPart;FileTimeToSystemTime(&ft,&t);
 char value[40];sprintf_s(value,"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);return value;
}
struct Raw {std::string text;ULONGLONG at;std::string stamp;RuleSnapshot rules;};
struct GraphRaw {GraphFact fact;std::string stamp;uint64_t lossSerial=0;RuleSnapshot rules;};
struct GraphProgress {GraphTransition point;std::string stamp;uint64_t referenceAt;};
struct GraphRetirement {std::atomic<uint64_t> binding{0};uint64_t at=0;};
// Only the current open is eligible. The player callback can supply a path
// even during a pause. Keep at most one transient name for the local resolver,
// never a queue of pending media, playback positions or unapproved events.
struct CurrentOpen {
 std::mutex gate;
 LONG generation=0;
 bool open=false,started=false,paused=false,resolved=false,lockSent=false;
 std::string pending,approved;
 DirectoryDecision restrictions;
 void close(){
  open=started=paused=resolved=lockSent=false;
  pending.clear();approved.clear();restrictions={};
 }
 void display(mpv::Surface* view)const{
  if(!view)return;
  InterlockedExchange(&view->current,started?(paused?-generation:generation):0);
  if(!started)InterlockedExchange(&view->bound,0);
 }
};
struct State : Transport {
 PlaybackIdentity item;bool confirmCallbackPath=false;
 mpv::SurfaceLink surface{true,true};
 motion::PlaybackClock studioClock;
 CurrentOpen current;
 // A worker resolves each source outside the fence. A packet must match its
 // approved binding and name before it can enter the warmup queue.
 struct Approval {uint64_t binding=0;std::string source;DirectoryDecision decision;RuleSnapshot rules;};
 std::mutex approvalGate;
 std::array<Approval,4> approvals{};
 std::atomic<uint64_t> policySince{0};
 // Binding IDs rotate on a pause. Keep only the random open token and the
 // callback / filter generations so resuming cannot bypass a per-open stop.
 uint64_t lastOpening=0;LONG lastGeneration=0;std::string openId;
 std::atomic<uint64_t> withdrawnOpening=0;
 std::string withdrawnEpoch;
 bool openingLocked=false,concealHandled=false;
 PlaybackWarmup warmup;
 std::optional<GraphProgress> progress;
 std::atomic<uint64_t> firstCallback{0},firstReady{0},firstMatched{0};
 std::atomic<bool> pluginDisabled=false,scriptKnown=false;std::mutex rawGate;
 std::deque<Raw> raw;size_t rawBytes=0;bool rawGap=false;
 MpscQueue<GraphRaw,4096> graphRaw;std::atomic<size_t> graphBytes{0};GraphTimeline timeline;uint64_t graphEpoch=0;
 std::atomic<uint64_t> graphLoss{0};uint64_t graphHandledLoss=0;
 GraphRetirement retirements[16];
 long long ratePos=0;ULONGLONG last=0,rateAt=0;int warmSamples=0;bool active=false;HWND hwnd=nullptr;
};
State* state=nullptr;std::mutex initGate;
void forgetCapture(State& s){
 s.policySince=GetTickCount64();
 s.item.enable(false);
 s.warmup.reset();s.timeline.forgetMedia();s.graphEpoch=0;s.progress.reset();
 s.active=false;s.last=s.rateAt=s.ratePos=s.warmSamples=0;
 s.path.clear();s.epoch.clear();s.duration=s.pos=0;s.rateWindowFrom=0;s.playState="Unknown";
 {std::lock_guard lock(s.approvalGate);s.approvals={};}
 {std::lock_guard lock(s.rawGate);s.raw.clear();s.rawBytes=0;s.rawGap=false;}
 GraphRaw stale;
 for(size_t i=0;i<4096&&s.graphRaw.pop(stale);++i)s.graphBytes-=sizeof(GraphRaw)+stale.fact.path.size();
}
void updateCapture(State& s){
 auto changed=refreshPolicy(s);
 const bool concealed=s.rules->concealed();
 if(!changed&&(!concealed||s.concealHandled))return;
 s.concealHandled=concealed;
 if(concealed){
  std::lock_guard lock(s.outGate);
  discardQueue(s);
 }
 forgetCapture(s);
 std::lock_guard lock(s.current.gate);
 auto& c=s.current;
 c.pending.clear();c.approved.clear();c.resolved=!s.rules->needsLocalDecision();
 c.display(s.surface.view);
}
void withdrawCapture(State& s){
 if(!stopped(s.stopSignal)||s.signalEpoch.empty()||s.signalEpoch==s.withdrawnEpoch)return;
 s.withdrawnEpoch=s.signalEpoch;
 s.withdrawnOpening=s.lastOpening;
 {
  std::lock_guard lock(s.current.gate);
  auto& c=s.current;
  if(c.open && (!s.graphMode||c.generation==s.lastGeneration)){
   c.restrictions.block=true;
   c.pending.clear();c.approved.clear();
  }
 }
 forgetCapture(s);
 std::lock_guard lock(s.outGate);
 pruneStopped(s);
}
bool currentCallback(State& s,std::string_view kind,std::string_view path,RuleSnapshot rules,int64_t position=-1){
 auto& c=s.current;
 std::lock_guard lock(c.gate);
 if(kind=="Close"||kind=="Complete"){
  if(s.surface.view)InterlockedExchange(&s.surface.view->redraw,0);
  s.studioClock.setFps(0,0);
  s.studioClock.change();
  bool accepted=s.published.load()==rules&&c.resolved&&!c.restrictions.block&&(c.approved.empty()||path==c.approved);
  c.close();c.display(s.surface.view);return accepted;
 }
 if(kind=="Open"||(!c.open&&(kind=="Start"||kind=="Time"||kind=="Pause"||kind=="Resume"))){
  if(c.generation&&s.surface.view)InterlockedExchange(&s.surface.view->redraw,0);
  s.studioClock.setFps(0,0);
  s.studioClock.change();
  s.item.forget();
  c.close();c.open=true;
  c.generation=c.generation==LONG_MAX?1:c.generation+1;
 }
 if(!c.open)return false;
 if(kind=="Start"||kind=="Time"||kind=="Pause"||kind=="Resume")c.started=true;
 if(kind=="Pause")c.paused=true;
 if(kind=="Resume")c.paused=false;
 // A policy refresh may race dispatch. Apply player state even if history
 // must discard this callback before examining or retaining its path.
 c.display(s.surface.view);
 // PlaybackTime comes from the active player callback. Only a bound Studio
 // window needs this clock, including when history has no permitted path.
 if(kind=="Time")s.studioClock.sample(s.surface.view,c.generation,position);
 if(s.published.load()!=rules || (c.restrictions.block && !rules->needsLockDecision()))return false;
 if(!rules->needsLocalDecision())c.resolved=true;
 if(c.resolved&&!c.approved.empty()&&path!=c.approved){
  c.approved.clear();c.resolved=false;
 }
 // The graph worker can finish the directory check before PotPlayer
 // dispatches Open, Start and Time together. Reuse only its exact verdict
 // without waiting for I/O or retaining any unapproved position.
 if(!c.resolved && s.confirmCallbackPath && rules->capture() && !s.suppressed &&
    !path.empty() && (c.pending.empty()||c.pending==path)){
  std::unique_lock approval(s.approvalGate,std::try_to_lock);
  if(approval)for(const auto& a:s.approvals){
   if(!a.binding||a.rules!=rules||a.source!=path)continue;
   c.restrictions.tighten(a.decision);
   c.approved=path;c.pending.clear();c.resolved=true;
   break;
  }
 }
 if(!c.resolved && c.pending.empty()){
  if(path.empty()){c.restrictions=DirectoryDecision::uncertain();c.resolved=true;}
  else c.pending=path;
 }
 return c.resolved&&!c.restrictions.block;
}
void resolveCurrent(State& s){
 auto& c=s.current;
 std::unique_lock lock(c.gate);
 if(!c.open)return;
 if(!c.pending.empty()){
  auto candidate=std::move(c.pending);c.pending.clear();
  auto generation=c.generation;
  lock.unlock();
  auto decision=s.rules->decide(candidate);
  lock.lock();
  if(!c.open||c.generation!=generation||c.resolved)return;
  c.pending.clear();c.restrictions.tighten(decision);c.resolved=true;
  if(!c.restrictions.block&&s.rules->capture()&&!s.pluginDisabled&&!s.suppressed){
   c.approved=candidate;
   if(s.confirmCallbackPath)s.item.callback("Open",candidate,GetTickCount64());
  }
  c.display(s.surface.view);
 }
 if(c.started && c.restrictions.lock && (c.restrictions.block||!s.rules->capture()) && !c.lockSent){
  c.lockSent=true;lock.unlock();emit(s,"InstanceStarted",GetTickCount64(),utc(),false,true);
 }
}
#ifdef _DEBUG
void testTrace(const wchar_t* variable,std::string_view message){
 wchar_t file[32768];DWORD n=GetEnvironmentVariableW(variable,file,32768);if(!n||n>=32768)return;
 HANDLE stream=CreateFileW(file,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(stream!=INVALID_HANDLE_VALUE){auto line=std::to_string(GetTickCount64())+"\t"+std::string(message)+"\n";DWORD written;WriteFile(stream,line.data(),static_cast<DWORD>(line.size()),&written,nullptr);CloseHandle(stream);}
}
#endif
BOOL CALLBACK findWindow(HWND h,LPARAM arg){DWORD pid=0;GetWindowThreadProcessId(h,&pid);if(pid!=GetCurrentProcessId())return TRUE;wchar_t cls[80];GetClassNameW(h,cls,80);if(wcscmp(cls,L"PotPlayer64")==0){*reinterpret_cast<HWND*>(arg)=h;return FALSE;}return TRUE;}
#ifdef POTTRACE_BRIDGE_TEST
bool query(HWND h,WPARAM key,long long& value);
#else
bool query(HWND h,WPARAM key,long long& value){DWORD_PTR result=0;if(!h||!SendMessageTimeoutW(h,WM_USER,key,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,80,&result))return false;value=static_cast<LONG_PTR>(result);return true;}
#endif
void sample(State& s,ULONGLONG now){
 if(s.graphMode||!s.rules->capture()||s.path.empty())return;
 if(!s.hwnd||!IsWindow(s.hwnd))EnumWindows(findWindow,reinterpret_cast<LPARAM>(&s.hwnd));
 long long status=0,pos=0,total=0;
 if(!query(s.hwnd,0x5006,status)||!query(s.hwnd,0x5004,pos)||!query(s.hwnd,0x5002,total)){
  if(s.active)emit(s,"Gap",now,utc(),true);s.last=now;return;
 }
#ifdef _DEBUG
 if(!s.rules->protectedInstall()&&!s.rules->hasDirectories())
  testTrace(L"POTTRACE_TEST_RAW_TRACE","Sample\t"+std::to_string(status)+"\t"+std::to_string(pos)+"\t"+std::to_string(total));
#endif
 if(!s.active){
  if((status!=1&&status!=2)||total<=0)return;
  s.active=true;s.pos=pos;s.duration=total;s.playState=status==2?"Playing":"Paused";s.last=now;s.warmSamples=0;s.rateAt=now;s.ratePos=pos;
  emit(s,"MediaOpened",now,utc());return;
 }
 // The verified WM_USER position is refreshed in roughly 500 ms steps.
 // Keep the previous anchor across a brief unchanged sample instead of
 // inventing a pause or a rate change from a quantized value.
 if(status==2&&s.playState=="Playing"&&pos==s.pos&&now-s.last<900)return;
 auto old=s.playState;auto previous=s.pos;auto dt=static_cast<long long>(now-s.last);
 s.pos=pos;s.duration=total;s.playState=status==2?"Playing":status==1?"Paused":"Stopped";
 std::string kind="Snapshot";bool gap=dt>1500;
 if(gap)kind="Gap";
 else if(s.playState=="Stopped"){kind="Stopped";s.active=false;}
 else if(s.playState=="Paused"&&old!="Paused")kind="Paused";
 else if(s.playState=="Playing"&&old=="Paused")kind="Resumed";
 else if(s.playState=="Playing"&&(old=="Playing"||old=="Buffering")){
  auto result=classify(dt,pos-previous,s.rate);
  if(s.warmSamples<2&&pos>previous&&dt>0&&dt<=1500&&pos-previous<=dt*s.rate+100){result={"Snapshot",s.rate,false};s.warmSamples++;}
  kind=result.kind;gap=result.gap;s.rate=result.rate;
  if(kind=="BufferingStarted")s.playState="Buffering";
  else if(old=="Buffering"&&kind=="Snapshot")kind="BufferingEnded";
 }
 if(kind=="Snapshot"&&s.playState=="Playing"&&now-s.rateAt>=2000){
  double estimated=estimateRate(static_cast<long long>(now-s.rateAt),pos-s.ratePos,s.rate);
  if(estimated!=s.rate){s.rate=estimated;kind="RateChanged";}
  s.rateAt=now;s.ratePos=pos;
 }else if(kind!="Snapshot"){s.rateAt=now;s.ratePos=pos;}
 emit(s,kind,now,utc(),gap);s.last=now;if(kind=="Stopped")s.path.clear();
}
void callback(State& s,const Raw& raw){
 if(s.graphMode)return;
 auto a=raw.text.find('\t'),b=raw.text.find('\t',a+1),c=raw.text.find('\t',b+1);if(a==std::string::npos||b==std::string::npos||c==std::string::npos)return;
 auto kind=raw.text.substr(0,a),path=raw.text.substr(c+1);long long total=0;
 try{total=std::stoll(raw.text.substr(a+1,b-a-1));}catch(...){return;}
 ULONGLONG now=std::max(raw.at,s.last);
 if(kind=="Open"){
  if(s.active){emit(s,"MediaClosed",now,raw.stamp);s.active=false;}
  s.path=path;s.epoch=guid();s.rate=1;s.pos=0;s.duration=0;s.last=now;s.playState="Unknown";emit(s,"MediaOpened",now,raw.stamp);return;
 }
 if(kind=="Start"){
  if(s.active&&s.path==path){s.duration=total;return;}
  if(s.epoch.empty()||s.path!=path){if(s.active)emit(s,"MediaClosed",now,raw.stamp);s.epoch=guid();}
  s.path=path;s.duration=total;s.pos=0;s.playState="Unknown";s.active=false;s.last=now;s.rate=1;
  // Start can arrive after Pause or even Stop. Only a current successful
  // observation may activate the session; a timeout leaves it pending.
  sample(s,std::max(now,GetTickCount64()));return;
 }
 if(!s.active||s.path!=path){if(kind=="Close"&&s.path==path)s.path.clear();return;}
 if(kind=="Time")return;
 if(kind=="Pause"||kind=="Resume"){
  long long actual=0;if(!query(s.hwnd,0x5006,actual))return;
  auto desired=kind=="Pause"?"Paused":"Playing";
  if((kind=="Pause"&&actual!=1)||(kind=="Resume"&&actual!=2)||s.playState==desired)return;
 }
 query(s.hwnd,0x5004,s.pos);
 if(kind=="Pause")s.playState="Paused";
 if(kind=="Resume")s.playState="Playing";
 emit(s,kind=="Pause"?"Paused":kind=="Resume"?"Resumed":kind=="Complete"?"Completed":"MediaClosed",now,raw.stamp);
 s.last=now;s.rateAt=now;s.ratePos=s.pos;if(kind=="Close"||kind=="Complete"){s.active=false;s.epoch.clear();s.path.clear();}
}
void graphEvent(State& s,const GraphTransition& e,const std::string& stamp,uint64_t referenceAt){
  if(s.graphEpoch!=e.epoch){
   std::lock_guard lock(s.current.gate);
   const auto generation=s.current.open?s.current.generation:0;
   bool same=generation&&s.lastGeneration ? generation==s.lastGeneration : e.opening&&e.opening==s.lastOpening;
   if(!same||s.openId.empty()){s.openId=guid();s.openingLocked=false;}
   s.lastGeneration=generation;s.lastOpening=e.opening;s.graphEpoch=e.epoch;s.epoch=s.openId;
  }
  s.path=e.path;s.pos=e.position.value_or(0);s.duration=e.duration.value_or(0);
  s.positionKnown=e.position.has_value();s.durationKnown=e.duration.has_value();
  s.playState=e.state;s.rate=e.rate;s.active=e.kind!="MediaClosed";s.last=e.at;
  s.rateKnown=e.rateKnown;s.rateEstimated=e.estimatedRate;s.rateWindowFrom=e.rateWindowFrom;
  bool notify=e.kind=="MediaOpened"&&e.privacyLock&&!s.openingLocked;
  s.openingLocked|=notify;
  emit(s,e.kind,e.at,shiftedUtc(stamp,static_cast<int64_t>(e.at)-static_cast<int64_t>(referenceAt)),e.gap,notify);
  if(!s.active){s.path.clear();s.epoch.clear();}
}
void flushProgress(State& s){
 if(!s.progress)return;
 auto& p=*s.progress;
 graphEvent(s,p.point,p.stamp,p.referenceAt);
 s.progress.reset();
}
constexpr uint64_t progressIntervalMs=225,pausedIntervalMs=1000;
uint64_t progressInterval(const State& s){
 return s.playState=="Paused" ? pausedIntervalMs : progressIntervalMs;
}
void graphTransitions(State& s,const std::vector<GraphTransition>& transitions,const std::string& stamp,uint64_t referenceAt){
 for(const auto& e:transitions){
  // Evaluate every observation, but assign wire sequence numbers only
  // to bounded smooth progress and unchanged paused heartbeats. Retain
  // the last real point before each boundary, including gaps and seeks.
  // Several advances may share one Windows tick. The directory lock flag
  // persists on snapshots but is acted upon only on MediaOpened.
  auto interval=progressInterval(s);
  bool stationary=s.playState=="Paused" && e.position.has_value()==s.positionKnown &&
                  (!e.position || *e.position==s.pos);
  bool advancing=s.playState=="Playing" && s.positionKnown && e.position &&
                 *e.position>(s.progress ? *s.progress->point.position : s.pos) &&
                 *e.position-s.pos<=500 && e.at>=s.last && e.at-s.last<=500 &&
                 (!s.rateKnown || std::abs((*e.position-s.pos)-(e.at-s.last)*s.rate)<=500);
  if(e.kind=="Snapshot" && !e.gap && s.active &&
     s.graphEpoch==e.epoch && s.path==e.path && s.playState==e.state &&
     e.rateKnown==s.rateKnown && e.estimatedRate==s.rateEstimated && e.rate==s.rate &&
     s.durationKnown==e.duration.has_value() && (!e.duration || *e.duration==s.duration) &&
     e.at>=s.last && e.at-s.last<=2*interval && (!s.progress || e.at>=s.progress->point.at) &&
     (stationary || (advancing && s.durationKnown))){
   if(e.at-s.last<interval){
    s.progress=GraphProgress{e,stamp,referenceAt};
    continue;
   }
   s.progress.reset();
  }
  flushProgress(s);
  graphEvent(s,e,stamp,referenceAt);
 }
}
void graphCallback(State& s,const GraphFact& fact,const std::string& stamp){
 if(!s.rules->capture())return;
 if(fact.opening && fact.opening==s.withdrawnOpening)return;
 for(const auto& confirmed:s.warmup.accept(fact))
  graphTransitions(s,s.timeline.apply(confirmed),stamp,fact.at);
}
void drainGraphRetirements(State& s){
 for(auto& slot:s.retirements){auto binding=slot.binding.load();if(!binding||binding==UINT64_MAX)continue;auto at=slot.at;slot.binding=0;
  {std::lock_guard lock(s.approvalGate);for(auto& approval:s.approvals)if(approval.binding==binding)approval={};}
  GraphFact close;close.kind=GraphFactKind::Closed;close.binding=binding;close.begin=close.at=at;
  graphCallback(s,close,shiftedUtc(utc(),static_cast<int64_t>(at)-static_cast<int64_t>(GetTickCount64())));
 }
}
void observe(State* p){auto& s=*p;EnumWindows(findWindow,reinterpret_cast<LPARAM>(&s.hwnd));emit(s,"InstanceStarted",GetTickCount64(),utc());ULONGLONG next=0;bool wasSuppressed=false;
 while(!s.stop){
  updateCapture(s);withdrawCapture(s);resolveCurrent(s);
  std::deque<Raw> batch;bool gap=false;{std::lock_guard lock(s.rawGate);batch.swap(s.raw);s.rawBytes=0;gap=s.rawGap;s.rawGap=false;}
  if(gap)emit(s,"Gap",GetTickCount64(),utc(),true);
  for(const auto& raw:batch)if(raw.rules==s.rules)callback(s,raw);
  GraphRaw raw;for(int count=0;count<4096&&s.graphRaw.pop(raw);++count){
   s.graphBytes-=sizeof(GraphRaw)+raw.fact.path.size();
   if(raw.rules!=s.rules||!raw.rules->capture())continue;
   if(raw.lossSerial!=s.graphHandledLoss){s.warmup.reset();graphTransitions(s,s.timeline.interrupt(raw.fact.at),raw.stamp,raw.fact.at);s.graphHandledLoss=raw.lossSerial;}
   graphCallback(s,raw.fact,raw.stamp);
  }
  drainGraphRetirements(s);
  if(s.rules->protectedInstall() && (s.connection.load()&1)){
   Activity activity;
   {
    std::lock_guard lock(s.current.gate);
    const auto& c=s.current;
    activity=!c.started ? Activity::Idle :
     c.restrictions.block || !s.rules->capture() ? Activity::NotRecording :
     c.resolved ? Activity::Open : Activity::Unknown;
   }
   s.activity.report(s.instance,activity);
  }
  if(s.progress && GetTickCount64()>=s.last+progressInterval(s))flushProgress(s);
  if(s.suppressed){
   if(!wasSuppressed){
    forgetCapture(s);
    {std::lock_guard lock(s.current.gate);s.current.approved.clear();}
    {std::lock_guard lock(s.outGate);discardQueue(s);}
    wasSuppressed=true;
   }
   Sleep(20);continue;
  }
  if(wasSuppressed){s.epoch=guid();s.active=false;wasSuppressed=false;}
  auto now=GetTickCount64();if(now>=next){sample(s,now);next=now+(s.playState=="Paused"?500:250);}
  if(s.concealHandled)Sleep(20);
  else s.rules->waitForConceal(20);
 }
}
DWORD WINAPI observeEntry(void* value){auto s=static_cast<State*>(value);try{observe(s);}catch(...){s->stop=true;}return 0;}
DWORD WINAPI transportEntry(void* value){auto s=static_cast<State*>(value);try{transport(s);}catch(...){s->stop=true;}return 0;}
}
extern "C" __declspec(dllexport) int32_t PotTrace_Initialize(const uint8_t* bytes,uint32_t length) try {
 if(!bytes||!length||length>131072)return -1;std::lock_guard lock(initGate);if(state)return state->stop?-2:0;
 auto folder=wide(std::string_view(reinterpret_cast<const char*>(bytes),length));if(folder.empty())return -1;
 HMODULE pinned=nullptr;GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&PotTrace_Initialize),&pinned);
 state=new State;state->folder=std::move(folder);
 state->graphMode=ini(state->folder+L"\\pottrace-bridge.ini",L"SourceMode")==L"DirectShow";
 state->collectorMode=ini(state->folder+L"\\pottrace-bridge.ini",L"CaptureBackend")==L"Collector";
 auto data=ini(state->folder+L"\\pottrace-bridge.ini",L"DataDirectory");
 if(!data.empty())state->policyFile=std::filesystem::path(data)/L"capture-policy.json";
 if(state->graphMode&&state->collectorMode){
  auto config=LoadCollectorConfig(std::filesystem::path(state->folder)/L"PotTrace.Collector.ax");
  if(!config.valid||_wcsicmp(state->policyFile.c_str(),config.policy.c_str())!=0){state->stop=true;return -3;}
  updateCapture(*state);
  state->confirmCallbackPath=config.valid&&config.confirmPlaybackPath;
  if(state->confirmCallbackPath)state->item.enable(state->rules->capture()&&IsPlayerPluginEnabled(config));
 }else updateCapture(*state);
 // CreateThread does not wait for the thread's CRT startup handshake. Waiting
 // here can stall the host's extension dispatch while it holds internal locks.
 bool observeEnabled=true,sendEnabled=true;
#ifdef _DEBUG
 wchar_t workers[64];if(GetEnvironmentVariableW(L"POTTRACE_TEST_WORKERS",workers,64)){
  observeEnabled=wcscmp(workers,L"sender")==0||wcscmp(workers,L"none")==0?false:true;
  sendEnabled=wcscmp(workers,L"observer")==0||wcscmp(workers,L"none")==0?false:true;
 }
#endif
 HANDLE observer=observeEnabled?CreateThread(nullptr,0,observeEntry,state,0,nullptr):nullptr;
 HANDLE sender=sendEnabled?CreateThread(nullptr,0,transportEntry,state,0,nullptr):nullptr;
 if(observer)CloseHandle(observer);if(sender)CloseHandle(sender);
 if((observeEnabled&&!observer)||(sendEnabled&&!sender)){state->stop=true;return -3;}return 0;
}catch(...){if(state)state->stop=true;return -3;}
extern "C" __declspec(dllexport) int32_t PotTrace_Enqueue(const uint8_t* bytes,uint32_t length){
 auto p=state;if(!p||p->stop||!bytes||length>262144)return -1;
 std::string_view message(reinterpret_cast<const char*>(bytes),length);
 if(message.starts_with("Ready\t")){
  std::lock_guard lock(p->current.gate);
  p->pluginDisabled=false;
  // PotPlayer repaints by HWND. Its unused redraw word distinguishes the
  // first delayed callback batch from a close, reload or later film. This
  // marker never supplies a token or changes capture permission.
  if(!p->scriptKnown.exchange(true)&&!p->current.generation&&p->surface.view)
   InterlockedExchange(&p->surface.view->redraw,-1);
  return 0;
 }
 if(p->pluginDisabled)return 0;
 auto kindEnd=message.find('\t');
 auto second=kindEnd==message.npos?message.npos:message.find('\t',kindEnd+1);
 auto third=second==message.npos?message.npos:message.find('\t',second+1);
 if(third==message.npos)return -1;
 auto rules=p->published.load();
 auto kind=message.substr(0,kindEnd),path=message.substr(third+1);
 try{
  auto number=[](std::string_view field){int64_t n=-1;auto result=std::from_chars(field.data(),field.data()+field.size(),n);return result.ec==std::errc()&&result.ptr==field.data()+field.size()?n:int64_t(-1);};
  auto position=number(message.substr(second+1,third-second-1));
  if(!currentCallback(*p,kind,path,rules,position)||!rules->capture()||p->suppressed)return 0;
  if(p->graphMode){
   if(p->confirmCallbackPath){
    const auto now=GetTickCount64();
    p->item.callback(kind,path,now,number(message.substr(kindEnd+1,second-kindEnd-1)),position);
    uint64_t unset=0;if(p->item.current(now+1))p->firstCallback.compare_exchange_strong(unset,now);
   }
   return 0;
  }
#ifdef _DEBUG
  if(!rules->protectedInstall()&&!rules->hasDirectories())testTrace(L"POTTRACE_TEST_RAW_TRACE",message);
#endif
  std::lock_guard lock(p->rawGate);
  if(p->published.load()!=rules)return 0;
  if(p->raw.size()>=4096||p->rawBytes+length>8*1024*1024){p->rawGap=true;return 1;}
  p->raw.push_back({std::string(message),GetTickCount64(),utc(),rules});p->rawBytes+=length;return 0;
 }catch(...){p->item.enable(false);return -1;}
}
extern "C" __declspec(dllexport) int32_t PotTrace_Shutdown(){
 if(state){
  state->pluginDisabled=true;state->item.enable(false);state->scriptKnown=true;
  if(!state->graphMode)state->stop=true;
  std::lock_guard lock(state->current.gate);
  if(state->surface.view)InterlockedExchange(&state->surface.view->redraw,0);
  state->studioClock.change();
  state->current.close();state->current.display(state->surface.view);
 }
 return 0;
}
extern "C" __declspec(dllexport) void PotTrace_MotionSegmentV1(double rate) noexcept {
 if(auto p=state){
  p->studioClock.setFps(0,0);
  p->studioClock.change(rate);
 }
}
extern "C" __declspec(dllexport) void PotTrace_MotionRateV1(double nominal,double rate) noexcept {
 if(auto p=state)p->studioClock.setFps(nominal,rate);
}
extern "C" __declspec(dllexport) uint64_t PotTrace_GraphSegmentV1(LONG token) noexcept {
 auto p=state;
 return p&&!p->stop&&!p->pluginDisabled?p->studioClock.graphSegment(p->surface.view,token):0;
}
extern "C" __declspec(dllexport) double PotTrace_MotionFpsV1(LONG token) noexcept {
 auto p=state;
 return p&&!p->stop&&!p->pluginDisabled?p->studioClock.fps(p->surface.view,token):0;
}
extern "C" __declspec(dllexport) const pottrace::motion::Source* PotTrace_MotionSourceV2() noexcept {
 using namespace pottrace::motion;
 static const Source api{
  sizeof(Source),
  [](LONG token) noexcept ->uint64_t {
   auto p=state;
   return p&&!p->stop&&!p->pluginDisabled?p->studioClock.segment(p->surface.view,token):0;
  },
  [](LONG token,Clock* out) noexcept {
   auto p=state;
   return p&&!p->stop&&!p->pluginDisabled&&p->studioClock.read(p->surface.view,token,out);
  },
  [](LONG,uint64_t,uint64_t,Valid,void*) noexcept ->HANDLE {
   // IFileSourceFilter::GetCurFile and the script supply names only.
   // Neither authorizes opening a possibly replaced file by that name.
   return INVALID_HANDLE_VALUE;
  }
 };
 return &api;
}
extern "C" __declspec(dllexport) void PotTrace_ConfirmationTiming(uint64_t* values){
 auto p=state;if(!p||!values)return;
 values[0]=p->firstCallback.load();values[1]=p->firstReady.load();values[2]=p->firstMatched.load();
}
extern "C" __declspec(dllexport) uint32_t PotTrace_CollectorState(){auto p=state;return !p?0:(p->graphMode?1u:0u)|(p->pluginDisabled?2u:0u)|(p->suppressed?4u:0u)|(p->stop?8u:0u)|(p->scriptKnown?16u:0u)|(p->published.load()->capture()?0u:32u);}
extern "C" __declspec(dllexport) void PotTrace_WaitForConceal(DWORD timeout){
 if(auto p=state)p->published.load()->waitForConceal(timeout);
 else Sleep(timeout);
}
extern "C" __declspec(dllexport) int32_t PotTrace_OpeningWithdrawn(uint64_t opening){
 auto p=state;return p && opening && p->withdrawnOpening==opening ? 1 : 0;
}
extern "C" __declspec(dllexport) void PotTrace_EnableItemConfirmation(int enabled){
 auto p=state;if(p&&p->confirmCallbackPath)p->item.enable(enabled&&p->published.load()->capture()&&!p->pluginDisabled&&!p->suppressed&&!p->stop);
}
extern "C" __declspec(dllexport) int32_t PotTrace_AllowSource(const char* path,uint32_t length,uint64_t revision,uint64_t binding) try {
 auto p=state;if(!p||p->stop||p->pluginDisabled||p->suppressed||!path||!length||length>131072||!binding)return -1;
 auto permit=p->published.load();
 if(!permit->capture()||permit->revision()!=revision)return -1;
 auto decision=permit->decide(std::string_view(path,length));
 std::lock_guard lock(p->approvalGate);
 if(permit!=p->published.load()||!permit->capture())return -1;
 auto& slots=p->approvals;
 auto slot=std::find_if(slots.begin(),slots.end(),[&](const auto& a){return a.binding==binding;});
 if(decision.block){if(slot!=slots.end())*slot={};return 0;}
 if(slot==slots.end())slot=std::min_element(slots.begin(),slots.end(),[](const auto& a,const auto& b){return a.binding<b.binding;});
 *slot={binding,std::string(path,length),decision,permit};
 return 1;
}catch(...){return -1;}
extern "C" __declspec(dllexport) int32_t PotTrace_RetireGraph(uint64_t binding,uint64_t at){
 auto p=state;if(!p||p->stop||!p->graphMode||!binding||binding==UINT64_MAX||at>GetTickCount64())return -1;
 for(auto& slot:p->retirements){uint64_t empty=0;if(slot.binding.compare_exchange_strong(empty,UINT64_MAX)){slot.at=at;slot.binding=binding;return 0;}}
 ++p->graphLoss;return 1;
}
extern "C" __declspec(dllexport) int32_t PotTrace_Graph(const PotTraceGraphPacket* packet){
 auto p=state;if(!p||p->stop||!p->graphMode||!packet||packet->size!=sizeof(PotTraceGraphPacket)||packet->kind>4||packet->rateFlags>31||packet->rateWindowFrom>packet->at||packet->pathLength>131072||(!packet->path&&packet->pathLength))return -1;
 const bool corroborate=packet->version==3&&packet->qualified==2&&p->confirmCallbackPath;
 if(!corroborate&&(packet->version!=2||packet->qualified>1))return -1;
 if((packet->rateFlags&16)&&(!corroborate||packet->kind!=1||packet->state!=2))return -1;
 auto now=GetTickCount64();if(packet->at>now||packet->begin>packet->at)return -1;
 auto permit=p->published.load();
 if(packet->opening && packet->opening==p->withdrawnOpening)return 2;
 if(!permit->capture()||packet->captureRevision!=permit->revision()||packet->begin<p->policySince.load())return 2;
 if(packet->kind!=3&&(p->pluginDisabled||p->suppressed))return 2;
 try{
  GraphFact f;f.kind=static_cast<GraphFactKind>(packet->kind);f.binding=packet->binding;f.generation=packet->generation;f.begin=packet->begin;f.at=packet->at;f.state=static_cast<GraphState>(packet->state);f.qualified=packet->qualified!=0;
  f.opening=packet->opening;
  if(p->collectorMode && (packet->kind<2||packet->pathLength||(packet->kind==2&&permit->hasDirectories()))){
   if(packet->kind<2&&!packet->pathLength)return 2;
   std::unique_lock lock(p->approvalGate,std::try_to_lock);
   if(!lock||p->published.load()!=permit)return 2;
   const auto& slots=p->approvals;
   auto approved=std::find_if(slots.begin(),slots.end(),[&](const auto& a){return a.binding==packet->binding&&
     a.binding && a.rules==permit && (!packet->pathLength || a.source==std::string_view(packet->path,packet->pathLength));});
   if(approved==slots.end())return 2;
   f.privacyLock=approved->decision.lock;
  }
  if(packet->pathLength)f.path.assign(packet->path,packet->pathLength);
  if(corroborate){
   auto proof=p->item.observation(f.path,f.begin);f.confirmationRequired=true;f.policyEpoch=proof.policy;
   f.identityEpoch=f.kind==GraphFactKind::Segment?p->item.current(f.begin):proof.epoch;
   f.witnessFirst=proof.first;f.witnessNext=proof.next;f.witnessDuration=proof.total;
   f.witnessStartDuration=proof.startDuration;f.foregroundStart=(packet->rateFlags&16)!=0;
   if(f.kind==GraphFactKind::Ready&&f.state==GraphState::Playing){
    uint64_t unset=0;p->firstReady.compare_exchange_strong(unset,f.at);
    unset=0;if(f.identityEpoch)p->firstMatched.compare_exchange_strong(unset,f.at);
   }
  }
  if(packet->position>=0)f.position=packet->position;if(packet->duration>=0)f.duration=packet->duration;f.rate=packet->rate;
  f.rateKnown=(packet->rateFlags&1)!=0;f.estimatedRate=(packet->rateFlags&2)!=0;f.rateChange=(packet->rateFlags&4)!=0;f.rateWindowFrom=packet->rateWindowFrom;
  f.positionDiscontinuity=(packet->rateFlags&8)!=0;
  FILETIME filetime;GetSystemTimeAsFileTime(&filetime);ULARGE_INTEGER ticks;ticks.LowPart=filetime.dwLowDateTime;ticks.HighPart=filetime.dwHighDateTime;ticks.QuadPart-=(now-packet->at)*10000;
  filetime.dwLowDateTime=ticks.LowPart;filetime.dwHighDateTime=ticks.HighPart;SYSTEMTIME time;FileTimeToSystemTime(&filetime,&time);char stamp[40];sprintf_s(stamp,"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute,time.wSecond,time.wMilliseconds);
  GraphRaw entry{std::move(f),stamp,p->graphLoss.load(),permit};
  if(permit!=p->published.load()||!permit->capture())return 2;
  const auto bytes=sizeof(GraphRaw)+entry.fact.path.size();
  if(p->graphBytes.fetch_add(bytes)+bytes>8*1024*1024){p->graphBytes-=bytes;++p->graphLoss;return 1;}
  if(!p->graphRaw.push(std::move(entry))){p->graphBytes-=bytes;++p->graphLoss;return 1;}return 0;
 }catch(...){++p->graphLoss;return -1;}
}
