#include "../../native/PotTrace.Mpv/Plugin.cpp"
#include "PrivacyFixture.h"
#include <iostream>
#include <functional>

// Drive the real mpv event loop with an in-memory player and isolated files.
struct mpv_handle {
    std::string path;
    mpv_event event{};
    unsigned step=0,pathQueries=0,clockQueries=0;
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
    mpv_get_property=[](mpv_handle* h,const char*,mpv_format format,void* data){
        if(format==MPV_FORMAT_DOUBLE){++h->clockQueries;*static_cast<double*>(data)=73.445;}
        else if(format==MPV_FORMAT_FLAG)*static_cast<int*>(data)=0;
        return 0;
    };
    mpv_free=[](void* data){std::free(data);};
    mpv_wait_event=[](mpv_handle* h,double){
        h->event.event_id=h->next();
        return &h->event;
    };
    privacy_fixture::Fixture f;
    f.protect(1,{{11,f.hidden}});
    Transport wire;
    Surface view{};
    mpv_handle h;
    std::string recording;
    h.next=[&]{
        switch(++h.step){
        case 1: h.path=utf8(f.blocked.native());return MPV_EVENT_FILE_LOADED;
        case 2:
            require(wire.path.empty() && h.clockQueries==0,"queried a blocked movie's playback clock");
            require(view.current>0,"blocking history also disabled Studio");
            require(wire.outgoing.size()==2 && wire.outgoing.back().json.find("\"privacyLock\":true")!=std::string::npos,
                    "missing anonymous lock notification");
            for(auto& event:wire.outgoing)
                require(event.json.find("hidden-token")==std::string::npos && event.json.find("\"positionMs\":null")!=std::string::npos,
                        "control event exposed private media");
            return MPV_EVENT_PLAYBACK_RESTART;
        case 3:
            require(wire.outgoing.size()==2,"duplicate directory lock");
            h.path=utf8(f.ordinary.native());return MPV_EVENT_FILE_LOADED;
        case 4:
            require(wire.path==h.path && h.clockQueries>0,"ordinary video not captured");
            recording=wire.epoch;
            f.protect(2,{{32,{}}});f.update(2,true);Sleep(60);return MPV_EVENT_NONE;
        case 5:
            require(view.current==0 && wire.outgoing.empty() && wire.path.empty(),"forced original retained old playback");
            f.protect(3,{});f.update(3);Sleep(60);return MPV_EVENT_NONE;
        case 6:
            require(!recording.empty() && recording==wire.epoch,"policy change invented a new open");
            f.protect(4,{{160,{}},{67,f.hidden}});f.update(4,true);Sleep(60);return MPV_EVENT_NONE;
        case 7:
            h.path=utf8(f.blocked.native());h.pathQueries=h.clockQueries=0;
            return MPV_EVENT_FILE_LOADED;
        case 8:
            require(h.pathQueries==0 && h.clockQueries==0 && view.current==0,"manual stop still sampled media");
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
    return 0;
} catch(const std::exception& ex){std::cerr<<ex.what()<<'\n';return 1;}
