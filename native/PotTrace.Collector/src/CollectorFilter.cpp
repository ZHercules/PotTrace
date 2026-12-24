#include <streams.h>
#include <evr.h>
#include <mfidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <vector>
#include <memory>
#include "CollectorRuntime.h"
#include "VideoRate.h"
#include "StudioFeed.h"
#include "CollectorConfig.h"
#include "GraphSink.h"
#include "EffectiveRate.h"
#include "TerminalDelivery.h"

// Private production class; deliberately distinct from the diagnostic AX.
const CLSID CLSID_PotTraceCollector={0xa5092f25,0x09c8,0x46eb,{0x91,0x38,0x63,0x8e,0x3c,0x0b,0x42,0x87}};
namespace {
using Microsoft::WRL::ComPtr;
using namespace pottrace;
std::string utf8(std::wstring_view s){int n=WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);std::string result(n,'\0');if(n)WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),result.data(),n,nullptr,nullptr);return result;}
std::string filterName(IBaseFilter* filter){
 FILTER_INFO info{};if(FAILED(filter->QueryFilterInfo(&info)))return {};
 if(info.pGraph)info.pGraph->Release();return utf8(info.achName);
}
std::string currentFile(IFileSourceFilter* source,HRESULT& hr){LPOLESTR file=nullptr;hr=source->GetCurFile(&file,nullptr);std::unique_ptr<OLECHAR,decltype(&CoTaskMemFree)> owned(file,CoTaskMemFree);return SUCCEEDED(hr)&&file?utf8(file):std::string();}
#include "ConnectedRenderer.h"
#include "RendererMeasurement.h"

struct PlayerWindows {HWND main=nullptr;bool ambiguous=false;};
BOOL CALLBACK locateMainWindow(HWND window,LPARAM data){
 DWORD pid=0;GetWindowThreadProcessId(window,&pid);
 wchar_t cls[80]{};
 if(pid!=GetCurrentProcessId()||!GetClassNameW(window,cls,80)||wcscmp(cls,L"PotPlayer64")!=0)return TRUE;
 auto& found=*reinterpret_cast<PlayerWindows*>(data);
 if(found.main){found.ambiguous=true;return FALSE;}
 found.main=window;return TRUE;
}
bool playerObservedStart(const RendererMeasurement& r){
 if(!r.consistent||r.after!=State_Running||r.position<0||r.position>1000000||r.duration<=0)return false;
 PlayerWindows found;EnumWindows(locateMainWindow,reinterpret_cast<LPARAM>(&found));
 if(!found.main||found.ambiguous)return false;
 auto query=[&](WPARAM key,int64_t& value){
  DWORD_PTR result=0;
  if(!SendMessageTimeoutW(found.main,WM_USER,key,0,SMTO_BLOCK|SMTO_ABORTIFHUNG,8,&result))return false;
  value=static_cast<LONG_PTR>(result);return true;
 };
 int64_t before=0,position=-1,duration=-1,after=0;
 return query(0x5006,before)&&before==2&&query(0x5004,position)&&position>=0&&position<=100&&
        std::abs(position-r.position/10000)<=65&&query(0x5002,duration)&&std::abs(duration-r.duration/10000)<=50&&
        query(0x5006,after)&&after==2&&GetTickCount64()-r.begin<=50;
}

struct Service {
 CollectorConfig config;CollectorSink sink;CaptureGate gate;CollectorRuntime runtime;
 // Supply segment boundaries and a nominal frame rate without starting the
 // statistics bridge, sending graph packets, querying names or waiting on COM.
 using Boundary=void(*)(double) noexcept;
 using PublishRate=void(*)(double,double) noexcept;
 PublishRate publishRate=nullptr;
 std::atomic<Boundary> studioBoundary{nullptr};
 void NotifySegment(double rate) const noexcept {
  if(auto boundary=studioBoundary.load())boundary(rate);
 }
 void ConnectStudio() noexcept {
  if(!config.valid || studioBoundary.load())return;
  HMODULE bridge=nullptr;
  if(!GetModuleHandleExW(0,config.bridge.c_str(),&bridge))return;
  auto boundary=reinterpret_cast<Boundary>(GetProcAddress(bridge,"PotTrace_MotionSegmentV1"));
  if(boundary){
   publishRate=reinterpret_cast<PublishRate>(GetProcAddress(bridge,"PotTrace_MotionRateV1"));
   studioBoundary.store(boundary);
  }
  else FreeLibrary(bridge);
 }
 std::filesystem::path healthFile,moduleFile;uint64_t healthAt=0;
 // Optional diagnostics use the system-wide QPC clock. No media identifiers,
 // paths or positions are emitted. Only the manager writes stoppedAt.
 std::atomic<bool> diagnostics=false;
 std::atomic<uint64_t> lastAccepted=0;
 uint64_t stoppedAt=0;
 static uint64_t ticks() noexcept{LARGE_INTEGER value{};QueryPerformanceCounter(&value);return value.QuadPart;}
 std::atomic<uint64_t> rejected{0};
 // String literals have process lifetime. Multiple graphs may report here.
 std::atomic<const char*> lastBindResult{"not_attempted"};
 static DWORD WINAPI Manager(void* value){
  auto& s=*static_cast<Service*>(value);
  try{
   s.config=LoadCollectorConfig(s.moduleFile);
   auto folder=s.moduleFile.parent_path();
   auto mode=ReadCollectorIni((folder/L"pottrace-collector.ini").wstring(),L"PotTrace",L"Diagnostics");
   if(mode==L"1")s.healthFile=folder/L"collector-health.json";
   if(mode==L"PerProcess")s.healthFile=folder/(L"collector-health-"+std::to_wstring(GetCurrentProcessId())+L".json");
  }
  catch(...){s.gate.suppress();}
  s.diagnostics=!s.healthFile.empty();
  for(;;){
   s.Refresh();
   if(s.gate.allowed())s.sink.WaitForConceal(25);
   else Sleep(25);
  }
 }
 Service(){
  HMODULE module=nullptr;
  if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&Manager),&module))return;
  wchar_t file[32768]{};GetModuleFileNameW(module,file,32768);moduleFile=file;
  HANDLE manager=CreateThread(nullptr,0,Manager,this,0,nullptr);if(manager)CloseHandle(manager);else gate.suppress();
 }
 void Refresh() noexcept{
  try{
   // A one-way stop has priority over disk access and plugin inspection.
   // An older bridge still reports the durable policy through State().
   if(gate.allowed()&&(sink.State()&32)){
    gate.update({},false);
    runtime.SuspendCapture(GetTickCount64());
    if(diagnostics)stoppedAt=ticks();
   }
   ConnectStudio();
   if(publishRate){
    const auto rate=runtime.StudioRate();
    // Some graphs report a unit segment even while scaling their clock.
    // This affects only Studio's frame budget, never recorded duration.
    const double speed=rate.speed==1. ? studio::liveClock.read(rate.graph,GetTickCount64()) : rate.speed;
    publishRate(rate.source,speed);
   }
   auto policy=config.valid?ReadCapturePolicy(config.policy):CapturePolicy{};
   auto status=sink.State();if(status&4)gate.suppress();
   bool plugin=IsPlayerPluginEnabled(config)&&!(status&2);
   bool started=policy.allowed()&&plugin&&sink.Start(config);
   if(started)status=sink.State();
   gate.update(policy,started&&plugin&&!(status&(8|32)));
   if(config.confirmPlaybackPath)sink.EnableConfirmation(gate.allowed());
   if(!gate.allowed())runtime.SuspendCapture(GetTickCount64());
   if(diagnostics){
    if(gate.allowed()||!(sink.State()&32))stoppedAt=0;
    else if(!stoppedAt)stoppedAt=ticks();
   }
   if(!healthFile.empty()&&GetTickCount64()-healthAt>=250){
    healthAt=GetTickCount64();auto h=runtime.Snapshot();auto temp=healthFile;temp+=L".tmp";
    uint64_t timing[3]{};sink.ReadTiming(timing);
    {std::ofstream f(temp,std::ios::binary|std::ios::trunc);f<<"{\"at\":"<<healthAt<<",\"workers\":"<<h.workerCount<<",\"slots\":"<<h.occupiedSlots<<",\"failures\":"<<h.failures<<",\"rejected\":"<<rejected<<",\"lost\":"<<sink.lost<<",\"enabled\":"<<(gate.allowed()?"true":"false")<<",\"bridgeState\":"<<status
      <<",\"stoppedQpc\":"<<stoppedAt<<",\"lastAcceptedQpc\":"<<lastAccepted.load()
      <<",\"pluginPermitsCapture\":"<<(plugin?"true":"false")<<",\"policyAllowed\":"<<(policy.allowed()?"true":"false")
      <<",\"firstCurrentCallback\":"<<timing[0]<<",\"firstRunningGraph\":"<<timing[1]<<",\"firstConfirmedGraph\":"<<timing[2]
      <<",\"lastBindResult\":\""<<lastBindResult.load(std::memory_order_relaxed)<<"\"}";}
    MoveFileExW(temp.c_str(),healthFile.c_str(),MOVEFILE_REPLACE_EXISTING);
   }
  }catch(...){gate.update({},false);}
 }
};
Service& service(){static auto* value=new Service;return *value;}
bool retireBinding(uint64_t binding,uint64_t at) noexcept {
 auto& s=service();if(s.sink.Close(binding,at)==0)return true;++s.rejected;s.gate.suppress();return false;
}

struct Watch final : CollectorWork {
 ComPtr<IPin> upstream,downstream;ComPtr<IFilterGraph> graph;
 ComPtr<IBaseFilter> renderer;ComPtr<IFileSourceFilter> source;ComPtr<IMediaSeeking> seeking;
 HWND window=nullptr;std::atomic<bool> initialized{false};
 EffectiveRate effectiveRate;ClockContinuity continuity;ComPtr<IUnknown> heldClock;std::string ratePath;
 uint64_t rateRevision=0;TerminalDelivery terminal;
 uint64_t opening=0;
 struct Approved {uint64_t revision=0;std::string source;};
 Approved approved[2];std::atomic<bool> blocked=false;
 DWORD metadataInterval=25;
 DWORD MetadataInterval() const noexcept override{return metadataInterval;}
 Watch(IPin* inputPeer,IPin* outputPeer,IFilterGraph* owner):upstream(inputPeer),downstream(outputPeer),graph(owner){}
 void Admitted() noexcept override {
  control->onClose=retireBinding;opening=service().sink.nextOpen++;
  if(service().gate.allowed())control->binding=service().sink.next++;
 }
 const char* Bind(){
  PIN_INFO info{};if(FAILED(upstream->QueryPinInfo(&info))||!info.pFilter)return "upstream_pin_unavailable";
  ComPtr<IBaseFilter> owner;owner.Attach(info.pFilter);ComPtr<IFileSourceFilter> candidate;
  if(FAILED(owner.As(&candidate)))return "file_source_unavailable";
  auto connected=followVideoPeer(downstream.Get(),service().config.confirmPlaybackPath);
  if(connected.result!=S_OK||!connected.filter)return "connected_renderer_window_unavailable";
  DWORD pid=0;GetWindowThreadProcessId(connected.window,&pid);wchar_t cls[80]{};GetClassNameW(GetAncestor(connected.window,GA_ROOT),cls,80);
  if(connected.window&&(pid!=GetCurrentProcessId()||wcscmp(cls,L"PotPlayer64")!=0))return "renderer_window_owner_mismatch";
  ComPtr<IMediaSeeking> position;if(FAILED(graph.As(&position)))return "seeking_unavailable";
  source=candidate;renderer=connected.filter;window=connected.window;seeking=position;control->windowVerified=window!=nullptr;initialized=true;return window?"bound":"requires_playback_path";
 }
 void Observe(bool metadata) override {
  auto& s=service();
  auto& known=approved[metadata?1:0];
  if(s.gate.allowed()&&s.sink.OpeningWithdrawn(opening))blocked=true;
  if(!s.gate.allowed()||blocked){
   known={};
   if(!metadata){auto change=control->fence.changing();control->Close(GetTickCount64());}
   else {effectiveRate.reset();continuity.invalidate();ratePath.clear();heldClock.Reset();}
   return;
  }
  if(!metadata){
   if(!control->binding){auto ticket=control->fence.capture();control->fence.publish(ticket,[&]{if(s.gate.allowed()&&!control->binding)control->binding=s.sink.next++;});}
   if(control->retired||!control->binding)return;
   if(!initialized)s.lastBindResult.store(Bind(),std::memory_order_relaxed);
  }
  if(!initialized)return;auto ticket=control->fence.capture();if(!ticket.allowed)return;
  const auto binding=control->binding.load(),revision=s.gate.revision(),policy=s.gate.captureRevision();if(!binding)return;
  // Directory resolution can touch the file system. Only a query worker may
  // do this, never a streaming callback or a thread holding the graph fence.
  auto authorized=[&](const std::string& path){
   if(known.revision==revision && known.source==path)return true;
   auto result=s.sink.AllowSource(path,policy,binding);
   if(!s.gate.allowed()||s.gate.revision()!=revision||control->retired)return false;
   if(result<=0){
    known={};
    if(result==0)blocked=true; // A relaxation takes effect on the next real open.
    return false;
   }
   known={revision,path};
   return true;
  };
  if(metadata && known.revision!=revision){
   HRESULT hr;auto path=currentFile(source.Get(),hr);
   if(hr!=S_OK || path.empty() || !authorized(path))return;
  }
  auto r=ReadRendererMeasurement(renderer.Get(),source.Get(),seeking.Get(),window,metadata,!window);
  if(r.consistent && !authorized(r.path))return;
  const bool foregroundStart=metadata&&!window&&playerObservedStart(r);
  if(metadata){
   // Tighter sampling around zero and EOF bounds the unobserved first/last
   // interval, without increasing the steady-state cost for long movies.
   metadataInterval=!window&&r.consistent&&r.after==State_Running&&
    (r.position<20000000LL||r.duration-r.position<15000000LL)?8:25;
  }
  EffectiveRate nextRate;EffectiveRateResult effective;
  if(metadata){
   nextRate=effectiveRate;
   if(rateRevision!=revision){nextRate.reset();continuity.invalidate();rateRevision=revision;}
   continuity.observe(reinterpret_cast<uintptr_t>(r.clockIdentity.Get()),r.sameClock&&SUCCEEDED(r.clockResult)&&r.clockFrequency.QuadPart>0);
   if(!r.consistent||r.after!=State_Running||!r.sameClock||FAILED(r.clockResult)||r.clockFrequency.QuadPart<=0||r.path!=ratePath||heldClock.Get()!=r.clockIdentity.Get())nextRate.reset();
   if(r.consistent&&r.after==State_Running&&r.sameClock&&SUCCEEDED(r.clockResult)&&r.clockFrequency.QuadPart>0)
    effective=nextRate.observe(r.end,double(r.clockQpc.QuadPart)*1000/r.clockFrequency.QuadPart,double(r.position)/10000,double(r.clockTime)/10000,ticket.generation,reinterpret_cast<uintptr_t>(r.clockIdentity.Get()));
   if(effective.discontinuity)continuity.invalidate();effective.discontinuity=continuity.invalid();
  }
  bool submitted=false;
  control->fence.publish(ticket,[&]{
   if(blocked||!s.gate.allowed()||s.gate.revision()!=revision||control->binding!=binding)return;
   if(metadata){effectiveRate.swap(nextRate);ratePath=r.consistent?r.path:std::string{};}
   if(!r.consistent)return;
   PotTraceGraphPacket p;p.captureRevision=policy;p.kind=metadata?1:0;p.qualified=1;p.binding=binding;p.generation=ticket.generation;p.begin=r.begin;p.at=r.end;p.state=r.after;
   p.opening=opening;
   if(!window){p.version=3;p.qualified=2;}
   p.path=r.path.data();p.pathLength=static_cast<uint32_t>(r.path.size());p.position=metadata?r.position/10000:-1;p.duration=metadata?r.duration/10000:-1;
   p.rate=effective.value.value_or(1);p.rateFlags=2|(effective.value?1:0)|(effective.changed?4:0)|(effective.discontinuity?8:0)|(foregroundStart?16:0);p.rateWindowFrom=effective.from;
   auto result=s.sink.Send(p);submitted=result==0;
   if(submitted&&s.diagnostics)s.lastAccepted=s.ticks();
   if(result==2)known={};
  });
  if(metadata&&submitted){continuity.submitted(reinterpret_cast<uintptr_t>(r.clockIdentity.Get()),true);heldClock=r.clockIdentity;}
 }
 void Finished(bool metadata) noexcept override {if(!metadata)control->Close(GetTickCount64());}
};

class Collector final : public CTransInPlaceFilter {
 std::atomic<GraphLease> lease;std::shared_ptr<ObservationFence> idle=std::make_shared<ObservationFence>();
 void Retire() noexcept{auto held=lease.exchange(GraphLease{});if(held){service().NotifySegment(0);service().runtime.Retire(held);}}
 void Attach(){
  if(lease.load()||!m_pInput||!m_pOutput||!m_pGraph)return;
  ComPtr<IPin> input,output;
  // These calls are to this filter's own pins, not external graph traversal.
  if(FAILED(m_pInput->ConnectedTo(input.GetAddressOf()))||FAILED(m_pOutput->ConnectedTo(output.GetAddressOf())))return;
  auto work=std::make_shared<Watch>(input.Get(),output.Get(),m_pGraph);
  work->control->graphIdentity=m_pGraph;
  work->control->sourceFps=videoRate(m_pInput->CurrentMediaType());
  work->control->playbackRate=m_pInput->CurrentRate();
  auto attached=service().runtime.Attach(work);if(!attached){++service().rejected;return;}GraphLease empty;if(!lease.compare_exchange_strong(empty,attached))service().runtime.Retire(attached);
 }
public:
 Collector(LPUNKNOWN outer,HRESULT* hr):CTransInPlaceFilter(NAME("PotTrace Collector"),outer,CLSID_PotTraceCollector,hr,false){service();}
 ~Collector() override {Retire();}
 static CUnknown* WINAPI Create(LPUNKNOWN outer,HRESULT* hr){try{return new Collector(outer,hr);}catch(...){if(hr)*hr=E_OUTOFMEMORY;return nullptr;}}
 HRESULT CheckInputType(const CMediaType* type) override{return type&&type->majortype==MEDIATYPE_Video?S_OK:VFW_E_TYPE_NOT_ACCEPTED;}
 HRESULT SetMediaType(PIN_DIRECTION direction,const CMediaType* type) override{
  auto hr=CTransInPlaceFilter::SetMediaType(direction,type);
  if(SUCCEEDED(hr)&&direction==PINDIR_INPUT){
   if(auto held=lease.load())held->sourceFps=type?videoRate(*type):0;
  }
  return hr;
 }
 HRESULT Transform(IMediaSample*) override{return S_OK;}
 STDMETHODIMP Pause() override {CAutoLock lock(m_pLock);Attach();auto held=lease.load();auto change=(held?held->fence:*idle).changing();return CTransInPlaceFilter::Pause();}
 STDMETHODIMP Run(REFERENCE_TIME start) override {CAutoLock lock(m_pLock);Attach();auto held=lease.load();auto change=(held?held->fence:*idle).changing();return CTransInPlaceFilter::Run(start);}
 STDMETHODIMP Stop() override {CAutoLock lock(m_pLock);Retire();return CTransInPlaceFilter::Stop();}
 STDMETHODIMP JoinFilterGraph(IFilterGraph* graph,LPCWSTR name) override{CAutoLock lock(m_pLock);if(!graph)Retire();return CTransInPlaceFilter::JoinFilterGraph(graph,name);}
 HRESULT NewSegment(REFERENCE_TIME start,REFERENCE_TIME stop,double rate) override{
  auto held=lease.load();auto change=(held?held->fence:*idle).changing();auto& s=service();
  if(held)held->playbackRate=rate;
  s.NotifySegment(rate);
  if(held&&s.gate.allowed()&&held->binding){PotTraceGraphPacket p;p.captureRevision=s.gate.captureRevision();p.kind=2;p.qualified=1;p.binding=held->binding;p.generation=held->fence.capture().generation;p.begin=p.at=GetTickCount64();p.position=start/10000;
   if(s.config.confirmPlaybackPath&&!held->windowVerified){p.version=3;p.qualified=2;}
   s.sink.Send(p);}
  return CTransInPlaceFilter::NewSegment(start,stop,rate);
 }
};
const AMOVIESETUP_MEDIATYPE media={&MEDIATYPE_Video,&MEDIASUBTYPE_NULL};
const AMOVIESETUP_PIN pins[]={{L"Input",FALSE,FALSE,FALSE,FALSE,&CLSID_NULL,nullptr,1,&media},{L"Output",FALSE,TRUE,FALSE,FALSE,&CLSID_NULL,nullptr,1,&media}};
const AMOVIESETUP_FILTER setup={&CLSID_PotTraceCollector,L"PotTrace Collector",MERIT_DO_NOT_USE,2,pins};
}
CFactoryTemplate g_Templates[]={
 {L"PotTrace Collector",&CLSID_PotTraceCollector,Collector::Create,nullptr,&setup},
 {L"PotTrace Studio Feed",&pottrace::studio::feedClass,pottrace::studio::create,nullptr,nullptr}
};
int g_cTemplates=sizeof(g_Templates)/sizeof(g_Templates[0]);
STDAPI DllRegisterServer(){return E_ACCESSDENIED;}
STDAPI DllUnregisterServer(){return E_ACCESSDENIED;}
extern "C" __declspec(dllexport) void PotTrace_CollectorHealth(unsigned long long* counters){if(!counters)return;auto h=service().runtime.Snapshot();counters[0]=h.workerCount;counters[1]=h.occupiedSlots;counters[2]=h.failures;counters[3]=service().rejected;counters[4]=service().sink.lost;counters[5]=service().gate.allowed();}
extern "C" BOOL WINAPI DllEntryPoint(HINSTANCE,DWORD,LPVOID);
BOOL APIENTRY DllMain(HINSTANCE instance,DWORD reason,LPVOID reserved){return DllEntryPoint(instance,reason,reserved);}
