#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>

namespace privacy_fixture {
namespace fs = std::filesystem;
struct Fixture {
    fs::path root=fs::current_path()/(L"privacy-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    fs::path policy=root/"Data/capture-policy.json";
    fs::path rules=root/"Data/privacy.capture";
    fs::path hidden=root/L"测试-private";
    fs::path blocked=hidden/"sub/hidden-token.mp4";
    fs::path ordinary=root/L"测试-private2"/"ordinary.mp4";
    fs::path allowed=hidden/"except/allowed.mp4";
    Fixture(){
        if(!fs::create_directory(root)) throw std::runtime_error("test folder collision");
        for(const auto& f:{blocked,ordinary,allowed}){
            fs::create_directories(f.parent_path());
            std::ofstream(f).put('x');
        }
        fs::create_directory(root/"Data");
        std::ofstream(root/"Data/privacy.enabled").put('x');
        update(1);
    }
    ~Fixture(){std::error_code ec;fs::remove_all(root,ec);}
    void update(int revision,bool paused=false){
        std::ofstream(policy)<<"{\"Enabled\":true,\"RecordingPaused\":"<<(paused?"true":"false")
                            <<",\"Revision\":"<<revision<<"}";
    }
    void protect(uint64_t revision,const std::vector<std::pair<int,fs::path>>& entries){
        std::vector<BYTE> bytes(48+33*entries.size(),0);
        std::memcpy(bytes.data(),"PTC1",4);
        std::memcpy(bytes.data()+4,&revision,8);
        std::fill_n(bytes.data()+12,32,BYTE(0x67));
        auto count=static_cast<uint32_t>(entries.size());
        std::memcpy(bytes.data()+44,&count,4);
        size_t at=48;
        for(auto& [flags,folder]:entries){
            bytes[at++]=static_cast<BYTE>(flags);
            if(!folder.empty()){
                auto upper=folder.native();
                CharUpperBuffW(upper.data(),static_cast<DWORD>(upper.size()));
                auto normalized=fs::path(upper).make_preferred().u8string();
                if(BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE,bytes.data()+12,32,
                   reinterpret_cast<PUCHAR>(normalized.data()),static_cast<ULONG>(normalized.size()),bytes.data()+at,32)<0)
                    throw std::runtime_error("fixture HMAC failed");
            }
            at+=32;
        }
        DATA_BLOB input{static_cast<DWORD>(bytes.size()),bytes.data()},output{};
        if(!CryptProtectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output))
            throw std::runtime_error("fixture protection failed");
        std::ofstream(rules,std::ios::binary).write(reinterpret_cast<char*>(output.pbData),output.cbData);
        LocalFree(output.pbData);
    }
};
}
