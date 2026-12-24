#pragma once
#include <windows.h>
#include <bcrypt.h>
#include "MotionSource.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace pottrace::mpv {
// The audited Windows build imports _get_osfhandle from the UCRT. A plugin
// compiled with /MT has a different descriptor table. Never use its fd 0.
// Only this executable is supported until other builds are verified.
inline bool verifiedMpvFile(const wchar_t* path) {
    constexpr std::array<BYTE,32> expected={
        0xdd,0x3e,0x3a,0xdb,0x89,0x87,0xbf,0x88,0xfc,0x26,0xd5,0xf7,0xd9,0xcf,0x9b,0x5b,
        0x09,0x69,0x80,0xf8,0x6b,0x63,0x69,0x8c,0x3b,0x1e,0x2f,0x34,0xc6,0x54,0xfe,0x3b};
    auto file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                          FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    std::unique_ptr<void,decltype(&CloseHandle)> owned(file,CloseHandle);
    FILE_BASIC_INFO info{};
    FILETIME created{},a{},b{},c{};
    LARGE_INTEGER size{};
    if(!GetProcessTimes(GetCurrentProcess(),&created,&a,&b,&c) ||
       !GetFileInformationByHandleEx(file,FileBasicInfo,&info,sizeof(info)) ||
       info.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT || info.ChangeTime.QuadPart<=0 ||
       uint64_t(info.ChangeTime.QuadPart)>((uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime) ||
       !GetFileSizeEx(file,&size) || size.QuadPart!=159645696)return false;
    BCRYPT_HASH_HANDLE hash{};
    if(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&hash,nullptr,0,nullptr,0,0)<0)return false;
    struct Cleanup {BCRYPT_HASH_HANDLE hash;~Cleanup(){BCryptDestroyHash(hash);}} cleanup{hash};
    std::array<BYTE,32> digest{};
    constexpr DWORD block=256*1024;
    auto buffer=std::make_unique<BYTE[]>(block);
    for(auto left=size.QuadPart;left>0;){
        DWORD read=0;
        if(!ReadFile(file,buffer.get(),block,&read,nullptr) || !read || read>left ||
           BCryptHashData(hash,buffer.get(),read,0)<0)return false;
        left-=read;
    }
    return BCryptFinishHash(hash,digest.data(),DWORD(digest.size()),0)>=0 && digest==expected;
}
inline bool verifiedMpvHost() {
    // First authorized descriptor attempt only. No work on path-only opens,
    // clock polls, ordinary presentation or subsequent acquisitions.
    static const bool verified=[]{
        std::wstring exe(32768,L'\0');
        auto length=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
        return length && length<exe.size() && verifiedMpvFile(exe.c_str());
    }();
    return verified;
}
// mpv 0.42 stream/stream_file.c binds "-" and "fd://0" directly to fd 0.
// Accept only inherited, unredirected-since-start disk stdin. In particular
// do not infer an fd from a movie path or search a process handle table.
inline HANDLE inheritedInput() noexcept {
    STARTUPINFOW start{};
    GetStartupInfoW(&start);
    auto file=start.hStdInput;
    auto ucrt=GetModuleHandleW(L"ucrtbase.dll");
    using FileHandle=intptr_t(__cdecl*)(int);
    auto getFile=ucrt?reinterpret_cast<FileHandle>(GetProcAddress(ucrt,"_get_osfhandle")):nullptr;
    if(!(start.dwFlags&STARTF_USESTDHANDLES) || start.cbReserved2 || !file || file==INVALID_HANDLE_VALUE ||
       file!=GetStdHandle(STD_INPUT_HANDLE) || GetFileType(file)!=FILE_TYPE_DISK || !getFile ||
       file!=reinterpret_cast<HANDLE>(getFile(0)))return INVALID_HANDLE_VALUE;
    return file;
}
struct DiskInput {
    FILE_ID_INFO id{};
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};

    bool query(HANDLE file) noexcept {
        FILETIME created{},a{},b{},c{};
        if(!GetProcessTimes(GetCurrentProcess(),&created,&a,&b,&c) ||
           !GetFileInformationByHandleEx(file,FileIdInfo,&id,sizeof(id)) ||
           !GetFileInformationByHandleEx(file,FileBasicInfo,&basic,sizeof(basic)) ||
           !GetFileInformationByHandleEx(file,FileStandardInfo,&standard,sizeof(standard)))return false;
        const auto start=(uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime;
        constexpr DWORD unsuitable=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_ENCRYPTED|
            FILE_ATTRIBUTE_RECALL_ON_OPEN|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
        // This input predates the process. Even a rename before an in-play
        // grant makes it ineligible. Never test the replacement by reading it.
        const FILE_ID_128 empty{};
        return id.VolumeSerialNumber && std::memcmp(&id.FileId,&empty,sizeof(empty)) &&
            !standard.Directory && !standard.DeletePending && standard.NumberOfLinks==1 &&
            standard.EndOfFile.QuadPart>0 && !(basic.FileAttributes&unsuitable) &&
            basic.LastWriteTime.QuadPart>0 && uint64_t(basic.LastWriteTime.QuadPart)<=start &&
            basic.ChangeTime.QuadPart>0 && uint64_t(basic.ChangeTime.QuadPart)<=start;
    }
    bool matches(HANDLE file) const noexcept {
        DiskInput other;
        return other.query(file) && !std::memcmp(&other.id,&id,sizeof(id)) &&
            other.standard.EndOfFile.QuadPart==standard.EndOfFile.QuadPart &&
            other.basic.LastWriteTime.QuadPart==basic.LastWriteTime.QuadPart &&
            other.basic.ChangeTime.QuadPart==basic.ChangeTime.QuadPart;
    }
};
inline bool plainMp4(HANDLE file) {
    // Names are used only to exclude unsupported files, never to open one.
    std::wstring name(32768,L'\0'),opened(name.size(),L'\0');
    const auto n=GetFinalPathNameByHandleW(file,name.data(),DWORD(name.size()),VOLUME_NAME_DOS|FILE_NAME_NORMALIZED);
    if(n<12 || n>=name.size() || !name.starts_with(L"\\\\?\\") || name[5]!=L':' || name[6]!=L'\\' ||
       name.find(L':',6)!=name.npos || _wcsicmp(name.c_str()+n-4,L".mp4") ||
       GetFinalPathNameByHandleW(file,opened.data(),DWORD(opened.size()),VOLUME_NAME_DOS|FILE_NAME_OPENED)!=n ||
       std::wmemcmp(opened.data(),name.data(),n))return false;
    wchar_t volume[32]{},root[]={name[4],L':',L'\\',0};
    return GetDriveTypeW(root)==DRIVE_FIXED &&
        GetVolumeInformationByHandleW(file,nullptr,0,nullptr,nullptr,nullptr,volume,ARRAYSIZE(volume)) &&
        _wcsicmp(volume,L"NTFS")==0;
}
inline HANDLE reopenInput(int64_t bytes,motion::Valid valid,void* ctx) {
    if(!valid || !valid(ctx))return INVALID_HANDLE_VALUE;
    auto player=inheritedInput();
    DiskInput proof;
    if(player==INVALID_HANDLE_VALUE || !valid(ctx) || !proof.query(player) || proof.standard.EndOfFile.QuadPart!=bytes ||
       !plainMp4(player) || !valid(ctx))return INVALID_HANDLE_VALUE;
    // ReOpenFile has a distinct cursor. DuplicateHandle would share the
    // player's file position. Refuse existing writers and permit rename.
    auto reader=ReOpenFile(player,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,0);
    if(reader==INVALID_HANDLE_VALUE)return reader;
    std::unique_ptr<void,decltype(&CloseHandle)> owned(reader,CloseHandle);
    if(!valid(ctx) || inheritedInput()!=player || !proof.matches(reader) || !proof.matches(player) ||
       !valid(ctx))return INVALID_HANDLE_VALUE;
    return owned.release();
}
}
