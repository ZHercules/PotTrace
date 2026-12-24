#include "LookaheadWire.h"
#include <psapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <string>
#include <vector>

namespace pottrace::beauty::lookahead {
namespace {
struct Handle {
    HANDLE h{};
    Handle()=default;
    Handle(const Handle&)=delete;
    ~Handle() {if (h) CloseHandle(h);}
};
struct Identity {
    FILE_ID_INFO id{};
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    bool query(HANDLE file) {
        return GetFileType(file)==FILE_TYPE_DISK &&
            GetFileInformationByHandleEx(file,FileIdInfo,&id,sizeof(id)) &&
            GetFileInformationByHandleEx(file,FileBasicInfo,&basic,sizeof(basic)) &&
            GetFileInformationByHandleEx(file,FileStandardInfo,&standard,sizeof(standard)) &&
            !standard.Directory && !standard.DeletePending && standard.EndOfFile.QuadPart>0 &&
            !(basic.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|
                                    FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN));
    }
    bool same(HANDLE file) const {
        Identity now;
        return now.query(file) && memcmp(&id,&now.id,sizeof(id))==0 &&
            standard.EndOfFile.QuadPart==now.standard.EndOfFile.QuadPart &&
            basic.LastWriteTime.QuadPart==now.basic.LastWriteTime.QuadPart &&
            basic.ChangeTime.QuadPart==now.basic.ChangeTime.QuadPart;
    }
};
uint64_t cpuTime(HANDLE process) {
    FILETIME start{},end{},kernel{},user{};
    if (!GetProcessTimes(process,&start,&end,&kernel,&user)) return 0;
    auto ticks=[](FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)+t.dwLowDateTime;};
    return ticks(kernel)+ticks(user);
}

struct Session {
    Handle budget,mapping,readDone,frameDone,job,worker;
    HANDLE file{};
    Identity identity;
    Wire* wire{};
    Clock clock{};
    uint64_t lastFrame{},lastUpdate{},lastCpu{},lastRead{};
    unsigned pressure{};
    static constexpr double burst=4*1024*1024;
    double credit=burst;
    std::array<unsigned char,Wire::chunk> staging{};
    ~Session() {
        if (wire) InterlockedExchange(&wire->stopped,1);
        if (worker.h) {
            SetEvent(readDone.h);
            SetEvent(frameDone.h);
            if (WaitForSingleObject(worker.h,75)!=WAIT_OBJECT_0) {
                TerminateJobObject(job.h,1);
                WaitForSingleObject(worker.h,100);
            }
        }
        if (wire) {
            SecureZeroMemory(wire,sizeof(Wire));
            UnmapViewOfFile(wire);
        }
        SecureZeroMemory(staging.data(),staging.size());
    }
    bool launch(const wchar_t* exe) {
        budget.h=CreateMutexW(nullptr,FALSE,L"Local\\PotTrace.Beauty.Lookahead");
        if (!budget.h || GetLastError()==ERROR_ALREADY_EXISTS || !identity.query(file)) return false;
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        readDone.h=CreateEventW(&sa,FALSE,FALSE,nullptr);
        frameDone.h=CreateEventW(&sa,FALSE,FALSE,nullptr);
        mapping.h=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Wire),nullptr);
        if (!mapping.h || !readDone.h || !frameDone.h) return false;
        wire=static_cast<Wire*>(MapViewOfFile(mapping.h,FILE_MAP_WRITE,0,0,sizeof(Wire)));
        if (!wire) return false;
        wire->magic=Wire::signature;
        wire->readDone=readDone.h;
        wire->frameDone=frameDone.h;
        wire->size=identity.standard.EndOfFile.QuadPart;
        wire->mediaUs=clock.mediaUs;
        wire->leadUs=LONG64(150000*clock.rate);
        job.h=CreateJobObjectW(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|
            JOB_OBJECT_LIMIT_ACTIVE_PROCESS|JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limits.BasicLimitInformation.ActiveProcessLimit=1;
        limits.ProcessMemoryLimit=192*1024*1024;
        if (!job.h || !SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))
            return false;
        SIZE_T length=0;
        InitializeProcThreadAttributeList(nullptr,2,0,&length);
        std::vector<unsigned char> storage(length);
        STARTUPINFOEXW si{};
        si.StartupInfo.cb=sizeof(si);
        si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(si.lpAttributeList,2,0,&length)) return false;
        struct Cleanup {
            LPPROC_THREAD_ATTRIBUTE_LIST list;
            ~Cleanup(){DeleteProcThreadAttributeList(list);}
        } cleanup{si.lpAttributeList};
        HANDLE inherited[]={mapping.h,readDone.h,frameDone.h};
        if (!UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                inherited,sizeof(inherited),nullptr,nullptr) ||
            !UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,
                &job.h,sizeof(HANDLE),nullptr,nullptr)) return false;
        std::wstring command=L"FaceHost --decode "+std::to_wstring(uintptr_t(mapping.h));
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe,command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|
            EXTENDED_STARTUPINFO_PRESENT|BELOW_NORMAL_PRIORITY_CLASS,nullptr,nullptr,&si.StartupInfo,&pi)) return false;
        worker.h=pi.hProcess;
        CloseHandle(pi.hThread);
        for (auto item:inherited) if (!SetHandleInformation(item,HANDLE_FLAG_INHERIT,0)) return false;
        lastRead=lastUpdate=lastFrame=GetTickCount64();
        lastCpu=cpuTime(worker.h);
        return true;
    }
    bool service(uint64_t now,const std::function<bool()>& authorized,Broker::Stats& stats) {
        const int64_t offset=wire->offset;
        const unsigned count=wire->count;
        const int64_t size=identity.standard.EndOfFile.QuadPart;
        if (offset<0 || !count || count>Wire::chunk || offset>size-count) return false;
        // Container startup and keyframe seek have bounded burst credit.
        // Refills approximate 1.2x mean media consumption, with an absolute cap.
        const auto duration=InterlockedCompareExchange64(&wire->durationUs,0,0);
        const double rate=duration>0 ? double(size)*1200000*clock.rate/duration : burst;
        credit=std::min(burst,credit+(now-lastRead)*std::clamp(rate,65536.,8388608.)/1000.);
        lastRead=now;
        if (credit<count) return true;
        DWORD got=0;
        LARGE_INTEGER position{};
        position.QuadPart=offset;
        if (!identity.same(file) || !SetFilePointerEx(file,position,nullptr,FILE_BEGIN) ||
            !authorized() || !ReadFile(file,staging.data(),count,&got,nullptr) || got!=count) return false;
        stats.bytes+=got;
        credit-=got;
        if (!identity.same(file) || !authorized()) return false;
        memcpy(wire->bytes,staging.data(),got);
        SecureZeroMemory(staging.data(),got);
        InterlockedExchange(&wire->requested,0);
        return SetEvent(readDone.h)!=0;
    }
    bool resources(uint64_t now,Broker::Stats& stats) {
        if (now-lastUpdate<1000) return true;
        const auto cpu=cpuTime(worker.h);
        PROCESS_MEMORY_COUNTERS_EX memory{};
        if (!GetProcessMemoryInfo(worker.h,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory)))
            return false;
        const auto elapsed=now-lastUpdate;
        const auto logical=std::max(1ul,GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
        stats.peakPrivate=std::max(stats.peakPrivate,memory.PrivateUsage);
        stats.cpuPermille=unsigned((cpu-lastCpu)/(elapsed*10*logical));
        const bool hot=memory.PrivateUsage>64*1024*1024 || cpu-lastCpu>elapsed*50*logical;
        pressure=hot ? pressure+1 : 0;
        stats.reduced|=pressure>=2;
        stats.pressureStopped=pressure>=4;
        lastCpu=cpu;
        lastUpdate=now;
        return pressure<4;
    }
};
}
struct Broker::State {
    std::unique_ptr<Session> session;
    Stats stats{};
    SRWLOCK lock=SRWLOCK_INIT;
    Matcher matcher;
    std::array<Frame,maxFrames> frames{};
    unsigned count{};
    int horizon{};
    std::atomic<int64_t> correction{};
    void publish(const Frame& frame,int ms) {
        AcquireSRWLockExclusive(&lock);
        if (count==maxFrames) {
            memmove(frames.data(),frames.data()+1,(maxFrames-1)*sizeof(Frame));
            --count;
        }
        frames[count++]=frame;
        horizon=ms;
        ReleaseSRWLockExclusive(&lock);
    }
};
Broker::Broker():state_(std::make_unique<State>()) {}
Broker::~Broker() {stop();}
bool Broker::start(HANDLE file,const wchar_t* exe,Clock clock) {
    stop();
    state_->stats={};
    if (!file || file==INVALID_HANDLE_VALUE || !exe || !exe[0] || exe[1]!=L':' ||
        (exe[2]!=L'\\' && exe[2]!=L'/') || !clock.valid()) return false;
    auto session=std::make_unique<Session>();
    session->file=file;
    session->clock=clock;
    if (!session->launch(exe)) return false;
    state_->session=std::move(session);
    return true;
}
bool Broker::pump(Clock clock,const std::function<bool()>& authorized) {
    auto& state=*state_;
    if (!state.session) return false;
    auto fail=[&] {stop();return false;};
    auto& s=*state.session;
    if (!clock.valid() || clock.epoch!=s.clock.epoch || clock.rate!=s.clock.rate ||
        clock.mediaUs<s.clock.mediaUs-40000 || clock.mediaUs-s.clock.mediaUs>300000 ||
        !authorized || !authorized()) return fail();
    // A fresh player sample can correct a slightly optimistic extrapolation.
    // A real seek starts a new epoch. Never move the read cursor back here.
    clock.mediaUs=std::max(clock.mediaUs,s.clock.mediaUs);
    if (!GetExitCodeProcess(s.worker.h,&state.stats.status) || state.stats.status!=STILL_ACTIVE) return fail();
    const auto now=GetTickCount64();
    if (!s.resources(now,state.stats) || now-s.lastFrame>(state.stats.frames?1500:5000)) return fail();
    s.clock=clock;
    auto& wire=*s.wire;
    const int horizon=s.pressure>=2?50:100;
    InterlockedExchange64(&wire.mediaUs,clock.mediaUs);
    // B-frame streams can have a stable presentation offset. Cover it only
    // after content lock, retaining the 200 ms viewing / 300 ms media caps.
    const auto lead=std::min<LONG64>({300000,LONG64(200000*clock.rate),
        LONG64((horizon+50)*1000*clock.rate)+state.correction.load()});
    InterlockedExchange64(&wire.leadUs,lead);
    if (InterlockedCompareExchange(&wire.requested,0,0) && !s.service(now,authorized,state.stats)) return fail();
    if (InterlockedCompareExchange(&wire.ready,0,0)) {
        auto frame=wire.frame;
        if (!authorized() || frame.mediaUs<0 || frame.mediaUs>clock.mediaUs+300000) return fail();
        if (frame.mediaUs>=clock.mediaUs-100000 && frame.mediaUs<=clock.mediaUs+lead) {
            frame.epoch=clock.epoch;
            state.publish(frame,horizon);
            ++state.stats.frames;
            s.lastFrame=now;
        }
        InterlockedExchange(&wire.ready,0);
        SetEvent(s.frameDone.h);
    }
    return true;
}
void Broker::stop() {
    if (!state_->session) return;
    AcquireSRWLockExclusive(&state_->lock);
    state_->count=0;
    state_->matcher={};
    state_->correction=0;
    SecureZeroMemory(state_->frames.data(),sizeof(state_->frames));
    ReleaseSRWLockExclusive(&state_->lock);
    state_->session.reset();
}
Broker::Stats Broker::stats() const {return state_->stats;}
Result Broker::check(Clock clock,unsigned width,unsigned height,const unsigned char* rgb,const Regions& regions) {
    auto& state=*state_;
    if (!TryAcquireSRWLockExclusive(&state.lock)) return {};
    auto result=state.matcher.check(clock,width,height,rgb,regions,
        std::span<const Frame>(state.frames.data(),state.count),state.horizon);
    if (result.matched) state.correction=std::max<int64_t>(0,result.sampleUs-clock.mediaUs);
    ReleaseSRWLockExclusive(&state.lock);
    return result;
}
}
