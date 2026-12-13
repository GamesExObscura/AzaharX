// SPDX-License-Identifier: MIT
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <stdexcept>
#include <vector>

// Private desktop integration only. The native authenticated stream still verifies
// the key; these DPAPI records only let this Windows account find a running host.
namespace doubleshot::desktop {
namespace fs=std::filesystem;
inline constexpr std::array Names{L"CemuX",L"AzaharX",L"melonDSX"};
inline constexpr std::array Addresses{"127.0.0.1","127.0.0.2","127.0.0.3"};
inline fs::path Root() {
    wchar_t overridePath[32768]{};
    const auto n=GetEnvironmentVariableW(L"DOUBLE_SHOT_PRIVATE_ROOT",overridePath,32768);
    if(n && n<32768)return overridePath;
    PWSTR path{};
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&path)))
        throw std::runtime_error("Could not locate private Double Shot settings");
    fs::path result=fs::path(path)/L"Double Shot GamePad Private";CoTaskMemFree(path);return result;
}
inline fs::path ExeDir() {
    std::wstring p(32768,L'\0');const auto n=GetModuleFileNameW(nullptr,p.data(),DWORD(p.size()));
    p.resize(n);return fs::path(p).parent_path();
}
inline bool AtomicWrite(const fs::path& path,const char* data,std::size_t size) {
    fs::create_directories(path.parent_path());
    auto tmp=path;tmp+=L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
    std::ofstream f(tmp,std::ios::binary|std::ios::trunc);f.write(data,std::streamsize(size));f.close();
    if(f && MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
    std::error_code ec;fs::remove(tmp,ec);return false;
}
inline fs::path ModePath(unsigned index){return Root()/(L"host-"+std::to_wstring(index)+L"-mode.txt");}
inline bool Enabled(unsigned index) {
    std::ifstream f(ModePath(index));std::string mode;
    if(f>>mode)return mode=="gamepad";
    return fs::is_regular_file(Root()/L"gamepad-enabled.txt");
}
inline void UnregisterApplication(unsigned index) noexcept;
inline void SetMode(unsigned index,bool gamepad) {
    if(!gamepad)UnregisterApplication(index);
    const std::string mode=gamepad?"gamepad\n":"handheld\n";
    if(!AtomicWrite(ModePath(index),mode.data(),mode.size()))throw std::runtime_error("Could not save Double Shot mode");
    if(gamepad&&!AtomicWrite(Root()/L"gamepad-enabled.txt","enabled\n",8))throw std::runtime_error("Could not enable private GamePad setup");
}
inline std::uint64_t Birth(HANDLE p) {
    FILETIME creation{},exit{},kernel{},user{};
    if(!GetProcessTimes(p,&creation,&exit,&kernel,&user))return 0;
    return (std::uint64_t(creation.dwHighDateTime)<<32)|creation.dwLowDateTime;
}
struct Endpoint {
    unsigned index{},pid{};std::uint64_t birth{},serial{};std::string code;
    bool operator==(const Endpoint&)const=default;
};
inline bool ValidKey(const std::string& key) {
    return key.size()==32&&key.find_first_not_of("0123456789ABCDEFabcdef")==std::string::npos;
}
inline fs::path EndpointPath(unsigned i){return Root()/(L"host-"+std::to_wstring(i)+L".dpapi");}
inline void Publish(unsigned index,const std::string& key) {
    if(index>=Names.size()||!ValidKey(key))throw std::runtime_error("Invalid private host registration");
    const auto plain="DSGP1\n"+std::to_string(index)+"\n"+std::to_string(GetCurrentProcessId())+"\n"+
        std::to_string(Birth(GetCurrentProcess()))+"\n"+std::to_string(GetTickCount64())+"\n"+key+"\n";
    DATA_BLOB in{DWORD(plain.size()),reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))},out{};
    if(!CryptProtectData(&in,L"Private GamePad host",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))
        throw std::runtime_error("Could not protect private host registration");
    const bool saved=AtomicWrite(EndpointPath(index),reinterpret_cast<char*>(out.pbData),out.cbData);
    SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);
    if(!saved)throw std::runtime_error("Could not register private GamePad host");
}
inline std::optional<Endpoint> Read(unsigned index) {
    try {
        const auto path=EndpointPath(index);const auto size=fs::file_size(path);
        if(!size||size>4096)return {};
        std::vector<BYTE> bytes(static_cast<std::size_t>(size));std::ifstream f(path,std::ios::binary);
        if(!f.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(size)))return {};
        DATA_BLOB in{DWORD(bytes.size()),bytes.data()},out{};
        if(!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))return {};
        std::string text(reinterpret_cast<char*>(out.pbData),out.cbData);SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);
        std::istringstream input(text);std::string magic,extra;Endpoint e;
        if(!(input>>magic>>e.index>>e.pid>>e.birth>>e.serial>>e.code)||input>>extra||magic!="DSGP1"||
           e.index!=index||index>=Names.size()||!e.pid||!e.birth||!ValidKey(e.code))return {};
        const auto p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,e.pid);
        if(!p)return {};
        const bool live=WaitForSingleObject(p,0)==WAIT_TIMEOUT&&Birth(p)==e.birth;CloseHandle(p);
        return live?std::optional(e):std::nullopt;
    }catch(...){return {};}
}
inline void Withdraw(unsigned index) {
    const auto e=Read(index);if(!e||e->pid!=GetCurrentProcessId())return;
    std::error_code ec;fs::remove(EndpointPath(index),ec);
}
// Application presence is independent of a running game/stream endpoint.
inline fs::path ApplicationPath(unsigned index,unsigned pid=GetCurrentProcessId()) {
    return Root()/(L"app-"+std::to_wstring(index)+L"-"+std::to_wstring(pid)+L".txt");
}
inline void RegisterApplication(unsigned index) {
    if(index>=Names.size()||!Enabled(index))return;
    const auto record="DSAPP1\n"+std::to_string(index)+"\n"+std::to_string(GetCurrentProcessId())+"\n"+
        std::to_string(Birth(GetCurrentProcess()))+"\n";
    if(!AtomicWrite(ApplicationPath(index),record.data(),record.size()))
        throw std::runtime_error("Could not register emulator lifetime");
}
inline void UnregisterApplication(unsigned index) noexcept {
    try{std::error_code ec;fs::remove(ApplicationPath(index),ec);Withdraw(index);}catch(...){}
}
inline bool AnyApplication() noexcept {
    try {
        if(!fs::is_directory(Root()))return false;
        for(const auto& entry:fs::directory_iterator(Root())) {
            const auto name=entry.path().filename().wstring();
            if(!name.starts_with(L"app-")||!name.ends_with(L".txt")||!entry.is_regular_file())continue;
            if(entry.file_size()>128)continue;
            std::ifstream file(entry.path());std::string magic,extra;unsigned index=0,pid=0;std::uint64_t birth=0;
            if(!(file>>magic>>index>>pid>>birth)||file>>extra||magic!="DSAPP1"||index>=Names.size()||!pid||!birth)continue;
            if(entry.path()!=ApplicationPath(index,pid)||!Enabled(index))continue;
            HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
            if(!process)continue;
            const bool live=WaitForSingleObject(process,0)==WAIT_TIMEOUT&&Birth(process)==birth;
            CloseHandle(process);if(live)return true;
        }
    }catch(...){}
    return false;
}
inline bool OpenReceiver(bool setup=false,bool folders=false) {
    // Offline native-host fixtures run the receiver themselves, without USB.
    if(GetEnvironmentVariableW(L"DOUBLE_SHOT_PRIVATE_TEST_NO_LAUNCH",nullptr,0))return true;
    const auto base=ExeDir();
    std::vector<fs::path> candidates;
    // The firmware installer registers the portable app once. Keep the legacy
    // settings directory so accepted device-mode and adapter choices survive.
    std::ifstream registered(Root()/L"gamepad-app.txt",std::ios::binary);
    std::string path((std::istreambuf_iterator<char>(registered)),{});
    if(!path.empty()&&path.size()<32768)candidates.push_back(fs::u8path(path));
    for(const auto& folder:{base/L"DoubleShot GamePad Edition",base.parent_path()/L"DoubleShot GamePad Edition release",
            base/L"Double Shot",base.parent_path()/L"Double Shot"})candidates.push_back(folder/L"Double Shot.exe");
    for(const auto& exe:candidates) {
        // The accepted Handheld PC app uses the same historical executable
        // name. Its folder is not a GamePad receiver without these workers.
        if(!fs::is_regular_file(exe)||!fs::is_regular_file(exe.parent_path()/L"GamePadBridge.exe")||
           !fs::is_regular_file(exe.parent_path()/L"encoder.exe"))continue;
        auto args=L"\""+exe.wstring()+L"\" "+(folders?L"--gamepad-folders":setup?L"--gamepad-setup":L"--gamepad-auto");
        STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};
        if(CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,0,nullptr,exe.parent_path().c_str(),&si,&pi)) {
            CloseHandle(pi.hThread);CloseHandle(pi.hProcess);return true;
        }
    }
    return false;
}
inline void RegisterReceiver() {
    const auto executable=ExeDir()/L"Double Shot.exe";
    const auto encoded=executable.u8string();
    if(!AtomicWrite(Root()/L"gamepad-app.txt",reinterpret_cast<const char*>(encoded.data()),encoded.size()))
        throw std::runtime_error("Could not save the GamePad Edition application location");
}
}
