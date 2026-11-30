// SPDX-License-Identifier: MPL-2.0
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <bcrypt.h>
#include "WindowsSerialPort.h"
#include <algorithm>
#include <cwctype>
#include <array>

namespace gamepad {
bool IsPrototypeInstance(const std::wstring& value) {
    std::wstring s = value;
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    constexpr wchar_t prefix[] = L"USB\\VID_0BDA&PID_8721\\CEMUXGP-";
    if (!s.starts_with(prefix) || s.size() != std::size(prefix) - 1 + 8) return false;
    return std::all_of(s.end() - 8, s.end(), [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F'); });
}
namespace {
constexpr GUID ComInterface{0x86e0d1e0, 0x8089, 0x11d0, {0x9c,0xe4,0x08,0x00,0x3e,0x30,0x1f,0x73}};
std::wstring PrototypeAncestor(DEVINST dev) {
    for (int depth = 0; depth != 6; ++depth) {
        wchar_t name[MAX_DEVICE_ID_LEN]{};
        if (CM_Get_Device_IDW(dev, name, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS && IsPrototypeInstance(name)) return name;
        DEVINST parent{};
        if (CM_Get_Parent(&parent, dev, 0) != CR_SUCCESS) break;
        dev = parent;
    }
    return {};
}
class Serial final : public ByteTransport {
public:
    Serial(HANDLE handle, const std::atomic_bool& cancel) : handle_(handle), cancel_(cancel) {}
    ~Serial() override { CloseHandle(handle_); }
    bool Write(std::span<const uint8_t> bytes, uint32_t timeout) override {
        size_t offset = 0;
        const auto start = GetTickCount64();
        while (offset < bytes.size()) {
            const auto elapsed = GetTickCount64() - start;
            if (elapsed >= timeout) return false;
            const int count = Io(true, const_cast<uint8_t*>(bytes.data()) + offset,
                                 static_cast<DWORD>(bytes.size() - offset), timeout - static_cast<uint32_t>(elapsed));
            if (count <= 0) return false;
            offset += static_cast<size_t>(count);
        }
        return true;
    }
    int Read(std::span<uint8_t> bytes, uint32_t timeout) override {
        return Io(false, bytes.data(), static_cast<DWORD>(bytes.size()), timeout);
    }
private:
    int Io(bool write, uint8_t* buffer, DWORD size, uint32_t timeout) {
        if (cancel_) return -1;
        OVERLAPPED ov{}; ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ov.hEvent) return -1;
        DWORD transferred = 0;
        BOOL okay = write ? WriteFile(handle_, buffer, size, &transferred, &ov) : ReadFile(handle_, buffer, size, &transferred, &ov);
        if (!okay && GetLastError() == ERROR_IO_PENDING) {
            const auto start = GetTickCount64();
            DWORD wait = WAIT_TIMEOUT;
            while (!cancel_ && GetTickCount64() - start < timeout) {
                const auto left = timeout - static_cast<DWORD>(GetTickCount64() - start);
                wait = WaitForSingleObject(ov.hEvent, std::min<DWORD>(left, 20));
                if (wait != WAIT_TIMEOUT) break;
            }
            if (wait != WAIT_OBJECT_0) {
                CancelIoEx(handle_, &ov);
                // Cancellation must complete before this stack OVERLAPPED or buffer can be released.
                okay = GetOverlappedResult(handle_, &ov, &transferred, TRUE);
                if (!okay && GetLastError() == ERROR_OPERATION_ABORTED) {
                    CloseHandle(ov.hEvent); return cancel_ ? -1 : 0;
                }
            } else okay = GetOverlappedResult(handle_, &ov, &transferred, FALSE);
        }
        CloseHandle(ov.hEvent);
        return okay ? static_cast<int>(transferred) : -1;
    }
    HANDLE handle_;
    const std::atomic_bool& cancel_;
};
}
std::vector<UsbDevice> EnumeratePrototypeUsb() {
    std::vector<UsbDevice> result;
    const auto set = SetupDiGetClassDevsW(&ComInterface, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return result;
    SP_DEVICE_INTERFACE_DATA iface{}; iface.cbSize = sizeof(iface);
    for (DWORD index = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &ComInterface, index, &iface); ++index) {
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &needed, nullptr);
        if (needed < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || needed > 65536) continue;
        std::vector<uint8_t> memory(needed);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(memory.data()); detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA dev{}; dev.cbSize = sizeof(dev);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, needed, nullptr, &dev)) continue;
        auto instance = PrototypeAncestor(dev.DevInst);
        if (instance.empty()) continue;
        wchar_t label[512]{};
        SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_FRIENDLYNAME, nullptr,
            reinterpret_cast<PBYTE>(label), sizeof(label), nullptr);
        label[511] = 0;
        result.push_back({detail->DevicePath, instance, label[0] ? label : L"Private GamePad CDC prototype"});
    }
    SetupDiDestroyDeviceInfoList(set); return result;
}
std::unique_ptr<ByteTransport> OpenPrototypeUsb(const UsbDevice& selected, const std::atomic_bool& cancel, std::wstring& error) {
    const auto current = EnumeratePrototypeUsb();
    if (std::none_of(current.begin(), current.end(), [&](const auto& d) { return d.path == selected.path && d.instance == selected.instance; })) {
        error = L"Selected prototype is no longer present. Refresh the list."; return {};
    }
    return detail::OpenSelectedSerial(selected.path,cancel,error);
}
std::unique_ptr<ByteTransport> detail::OpenSelectedSerial(const std::wstring& path,const std::atomic_bool& cancel,
                                                        std::wstring& error) {
    if (cancel) { error=L"USB opening cancelled."; return {}; }
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
    if (handle == INVALID_HANDLE_VALUE) { error = L"Cannot open the selected prototype USB interface."; return {}; }
    DCB dcb{}; dcb.DCBlength = sizeof(dcb);
    bool okay = GetCommState(handle, &dcb) != FALSE;
    dcb.BaudRate = 115200; dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE; dcb.fParity = FALSE; dcb.fOutxCtsFlow = FALSE; dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE; dcb.fDsrSensitivity = FALSE; dcb.fOutX = FALSE; dcb.fInX = FALSE;
    dcb.fErrorChar = FALSE; dcb.fNull = FALSE; dcb.fRtsControl = RTS_CONTROL_DISABLE; dcb.fAbortOnError = FALSE;
    COMMTIMEOUTS timeouts{}; timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD; timeouts.ReadTotalTimeoutConstant = 30;
    timeouts.WriteTotalTimeoutConstant = 250;
    okay = okay && SetCommState(handle, &dcb) && SetCommTimeouts(handle, &timeouts);
    if (!okay) { CloseHandle(handle); error = L"USB serial configuration failed."; return {}; }
    try { return std::make_unique<Serial>(handle, cancel); }
    catch (...) { CloseHandle(handle); throw; }
}
uint32_t RandomSessionToken() {
    uint32_t token = 0;
    do {
        if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&token), sizeof(token), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return 0;
    } while (!token);
    return token;
}
bool GeneratePairSeed(std::span<uint8_t> seed) {
    if (seed.size() != GP_USB_SEED_BYTES) { gp_clear(seed.data(), seed.size()); return false; }
    if (BCryptGenRandom(nullptr, seed.data(), static_cast<ULONG>(seed.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        gp_clear(seed.data(), seed.size()); return false;
    }
    return true;
}
}
