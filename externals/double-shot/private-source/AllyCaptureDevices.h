// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <mfapi.h>
#include <mfidl.h>
#include <wrl/client.h>

namespace gamepad::ally {
// Enumerate without activating a device.
inline HRESULT CaptureDeviceCount(const GUID& kind,UINT32& count) {
    count=0;
    Microsoft::WRL::ComPtr<IMFAttributes> attributes;
    auto result=MFCreateAttributes(&attributes,1);
    if (FAILED(result)) return result;
    result=attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,kind);
    if (FAILED(result)) return result;
    IMFActivate** devices=nullptr;
    result=MFEnumDeviceSources(attributes.Get(),&devices,&count);
    if (devices) {
        for (UINT32 i=0;i<count;++i) if (devices[i]) devices[i]->Release();
        CoTaskMemFree(devices);
    }
    return result;
}
}
