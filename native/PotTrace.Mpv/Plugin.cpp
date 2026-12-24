#define MPV_CPLUGIN_DYNAMIC_SYM
#include <client.h>
#include "PipeTransport.h"
#include "Samples.h"
#include "Surface.h"
#include "StudioPrerender.h"
#include "TemporaryTiming.h"
#include "MotionClock.h"
#include "../PotTrace.Collector/include/CollectorConfig.h"
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>

namespace {
namespace fs=std::filesystem;
using namespace pottrace::mpv;

std::string property(mpv_handle* h,const char* key) {
    auto raw=mpv_get_property_string(h,key);
    if (!raw) return {};
    std::string result(raw);
    mpv_free(raw);
    return result;
}
bool studioOptions(mpv_handle* h) {
    return property(h,"options/vo")=="gpu-next" && property(h,"options/gpu-api")=="d3d11"
        && property(h,"options/gpu-context")=="d3d11" && property(h,"options/d3d11-output-mode")=="window"
        && property(h,"options/d3d11-output-format")=="rgba8" && property(h,"options/d3d11-output-csp")=="srgb";
}
bool flag(mpv_handle* h,const char* key) {
    int value=0;
    return mpv_get_property(h,key,MPV_FORMAT_FLAG,&value)>=0 && value!=0;
}
double number(mpv_handle* h,const char* key,double fallback) {
    double value=0;
    return mpv_get_property(h,key,MPV_FORMAT_DOUBLE,&value)>=0 && std::isfinite(value)?value:fallback;
}
long long ms(double seconds) {
    return std::llround(std::clamp(seconds,0.,1e12)*1000);
}
long long now() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Expose only clock and binding information to Studio.
struct Studio {
    SRWLOCK gate=SRWLOCK_INIT;
    Surface* screen{};
    mpv_handle* client{};
    pottrace::motion::PlaybackClock time;
    struct Binding {
        Studio& owner;
        Binding(Studio& movie,mpv_handle* player,Surface* target):owner(movie){
            AcquireSRWLockExclusive(&owner.gate);
            owner.time.change();
            owner.client=player;
            owner.screen=target;
            ReleaseSRWLockExclusive(&owner.gate);
        }
        ~Binding(){
            AcquireSRWLockExclusive(&owner.gate);
            owner.time.change();
            owner.client=nullptr;
            owner.screen=nullptr;
            ReleaseSRWLockExclusive(&owner.gate);
        }
    };
    uint64_t segment(LONG token) noexcept {
        if(!TryAcquireSRWLockShared(&gate))return 0;
        auto result=time.segment(screen,token);
        ReleaseSRWLockShared(&gate);
        return result;
    }
    double fps(LONG token) noexcept {
        if(!TryAcquireSRWLockShared(&gate))return 0;
        auto result=time.fps(screen,token);
        ReleaseSRWLockShared(&gate);
        return result;
    }
    bool clock(LONG token,pottrace::motion::Clock* out) noexcept {
        if(!TryAcquireSRWLockShared(&gate))return false;
        auto valid=time.read(screen,token,out);
        ReleaseSRWLockShared(&gate);
        return valid;
    }
};
Studio studio;

void startPanel(const fs::path& root) {
    auto program=root/L"app/PotTrace.BeautyPreview.exe";
    std::wstring args=L"\""+program.wstring()+L"\" --mpv \""+root.wstring()+L"\" --listen "+
        std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(program.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                       nullptr,program.parent_path().c_str(),&si,&pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
}

// Wait for player events and a revision-specific stop on the same client
// thread. Neither the UI dispatcher nor a thread-pool callback is needed to
// wake sampling. The mpv callback may run inside libmpv, so only set an event.
class ClientWait {
    mpv_handle* client;
    std::unique_ptr<void,decltype(&CloseHandle)> ready{nullptr,CloseHandle};
    static void wake(void* event) { SetEvent(event); }
public:
    explicit ClientWait(mpv_handle* h):client(h){}
    ~ClientWait(){ if(ready)mpv_set_wakeup_callback(client,nullptr,nullptr); }
    mpv_event* next(const std::shared_ptr<ConcealSignal>& stop,DWORD interval) {
        if(stop && stop->handle() && mpv_set_wakeup_callback) {
            if(!ready){
                ready.reset(CreateEventW(nullptr,FALSE,FALSE,nullptr));
                if(ready)mpv_set_wakeup_callback(client,wake,ready.get());
            }
            if(ready){
                auto event=mpv_wait_event(client,0);
                if(event->event_id!=MPV_EVENT_NONE)return event;
                HANDLE handles[]={stop->handle(),ready.get()};
                auto result=WaitForMultipleObjects(2,handles,FALSE,interval);
                if(result==WAIT_OBJECT_0+1)return mpv_wait_event(client,0);
                if(result!=WAIT_FAILED)return event;
            }
        }
        return mpv_wait_event(client,interval/1000.0);
    }
};

// Sampling belongs to mpv's client thread. Startup and writes use the pipe sender.
class Playback {
    mpv_handle* h;
    Transport& wire;
    Surface* surface;
    Sampler sampler;
    SnapshotGate snapshots;
    LONG generation=0;
    bool seeking=false, refresh=false;
    bool studioWaiting=true;
    long long next=0, nextPolicy=0;
    bool loaded=false, anchored=false, capturing=false;
    bool blocked=false,lockSent=false;
    bool decided=false,withdrawn=false,signalFailed=false;
    TemporaryTiming timing;
    StudioPrerender prerender;
    std::string openId;
    void setSurface(bool paused) {
        if (!surface) return;
        auto current=loaded ? (paused?-generation:generation) : 0;
        InterlockedExchange(&surface->current,current);
        if (!current) InterlockedExchange(&surface->bound,0);
    }
    void forget() {
        sampler=Sampler{};
        snapshots=SnapshotGate{};
        wire.path.clear(); wire.epoch.clear(); wire.playState="Unknown";
        wire.durationKnown=wire.positionKnown=seeking=false;
        wire.duration=wire.pos=0; wire.rate=1;
    }
    void checkPolicy(long long at) {
        const bool urgent=capturing && wire.rules->concealed();
        if (!urgent && at<nextPolicy && !wire.suppressed) return;
        nextPolicy=at+50;
        auto old=wire.rules;
        // The event can only withdraw a grant. Wait for an authorized new
        // revision on disk to resume, even if its files are being replaced.
        auto changed=!urgent && refreshPolicy(wire);
        if(changed){
            timing.reset();
            decided=decided && wire.rules->sameDirectories(*old);
        }
        if(!withdrawn && !openId.empty() && wire.signalEpoch==openId && stopped(wire.stopSignal)){
            withdrawn=true;
            forget();
            std::lock_guard lock(wire.outGate);
            pruneStopped(wire);
        }
        bool enabled=!wire.suppressed && wire.rules->capture();
        if (!changed && enabled==capturing) return;
#ifdef POTTRACE_MPV_STOP_PROBE
        const bool wasCapturing=capturing;
#endif
        capturing=enabled;
        forget();
#ifdef POTTRACE_MPV_STOP_PROBE
        // Test-only timing. The requesting process owns an anonymous-data
        // mapping for this fixture PID. Never write a diagnostic file.
        if(wasCapturing && !capturing) {
            LARGE_INTEGER tick{};
            QueryPerformanceCounter(&tick);
            auto name=L"Local\\PotTrace.MpvStopTest."+std::to_wstring(GetCurrentProcessId());
            if(auto mapping=OpenFileMappingW(FILE_MAP_WRITE,FALSE,name.c_str())){
                auto dest=static_cast<LONG64*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,8));
                if(dest){InterlockedCompareExchange64(dest,tick.QuadPart,0);UnmapViewOfFile(dest);}
                CloseHandle(mapping);
            }
        }
#endif
        if (wire.suppressed || urgent) {
            std::lock_guard lock(wire.outGate);
            discardQueue(wire);
        }
        if (loaded) {
            // New epoch and time origin, same Studio film and edits.
            begin();
            if (anchored) restarted();
        }
    }
    void push(Sample point,bool privacyLock=false) {
        point.stamp=utc();
        snapshots.offer(point,[&](const Sample& s){
            wire.pos=s.position;
            wire.rate=s.rate;
            wire.playState=s.state;
            emit(wire,std::string(s.kind),s.at,s.stamp,s.gap,privacyLock && &s==&point);
        });
    }
    void close(bool eof=false) {
        timing.reset();
        loaded=anchored=false;
        openId.clear();
        decided=withdrawn=signalFailed=false;
        blocked=lockSent=false;
        setSurface(false);
        if(surface)prerender.end();
        if (auto end=sampler.close(now(),eof)) {
            push(*end);
            wire.path.clear(); wire.epoch.clear(); wire.playState="Unknown";
            wire.durationKnown=wire.positionKnown=false;
            emit(wire,"Snapshot",now(),utc());
        }
        seeking=false;
    }
    void open() {
        close();
        if (property(h,"current-tracks/video/id").empty() || flag(h,"current-tracks/video/image") ||
            flag(h,"current-tracks/video/albumart")) return;
        loaded=true;
        generation=generation==LONG_MAX ? 1 : generation+1;
        begin();
    }
    void begin() {
        // The playback binding is independent of recording and directory policy.
        const bool paused=flag(h,"pause");
        if ((!capturing || withdrawn) && !wire.rules->needsLockDecision()) { setSurface(paused); return; }
        const auto unknown=[&]{
            if (wire.rules->hasDirectories()) {
                blocked=true;
                if (!lockSent) { emit(wire,"InstanceStarted",now(),utc(),false,true); lockSent=true; }
            }
            setSurface(paused);
        };
        const auto path=property(h,"path");
        // stdin has no history path. A block-only directory rule is already
        // satisfied by not recording it. An unresolved lock rule
        // keeps the same fail-closed behavior as other unknown sources.
        if(path=="-" || path=="fd://0"){
            blocked=true;
            if(wire.rules->needsLockDecision())unknown();
            else setSurface(paused);
            return;
        }
        if (path.empty() || path.find("://")!=std::string::npos) { unknown();return; }
        auto file=fs::path(wide(path));
        if (file.empty()) { unknown();return; }
        if (file.is_relative()) file=fs::path(wide(property(h,"working-directory")))/file;
        file=file.lexically_normal();
        if (!file.is_absolute() || file.native().starts_with(L"\\\\") ||
            file.native().find(L':',2)!=std::wstring::npos) { unknown();return; }
        auto candidate=utf8(file.native());
        auto decision=wire.rules->decide(candidate);
        decided=true;
        blocked|=decision.block;
        setSurface(paused);
        const bool notify=decision.lock && !lockSent;
        lockSent|=notify;
        if (!capturing || blocked || withdrawn) {
            if (notify) emit(wire,"InstanceStarted",now(),utc(),false,true);
            return;
        }
        const auto at=now();
        const auto duration=number(h,"duration",-1);
        wire.durationKnown=duration>0;
        wire.duration=ms(duration);
        // file-loaded starts dwell, playback-restart supplies the first
        // playable clock anchor. GPU startup can take hundreds of ms.
        wire.positionKnown=false;
        wire.path=std::move(candidate);
        if (openId.empty()) openId=guid();
        wire.epoch=openId;
        push(sampler.open(at,ms(number(h,"time-pos",0)),number(h,"speed",1),paused),notify);
        next=at+100;
    }
    void restarted() {
        anchored=loaded;
        if(wire.epoch.empty())seeking=false;
        if (wire.epoch.empty() || wire.positionKnown) { next=0; return; }
        const auto at=now();
        auto anchor=sampler.open(at,ms(number(h,"time-pos",0)),number(h,"speed",1),flag(h,"pause"));
        anchor.kind="Snapshot";
        wire.positionKnown=true;
        seeking=false;
        snapshots=SnapshotGate{}; // Never merge the first playable clock anchor.
        push(anchor);
        next=at+100;
    }
    void sample(long long at) {
        next=at+100;
        if (!loaded || (!surface && wire.epoch.empty())) return;
        const auto paused=flag(h,"pause");
        setSurface(paused);
        if (wire.epoch.empty() || !wire.positionKnown) return;
        const auto pos=number(h,"time-pos",-1);
        if (pos<0 || flag(h,"seeking")) return;
        const auto rate=number(h,"speed",1);
        if (auto s=sampler.tick(at,ms(pos),rate,paused,flag(h,"paused-for-cache"),seeking)) push(*s);
        seeking=false;
    }
    void sampleStudio(){
        if(!loaded || studioWaiting || !surface || !surface->matches(generation))return;
        const auto epoch=studio.time.segment(surface,generation);
        const auto tick=GetTickCount64();
        auto pos=number(h,"time-pos",-1);
        auto rate=number(h,"speed",-1);
        int jumping=0,buffering=0;
        if(pos<0 || rate<=0 || mpv_get_property(h,"seeking",MPV_FORMAT_FLAG,&jumping)<0 ||
           mpv_get_property(h,"paused-for-cache",MPV_FORMAT_FLAG,&buffering)<0 || jumping || buffering)return;
        studio.time.sample(surface,generation,epoch,ms(pos),tick,rate);
    }
    void temporary(){
        if(wire.rules->protectedInstall() && (wire.connection.load()&1))
            wire.activity.report(wire.instance,!loaded ? Activity::Idle :
                blocked || withdrawn || !capturing ? Activity::NotRecording : Activity::Open);
        const bool permitted=loaded && anchored && !blocked && !signalFailed &&
            !wire.stop && !wire.suppressed && wire.rules->permitsTiming(withdrawn) &&
            (!wire.rules->hasDirectories() || decided);
        if(!permitted){timing.reset();return;}
        timing.poll(wide(wire.instance),wire.connection.load(),[&]{
            // Do not infer playback from position, rate or the Studio surface.
            // An unsupported flag makes the remainder of this open ineligible.
            int paused=0,buffering=0,jumping=0,idle=0,ended=0;
            if(mpv_get_property(h,"pause",MPV_FORMAT_FLAG,&paused)<0 ||
               mpv_get_property(h,"paused-for-cache",MPV_FORMAT_FLAG,&buffering)<0 ||
               mpv_get_property(h,"seeking",MPV_FORMAT_FLAG,&jumping)<0 ||
               mpv_get_property(h,"core-idle",MPV_FORMAT_FLAG,&idle)<0 ||
               mpv_get_property(h,"eof-reached",MPV_FORMAT_FLAG,&ended)<0 || ended){
                signalFailed=true;
                return TemporaryTiming::Unavailable;
            }
            if(buffering || jumping || seeking)return TemporaryTiming::Waiting;
            if(paused)return TemporaryTiming::Paused;
            return idle ? TemporaryTiming::Waiting : TemporaryTiming::Playing;
        });
    }
public:
    Playback(mpv_handle* handle,Transport& sender,Surface* view,const fs::path& root)
        :h(handle),wire(sender),surface(view),prerender(handle,root){wire.policyFile=root/L"Data/capture-policy.json";}
    void run() {
        Studio::Binding binding(studio,h,surface);
        if (surface) {
            mpv_observe_property(h,2,"current-vo",MPV_FORMAT_NONE);
            mpv_observe_property(h,3,"current-tracks/video/id",MPV_FORMAT_NONE);
            mpv_observe_property(h,4,"container-fps",MPV_FORMAT_NONE);
            mpv_observe_property(h,5,"vf",MPV_FORMAT_NONE);
            mpv_observe_property(h,5,"cscale",MPV_FORMAT_NONE);
        }
        mpv_observe_property(h,4,"speed",MPV_FORMAT_NONE);
        for (auto key:{"pause","paused-for-cache"})
            mpv_observe_property(h,1,key,MPV_FORMAT_NONE);
        checkPolicy(now());
        emit(wire,"InstanceStarted",now(),utc());
        ClientWait wait(h);
        for (;;) {
            auto event=wait.next(capturing?wire.conceal:nullptr,surface?25:50);
            // Never resume an old epoch on the incoming file's path.
            if (event->event_id==MPV_EVENT_START_FILE || event->event_id==MPV_EVENT_END_FILE ||
                event->event_id==MPV_EVENT_FILE_LOADED || event->event_id==MPV_EVENT_SHUTDOWN ||
                event->event_id==MPV_EVENT_QUEUE_OVERFLOW) {
                studio.time.setFps(0,0);
                studio.time.change();
                studioWaiting=true;
                loaded=false;
                setSurface(false);
                nextPolicy=0;
            }
            if(event->event_id==MPV_EVENT_SEEK){
                studioWaiting=true;
                studio.time.change();
            }else if(event->event_id==MPV_EVENT_PLAYBACK_RESTART){
                studioWaiting=false;
                studio.time.change();
            }else if(event->event_id==MPV_EVENT_VIDEO_RECONFIG ||
                     (event->event_id==MPV_EVENT_PROPERTY_CHANGE && event->reply_userdata==3)){
                studio.time.change();
            }
            checkPolicy(now());
            if (surface && (event->event_id==MPV_EVENT_VIDEO_RECONFIG ||
                    event->event_id==MPV_EVENT_PLAYBACK_RESTART ||
                    (event->event_id==MPV_EVENT_PROPERTY_CHANGE && event->reply_userdata==2))) {
                // During window creation current-vo is temporarily unavailable.
                // Keep the startup decision until mpv reports a real output.
                const auto output=property(h,"current-vo");
                if (!output.empty()) InterlockedExchange(&surface->rendererReady,
                    output=="gpu-next" && studioOptions(h));
            }
            switch(event->event_id) {
                case MPV_EVENT_SHUTDOWN: close(); return;
                case MPV_EVENT_START_FILE:
                case MPV_EVENT_QUEUE_OVERFLOW: close(); break;
                case MPV_EVENT_FILE_LOADED: open(); break;
                case MPV_EVENT_END_FILE: close(event->data &&
                    static_cast<mpv_event_end_file*>(event->data)->reason==MPV_END_FILE_REASON_EOF); break;
                case MPV_EVENT_SEEK: seeking=true; break;
                case MPV_EVENT_PLAYBACK_RESTART: restarted(); break;
                case MPV_EVENT_PROPERTY_CHANGE: next=0; break;
                default: break;
            }
            if(surface && loaded && (event->event_id==MPV_EVENT_FILE_LOADED ||
               event->event_id==MPV_EVENT_VIDEO_RECONFIG || event->event_id==MPV_EVENT_PLAYBACK_RESTART ||
               (event->event_id==MPV_EVENT_PROPERTY_CHANGE &&
                (event->reply_userdata==3 || event->reply_userdata==4)))){
                studio.time.setFps(number(h,"container-fps",0),number(h,"speed",0));
            }
            auto at=now();
            if (at>=next) sample(at);
            // Let mpv start and seek on its own clock. No pause, audio
            // offset or transport commands are required to build a reserve.
            if(surface && anchored && !studioWaiting)
                prerender.update(surface->matches(generation),event->event_id==MPV_EVENT_VIDEO_RECONFIG ||
                    event->event_id==MPV_EVENT_PLAYBACK_RESTART ||
                    (event->event_id==MPV_EVENT_PROPERTY_CHANGE && event->reply_userdata==5));
            sampleStudio();
            temporary();
            if (surface && InterlockedExchange(&surface->redraw,0) && surface->current<0) {
                // A transparent OSD change requests a new Present without
                // seeking, unpausing, or replacing another script's overlay.
                refresh=!refresh;
                const char* args[]={"osd-overlay","0","ass-events",
                    refresh?"{\\alpha&HFF&}1":"{\\alpha&HFF&}2",nullptr};
                mpv_command(h,args);
            }
        }
    }
};
}

extern "C" __declspec(dllexport) double PotTrace_MotionFpsV1(LONG token) noexcept {
    return studio.fps(token);
}
extern "C" __declspec(dllexport) const pottrace::motion::Source* PotTrace_MotionSourceV2() noexcept {
    using namespace pottrace::motion;
    static const Source api{
        sizeof(Source),
        [](LONG token) noexcept {return studio.segment(token);},
        [](LONG token,Clock* out) noexcept {return studio.clock(token,out);},
        // Retain the V2 ABI for old add-ons. A file reader is no longer available.
        [](LONG,uint64_t,uint64_t,Valid,void*) noexcept {return INVALID_HANDLE_VALUE;}
    };
    return &api;
}

extern "C" __declspec(dllexport) int mpv_open_cplugin(mpv_handle *h) try {
    if (!mpv_wait_event || !mpv_get_property || !mpv_get_property_string || !mpv_free ||
        !mpv_observe_property || !mpv_command) return -1;
    wchar_t buf[32768]{};
    const auto n=GetModuleFileNameW(nullptr,buf,ARRAYSIZE(buf));
    if (!n || n>=ARRAYSIZE(buf) || _wcsicmp(fs::path(buf).filename().c_str(),L"mpv.exe")) return -1;
    const auto root=fs::path(buf).parent_path();
    // The package self-test uses the real transport and a fresh, private pipe.
    // Never touch the running player channel, models, panel or history in this mode.
    wchar_t probe[33]{};
    if (GetEnvironmentVariableW(L"POTTRACE_MPV_PROBE",probe,ARRAYSIZE(probe))==32 &&
        std::wstring_view(probe).find_first_not_of(L"0123456789abcdef")==std::wstring_view::npos) {
        Transport check;
        check.channel=std::wstring(L"check-")+probe;
        check.graphMode=true;
        check.pollMs=10;
        emit(check,"InstanceStarted",now(),utc());
        std::thread sender([&]{try {transport(&check);} catch (...) {check.stop=true;}});
        bool acknowledged=false;
        const auto deadline=now()+4500;
        while (!check.stop && now()<deadline) {
            {std::lock_guard guard(check.outGate); acknowledged=check.outgoing.empty();}
            if (acknowledged) break;
            Sleep(10);
        }
        check.stop=true;
        sender.join();
        const char* quit[]={"quit",acknowledged?"0":"21",nullptr};
        return mpv_command(h,quit);
    }
    const auto app=root/L"app";
    std::string id;
    std::ifstream(app/L"mpv.id")>>id;
    if (id.size()!=32 || id.find_first_not_of("0123456789abcdef")!=id.npos ||
        !fs::is_regular_file(app/L"PotTrace.exe")) return -1;
    Transport wire;
    wire.channel=L"mpv-"+wide(id);
    wire.exe=(app/L"PotTrace.exe").wstring();
    wire.graphMode=true;
    wire.pollMs=35;
    wire.positionKnown=wire.durationKnown=false;
    SurfaceLink link(true);
    Surface* surface=nullptr;
    if (link.view && fs::is_regular_file(root/L"PotTraceFace.addon64") &&
        fs::is_regular_file(root/L"ReShade.ini") && fs::is_regular_file(app/L"PotTrace.BeautyPreview.exe")) {
        // Keep the guidance listener available even with a different --vo.
        if (studioOptions(h) && LoadLibraryExW((app/L"ReShade64.dll").c_str(),nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            surface=link.view;
            InterlockedExchange(&surface->rendererReady,1);
        }
        startPanel(root);
    }
    std::thread sender([&]{ try { transport(&wire); } catch (...) { wire.stop=true; } });
    int result=0;
    try { Playback(h,wire,surface,root).run(); } catch (...) { result=-1; }
    // Wait briefly for the final acknowledgement only on shutdown.
    const auto deadline=now()+400;
    while (!wire.stop && !wire.suppressed && now()<deadline) {
        {std::lock_guard guard(wire.outGate); if (wire.outgoing.empty()) break;}
        Sleep(5);
    }
    wire.stop=true;
    sender.join();
    return result;
} catch (...) { return -1; }
