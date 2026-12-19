#pragma once
#include "GraphPacket.h"
#include "CollectorConfig.h"
namespace pottrace {
class CollectorSink {
 using Init=int32_t(*)(const uint8_t*,uint32_t);using Submit=int32_t(*)(const PotTraceGraphPacket*);using Status=uint32_t(*)();using Retire=int32_t(*)(uint64_t,uint64_t);
 Submit submit=nullptr;Status status=nullptr;HMODULE module=nullptr;
 Retire retire=nullptr;
 using IdentitySwitch=void(*)(int);
 IdentitySwitch identitySwitch=nullptr;
 using Authorize=int32_t(*)(const char*,uint32_t,uint64_t,uint64_t);
 Authorize authorize=nullptr;
 using Withdrawn=int32_t(*)(uint64_t);
 Withdrawn withdrawn=nullptr;
 using Timing=void(*)(uint64_t*);Timing timing=nullptr;
 using WaitForStop=void(*)(DWORD);WaitForStop waitForStop=nullptr;
public:
 std::atomic<uint64_t> next{1},nextOpen{1},lost{0};
 bool Start(const CollectorConfig& config){
  if(submit)return true;if(module||!config.valid)return false;
  auto bridgeConfig=(std::filesystem::path(config.bridge).parent_path()/L"pottrace-bridge.ini").wstring();
  if(ReadCollectorIni(bridgeConfig,L"PotTrace",L"SourceMode")!=L"DirectShow"||ReadCollectorIni(bridgeConfig,L"PotTrace",L"CaptureBackend")!=L"Collector")return false;
  module=LoadLibraryExW(config.bridge.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);if(!module)return false;
  auto initialize=reinterpret_cast<Init>(GetProcAddress(module,"PotTrace_Initialize"));auto enqueue=reinterpret_cast<Submit>(GetProcAddress(module,"PotTrace_Graph"));
  status=reinterpret_cast<Status>(GetProcAddress(module,"PotTrace_CollectorState"));
  retire=reinterpret_cast<Retire>(GetProcAddress(module,"PotTrace_RetireGraph"));
  identitySwitch=reinterpret_cast<IdentitySwitch>(GetProcAddress(module,"PotTrace_EnableItemConfirmation"));
  authorize=reinterpret_cast<Authorize>(GetProcAddress(module,"PotTrace_AllowSource"));
  withdrawn=reinterpret_cast<Withdrawn>(GetProcAddress(module,"PotTrace_OpeningWithdrawn"));
  timing=reinterpret_cast<Timing>(GetProcAddress(module,"PotTrace_ConfirmationTiming"));
  waitForStop=reinterpret_cast<WaitForStop>(GetProcAddress(module,"PotTrace_WaitForConceal"));
  auto folder=std::filesystem::path(config.bridge).parent_path().wstring();
  int n=WideCharToMultiByte(CP_UTF8,0,folder.data(),static_cast<int>(folder.size()),nullptr,0,nullptr,nullptr);std::string encoded(n,'\0');WideCharToMultiByte(CP_UTF8,0,folder.data(),static_cast<int>(folder.size()),encoded.data(),n,nullptr,nullptr);
  if(!initialize||!enqueue||!status||!retire||!authorize||!withdrawn||initialize(reinterpret_cast<const uint8_t*>(encoded.data()),static_cast<uint32_t>(encoded.size()))!=0||(status()&1)==0)return false;
  submit=enqueue;return true;
 }
 uint32_t State() const noexcept{return status?status():0;}
 void WaitForConceal(DWORD timeout) const noexcept{if(waitForStop)waitForStop(timeout);else Sleep(timeout);}
 bool OpeningWithdrawn(uint64_t opening) const noexcept{return withdrawn&&withdrawn(opening)!=0;}
 int32_t AllowSource(const std::string& path,uint64_t revision,uint64_t binding) const noexcept{
  return authorize&&path.size()<=131072 ? authorize(path.data(),uint32_t(path.size()),revision,binding) : -1;
 }
 void EnableConfirmation(bool enabled){if(identitySwitch)identitySwitch(enabled);}
 void ReadTiming(uint64_t* values){if(timing)timing(values);}
 int32_t Close(uint64_t binding,uint64_t at) noexcept{return retire?retire(binding,at):2;}
 int32_t Send(PotTraceGraphPacket packet) noexcept{if(!submit)return 2;auto result=submit(&packet);if(result<0||result==1)++lost;return result;}
};
}
