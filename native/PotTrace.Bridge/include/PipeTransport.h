#pragma once
#include <windows.h>
#include <sddl.h>
#include <objbase.h>
#include <vector>
#include <mutex>
#include <atomic>
#include "BridgeSupport.h"
#include "CapturePrivacy.h"

// Shared bounded event queue and acknowledged per-user pipe. Only the sender
// thread waits for the statistics host. Each adapter owns its media state.
namespace {
using namespace pottrace;
std::wstring wide(std::string_view s){int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);std::wstring r(n,L'\0');if(n)MultiByteToWideChar(CP_UTF8,0,s.data(),static_cast<int>(s.size()),r.data(),n);return r;}
std::string utf8(std::wstring_view s){int n=WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);std::string r(n,'\0');if(n)WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),r.data(),n,nullptr,nullptr);return r;}
std::string guid(){GUID g;CoCreateGuid(&g);wchar_t value[40];StringFromGUID2(g,value,40);return utf8(std::wstring_view(value+1,36));}
std::string utc(){SYSTEMTIME t;GetSystemTime(&t);char s[40];sprintf_s(s,"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);return s;}
std::wstring sid(){HANDLE token=nullptr;if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return {};DWORD n=0;GetTokenInformation(token,TokenUser,nullptr,0,&n);std::vector<char> b(n);GetTokenInformation(token,TokenUser,b.data(),n,&n);CloseHandle(token);LPWSTR text=nullptr;if(!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(b.data())->User.Sid,&text))return {};std::wstring r=text;LocalFree(text);return r;}
// A one-way, per-open stop signal. The player owns the handle so the
// withdrawal survives a host restart and has no on-disk media identifier.
using OpenStop=std::shared_ptr<void>;
bool stopped(const OpenStop& signal){return signal && WaitForSingleObject(signal.get(),0)!=WAIT_TIMEOUT;}
struct Out {long long seq;std::string json;RuleSnapshot rules;OpenStop stopSignal;};
// Volatile advisory status only. Never enqueue, persist or use for access
// decisions. The host independently verifies actual recording sessions.
enum class Activity : LONG64 { Unknown, Idle, NotRecording, Open };
class ActivitySignal {
 OpenStop mapping;
 LONG64* value=nullptr;
 ULONGLONG last=0;
 Activity previous=Activity::Unknown;
public:
 ~ActivitySignal(){if(value)UnmapViewOfFile(value);}
 void report(const std::string& instance,Activity activity){
  auto now=GetTickCount64();
  if(previous==activity && now-last<250)return;
  last=now;previous=activity;
  if(!value){
   auto name=L"Local\\PotTrace.Status."+wide(instance);
   auto handle=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,8,name.c_str());
   if(!handle)return;
   if(GetLastError()==ERROR_ALREADY_EXISTS){CloseHandle(handle);return;}
   mapping=OpenStop(handle,CloseHandle);
   value=static_cast<LONG64*>(MapViewOfFile(handle,FILE_MAP_WRITE,0,0,8));
   if(!value){mapping.reset();return;}
  }
  InterlockedExchange64(value,static_cast<LONG64>(now<<2)|static_cast<LONG64>(activity));
 }
};
struct Transport {
 ActivitySignal activity;
 std::atomic<bool> stop=false,suppressed=false;
 // Odd while a verified host is attached. A rapid reconnect must still
 // invalidate an in-memory preview of the previous connection.
 std::atomic<uint64_t> connection=0;
 std::mutex outGate;
 DWORD pollMs=200;
 long long seq=0,pos=0,duration=0;
 double rate=1;
 std::string playState="Unknown";
 bool graphMode=false,collectorMode=false,positionKnown=true,durationKnown=true;
 bool rateKnown=true,rateEstimated=false;uint64_t rateWindowFrom=0;
 std::deque<Out> outgoing;size_t outBytes=0;bool outGap=false;
 std::wstring folder,exe,data,channel,pipe;std::string instance=guid(),epoch,path;
 std::string signalEpoch;
 OpenStop stopSignal;
 std::filesystem::path policyFile;
 // The observer owns mutable playback data. Callbacks use the published,
 // immutable snapshot and the sender verifies the original version again.
 RuleSnapshot rules=std::make_shared<CaptureRules>(CaptureInputs{{true,true,false,0}});
 std::atomic<RuleSnapshot> published{rules};
 std::shared_ptr<ConcealSignal> conceal;
 uint64_t highestRevision=0;
 bool everProtected=false;
};
void pruneStopped(Transport& s){
 std::erase_if(s.outgoing,[&](const Out& item){
  if(!stopped(item.stopSignal))return false;
  s.outBytes-=item.json.size();return true;
 });
}
void discardQueue(Transport& s){
 s.outgoing.clear();s.outBytes=0;s.outGap=true;
}
bool refreshPolicy(Transport& s){
 if(s.policyFile.empty())return false;
 auto next=CaptureInputs::read(s.policyFile);
 s.everProtected|=next.protectedInstall;
 if((s.everProtected&&!next.protectedInstall)||next.policy.revision<s.highestRevision)next.policy.valid=false;
 if(s.rules->matches(next))return false;
 auto rules=std::make_shared<CaptureRules>(std::move(next));
 if(rules->trusted())s.highestRevision=rules->revision();
 if(s.graphMode&&s.collectorMode&&rules->protectedInstall()&&rules->capture()){
  // A transient incomplete pair of policy files cannot clear the latch.
  if(!s.conceal||s.conceal->revision!=rules->revision())
   s.conceal=std::make_shared<ConcealSignal>(wide(s.instance),rules->revision());
  rules->bindConceal(s.conceal);
 }
 std::lock_guard lock(s.outGate);
 if(s.seq){
  discardQueue(s);
  // Never label the first open after an idle settings change as a gap.
  s.outGap=!s.epoch.empty()&&rules->capture();
 }
 s.rules=std::move(rules);s.published.store(s.rules);
 s.path.clear();s.epoch.clear();s.playState="Unknown";
 s.duration=s.pos=0;s.rate=1;s.rateWindowFrom=0;s.rateEstimated=false;
 return true;
}
void emit(Transport& s,std::string kind,ULONGLONG now,const std::string& stamp,bool gap=false,bool privacyLock=false){
 if(s.suppressed)return;
 std::lock_guard lock(s.outGate);
 const bool control=kind=="InstanceStarted";
 if(!s.rules->capture()&&!control)return;
 OpenStop signal;
 if(!control&&s.rules->protectedInstall()&&!s.epoch.empty()){
  if(s.signalEpoch!=s.epoch||!s.stopSignal){
   auto ids=wide(s.instance+"."+s.epoch);
   for(auto& ch:ids)if(ch>=L'a'&&ch<=L'f')ch=static_cast<wchar_t>(ch-L'a'+L'A');
   auto name=L"Local\\PotTrace.Stop."+ids;
   auto handle=CreateEventW(nullptr,TRUE,FALSE,name.c_str());
   if(!handle)return;
   s.stopSignal=OpenStop(handle,CloseHandle);
   s.signalEpoch=s.epoch;
  }
  signal=s.stopSignal;
  if(stopped(signal)){pruneStopped(s);return;}
 }
 if(s.outGap&&!control){gap=true;s.outGap=false;}
 long long seq=++s.seq;
 std::string j="{\"protocolVersion\":1,\"captureRevision\":"+std::to_string(s.rules->revision())+
  ",\"privacyLock\":"+(privacyLock?"true":"false")+",\"instanceId\":"+quote(s.instance)+
  ",\"sequence\":"+std::to_string(seq)+",\"kind\":"+quote(kind)+
  ",\"quality\":"+quote(gap?"Gap":s.graphMode?"Observed":"Estimated");
 // Protected startup and anonymous locking are control decisions. They
 // carry no observation clock, even when a lock was triggered by playback.
 if(!control || (s.rules->capture()&&!s.rules->protectedInstall()))
  j+=",\"observedAtUtc\":"+quote(stamp)+",\"monotonicMs\":"+std::to_string(now);
 if(control)j+=",\"mediaEpoch\":null,\"sourcePath\":null,\"positionMs\":null,\"durationMs\":null,\"state\":\"Unknown\",\"rate\":null}";
 else j+=",\"mediaEpoch\":"+(s.epoch.empty()?"null":quote(s.epoch))+",\"sourcePath\":"+(s.path.empty()?"null":quote(s.path))+
  ",\"positionMs\":"+(s.positionKnown?std::to_string(std::max(0LL,s.pos)):"null")+
  ",\"durationMs\":"+(s.durationKnown?std::to_string(std::max(0LL,s.duration)):"null")+
  ",\"state\":"+quote(s.playState)+",\"rate\":"+(s.rateKnown?std::to_string(s.rate):"null")+
  ",\"rateIsEstimated\":"+(s.rateEstimated?"true":"false")+",\"rateWindowStartMs\":"+
  (s.rateWindowFrom?std::to_string(s.rateWindowFrom):"null")+"}";
 if(s.outgoing.size()>=4096||s.outBytes+j.size()>8*1024*1024){s.outGap=true;return;}
#ifdef _DEBUG
 // Explicit fixture diagnostics only; normal builds never write event traces.
 wchar_t tracePath[32768];
 if(!s.rules->protectedInstall() && !s.rules->hasDirectories() && s.rules->capture() &&
    GetEnvironmentVariableW(L"POTTRACE_TEST_EVENT_TRACE",tracePath,32768)>0){
  HANDLE trace=CreateFileW(tracePath,FILE_APPEND_DATA,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(trace!=INVALID_HANDLE_VALUE){auto line=j+"\n";DWORD written;WriteFile(trace,line.data(),static_cast<DWORD>(line.size()),&written,nullptr);CloseHandle(trace);}
 }
#endif
 s.outBytes+=j.size();s.outgoing.push_back({seq,std::move(j),s.rules,signal});
}
constexpr DWORD pipeIoTimeoutMs=2000;
constexpr DWORD protectedGraphAckTimeoutMs=5000;
bool transfer(HANDLE pipe,bool write,void* data,DWORD length,DWORD timeoutMs=pipeIoTimeoutMs){
 auto bytes=static_cast<char*>(data);while(length){OVERLAPPED ov{};ov.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);DWORD count=0;
  BOOL ok=write?WriteFile(pipe,bytes,length,&count,&ov):ReadFile(pipe,bytes,length,&count,&ov);
  if(!ok&&GetLastError()==ERROR_IO_PENDING){if(WaitForSingleObject(ov.hEvent,timeoutMs)!=WAIT_OBJECT_0){CancelIoEx(pipe,&ov);WaitForSingleObject(ov.hEvent,INFINITE);CloseHandle(ov.hEvent);return false;}ok=GetOverlappedResult(pipe,&ov,&count,FALSE);}
  CloseHandle(ov.hEvent);if(!ok||count==0)return false;bytes+=count;length-=count;
 }return true;
}
bool send(HANDLE pipe,std::string json){DWORD len=static_cast<DWORD>(json.size());return transfer(pipe,true,&len,4)&&transfer(pipe,true,json.data(),len);}
bool receive(HANDLE pipe,std::string& json,DWORD headerTimeoutMs=pipeIoTimeoutMs){
 DWORD len=0;
 if(!transfer(pipe,false,&len,4,headerTimeoutMs)||len==0||len>1024*1024)return false;
 json.resize(len);return transfer(pipe,false,json.data(),len);
}
// Two portable copies can share a channel name. Verify the executable and
// login session using the connected pipe before releasing protected events.
bool expectedHost(HANDLE pipe,const std::wstring& expected,DWORD session) {
 DWORD pid=0,actualSession=0;
 if(expected.empty()||!GetNamedPipeServerProcessId(pipe,&pid)||!ProcessIdToSessionId(pid,&actualSession)||actualSession!=session)return false;
 std::unique_ptr<void,decltype(&CloseHandle)> process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid),CloseHandle);
 std::wstring actual(32768,L'\0');DWORD size=DWORD(actual.size());
 if(!process||!QueryFullProcessImageNameW(process.get(),0,actual.data(),&size))return false;
 return CompareStringOrdinal(expected.c_str(),-1,actual.data(),int(size),TRUE)==CSTR_EQUAL;
}
std::wstring ini(const std::wstring& file,const wchar_t* key,const wchar_t* fallback=L""){wchar_t value[32768];GetPrivateProfileStringW(L"PotTrace",key,fallback,value,32768,file.c_str());return value;}
bool launch(Transport& s){if(s.exe.empty())return false;std::wstring args=L"\""+s.exe+L"\" --background --channel "+s.channel;if(s.collectorMode)args+=L" --collector";if(!s.data.empty())args+=L" --data-dir \""+s.data+L"\"";STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESHOWWINDOW;si.wShowWindow=SW_HIDE;PROCESS_INFORMATION pi{};
 if(!CreateProcessW(s.exe.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi))return false;CloseHandle(pi.hThread);CloseHandle(pi.hProcess);return true;}
void transport(Transport* p){auto& s=*p;if(s.channel.empty()){auto file=s.folder+L"\\pottrace-bridge.ini";s.exe=ini(file,L"HostPath");s.data=ini(file,L"DataDirectory");s.channel=ini(file,L"Channel",L"main");}
 if(s.channel.empty()||s.channel.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-")!=std::wstring::npos)return;
 DWORD session=0;ProcessIdToSessionId(GetCurrentProcessId(),&session);s.pipe=L"\\\\.\\pipe\\PotTrace."+sid()+L"."+std::to_wstring(session)+L"."+s.channel;
 std::deque<ULONGLONG> launches;ULONGLONG retryAt=0;
 while(!s.stop){
  if(s.graphMode&&s.suppressed){Sleep(100);continue;}
  HANDLE pipe=CreateFileW(s.pipe.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED|SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,nullptr);
  if(pipe==INVALID_HANDLE_VALUE){auto now=GetTickCount64();while(!launches.empty()&&now-launches.front()>=60000)launches.pop_front();if(!s.suppressed&&now>=retryAt&&launches.size()<3){launch(s);launches.push_back(now);retryAt=now+(launches.size()==1?1000:launches.size()==2?5000:15000);}Sleep(250);continue;}
  const bool sameHost=expectedHost(pipe,s.exe,session);
  std::string response;bool ok=send(pipe,"{\"version\":1,\"type\":\"Hello\",\"instanceId\":"+quote(s.instance)+",\"processId\":"+std::to_string(GetCurrentProcessId())+"}")&&receive(pipe,response);
  if(ok&&!s.graphMode)s.suppressed=false;
  if(ok&&sameHost)++s.connection;
  while(ok&&!s.stop){
   DWORD available=0;if(!PeekNamedPipe(pipe,nullptr,0,nullptr,&available,nullptr))break;
   if(available){if(!receive(pipe,response))break;if(response.find("UserExit")!=std::string::npos){s.suppressed=true;break;}}
   std::vector<Out> batch;size_t batchBytes=0;{std::lock_guard lock(s.outGate);for(auto& item:s.outgoing){if(!batchFits(batchBytes,batch.size(),item.json.size()))break;batchBytes+=item.json.size();batch.push_back(item);}}
   if(batch.empty()){Sleep(50);continue;}
   std::string frame="{\"version\":1,\"type\":\"Events\",\"instanceId\":"+quote(s.instance)+",\"events\":[";
   for(size_t i=0;i<batch.size();i++){if(i)frame+=',';frame+=batch[i].json;}frame+="]}";
   // Covers disconnected retries and the race with a copied batch. The host
   // independently checks captureRevision before admitting a received frame.
   auto permit=batch.front().rules;
   if(std::any_of(batch.begin(),batch.end(),[](const Out& item){return stopped(item.stopSignal);})){
    std::lock_guard lock(s.outGate);pruneStopped(s);continue;
   }
   if(!sameHost&&permit->protectedInstall())ok=false;
   if(!ok||s.suppressed||!permit->current(s.policyFile)||permit!=s.published.load()){
    std::lock_guard lock(s.outGate);
    if(s.published.load()==permit)discardQueue(s);
    continue;
   }
   // The protected DirectShow host confirms the batch only after sealing
   // every observation. Give it time to commit before forcing a reconnect.
   // Only the sender waits. Broken pipes still fail immediately.
   auto ackWait=s.graphMode&&s.collectorMode&&permit->protectedInstall()?protectedGraphAckTimeoutMs:pipeIoTimeoutMs;
   ok=send(pipe,std::move(frame))&&receive(pipe,response,ackWait);if(!ok)break;
   if(response.find("UserExit")!=std::string::npos){s.suppressed=true;break;}
   // A skipped batch is terminal but not an acknowledgement. Retire only
   // the submitted range so none of the gap is replayed on disk recovery.
   long long retire=0;
   if(response.find("\"command\":\"Skipped\"")!=std::string::npos)retire=batch.back().seq;
   else{
    auto at=response.find("\"ackSequence\":");if(at==std::string::npos){ok=false;break;}
    try{retire=std::stoll(response.substr(at+14));}catch(...){ok=false;break;}
   }
   {std::lock_guard lock(s.outGate);while(!s.outgoing.empty()&&s.outgoing.front().seq<=retire){s.outBytes-=s.outgoing.front().json.size();s.outgoing.pop_front();}}
   Sleep(s.pollMs);
  }
  if(s.connection.load()&1)++s.connection;
  CancelIoEx(pipe,nullptr);CloseHandle(pipe);Sleep(250);
 }
}
}
