// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <string_view>
#include <stdexcept>
namespace doubleshot::device {
// The existing mapping name identifies its receiver. Hold the process object,
// rather than repeatedly looking up a PID that Windows could later reuse.
class ReceiverOwner {
public:
    explicit ReceiverOwner(std::wstring_view mapping) {
        constexpr std::wstring_view prefix=L"Local\\DoubleShotDevice-";
        if(!mapping.starts_with(prefix))throw std::runtime_error("receiver mapping owner format");
        const auto suffix=mapping.substr(prefix.size());const auto dash=suffix.find(L'-');
        if(dash==std::wstring_view::npos||!dash||dash+1==suffix.size())throw std::runtime_error("receiver mapping owner format");
        unsigned long long pid=0;
        for(const auto digit:suffix.substr(0,dash)){
            if(digit<L'0'||digit>L'9')throw std::runtime_error("receiver mapping owner PID");
            pid=pid*10+unsigned(digit-L'0');
            if(pid>MAXDWORD)throw std::runtime_error("receiver mapping owner PID");
        }
        for(const auto digit:suffix.substr(dash+1))if(digit<L'0'||digit>L'9')throw std::runtime_error("receiver mapping owner timestamp");
        if(!pid)throw std::runtime_error("receiver mapping owner PID");
        handle_=OpenProcess(SYNCHRONIZE,FALSE,DWORD(pid));
        if(!handle_)throw std::runtime_error("receiver process unavailable");
    }
    ~ReceiverOwner(){if(handle_)CloseHandle(handle_);}
    ReceiverOwner(const ReceiverOwner&)=delete;
    ReceiverOwner& operator=(const ReceiverOwner&)=delete;
    bool Exited()const {
        const auto result=WaitForSingleObject(handle_,0);
        if(result==WAIT_FAILED)throw std::runtime_error("receiver process wait failed");
        return result==WAIT_OBJECT_0;
    }
private:
    HANDLE handle_{};
};
}
