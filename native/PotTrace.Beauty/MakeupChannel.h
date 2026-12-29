#pragma once
#include "MakeupProtocol.h"
#include <algorithm>
#include <string>

namespace pottrace::beauty::preview {
// Single producer under the Face8 render lease. Results are private to
// the job and consumed only after the matching reply. No pointers on wire.
struct MakeupResult {
    LONG frame,revision;
    unsigned count;
    MakeupLayout layout;
    uint32_t data[MakeupLayout::limit];
    void clear() {
        if(count)SecureZeroMemory(data,std::min<size_t>(count,MakeupLayout::limit)*sizeof(uint32_t));
        frame=revision=0;
        count=0; layout={};
    }
    bool write(LONG id,LONG rev,const MakeupFrame& src) {
        if(!src.valid()){clear();return false;}
        // The request lease excludes readers. Overwrite the live portion
        // once and erase only the tail that would outlive a smaller tile.
        const auto prior=std::min<size_t>(count,MakeupLayout::limit);
        layout=src;
        count=unsigned(src.pixels.size());
        if(prior>count)SecureZeroMemory(data+count,(prior-count)*sizeof(uint32_t));
        if(count)std::copy_n(src.pixels.data(),count,data);
        frame=id;
        revision=rev;
        return true;
    }
    bool read(LONG id,LONG rev,MakeupFrame& dst) const {
        dst.reset();
        const auto n=count;
        const auto frozen=layout;
        if(frame!=id || revision!=rev || !frozen.valid(n))return false;
        static_cast<MakeupLayout&>(dst)=frozen;
        try {dst.pixels.assign(data,data+n);}
        catch(const std::bad_alloc&){dst.reset();return false;}
        return true;
    }
};

struct MakeupPacket {
    LONG revision;
    unsigned enabled,reserved[2];
    MakeupLook look;
};
struct MakeupChannel {
    uint32_t magic,version,length;
    LONG panel,worker,renderer;
    unsigned reserved;
    LONG skippedRevision;
    MakeupPacket current,prior;

    // The panel maps only the 256-byte prefix. Like Channel::job, this
    // frozen packet is independent of the next UI or recompose revision.
    MakeupLook job;
    LONG jobRevision;
    MakeupResult result;
    bool matches(LONG pid) const {
        return magic==0x31554D50 && version==1 && length==256 && panel==pid && pid>0 &&
            !reserved;
    }
    bool snapshot(LONG rev,MakeupLook& dst) {
        auto read=[&](MakeupPacket& packet) {
            if(InterlockedCompareExchange(&packet.revision,0,0)!=rev)return false;
            auto next=packet;
            if(InterlockedCompareExchange(&packet.revision,0,0)!=rev || next.revision!=rev ||
               next.reserved[0] || next.reserved[1] || !next.look.valid() || next.enabled!=next.look.mask())
                return false;
            dst=next.look;
            return true;
        };
        if(rev>0)for(int attempt=0;attempt<2;++attempt)
            if(read(current) || read(prior))return true;
        return false;
    }
    void clear() {
        jobRevision=0;job={};result.clear();
    }
};
static_assert(sizeof(MakeupPacket)==112 && offsetof(MakeupChannel,current)==32 &&
              offsetof(MakeupChannel,prior)==144 && offsetof(MakeupChannel,job)==256 &&
              sizeof(MakeupChannel)<=3*1024*1024);

class MakeupLink {
    HANDLE mapping{};
public:
    MakeupChannel* data{};
    explicit MakeupLink(const std::wstring& id,LONG panel) {
        if(!panel)return;
        mapping=OpenFileMappingW(FILE_MAP_WRITE,FALSE,(id+L".Makeup1").c_str());
        if(!mapping)return;
        auto p=static_cast<MakeupChannel*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(MakeupChannel)));
        if(p && p->matches(panel)) data=p;
        else if(p) UnmapViewOfFile(p);
    }
    MakeupLink(const MakeupLink&)=delete;
    ~MakeupLink() {
        if(data)UnmapViewOfFile(data);
        if(mapping)CloseHandle(mapping);
    }
    void skipped(LONG rev) const {
        if(data && data->current.revision==rev)InterlockedExchange(&data->skippedRevision,rev);
    }
    bool snapshot(LONG worker,LONG rev,MakeupLook& dst) const {
        dst={};
        if(!data || !worker || data->worker!=worker || data->renderer!=1)return true;
        return data->snapshot(rev,dst);
    }
    bool freeze(LONG worker,LONG rev) const {
        if(!data)return true;
        data->jobRevision=0;
        if(!worker || data->worker!=worker || data->renderer!=1){data->clear();return true;}
        // A damaged optional packet must never disable a valid body,
        // face or retouch command. Link rechecks the main revision next.
        if(!data->snapshot(rev,data->job)){data->job={};skipped(rev);}
        data->jobRevision=rev;
        return true;
    }
    bool enabled(LONG rev) const {return data && data->jobRevision==rev && data->job.active();}
    void receive(LONG id,LONG rev,MakeupFrame& dst) const {
        if(!enabled(rev)){dst.reset();return;}
        // The base field is independently validated under the same lease.
        // Reject only the optional layer on a corrupt or missing reply.
        if(!data->result.read(id,rev,dst) || dst.look!=data->job){dst.reset();skipped(rev);}
        data->result.clear();
    }
};
}
