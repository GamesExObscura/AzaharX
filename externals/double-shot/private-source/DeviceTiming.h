// SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>
#include <mmsystem.h>
namespace doubleshot::device {
// The bridge is intentionally hidden and its audio plays on the GamePad. Windows
// must still honor this process's timer request when it judges it non-visible.
// https://learn.microsoft.com/windows/win32/api/processthreadsapi/nf-processthreadsapi-setprocessinformation
class TimingScope {
public:
    TimingScope(){
        PROCESS_POWER_THROTTLING_STATE power{};power.Version=PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        power.ControlMask=PROCESS_POWER_THROTTLING_EXECUTION_SPEED|PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
        policy_=SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&power,sizeof(power))!=FALSE;
        if(!policy_){power.ControlMask=PROCESS_POWER_THROTTLING_EXECUTION_SPEED;SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&power,sizeof(power));}
        timer_=timeBeginPeriod(1)==TIMERR_NOERROR;
    }
    ~TimingScope(){if(timer_)timeEndPeriod(1);}
    bool PolicyApplied()const{return policy_;}
private:bool timer_{},policy_{};
};
}
