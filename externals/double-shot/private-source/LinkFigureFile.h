// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "LinkAmiibo.h"
#include <filesystem>
#include <fstream>
#include <windows.h>

namespace gamepad::link_amiibo {
enum class SaveStatus { Saved, Conflict, Failed };

inline bool LocalFigureFile(const std::filesystem::path& path) {
    if (!path.is_absolute() || path.root_name().native().size()!=2 ||
        path!=path.lexically_normal() || GetDriveTypeW(path.root_path().c_str())!=DRIVE_FIXED) return false;
    for (auto part=path; part!=part.root_path(); part=part.parent_path()) {
        const auto name=part.filename().native();
        if (name.empty() || name.find(L':')!=name.npos) return false;
        const auto attr=GetFileAttributesW(part.c_str());
        if (attr==INVALID_FILE_ATTRIBUTES || (attr&FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(attr&FILE_ATTRIBUTE_DIRECTORY)!=(part!=path)) return false;
    }
    return true;
}

// Only the locally selected file can be replaced. A matching backup is kept beside it.
inline SaveStatus SaveFigureFile(const std::filesystem::path& path, Family family,
                                 std::span<const std::uint8_t> old, std::span<const std::uint8_t> next) {
    if (!SameFigure(family,old,next) || !LocalFigureFile(path)) return SaveStatus::Conflict;
    const auto current=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,
                                   OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (current==INVALID_HANDLE_VALUE) return SaveStatus::Failed;
    BY_HANDLE_FILE_INFORMATION info{};
    std::array<std::uint8_t,1024> contents{};
    DWORD read{};
    const bool matches=GetFileInformationByHandle(current,&info) && info.nNumberOfLinks==1 &&
        !(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) &&
        info.nFileSizeHigh==0 && info.nFileSizeLow==old.size() &&
        ReadFile(current,contents.data(),static_cast<DWORD>(old.size()),&read,nullptr) &&
        read==old.size() && std::ranges::equal(std::span(contents).first(read),old);
    if (!matches) { CloseHandle(current); return SaveStatus::Conflict; }

    wchar_t temp[MAX_PATH]{}, backup[MAX_PATH]{};
    const auto folder=path.parent_path();
    if (!GetTempFileNameW(folder.c_str(),L"DSW",0,temp)) { CloseHandle(current); return SaveStatus::Failed; }
    const auto staging=CreateFileW(temp,GENERIC_WRITE,0,nullptr,TRUNCATE_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    DWORD written{};
    bool ok=staging!=INVALID_HANDLE_VALUE && WriteFile(staging,next.data(),static_cast<DWORD>(next.size()),&written,nullptr) &&
        written==next.size() && FlushFileBuffers(staging);
    if (staging!=INVALID_HANDLE_VALUE) CloseHandle(staging);
    if (ok) {
        ok=GetTempFileNameW(folder.c_str(),L"DSB",0,backup)!=0;
        if (ok) {
            const auto backup_name=std::filesystem::path(backup).replace_extension(L".bak");
            ok=MoveFileExW(backup,backup_name.c_str(),0)!=0;
            const auto stored=ok?CreateFileW(backup_name.c_str(),GENERIC_WRITE,0,nullptr,TRUNCATE_EXISTING,
                                            FILE_ATTRIBUTE_NORMAL,nullptr):INVALID_HANDLE_VALUE;
            if (ok && stored==INVALID_HANDLE_VALUE) ok=false;
            if (stored!=INVALID_HANDLE_VALUE) {
                ok=WriteFile(stored,old.data(),static_cast<DWORD>(old.size()),&written,nullptr) &&
                    written==old.size() && FlushFileBuffers(stored);
                CloseHandle(stored);
            }
            if (ok) {
                CloseHandle(current);
                const bool local=LocalFigureFile(path);
                std::ifstream check(path,std::ios::binary|std::ios::ate);
                const auto size=check.tellg();
                check.seekg(0);
                const bool unchanged=local && size==static_cast<std::streamoff>(old.size()) &&
                    check.read(reinterpret_cast<char*>(contents.data()),static_cast<std::streamsize>(old.size())) &&
                    std::ranges::equal(std::span(contents).first(old.size()),old);
                check.close();
                ok=unchanged && MoveFileExW(temp,path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
                DeleteFileW(temp);
                return ok?SaveStatus::Saved:unchanged?SaveStatus::Failed:SaveStatus::Conflict;
            }
            if (!ok) DeleteFileW(backup);
        }
    }
    CloseHandle(current);
    DeleteFileW(temp);
    return ok?SaveStatus::Saved:SaveStatus::Failed;
}
}
