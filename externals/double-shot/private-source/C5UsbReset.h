// SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>

namespace doubleshot::device {
// ESP USB Serial/JTAG normal hard-reset sequence. Keep DTR deasserted so this
// cannot request the ROM download boot mode. No serial payload/flash/NVS write.
// The caller must stop/join every reader and writer before using this handle.
template<class Cancelled>
DWORD NormalC5Reset(HANDLE serial,Cancelled&& cancelled){
    if(cancelled())return ERROR_OPERATION_ABORTED;
    if(!EscapeCommFunction(serial,CLRDTR)||!EscapeCommFunction(serial,CLRRTS)||!EscapeCommFunction(serial,CLRDTR))return GetLastError();
    if(cancelled())return ERROR_OPERATION_ABORTED;
    // usbser.sys can defer an RTS-only change. Reassert the unchanged low DTR
    // after each RTS transition to send the combined control-line state.
    DWORD error=ERROR_SUCCESS;
    if(!EscapeCommFunction(serial,SETRTS))error=GetLastError();
    else if(!EscapeCommFunction(serial,CLRDTR))error=GetLastError();
    if(!error)for(unsigned i=0;i<10&&!cancelled();++i)Sleep(20);
    // Always attempt both release notifications, even if asserting reset or
    // notifying the driver failed, or shutdown arrived during the pulse.
    if(!EscapeCommFunction(serial,CLRRTS)&&!error)error=GetLastError();
    if(!EscapeCommFunction(serial,CLRDTR)&&!error)error=GetLastError();
    if(error)return error;
    for(unsigned i=0;i<10&&!cancelled();++i)Sleep(20);
    return cancelled()?ERROR_OPERATION_ABORTED:ERROR_SUCCESS;
}
}
