// SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>
#include <filesystem>
#include <stdexcept>
namespace doubleshot::build {
inline constexpr unsigned Revision=2026121239;
inline constexpr wchar_t Label[]=L"DOUBLESHOT-GAMEPAD-EDITION-1.0.0";
inline constexpr wchar_t WindowClass[]=L"DoubleShotPrivateGamePadMenu-20261204";
inline constexpr wchar_t MutexName[]=L"Local\\DoubleShotPrivateGamePadMenu-20261204";
inline constexpr unsigned QueryMessage=WM_APP+61;
inline constexpr unsigned RootQueryMessage=WM_APP+62;
// This distinguishes private settings folders, not authorization or host keys.
inline unsigned RootToken(const std::filesystem::path& root){
    std::wstring full(32768,L'\0');
    const auto n=GetFullPathNameW(root.c_str(),DWORD(full.size()),full.data(),nullptr);
    full=n&&n<full.size()?full.substr(0,n):root.lexically_normal().wstring();
    for(auto& ch:full)if(ch==L'/')ch=L'\\';
    while(full.size()>3&&full.back()==L'\\')full.pop_back();
    CharUpperBuffW(full.data(),DWORD(full.size()));
    unsigned token=2166136261u;for(const auto ch:full){token^=unsigned(ch);token*=16777619u;}
    return token?token:1u;
}
// Old private receivers used this same class but did not expose a revision.
// Close those normally, allowing their worker to release USB before taking over.
inline bool ReuseOrClose(HWND existing,unsigned wake,unsigned requestedRoot=0) {
    DWORD_PTR revision{};
    if(!SendMessageTimeoutW(existing,QueryMessage,0,0,SMTO_ABORTIFHUNG,1500,&revision))
        throw std::runtime_error("The older private Double Shot is busy. Close it and open this build again.");
    DWORD_PTR currentRoot{};
    const bool matchingRoot=!requestedRoot||
        (SendMessageTimeoutW(existing,RootQueryMessage,0,0,SMTO_ABORTIFHUNG,1500,&currentRoot)&&currentRoot==requestedRoot);
    if(revision==Revision&&matchingRoot){
        // An explicit setup command may arrive while the emulator is fullscreen.
        // Transfer the new foreground child's right to activate the existing
        // receiver's pairing/file/country dialog. Auto-connect stays in back.
        if(wake!=3){DWORD owner{};GetWindowThreadProcessId(existing,&owner);if(owner)AllowSetForegroundWindow(owner);}
        PostMessageW(existing,WM_APP+60,wake,0);return true;
    }
    DWORD pid{};GetWindowThreadProcessId(existing,&pid);
    HANDLE process=OpenProcess(SYNCHRONIZE,FALSE,pid);
    if(!process)throw std::runtime_error("Close the older private Double Shot before opening this build.");
    PostMessageW(existing,WM_CLOSE,0,0);
    const auto result=WaitForSingleObject(process,12000);CloseHandle(process);
    if(result!=WAIT_OBJECT_0)throw std::runtime_error("The older private Double Shot has not finished closing. Close it before opening this build.");
    return false;
}
}
