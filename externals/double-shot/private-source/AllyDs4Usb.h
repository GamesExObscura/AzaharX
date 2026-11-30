// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "AllyControls.h"
#include "AllyRumble.h"
#include <hidsdi.h>
#include <setupapi.h>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

namespace gamepad::ally::controls::ds4 {
struct Report {
    std::uint32_t buttons{};
    std::array<int,4> axes{};
    Motion motion;
    bool motion_present{};
};
inline std::optional<Report> Decode(std::span<const std::uint8_t> bytes) {
    if (bytes.size()<10 || bytes[0]!=1 || (bytes[5]&15)>8) return {};
    Report out;
    const auto axis=[](int b,bool invert) {
        constexpr int dead=8;
        const auto v=(b-128)*(invert?-1:1);
        const int extent=(v<0)==invert?127:128;
        const int limit=v<0?32768:32767;
        return std::abs(v)<=dead?0:std::clamp((v+(v<0?dead:-dead))*limit/(extent-dead),-32768,32767);
    };
    for (unsigned i=0;i<4;++i) out.axes[i]=axis(bytes[i+1],(i&1)!=0);
    constexpr std::array<std::uint8_t,4> face{0x20,0x40,0x10,0x80};
    for (unsigned i=0;i<face.size();++i) if (bytes[5]&face[i]) out.buttons|=1u<<i;
    constexpr std::array<std::uint8_t,8> other{1,2,4,8,0x20,0x10,0x40,0x80};
    constexpr std::array<unsigned,8> target{4,5,6,7,8,9,14,15};
    for (unsigned i=0;i<other.size();++i) if (bytes[6]&other[i]) out.buttons|=1u<<target[i];
    if (bytes[7]&1) out.buttons|=link_buttons::Bit(link_buttons::Guide);
    if (bytes[7]&2) out.buttons|=link_buttons::Bit(link_buttons::Touchpad);
    if (bytes[8]>30) out.buttons|=1u<<6;
    if (bytes[9]>30) out.buttons|=1u<<7;
    constexpr std::array<std::uint32_t,9> hats{0x400,0x2400,0x2000,0x2800,0x800,0x1800,0x1000,0x1400,0};
    out.buttons|=hats[bytes[5]&15];
    if (bytes.size()>=25) {
        const auto signed16=[&](unsigned i) {
            const int v=bytes[i]+256*bytes[i+1];
            return v>=32768?v-65536:v;
        };
        const auto x=signed16(19),y=signed16(21),z=signed16(23);
        if (x || y || z) {
            constexpr auto scale=std::numbers::pi/(180.0*16.0);
            out.motion.gyro={signed16(13)*scale,-signed16(15)*scale,-signed16(17)*scale};
            out.motion.accel={-x/8192.0,y/8192.0,z/8192.0};
            out.motion_present=true;
        }
    }
    return out;
}
inline std::array<std::uint8_t,64> MotorReport(bool on,unsigned strength=50) {
    std::array<std::uint8_t,64> data{};
    data[0]=5; data[1]=1; // USB output report, motors only.
    if (on) { data[4]=static_cast<std::uint8_t>(MotorStrength(96,255,strength)); data[5]=static_cast<std::uint8_t>(MotorStrength(128,255,strength)); }
    return data;
}
struct Candidate {
    std::wstring path;
    USHORT input_size{},output_size{};
};
inline std::vector<Candidate> Scan() {
    GUID hid{};
    HidD_GetHidGuid(&hid);
    const auto devices=SetupDiGetClassDevsW(&hid,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
    if (devices==INVALID_HANDLE_VALUE) return {};
    struct List { HDEVINFO value; ~List(){SetupDiDestroyDeviceInfoList(value);} } list{devices};
    std::vector<Candidate> result;
    for (DWORD i=0;;++i) {
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize=sizeof(iface);
        if (!SetupDiEnumDeviceInterfaces(list.value,nullptr,&hid,i,&iface)) break;
        DWORD size=0;
        SetupDiGetDeviceInterfaceDetailW(list.value,&iface,nullptr,0,&size,nullptr);
        if (size<sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || size>65536) continue;
        std::vector<std::byte> data(size);
        auto* detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(data.data());
        detail->cbSize=sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(list.value,&iface,detail,size,nullptr,nullptr)) continue;
        std::wstring path=detail->DevicePath,lower=path;
        CharLowerBuffW(lower.data(),static_cast<DWORD>(lower.size()));
        if (lower.find(L"bth")!=std::wstring::npos || lower.find(L"vid_054c")==std::wstring::npos) continue;
        const auto metadata=CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
        if (metadata==INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES id{};
        id.Size=sizeof(id);
        PHIDP_PREPARSED_DATA preparsed=nullptr;
        HIDP_CAPS caps{};
        const bool found=HidD_GetAttributes(metadata,&id) && id.VendorID==0x054c &&
            (id.ProductID==0x05c4 || id.ProductID==0x09cc) &&
            HidD_GetPreparsedData(metadata,&preparsed) &&
            HidP_GetCaps(preparsed,&caps)==HIDP_STATUS_SUCCESS;
        if (preparsed) HidD_FreePreparsedData(preparsed);
        CloseHandle(metadata);
        if (found && caps.UsagePage==1 && (caps.Usage==4 || caps.Usage==5) &&
            caps.InputReportByteLength>=10 && caps.InputReportByteLength<=64 && caps.OutputReportByteLength<=64) {
            result.push_back({std::move(path),caps.InputReportByteLength,caps.OutputReportByteLength});
        }
    }
    return result;
}
class UsbDevice {
public:
    explicit UsbDevice(const Candidate& c):input_size_(c.input_size),output_size_(c.output_size) {
        constexpr auto shared=FILE_SHARE_READ|FILE_SHARE_WRITE;
        file_=CreateFileW(c.path.c_str(),GENERIC_READ|GENERIC_WRITE,shared,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        writable_=file_!=INVALID_HANDLE_VALUE && output_size_>=32;
        if (file_==INVALID_HANDLE_VALUE)
            file_=CreateFileW(c.path.c_str(),GENERIC_READ,shared,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        if (file_==INVALID_HANDLE_VALUE) { read_error_=GetLastError(); return; }
        read_.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        write_.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if (!read_.hEvent || !write_.hEvent) read_error_=GetLastError();
    }
    UsbDevice(const UsbDevice&)=delete;
    UsbDevice& operator=(const UsbDevice&)=delete;
    ~UsbDevice() {
        if (file_!=INVALID_HANDLE_VALUE) {
            if (writing_) Finish(write_,writing_);
            if (motor_sent_ && !writing_) {
                SendMotor(false);
                if (writing_) Finish(write_,writing_);
            }
            if (reading_) Finish(read_,reading_);
            CloseHandle(file_);
        }
        if (read_.hEvent) CloseHandle(read_.hEvent);
        if (write_.hEvent) CloseHandle(write_.hEvent);
    }
    bool Open() const { return file_!=INVALID_HANDLE_VALUE && read_.hEvent && write_.hEvent; }
    bool Writable() const { return Open() && writable_; }
    DWORD ReadError() const { return read_error_; }
    DWORD WriteError() const { return write_error_; }
    unsigned Reports() const { return reports_; }
    std::optional<Report> Poll(std::uint64_t now) {
        if (!Open() || read_error_) return {};
        CheckWrite();
        for (unsigned i=0;i<8;++i) {
            DWORD bytes=0;
            if (reading_) {
                if (!GetOverlappedResult(file_,&read_,&bytes,FALSE)) {
                    const auto err=GetLastError();
                    if (err==ERROR_IO_INCOMPLETE) break;
                    reading_=false; read_error_=err; break;
                }
                reading_=false;
            } else {
                ResetEvent(read_.hEvent);
                if (!ReadFile(file_,incoming_.data(),input_size_,&bytes,&read_)) {
                    const auto err=GetLastError();
                    if (err==ERROR_IO_PENDING) reading_=true;
                    else read_error_=err;
                    break;
                }
            }
            if (auto report=Decode({incoming_.data(),bytes})) {
                current_=report; last_=now; ++reports_;
            }
        }
        return now-last_<250000?current_:std::nullopt;
    }
    bool Rumble(bool on,unsigned strength=50) {
        if (!Writable()) return !on;
        CheckWrite();
        if (!writing_ && (on!=motor_sent_ || strength!=motor_strength_ || write_error_)) SendMotor(on,strength);
        return !write_error_;
    }
private:
    void Finish(OVERLAPPED& io,bool& pending) {
        if (WaitForSingleObject(io.hEvent,12)==WAIT_TIMEOUT) CancelIoEx(file_,&io);
        DWORD count=0;
        GetOverlappedResult(file_,&io,&count,TRUE);
        pending=false;
    }
    void CheckWrite() {
        if (!writing_) return;
        DWORD bytes=0;
        if (GetOverlappedResult(file_,&write_,&bytes,FALSE)) {
            writing_=false;
            write_error_=bytes==output_size_?0:ERROR_WRITE_FAULT;
        } else if (const auto err=GetLastError();err!=ERROR_IO_INCOMPLETE) {
            writing_=false; write_error_=err;
        }
    }
    void SendMotor(bool on,unsigned strength=50) {
        outgoing_=MotorReport(on,strength);
        motor_strength_=strength;
        ResetEvent(write_.hEvent);
        DWORD bytes=0;
        write_error_=0;
        if (!WriteFile(file_,outgoing_.data(),output_size_,&bytes,&write_)) {
            const auto err=GetLastError();
            if (err==ERROR_IO_PENDING) writing_=true;
            else write_error_=err;
        } else if (bytes!=output_size_) write_error_=ERROR_WRITE_FAULT;
        if (!write_error_) motor_sent_=on;
    }
    HANDLE file_{INVALID_HANDLE_VALUE};
    OVERLAPPED read_{},write_{};
    std::array<std::uint8_t,64> incoming_{},outgoing_{};
    const DWORD input_size_,output_size_;
    bool writable_{},reading_{},writing_{},motor_sent_{};
    unsigned motor_strength_{50};
    DWORD read_error_{},write_error_{};
    std::uint64_t last_{};
    unsigned reports_{};
    std::optional<Report> current_;
};
}
