#pragma once
#include <client.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <string_view>

namespace pottrace::mpv {
// Studio's preference is independent of history and defaults to off. The
// panel atomically replaces this single byte, including during playback.
inline bool prerenderEnabled(const std::filesystem::path& path) {
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    BY_HANDLE_FILE_INFORMATION info{};
    DWORD bytes{};
    char value{};
    bool enabled=GetFileInformationByHandle(file,&info) &&
        !(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) &&
        !info.nFileSizeHigh && info.nFileSizeLow==1 &&
        ReadFile(file,&value,1,&bytes,nullptr) && bytes==1 && value=='1';
    CloseHandle(file);
    return enabled;
}

class StudioPrerender {
    using Path=std::filesystem::path;
    mpv_handle* player;
    Path directory,preference;
    ULONGLONG next{};
    bool loaded=false,attempted=false;
    bool ownsChroma=false;
    std::string active,script;
    static constexpr auto label="@pottrace_prerender";

    // mpv 0.42 loads VSScript by basename. Hold the private modules for the
    // process lifetime because VSScript owns a persistent Python interpreter.
    // Never change PATH, global DLL directories or the player's environment.
    bool runtime() {
        if(GetEnvironmentVariableW(L"VSSCRIPT_PATH",nullptr,0) || GetLastError()!=ERROR_ENVVAR_NOT_FOUND)
            return false;
        auto local=[](const Path& path,bool folder=false) {
            DWORD flags=GetFileAttributesW(path.c_str());
            return flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_REPARSE_POINT) &&
                   bool(flags&FILE_ATTRIBUTE_DIRECTORY)==folder;
        };
        if(!directory.is_absolute() || !local(directory.parent_path(),true) || !local(directory,true))
            return false;
        for(auto name:{L"StudioFrames.py",L"PotTrace.Render.dll",L"python312._pth",L"python312.zip",
                       L"portable.vs",L"vapoursynth.cp312-win_amd64.pyd",L"_ctypes.pyd",L"libffi-8.dll"})
            if(!local(directory/name))return false;
        if(loaded)return true;
        constexpr const wchar_t* modules[]={L"python312.dll",L"vapoursynth.dll",L"VSScript.dll"};
        for(auto name:modules)
            if(GetModuleHandleW(name) || !local(directory/name))return false;
        HMODULE handles[3]{};
        unsigned count=0;
        for(auto name:modules) {
            auto module=LoadLibraryExW((directory/name).c_str(),nullptr,
                                        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(module)handles[count++]=module;
            if(!module || GetModuleHandleW(name)!=module) {
                while(count)FreeLibrary(handles[--count]);
                return false;
            }
        }
        loaded=true;
        return true;
    }
    struct Property {
        mpv_node node{};
        Property(mpv_handle* h,const char* name) {
            if(mpv_get_property(h,name,MPV_FORMAT_NODE,&node)<0)node={};
        }
        Property(const Property&)=delete;
        ~Property(){if(node.format!=MPV_FORMAT_NONE)mpv_free_node_contents(&node);}
    };
    static mpv_node field(const mpv_node& map,std::string_view key) {
        if(map.format==MPV_FORMAT_NODE_MAP && map.u.list)
            for(int i=0;i<map.u.list->num;++i)
                if(key==map.u.list->keys[i])return map.u.list->values[i];
        return {};
    }
    static std::string_view text(const mpv_node& map,std::string_view key) {
        auto item=field(map,key);
        return item.format==MPV_FORMAT_STRING?item.u.string:"";
    }
    static int64_t integer(const mpv_node& map,std::string_view key) {
        auto item=field(map,key);
        return item.format==MPV_FORMAT_INT64?item.u.int64:-1;
    }
    bool is(const char* name,std::string_view expected) const {
        auto raw=mpv_get_property_string(player,name);
        if(!raw)return false;
        bool equal=expected==raw;
        mpv_free(raw);
        return equal;
    }
    // gpu-next's separate chroma pass prevents the add-on from matching
    // the source planes. Only borrow mpv's empty, inherited default. An
    // explicit bilinear choice already works and belongs to the user.
    bool defaultChroma() const {
        return mpv_set_property_string && is("option-info/cscale/set-from-commandline","no") &&
               is("option-info/cscale/set-locally","no") && is("option-info/cscale/default-value","") &&
               is("options/cscale","");
    }
    bool useChroma() {
        if(is("options/cscale","bilinear"))return true;
        if(!defaultChroma() || mpv_set_property_string(player,"options/cscale","bilinear")<0)return false;
        ownsChroma=true;
        return true;
    }
    void restoreChroma() {
        if(!ownsChroma)return;
        // A later file-local choice can mask our borrowed default. mpv
        // restores the masked value at EOF, so release it there instead.
        if(is("option-info/cscale/set-locally","yes"))return;
        // A live change takes precedence, including a change back to "".
        if(is("options/cscale","bilinear"))
            mpv_set_property_string(player,"options/cscale","");
        ownsChroma=false;
    }
    // Only use the output profile mpv has resolved for this decoder.
    // Its VS adapter leaves _Transfer and _Primaries off individual frames.
    std::string options() const {
        double fps{},speed{};
        if(mpv_get_property(player,"speed",MPV_FORMAT_DOUBLE,&speed)<0 || speed!=1 ||
           mpv_get_property(player,"container-fps",MPV_FORMAT_DOUBLE,&fps)<0 || !(fps>=15 && fps<=120) ||
           !is("hwdec-current","no") || !is("seekable","yes") || !is("demuxer-via-network","no"))return {};
        Property video(player,"video-params");
        auto& v=video.node;
        auto w=integer(v,"w"),h=integer(v,"h");
        auto matrix=text(v,"colormatrix"),range=text(v,"colorlevels");
        auto gamma=text(v,"gamma"),primaries=text(v,"primaries");
        if(text(v,"pixelformat")!="yuv420p" || w<160 || h<90 || w>1920 || h>1080 || ((w|h)&1) ||
           integer(v,"rotate")!=0 || text(v,"stereo-in")!="mono" ||
           (matrix!="bt.601" && matrix!="bt.709") || (range!="limited" && range!="full") ||
           (gamma!="bt.1886" && gamma!="srgb" && gamma!="gamma2.2" && gamma!="gamma2.8") ||
           (primaries!="bt.709" && primaries!="bt.601-525" && primaries!="bt.601-625"))return {};
        // Match StudioFrames.mpv_plan. The extra two slots protect the
        // current image and its handoff, even if the worker asks for more.
        int count=2+std::min({60,int(fps*.75),int(std::ceil(fps*.5))+int(fps*.15)+2});
        auto data="pottrace1-"+std::to_string(count)+(matrix=="bt.709"?"-1":"-6")+(range=="full"?"-1":"-0");
        return ":buffered-frames="+std::to_string(count)+":concurrent-frames=1:user-data="+data;
    }
    enum Chain { Empty, Ours, Altered, Foreign };
    Chain chain() const {
        Property filters(player,"vf");
        auto& list=filters.node;
        if(list.format!=MPV_FORMAT_NODE_ARRAY || !list.u.list)return Foreign;
        if(!list.u.list->num)return Empty;
        for(int i=0;i<list.u.list->num;++i) {
            auto& row=list.u.list->values[i];
            auto params=field(row,"params");
            if(!active.empty() && text(row,"name")=="vapoursynth" && text(row,"label")==label+1 &&
               text(params,"file")==script && text(params,"user-data")==std::string_view(active).substr(active.rfind('=')+1)) {
                auto enabled=field(row,"enabled");
                return list.u.list->num==1 && enabled.format==MPV_FORMAT_FLAG && enabled.u.flag?Ours:Altered;
            }
        }
        return Foreign;
    }
    void remove() {
        restoreChroma();
        if(active.empty())return;
        auto state=chain();
        if(state==Ours || state==Altered) {
            const char* args[]={"vf","remove",label,nullptr};
            mpv_command(player,args);
        }
        active.clear();
    }
public:
    StudioPrerender(mpv_handle* h,const Path& root):player(h),directory(root/L"app/prerender"),
        preference(root/L"Data/studio-prerender-v1.txt") {}
    ~StudioPrerender(){restoreChroma();}
    void end() {
        remove();
        next=0;
        attempted=false;
    }
    void update(bool ready,bool changed) {
        auto tick=GetTickCount64();
        if(!mpv_free_node_contents || (!changed && tick<next))return;
        next=tick+250;
        if(!ready || !prerenderEnabled(preference)) {
            remove();
            attempted=false;
            return;
        }
        if(active.empty() && attempted)return;
        auto state=chain();
        if(state==Foreign || state==Altered || (!active.empty() &&
           (state==Empty || !is("options/cscale","bilinear")))) {
            // A user or another script owns vf. Never replace their chain,
            // duplicate their filter or reinstall after explicit removal.
            remove();
            attempted=true;
            return;
        }
        auto params=options();
        if(params==active)return;
        remove();
        if(params.empty()){attempted=false;return;}
        attempted=true;
        if((!is("options/cscale","bilinear") && !defaultChroma()) || !runtime() || chain()!=Empty)return;
        auto bytes=(directory/L"StudioFrames.py").generic_u8string();
        script.assign(bytes.begin(),bytes.end());
        // mpv's fixed-length quoting counts UTF-8 bytes, including drive
        // colons, spaces and commas. Never parse this as a shell command.
        auto filter=std::string(label)+":vapoursynth=file=%"+std::to_string(script.size())+"%"+script+params;
        const char* args[]={"vf","add",filter.c_str(),nullptr};
        if(!useChroma())return;
        if(mpv_command(player,args)>=0)active=std::move(params);
        else restoreChroma();
    }
};
}
