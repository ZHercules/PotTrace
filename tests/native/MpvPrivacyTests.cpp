#include "../../native/PotTrace.Mpv/Plugin.cpp"
#include "PrivacyFixture.h"
#include "MotionSourceFixture.h"
#include <iostream>
#include <functional>

// Drive the real mpv event loop with an in-memory player and isolated files.
struct mpv_handle {
    void (*wake)(void*)=nullptr;
    void* context=nullptr;
    double timeout=0;
    std::string path;
    mpv_event event{};
    unsigned step=0,pathQueries=0,clockQueries=0;
    unsigned stateQueries=0;
    double sourceFps=59.94,speed=1.5;
    unsigned fpsQueries=0;
    bool paused=false,buffering=false,unreliable=false;
    std::function<mpv_event_id()> next;
};
void require(bool ok,const char* failure){if(!ok)throw std::runtime_error(failure);}
int main() try {
    mpv_observe_property=[](mpv_handle*,uint64_t,const char*,mpv_format){return 0;};
    mpv_get_property_string=[](mpv_handle* h,const char* name)->char*{
        auto key=std::string_view(name);
        if(key=="current-tracks/video/id")return _strdup("1");
        if(key=="path"){++h->pathQueries;return _strdup(h->path.c_str());}
        return nullptr;
    };
    mpv_get_property=[](mpv_handle* h,const char* name,mpv_format format,void* data){
        if(format==MPV_FORMAT_DOUBLE){
            const std::string_view key(name);
            if(key=="container-fps"){++h->fpsQueries;*static_cast<double*>(data)=h->sourceFps;}
            else if(key=="speed")*static_cast<double*>(data)=h->speed;
            else {++h->clockQueries;*static_cast<double*>(data)=73.445;}
        }
        else if(format==MPV_FORMAT_FLAG){
            const std::string_view key(name);
            if(key=="paused-for-cache"){
                ++h->stateQueries;
                if(h->unreliable)return -1;
            }
            *static_cast<int*>(data)=(key=="pause" && h->paused) || (key=="paused-for-cache" && h->buffering);
        }
        return 0;
    };
    mpv_free=[](void* data){std::free(data);};
    mpv_wait_event=[](mpv_handle* h,double timeout){
        h->timeout=timeout;
        h->event.event_id=h->next();
        return &h->event;
    };
    privacy_fixture::Fixture f;
    f.protect(1,{{11,f.hidden}});
    Transport wire;
    wire.connection=1;
    auto activity=[&]{
        auto key=wide("Local\\PotTrace.Status."+wire.instance);
        auto mapping=OpenFileMappingW(FILE_MAP_READ,FALSE,key.c_str());
        require(mapping!=nullptr,"anonymous activity not available");
        auto value=static_cast<const LONG64*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,8));
        CloseHandle(mapping);
        require(value!=nullptr,"invalid anonymous activity");
        auto state=*value;
        UnmapViewOfFile(value);
        require(GetTickCount64()-static_cast<ULONGLONG>(state>>2)<=2000,"expired activity");
        return state&3;
    };
    Surface view{};
    mpv_handle h;
    std::string recording;
    h.next=[&]{
        switch(++h.step){
        case 1: h.path=utf8(f.blocked.native());return MPV_EVENT_FILE_LOADED;
        case 2:
            require(activity()==2,"blocked file reported as idle or recording");
            require(wire.path.empty() && h.clockQueries==0,"queried a blocked movie's playback clock");
            require(view.current>0,"blocking history also disabled Studio");
            require(wire.outgoing.size()==2 && wire.outgoing.back().json.find("\"privacyLock\":true")!=std::string::npos,
                    "missing anonymous lock notification");
            for(auto& event:wire.outgoing)
                require(event.json.find("hidden-token")==std::string::npos && event.json.find("\"positionMs\":null")!=std::string::npos &&
                        event.json.find("observedAtUtc")==std::string::npos && event.json.find("monotonicMs")==std::string::npos,
                        "control event exposed private media");
            return MPV_EVENT_PLAYBACK_RESTART;
        case 3:
            require(wire.outgoing.size()==2,"duplicate directory lock");
            h.path=utf8(f.ordinary.native());return MPV_EVENT_FILE_LOADED;
        case 4:
            require(activity()==3,"ordinary file did not clear blocked activity");
            require(wire.path==h.path && h.clockQueries>0,"ordinary video not captured");
            recording=wire.epoch;
            f.protect(2,{{32,{}}});f.update(2,true);Sleep(60);return MPV_EVENT_NONE;
        case 5:
            require(view.current>0 && wire.outgoing.empty() && wire.path.empty(),"legacy pause interfered with Studio or retained history");
            f.protect(3,{});f.update(3);Sleep(60);return MPV_EVENT_NONE;
        case 6:
            require(!recording.empty() && recording==wire.epoch,"policy change invented a new open");
            f.protect(4,{{160,{}},{67,f.hidden}});f.update(4,true);Sleep(60);return MPV_EVENT_NONE;
        case 7:
            h.path=utf8(f.blocked.native());h.pathQueries=h.clockQueries=0;
            return MPV_EVENT_FILE_LOADED;
        case 8:
            require(h.pathQueries==0 && h.clockQueries==0 && view.current>0,"manual stop still sampled media");
            f.protect(5,{});f.update(5);Sleep(60);return MPV_EVENT_NONE;
        default:
            require(!wire.epoch.empty() && wire.epoch!=recording && view.current>0,"new open did not reset epoch");
            for(auto& event:wire.outgoing)
                require(event.json.find("\"captureRevision\":5")!=std::string::npos,"stale batch survived resume");
            return MPV_EVENT_SHUTDOWN;
        }
    };
    Playback(&h,wire,&view,f.root).run();
    require(view.current==0,"studio still bound after shutdown");

    // A foreground shortcut must break an idle event wait before the next
    // file poll. No update on disk is needed to stop the current revision.
    Transport immediate;
    immediate.graphMode=true;
    immediate.connection=1;
    h={};
    h.path=utf8(f.ordinary.native());
    mpv_set_wakeup_callback=[](mpv_handle* client,void (*notify)(void*),void* arg){
        client->wake=notify;client->context=arg;
    };
    h.next=[&]{
        switch(++h.step){
        case 1:return MPV_EVENT_FILE_LOADED;
        case 2:{
            require(!immediate.path.empty(),"test movie not captured");
            auto name=wide("Local\\PotTrace.Conceal."+immediate.instance+".5");
            auto signal=OpenEventW(EVENT_MODIFY_STATE,FALSE,name.c_str());
            require(signal!=nullptr,"mpv did not bind the revision stop event");
            SetEvent(signal);
            CloseHandle(signal);
            require(h.wake && h.timeout==0,"mpv client still sleeps in the event queue");
            return MPV_EVENT_NONE;
        }
        case 3:
            require(immediate.path.empty() && !immediate.rules->capture(),"stop still sampling");
            f.protect(6,{});f.update(6);Sleep(60);return MPV_EVENT_NONE;
        default:
            require(!immediate.path.empty() && immediate.rules->capture(),"authorized resume failed");
            return MPV_EVENT_SHUTDOWN;
        }
    };
    Playback(&h,immediate,nullptr,f.root).run();
    require(!h.wake && !h.context,"wakeup callback survived shutdown");
    mpv_set_wakeup_callback=nullptr;

    // Exercise the real memory-only subscription without Studio or a host.
    f.protect(6,{{129,{}}});f.update(6,true);
    Transport preview;
    preview.connection=1;
    auto name=wide("Local\\PotTrace.Timing."+preview.instance);
    auto offer=[&]()->LONG64{
        auto file=OpenFileMappingW(FILE_MAP_READ,FALSE,name.c_str());
        if(!file)return 0;
        auto view=static_cast<const LONG64*>(MapViewOfFile(file,FILE_MAP_READ,0,0,8));
        CloseHandle(file);
        require(view!=nullptr,"invalid offer");
        auto key=*view;
        UnmapViewOfFile(view);
        return key;
    };
    HANDLE request=nullptr;LONG64* words=nullptr;
    auto start=[&]{
        auto key=offer();
        require(key!=0,"timing unavailable");
        auto full=name+L"."+std::to_wstring(key);
        request=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,16,full.c_str());
        require(request && GetLastError()!=ERROR_ALREADY_EXISTS,"subscription already present");
        words=static_cast<LONG64*>(MapViewOfFile(request,FILE_MAP_WRITE,0,0,16));
        require(words&&words[1]==0,"pre-cached timing");
        words[0]=1;
    };
    auto stop=[&]{
        words[0]=0;
        UnmapViewOfFile(words);
        CloseHandle(request);
    };
    h={};h.path=utf8(f.ordinary.native());
    h.next=[&]{
        switch(++h.step){
        case 1: return MPV_EVENT_FILE_LOADED;
        case 2:
            require(!offer(),"timing offered on an unconfirmed open");
            return MPV_EVENT_PLAYBACK_RESTART;
        case 3:
            require(!h.stateQueries && !h.pathQueries && !h.clockQueries,"manual stop pre-sampled state or identity");
            start();break;
        case 4:
            require((words[1]&3)==TemporaryTiming::Playing,"missing confirmed play");
            h.paused=true;break;
        case 5:
            require((words[1]&3)==TemporaryTiming::Paused,"missing pause");
            h.buffering=true;break;
        case 6:
            require((words[1]&3)==TemporaryTiming::Waiting,"counted buffering");
            require(!h.pathQueries && !h.clockQueries && preview.outgoing.size()==1,"anonymous timing reached history");
            stop();break;
        case 7:
            require(h.stateQueries==3,"sampled after unsubscribe");
            start();return MPV_EVENT_START_FILE;
        case 8:
            require(!offer() && !words[1],"file change retained a previous subscription");
            stop();
            f.protect(7,{{129,{}},{67,f.hidden}});f.update(7,true);
            return MPV_EVENT_FILE_LOADED;
        case 9:return MPV_EVENT_PLAYBACK_RESTART;
        case 10:
            require(!offer()&&!h.pathQueries,"excluded directory not ruled out without a new path query");
            f.protect(8,{{128,{}}});f.update(8,true);break;
        case 11:
            require(!offer(),"guest pause allowed timing");
            f.protect(9,{});f.update(9);break;
        case 12:
            require(!preview.path.empty() && preview.stopSignal,"recording did not resume");
            require(SetEvent(preview.stopSignal.get())!=0,"owner stop failed");
            h.pathQueries=h.clockQueries=0;
            h.buffering=false;break;
        case 13:
            require(preview.path.empty() && !h.pathQueries && !h.clockQueries && preview.outgoing.empty(),
                    "per-open withdrawal continued sampling media");
            start();break;
        case 14:
            require((words[1]&3)==TemporaryTiming::Paused,"per-open stop lacked anonymous timing");
            preview.connection=2;break;
        case 15:
            require(!offer(),"timing survived disconnect");
            stop();preview.connection=3;break;
        case 16:
            start();h.unreliable=true;break;
        default:
            require(!offer() && !words[1],"missing state treated as playing");
            stop();return MPV_EVENT_SHUTDOWN;
        }
        Sleep(125);return MPV_EVENT_NONE;
    };
    Playback(&h,preview,nullptr,f.root).run();
    // Drive a bound Studio movie while recording is off. Policy changes
    // must not invent a seek or resume reading the history clock.
    f.protect(10,{{128,{}}});f.update(10,true);
    Transport motion;
    Surface screen{};screen.rendererReady=1;
    h={};h.path=utf8(f.ordinary.native());
    auto& api=motion_fixture::api();
    motion_fixture::Clock stamp{};
    uint64_t epoch=0;
    LONG token=0;
    h.next=[&]{
        switch(++h.step){
        case 1:return MPV_EVENT_FILE_LOADED;
        case 2:
            token=screen.current;
            require(token>0&&!api.segment(token)&&!h.pathQueries&&!h.clockQueries,"queried an unbound movie");
            require(!motion_fixture::fps(token),"unbound mpv frame rate visible");
            screen.bound=token;
            require(std::abs(motion_fixture::fps(token)-89.91)<1e-9,"missing rate at file load before restart");
            return MPV_EVENT_PLAYBACK_RESTART;
        case 3:
            epoch=api.segment(token);
            require(epoch && api.clock(token,&stamp) && stamp.segment==epoch && stamp.positionMs==73445 &&
                    stamp.rate==1.5 && !stamp.paused,"Studio clock unavailable with history stopped");
            require(api.acquire(token,epoch,0,motion_fixture::allowed,nullptr)==INVALID_HANDLE_VALUE && !h.pathQueries,
                    "an unapproved attempt queried the source");
            require(api.acquire(token,epoch,1,motion_fixture::allowed,nullptr)==INVALID_HANDLE_VALUE,
                    "path-only movie received read access");
            f.protect(11,{{129,{}}});f.update(11,true);Sleep(65);
            return MPV_EVENT_NONE;
        case 4:
            require(api.segment(token)==epoch,"statistics policy reset the Studio segment");
            require(motion.path.empty()&&motion.epoch.empty(),"Studio forced an open in history");
            for(auto& packet:motion.outgoing)
                require(packet.json.find("\"positionMs\":73445")==packet.json.npos &&
                        packet.json.find(h.path)==packet.json.npos,"Studio disclosed the clock or file to history");
            return MPV_EVENT_SEEK;
        case 5:
            require(api.segment(token)!=epoch&&!api.clock(token,&stamp),"seek retained the previous timeline");
            return MPV_EVENT_PLAYBACK_RESTART;
        case 6:
            require(api.clock(token,&stamp)&&stamp.segment!=epoch,"playback restart reused the old timeline");
            epoch=stamp.segment;
            h.event.reply_userdata=3;
            return MPV_EVENT_PROPERTY_CHANGE;
        case 7:
            require(api.segment(token)!=epoch,"video track change retained the previous segment");
            h.sourceFps=120;
            return MPV_EVENT_VIDEO_RECONFIG;
        case 8:
            require(motion_fixture::fps(token)==180,"video reconfiguration lost high source frame rate");
            h.speed=0.5;h.event.reply_userdata=4;
            return MPV_EVENT_PROPERTY_CHANGE;
        case 9:{
            auto count=h.fpsQueries;
            for(int i=0;i<200;++i)require(motion_fixture::fps(token)==60,"speed change lost");
            require(h.fpsQueries==count&&!motion_fixture::fps(token+1),"frame-rate query polled player or crossed films");
            h.sourceFps=0;
            return MPV_EVENT_VIDEO_RECONFIG;
        }
        case 10:
            require(!motion_fixture::fps(token),"missing source rate reused previous reconfiguration");
            return MPV_EVENT_END_FILE;
        default:
            require(!api.segment(token)&&!api.clock(token,&stamp)&&!motion_fixture::fps(token),"ended movie still published a time");
            return MPV_EVENT_SHUTDOWN;
        }
    };
    Playback(&h,motion,&screen,f.root).run();
    // Redirected input has no recordable name, even when "-" happens to
    // exist in the working directory. A block-only rule must not evict the
    // Studio binding on resume. Keep the conservative unknown-source lock.
    for(auto input:{"-","fd://0"}){
        Transport redirected;
        f.protect(12,{{129,{}},{67,f.hidden}});f.update(12,true);
        h={};h.path=input;
        h.next=[&]{
            switch(++h.step){
            case 1:return MPV_EVENT_FILE_LOADED;
            case 2:
                token=screen.current;
                require(token>0,"paused history removed redirected Studio binding");
                screen.bound=token;
                return MPV_EVENT_PLAYBACK_RESTART;
            case 3:
                epoch=api.segment(token);
                f.protect(13,{{67,f.hidden}});f.update(13);Sleep(65);
                return MPV_EVENT_NONE;
            case 4:
                require(screen.current==token && epoch && api.segment(token)==epoch,
                        "block-only history rule disabled redirected Studio");
                require(redirected.path.empty()&&redirected.epoch.empty(),"redirected input entered history");
                f.protect(14,{{11,f.hidden}});f.update(14);Sleep(65);
                return MPV_EVENT_NONE;
            default:
                require(screen.current==token&&screen.bound==token&&!redirected.outgoing.empty()&&
                    redirected.outgoing.back().json.find("\"privacyLock\":true")!=std::string::npos,
                    "unknown directory bypassed lock safety");
                return MPV_EVENT_SHUTDOWN;
            }
        };
        Playback(&h,redirected,&screen,f.root).run();
        f.protect(15,{{5,f.hidden}});f.update(15);
        h={};h.path=input;
        h.next=[&]{
            if(++h.step==1)return MPV_EVENT_FILE_LOADED;
            require(screen.current>0 && redirected.path.empty(),"legacy directory flag disabled Studio or recorded stdin");
            return MPV_EVENT_SHUTDOWN;
        };
        Playback(&h,redirected,&screen,f.root).run();
    }
    return 0;
} catch(const std::exception& ex){std::cerr<<ex.what()<<'\n';return 1;}
