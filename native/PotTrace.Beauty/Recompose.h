#pragma once
#include "FaceChannel.h"
#include <chrono>

namespace pottrace::beauty::preview {
// Only the PotPlayer decoder sets this on a frozen, automatic job.
// The control packet and the existing panel/channel layout are unchanged.
constexpr LONG retainFitFlag=64,shortLeadFlag=128,nextFitFlag=256,refillFitFlag=512;
struct FitKey {
    LONG64 timeline{},observed{};
    LONG view{};
    unsigned w{},h{};
    bool operator==(const FitKey&) const=default;
};
inline bool automatic(const EditControl& packet,const ShapeSettings& shape) {
    return !packet.flags && !packet.compare && !packet.edits.count && !packet.edits.target &&
           !shape.manual() && shape.valid();
}
inline bool replayAllowed(Channel& c,LONG64 command,ShapeSettings& shape) {
    EditControl packet{};
    if (!decode(command) || command&meshFlag || c.online!=1 || c.clear || c.paused ||
        c.prerender!=1 || c.rendererApi!=11 || !c.snapshot(command,packet,shape) ||
        !automatic(packet,shape)) return false;
    shape.light={};
    return true;
}
// A second single-slot mailbox lets Present recompose an already identified
// picture while the detector is processing a later one. No RGB, poses, face
// points, identity data or playback paths cross this interface.
struct RecomposeSlot {
    LONG state,pose;
    FitKey key;
    LONG64 command;
    uint32_t regions[capacity];
    MakeupResult makeup;
    LONG keepWarp;
    static constexpr LONG held=6,abandoned=7;
    void release(){
        makeup.clear();
        SecureZeroMemory(regions,sizeof(regions));
        InterlockedExchange(&state,Free);
    }
    void abandon(){
        // Either the author owns Busy and will erase, or a completed
        // result is ours to retire. No unacknowledged tile survives.
        const auto prior=InterlockedCompareExchange(&state,abandoned,Busy);
        if(prior!=Busy && prior!=held && prior!=abandoned && prior!=Free &&
           InterlockedCompareExchange(&state,held,prior)==prior)release();
    }
    void complete(LONG result){
        if(InterlockedCompareExchange(&state,result,Busy)==abandoned)release();
    }
};
struct RecomposeLink {
    Handle file{nullptr},request{nullptr},reply{nullptr};
    RecomposeSlot* slot{};
    explicit RecomposeLink(const std::wstring& channel,LONG worker,bool host=false) {
        const auto id=channel+L".fit."+std::to_wstring(worker);
        file.h=host?CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(RecomposeSlot),id.c_str()):
                    OpenFileMappingW(FILE_MAP_WRITE,FALSE,id.c_str());
        if(!file.h || (host && GetLastError()==ERROR_ALREADY_EXISTS))return;
        auto event=[&](Handle& target,const std::wstring& name) {
            target.h=host?CreateEventW(nullptr,FALSE,FALSE,name.c_str()):
                OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE,FALSE,name.c_str());
            return target.h && (!host || GetLastError()!=ERROR_ALREADY_EXISTS);
        };
        if(!event(request,id+L".in") || !event(reply,id+L".out"))return;
        slot=static_cast<RecomposeSlot*>(MapViewOfFile(file.h,FILE_MAP_WRITE,0,0,sizeof(RecomposeSlot)));
    }
    ~RecomposeLink(){if(slot)UnmapViewOfFile(slot);}
    struct Read {
        RecomposeSlot* slot{};
        Read()=default;
        Read(const Read&)=delete;
        ~Read(){
            if(!slot)return;
            slot->release();
        }
    };
    LONG get(FitKey key,LONG64 command,DWORD timeout,Read& result,bool keepWarp=false) {
        if(!slot || result.slot || !validSize(key.w,key.h))return Failed;
        // A timed-out writer keeps ownership until it signals completion.
        // Claiming a completed, unconsumed reply discards it atomically.
        constexpr LONG held=RecomposeSlot::held;
        LONG prior=InterlockedCompareExchange(&slot->state,Free,Free);
        // A still-running request says nothing about fit compatibility.
        // Never retire a full decoder queue for one occupied mailbox.
        if(prior==Busy || prior==held || prior==RecomposeSlot::abandoned || InterlockedCompareExchange(&slot->state,held,prior)!=prior)
            return Expired;
        slot->key=key;
        slot->command=command;
        slot->keepWarp=keepWarp;
        ResetEvent(reply.h);
        InterlockedExchange(&slot->state,Busy);
        SetEvent(request.h);
        using namespace std::chrono;
        const auto until=steady_clock::now()+milliseconds(timeout);
        for(;;){
            const auto left=ceil<milliseconds>(until-steady_clock::now()).count();
            if(WaitForSingleObject(reply.h,left>0?DWORD(left):0)!=WAIT_OBJECT_0){
                slot->abandon();
                return Expired;
            }
            const auto state=InterlockedCompareExchange(&slot->state,Busy,Busy);
            if(state==Busy)continue;
            if(state==held || InterlockedCompareExchange(&slot->state,held,state)!=state)return Failed;
            result.slot=slot;
            return slot->key==key && slot->command==command?state:Failed;
        }
    }
};
}
