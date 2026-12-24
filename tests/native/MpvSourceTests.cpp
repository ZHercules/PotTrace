#include "../../native/PotTrace.Mpv/Plugin.cpp"
#include "MotionSourceFixture.h"
#include <iostream>

// Exercise the real redirected Win32/CRT input and the retired reader ABI.
// Only libmpv's property boundary is substituted. The parent and child are
// both this test binary. No player, network service or installed data is used.
struct mpv_handle {
    std::string input="fd://0";
    int64_t length=0;
    bool external=false, twoVideos=false;
};
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
using Owned=std::unique_ptr<void,decltype(&CloseHandle)>;
constexpr DWORD shared=FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE;

void exercise(){
    HANDLE main=GetStdHandle(STD_INPUT_HANDLE);
    LARGE_INTEGER length{};
    require(GetFileSizeEx(main,&length)&&length.QuadPart>8,"missing inherited disk file");
    mpv_handle h;
    h.length=length.QuadPart;
    mpv_get_property_string=[](mpv_handle* player,const char* name)->char*{
        std::string_view key(name);
        if(key=="path"||key=="stream-path"||key=="stream-open-filename")return _strdup(player->input.c_str());
        if(key=="file-format")return _strdup("mov,mp4,m4a,3gp,3g2,mj2");
        if(key=="play-direction")return _strdup("forward");
        if(key=="current-tracks/video/codec")return _strdup("h264");
        if(key=="track-list/0/type")return _strdup("video");
        if(key=="track-list/1/type")return _strdup(player->twoVideos?"video":"audio");
        return nullptr;
    };
    mpv_get_property=[](mpv_handle* player,const char* name,mpv_format format,void* data){
        std::string_view key(name);
        if(format==MPV_FORMAT_INT64){
            auto& n=*static_cast<int64_t*>(data);
            if(key=="file-size"||key=="stream-end")n=player->length;
            else if(key=="track-list/count")n=2;
            else if(key=="track-list/0/id"||key=="current-tracks/video/id")n=9;
            else if(key=="track-list/0/ff-index"||key=="current-tracks/video/ff-index")n=0;
            else return -1;
            return 0;
        }
        if(format!=MPV_FORMAT_FLAG)return -1;
        *static_cast<int*>(data)=key=="seekable" || key=="track-list/0/selected" ||
            (key=="current-tracks/video/external" && player->external);
        return 0;
    };
    mpv_free=[](void* text){std::free(text);};
    Surface screen{};screen.current=screen.bound=7;screen.rendererReady=1;
    Studio::Binding player(studio,&h,&screen);
    studio.time.sample(&screen,7,1000);
    const auto& api=motion_fixture::api();
    auto epoch=api.segment(7);
    require(epoch!=0,"no playable segment");
    using motion_fixture::allowed;
    require(api.acquire(7,epoch,13,allowed,nullptr)==INVALID_HANDLE_VALUE,"unverified host build granted file access");
    require(api.acquire(7,epoch,0,allowed,nullptr)==INVALID_HANDLE_VALUE &&
            api.acquire(8,epoch,13,allowed,nullptr)==INVALID_HANDLE_VALUE &&
            api.acquire(7,epoch,13,nullptr,nullptr)==INVALID_HANDLE_VALUE,
        "missing grant or wrong film was accepted");
    LARGE_INTEGER pos{};
    require(SetFilePointerEx(main,{},&pos,FILE_CURRENT)&&pos.QuadPart==0,"main playback cursor moved");
    studio.time.change();
    require(api.acquire(7,epoch,13,allowed,nullptr)==INVALID_HANDLE_VALUE,"stale segment accepted");
}
void launch(const wchar_t* sample){
    struct Workspace {
        fs::path dir=fs::current_path()/(L"source-"+std::to_wstring(GetCurrentProcessId()));
        Workspace(){require(fs::create_directory(dir),"test folder collision");}
        ~Workspace(){std::error_code ec;fs::remove_all(dir,ec);}
    } temp;
    auto path=temp.dir/L"input.mp4";
    if(sample)fs::copy_file(sample,path);
    else std::ofstream(path,std::ios::binary)<<"synthetic file for a cursor test";
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    auto file=CreateFileW(path.c_str(),GENERIC_READ,shared,&sa,OPEN_EXISTING,0,nullptr);
    require(file!=INVALID_HANDLE_VALUE,"fixture cannot open its own input");
    Owned input(file,CloseHandle);
    STARTUPINFOW start{sizeof(start)};
    start.dwFlags=STARTF_USESTDHANDLES;
    start.hStdInput=file;
    start.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);
    start.hStdError=GetStdHandle(STD_ERROR_HANDLE);
    wchar_t exe[32768]{}, args[]=L"MpvSourceTests --child";
    PROCESS_INFORMATION child{};
    require(GetModuleFileNameW(nullptr,exe,ARRAYSIZE(exe)) &&
        CreateProcessW(exe,args,nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,temp.dir.c_str(),&start,&child),
        "failed to start redirected fixture");
    CloseHandle(child.hThread);
    Owned childProcess(child.hProcess,CloseHandle);
    DWORD exitCode=1;
    require(WaitForSingleObject(child.hProcess,10000)==WAIT_OBJECT_0 && GetExitCodeProcess(child.hProcess,&exitCode)
        && !exitCode,"redirected input test failed");
}
}
int wmain(int argc,wchar_t** argv) try {
    if(argc==2 && !wcscmp(argv[1],L"--child"))exercise();
    else launch(argc==2?argv[1]:nullptr);
    return 0;
} catch(const std::exception& ex){std::cerr<<ex.what()<<'\n';return 1;}
