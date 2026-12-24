#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <string>

namespace pottrace::mpv {
// Pagefile-backed objects only. The player advertises a random token, rotated
// on every open, policy or connection change. No playback state is included.
// The owner page creates the second mapping only for an explicit subscription.
// There is one writer per word and no queue, waiting, replay or persistence.
class TemporaryTiming {
    HANDLE offer=nullptr;
    LONG64* token=nullptr;
    std::wstring request;
    uint64_t connection=0, next=0;
public:
    enum State { Unavailable=0, Waiting=1, Playing=2, Paused=3 };
    TemporaryTiming()=default;
    TemporaryTiming(const TemporaryTiming&)=delete;
    ~TemporaryTiming(){reset();}
    void reset() noexcept {
        if(token){
            InterlockedExchange64(token,0);
            UnmapViewOfFile(token);
            token=nullptr;
        }
        if(offer){CloseHandle(offer);offer=nullptr;}
        request.clear();
        connection=next=0;
    }
    template<class Observe>
    void poll(std::wstring instance,uint64_t link,Observe observe){
        if(!(link&1)){reset();return;}
        if(link!=connection)reset();
        const auto tick=GetTickCount64();
        if(tick<next)return;
        next=tick+100;
        if(!offer){
            LONG64 key=0;
            if(BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&key),sizeof(key),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0 || !key)return;
            CharUpperBuffW(instance.data(),static_cast<DWORD>(instance.size()));
            auto name=L"Local\\PotTrace.Timing."+instance;
            request=name+L"."+std::to_wstring(key);
            offer=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(key),name.c_str());
            if(!offer || GetLastError()==ERROR_ALREADY_EXISTS){reset();return;}
            token=static_cast<LONG64*>(MapViewOfFile(offer,FILE_MAP_WRITE,0,0,sizeof(key)));
            if(!token){reset();return;}
            connection=link;
            InterlockedExchange64(token,key);
        }
        // Reopen each time so leaving the page or losing the app destroys
        // the subscription without a stop command or background retry.
        auto handle=OpenFileMappingW(FILE_MAP_WRITE,FALSE,request.c_str());
        if(!handle)return;
        auto words=static_cast<LONG64*>(MapViewOfFile(handle,FILE_MAP_WRITE,0,0,16));
        CloseHandle(handle);
        if(!words)return;
        const auto lease=InterlockedCompareExchange64(words,0,0);
        if(lease){
            const auto value=observe();
            if(value==Unavailable)reset();
            else if(InterlockedCompareExchange64(words,0,0)==lease){
                // One atomic 64-bit observation: sequence (16), monotonic
                // milliseconds (46), state (2). See TemporaryPlayback.cs.
                auto prior=static_cast<uint64_t>(InterlockedCompareExchange64(words+1,0,0));
                auto sample=(((prior>>48)+1)<<48) | (tick<<2) | value;
                InterlockedExchange64(words+1,static_cast<LONG64>(sample));
            }
        }
        UnmapViewOfFile(words);
    }
};
}
