// SPDX-License-Identifier: GPL-2.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <tlhelp32.h>
#include <mfapi.h>
#include <mferror.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>
#include <mmsystem.h>
#include <xinput.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <winrt/Windows.Devices.Sensors.h>
#include "AllyLan.h"
#include "LinkAmiibo.h"
#include "LinkFigureFile.h"
#include "LinkMic.h"
#include "LinkTiming.h"
#include "LinkTiming.h"
#include "AllyControls.h"
#include "LinkInputState.h"
#ifdef CEMUX_ALLY_SDL2
#include "AllyDeviceWindows.h"
#else
#include "AllyDevice.h"
#endif
#include "AllyCaptureDevices.h"
#ifdef DOUBLE_SHOT_AZAHAR
#include <compressapi.h>
#endif
#ifdef CEMUX_ALLY_CAMERA
#include "AllyCameraCapture.h"
#endif
#include "AllyOptions.h"
#ifdef DOUBLE_SHOT_GAMEPAD_C5
#include "PhysicalSetup.h"
#include "PrivateGamePadHost.h"
#include "GamePadMenu.h"
#include "CapturePolicy.h"
#include "NfcDemandPolicy.h"
#include "GamePadShortcut.h"
#include "PrivateBuild.h"
#include "GamePadPairing.h"
#include "PhysicalNeutral.h"
#include "PhysicalMotion.h"
#include "DeviceTiming.h"
#include "PhysicalHostLifetime.h"
#include "DeviceCanvas.h"
#include "LocalFrames.h"
#include "GamePadCameraDecoder.h"
#endif
#ifdef DOUBLE_SHOT_GAMEPAD_C5
#include "GamePadClient.h"
#include "AccessoryWire.h"
#include "PhysicalNfcPolicy.h"
#endif
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

using Microsoft::WRL::ComPtr;
namespace a=gamepad::ally;
namespace ctl=gamepad::ally::controls;
namespace nfc=gamepad::link_amiibo;
#ifdef CEMUX_ALLY_HOST_PROFILE
constexpr bool HostProfile=true;
#else
constexpr bool HostProfile=false;
#endif
#ifdef CEMUX_ALLY_OVERLAY
constexpr bool Overlay=true;
#else
constexpr bool Overlay=false;
#endif
#ifdef CEMUX_ALLY_AMIIBO
constexpr bool AmiiboPicker=true;
#else
constexpr bool AmiiboPicker=false;
#endif
namespace {
#ifdef CEMUX_ALLY_DOUBLE_SHOT
constexpr auto QuickMenuTitle=L"Double Shot quick menu";
constexpr auto ExitLabel=L"Exit Double Shot";
constexpr auto ProfileTitle=L"Double Shot";
#ifdef CEMUX_ALLY_CLEAN_MIC
#ifdef DOUBLE_SHOT_GAMEPAD_C5
constexpr auto AppDataFolder=L"Double Shot GamePad Private";
#else
constexpr auto AppDataFolder=L"Double Shot Mic Test";
#endif
#else
constexpr auto AppDataFolder=L"Double Shot";
#endif
constexpr auto DialogTitle="Double Shot";
#else
constexpr auto QuickMenuTitle=L"CafePad quick menu";
constexpr auto ExitLabel=L"Exit CafePad";
constexpr auto ProfileTitle=L"CafePad Link";
constexpr auto AppDataFolder=L"CemuX GamePad Link";
constexpr auto DialogTitle="GamePad Link";
#endif
constexpr int Width=854, Height=480;
#ifdef CEMUX_ALLY_AMIIBO
static_assert(gamepad::link_state::Offset+4<=gamepad::link_amiibo::WriteMarkerOffset);
#endif
constexpr UINT NewPicture=WM_APP+1, Paired=WM_APP+2, StreamEnded=WM_APP+3, StreamReady=WM_APP+4;
constexpr UINT StreamIdle=WM_APP+18;
constexpr UINT PairingNeedsAttention=WM_APP+5;
enum : UINT { ShowControls=101, ResetBindings, ToggleMotion, ToggleRumble, PulseRumble, CheckDevices,
    ShowConnection, ConnectHost, ForgetHost, NextController, AddressField, CodeField, ControllerChoice, SwapFaceButtons,
    ToggleHome, PulseHome, FitWindow, ToggleMic, SetNfcPaths, ToggleCamera, SwapXY, ImportPairing,
    RumbleStrength, PhysicalGamePad };
constexpr UINT FirstHostTab=600;
constexpr std::array NfcNames{L"amiibo",L"Skylanders",L"Disney Infinity",L"LEGO Dimensions"};
constexpr std::array NfcPathFiles{L"Amiibo-Folder.txt",L"Skylanders-Folder.txt",L"Infinity-Folder.txt",L"Dimensions-Folder.txt"};
constexpr std::array InfinitySlots{L"Play Set / Disc",L"Disc 2",L"Disc 3",L"Player 1",L"P1 Ability 1",L"P1 Ability 2",L"Player 2",L"P2 Ability 1",L"P2 Ability 2"};
constexpr std::array DimensionsSlots{L"Left 1",L"Center",L"Right 1",L"Left 2",L"Left 3",L"Right 2",L"Right 3"};
constexpr std::size_t FamilyIndex(nfc::Family family) { return static_cast<std::size_t>(family); }
#ifndef CEMUX_ALLY_SDL2
bool HandheldCompanionRunning() {
    const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if (snapshot==INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize=sizeof(entry);
    bool found=false;
    for (auto ok=Process32FirstW(snapshot,&entry);ok;ok=Process32NextW(snapshot,&entry)) {
        if (lstrcmpiW(entry.szExeFile,L"HandheldCompanion.exe")==0) { found=true; break; }
    }
    CloseHandle(snapshot);
    return found;
}
#endif
void Check(HRESULT hr,const char* stage) {
    if (FAILED(hr)) throw std::runtime_error(std::string(stage)+" failed (HRESULT "+std::to_string(hr)+")");
}
struct Media {
    explicit Media(DWORD apartment=COINIT_MULTITHREADED) {
        Check(CoInitializeEx(nullptr,apartment),"COM initialization");
        const auto hr=MFStartup(MF_VERSION);
        if (FAILED(hr)) { CoUninitialize(); Check(hr,"Media Foundation startup"); }
    }
    ~Media() { MFShutdown(); CoUninitialize(); }
};
struct Microphone {
    struct Block { WAVEHDR header{}; std::array<std::int16_t,960> pcm{}; };
    HWAVEIN device{};
    std::array<Block,4> blocks;
    unsigned next{},samples{},channels{};
    unsigned sent{},dropped{},peak{},error{};
    ~Microphone() { Stop(); }
    bool Start() {
        for (const WORD count:{WORD{1},WORD{2}}) {
            for (const DWORD rate:{DWORD{gamepad::link_mic::SampleRate},DWORD{48000}}) {
                const WORD stride=2*count;
                WAVEFORMATEX format{WAVE_FORMAT_PCM,count,rate,rate*stride,stride,16,0};
                error=waveInOpen(&device,WAVE_MAPPER,&format,0,0,CALLBACK_NULL);
                if (error==MMSYSERR_NOERROR) { samples=rate/100; channels=count; break; }
            }
            if (samples) break;
        }
        if (!samples) return false;
        for (auto& b:blocks) {
            b.header.lpData=reinterpret_cast<LPSTR>(b.pcm.data());
            b.header.dwBufferLength=samples*channels*2;
            error=waveInPrepareHeader(device,&b.header,sizeof(b.header));
            if (!error) error=waveInAddBuffer(device,&b.header,sizeof(b.header));
            if (error) { Stop(); return false; }
        }
        error=waveInStart(device);
        if (error) { Stop(); return false; }
        return true;
    }
    bool Pump(a::Peer& peer) {
        for (unsigned i=0;i<blocks.size();++i) {
            auto& b=blocks[next];
            if (!(b.header.dwFlags&WHDR_DONE)) break;
            if (b.header.dwBytesRecorded==b.header.dwBufferLength) {
                std::array<std::int16_t,gamepad::link_mic::Samples> converted{};
                const auto mono=[&](unsigned index) {
                    const int left=b.pcm[index*channels];
                    return channels==1?left:(left+b.pcm[index*channels+1])/2;
                };
                if (samples==480) {
                    for (unsigned k=0;k<converted.size()/2;++k) {
                        converted[2*k]=static_cast<std::int16_t>((2*mono(3*k)+mono(3*k+1))/3);
                        converted[2*k+1]=static_cast<std::int16_t>((mono(3*k+1)+2*mono(3*k+2))/3);
                    }
                } else for (unsigned k=0;k<converted.size();++k) converted[k]=static_cast<std::int16_t>(mono(k));
                for (auto s:converted) peak=std::max(peak,static_cast<unsigned>(std::abs(int(s))));
                if (peer.QueueMedia(a::Type::Microphone,{reinterpret_cast<const std::uint8_t*>(converted.data()),gamepad::link_mic::Bytes})) ++sent;
                else ++dropped;
            }
            if (waveInAddBuffer(device,&b.header,sizeof(b.header))!=MMSYSERR_NOERROR) return false;
            next=(next+1)%static_cast<unsigned>(blocks.size());
        }
        return true;
    }
    void Stop() {
        if (!device) return;
        waveInReset(device);
        for (auto& b:blocks) if (b.header.dwFlags&WHDR_PREPARED)
            waveInUnprepareHeader(device,&b.header,sizeof(b.header));
        waveInClose(device); device=nullptr;
    }
};
struct Decoder {
    ComPtr<IMFTransform> mft;
    MFT_OUTPUT_STREAM_INFO info{};
    int stride{}, rows{};
    unsigned next{};
    Decoder() {
        Check(CoCreateInstance(CLSID_CMSH264DecoderMFT,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&mft)),"H.264 decoder creation");
        ComPtr<IMFAttributes> attrs;
        if (SUCCEEDED(mft->GetAttributes(&attrs))) attrs->SetUINT32(MF_LOW_LATENCY,TRUE);
        ComPtr<IMFMediaType> in;
        Check(MFCreateMediaType(&in),"Input type creation");
        Check(in->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video),"Video media type");
        Check(in->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_H264),"H.264 media type");
        Check(MFSetAttributeSize(in.Get(),MF_MT_FRAME_SIZE,Width,Height),"Video dimensions");
        Check(in->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive),"Progressive video");
        Check(mft->SetInputType(0,in.Get(),0),"H.264 input type");
        Select();
        Check(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0),"Decoder startup");
        Check(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0),"Decoder stream start");
    }
    void Select() {
        for (DWORD i=0;;++i) {
            ComPtr<IMFMediaType> out;
            Check(mft->GetOutputAvailableType(0,i,&out),"NV12 output discovery");
            GUID format{};
            if (FAILED(out->GetGUID(MF_MT_SUBTYPE,&format)) || format!=MFVideoFormat_NV12) continue;
            UINT32 w=0,h=0,s=0;
            Check(MFGetAttributeSize(out.Get(),MF_MT_FRAME_SIZE,&w,&h),"NV12 dimensions");
            if (w<Width || w>896 || h!=Height) throw std::runtime_error("Unexpected GamePad decoder dimensions");
            out->GetUINT32(MF_MT_DEFAULT_STRIDE,&s);
            stride=static_cast<int>(s?s:w); rows=static_cast<int>(h);
            if (stride<Width || stride>4096) throw std::runtime_error("Unexpected NV12 stride");
            Check(mft->SetOutputType(0,out.Get(),0),"NV12 output type");
            Check(mft->GetOutputStreamInfo(0,&info),"NV12 stream layout");
            return;
        }
    }
    static void Pixels(const BYTE* y,const BYTE* uv,int pitch,std::vector<std::uint32_t>& rgba) {
        const auto channel=[](int x){return static_cast<std::uint32_t>(std::clamp(x>>8,0,255));};
        rgba.resize(Width*Height);
        for (int j=0;j<Height;++j) {
            for (int i=0;i<Width;++i) {
                const int l=std::max(0,static_cast<int>(y[i])-16)*298+128;
                const int u=uv[i&~1]-128,v=uv[(i&~1)+1]-128;
                rgba[j*Width+i]=channel(l+516*u)|(channel(l-100*u-208*v)<<8)|(channel(l+409*v)<<16);
            }
            y+=pitch;
            if (j&1) uv+=pitch;
        }
    }
    void Copy(IMFSample* sample,std::vector<std::uint32_t>& rgba) const {
        ComPtr<IMFMediaBuffer> buffer;
        Check(sample->ConvertToContiguousBuffer(&buffer),"NV12 frame buffer");
        ComPtr<IMF2DBuffer> surface;
        BYTE* data=nullptr;
        LONG pitch=0;
        if (SUCCEEDED(buffer.As(&surface)) && SUCCEEDED(surface->Lock2D(&data,&pitch))) {
            if (pitch<Width || pitch>4096) { surface->Unlock2D(); throw std::runtime_error("Invalid NV12 surface pitch"); }
            Pixels(data,data+pitch*rows,pitch,rgba);
            surface->Unlock2D();
        } else {
            DWORD length=0;
            Check(buffer->Lock(&data,nullptr,&length),"NV12 buffer lock");
            if (length<static_cast<DWORD>(stride*rows*3/2)) {
                buffer->Unlock(); throw std::runtime_error("Truncated NV12 frame");
            }
            Pixels(data,data+stride*rows,stride,rgba);
            buffer->Unlock();
        }
    }
    template<class Fn> void Drain(Fn present) {
        for (unsigned n=0;n<8;++n) {
            ComPtr<IMFSample> sample;
            if (!(info.dwFlags&MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) {
                ComPtr<IMFMediaBuffer> buffer;
                Check(MFCreateSample(&sample),"Output sample");
                Check(MFCreateAlignedMemoryBuffer(info.cbSize,info.cbAlignment?info.cbAlignment-1:0,&buffer),"Output buffer");
                Check(sample->AddBuffer(buffer.Get()),"Attach output buffer");
            }
            MFT_OUTPUT_DATA_BUFFER out{};
            out.pSample=sample.Get();
            DWORD flags=0;
            const auto hr=mft->ProcessOutput(0,1,&out,&flags);
            if (out.pEvents) out.pEvents->Release();
            if (out.pSample!=sample.Get()) sample.Attach(out.pSample);
            if (hr==MF_E_TRANSFORM_NEED_MORE_INPUT) return;
            if (hr==MF_E_TRANSFORM_STREAM_CHANGE) { Select(); continue; }
            Check(hr,"H.264 output");
            if (sample && !(out.dwStatus&MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE)) present(sample.Get());
        }
        throw std::runtime_error("Decoder output did not drain");
    }
    template<class Fn> void Feed(std::span<const std::uint8_t> bytes,bool idr,Fn present) {
        ComPtr<IMFSample> sample;
        ComPtr<IMFMediaBuffer> buffer;
        const auto size=static_cast<DWORD>(bytes.size());
        Check(MFCreateSample(&sample),"Input sample");
        Check(MFCreateMemoryBuffer(size,&buffer),"Input buffer");
        BYTE* dst=nullptr;
        Check(buffer->Lock(&dst,nullptr,nullptr),"Input buffer lock");
        std::copy(bytes.begin(),bytes.end(),dst);
        buffer->Unlock();
        Check(buffer->SetCurrentLength(size),"Input buffer length");
        Check(sample->AddBuffer(buffer.Get()),"Attach input buffer");
        Check(sample->SetSampleTime(static_cast<LONGLONG>(next++)*333333),"Input sample time");
        Check(sample->SetSampleDuration(333333),"Input sample duration");
        if (idr) sample->SetUINT32(MFSampleExtension_CleanPoint,TRUE);
        auto hr=mft->ProcessInput(0,sample.Get(),0);
        if (hr==MF_E_NOTACCEPTING) { Drain(present); hr=mft->ProcessInput(0,sample.Get(),0); }
        Check(hr,"H.264 input");
        Drain(present);
    }
};
struct Audio {
    struct Slot { WAVEHDR header{}; std::array<std::uint8_t,a::PcmBytes> bytes{}; bool busy{}; };
    HWAVEOUT device{};
    std::array<Slot,12> slots{};
    unsigned written{},dropped{},underruns{},prerolls{},max_queued{};
    bool buffered{},playing{};
    explicit Audio(bool smooth=false,bool enabled=true) : buffered(smooth) {
        if(!enabled)return;
        WAVEFORMATEX format{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        if (waveOutOpen(&device,WAVE_MAPPER,&format,0,0,CALLBACK_NULL)!=MMSYSERR_NOERROR)
            throw std::runtime_error("Could not open the default Windows audio output");
        if (buffered) {
            const auto result=waveOutPause(device);
            if (result==MMSYSERR_NOTSUPPORTED) buffered=false;
            else if (result!=MMSYSERR_NOERROR) {
                waveOutClose(device);device=nullptr;
                throw std::runtime_error("Could not prime streamed audio");
            }
        }
    }
    ~Audio() {
        if(!device)return;
        waveOutReset(device);
        for (auto& s:slots) if (s.busy) waveOutUnprepareHeader(device,&s.header,sizeof(s.header));
        waveOutClose(device);
    }
    void Write(std::span<const std::uint8_t> pcm) {
        if (pcm.size()!=a::PcmBytes) throw std::runtime_error("Invalid streamed audio packet size");
        if (!device) return;
        unsigned queued=0;
        if (buffered) {
            for (auto& s:slots) {
                if (s.busy && (s.header.dwFlags&WHDR_DONE) &&
                    waveOutUnprepareHeader(device,&s.header,sizeof(s.header))==MMSYSERR_NOERROR) s.busy=false;
                queued+=s.busy;
            }
            if (playing && !queued) {
                if (waveOutPause(device)!=MMSYSERR_NOERROR) throw std::runtime_error("Could not re-prime streamed audio");
                playing=false;++underruns;
            }
        }
        // Keep CemuX's six-slot immediate playback; prime only the 3DS/DS PC path.
        const unsigned limit=buffered?slots.size():6;
        for (unsigned i=0;i<limit;++i) {
            auto& s=slots[i];
            if (s.busy) {
                if (waveOutUnprepareHeader(device,&s.header,sizeof(s.header))!=MMSYSERR_NOERROR) continue;
                s.busy=false;
            }
            std::copy(pcm.begin(),pcm.end(),s.bytes.begin());
            s.header={};
            s.header.lpData=reinterpret_cast<LPSTR>(s.bytes.data());
            s.header.dwBufferLength=static_cast<DWORD>(s.bytes.size());
            if (waveOutPrepareHeader(device,&s.header,sizeof(s.header))!=MMSYSERR_NOERROR)
                throw std::runtime_error("Could not prepare GamePad audio");
            s.busy=true;
            if (waveOutWrite(device,&s.header,sizeof(s.header))!=MMSYSERR_NOERROR)
                throw std::runtime_error("Could not play GamePad audio");
            ++written;
            if (buffered) {
                max_queued=std::max(max_queued,queued+1);
                if (!playing && queued+1>=3) {
                    if (waveOutRestart(device)!=MMSYSERR_NOERROR) throw std::runtime_error("Could not start buffered audio");
                    playing=true;++prerolls;
                }
            }
            return;
        }
        ++dropped;
    }
};

struct Canvas {
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ old{};
    LONG width{},height{};
    void Reset() {
        if (dc) { if (old) SelectObject(dc,old); DeleteDC(dc); }
        if (bitmap) DeleteObject(bitmap);
        dc=nullptr; bitmap=nullptr; old=nullptr;
    }
    ~Canvas() { Reset(); }
    bool Prepare(HDC target,LONG w,LONG h) {
        if (dc && w==width && h==height) return true;
        Reset();
        if (w<=0 || h<=0) return false;
        dc=CreateCompatibleDC(target);
        bitmap=CreateCompatibleBitmap(target,w,h);
        if (dc && bitmap) old=SelectObject(dc,bitmap);
        if (!old) { Reset(); return false; }
        width=w; height=h; return true;
    }
};
struct PairingRecord {
    std::string ip, code;
    bool operator==(const PairingRecord&) const = default;
};
bool LanAddress(const std::string& ip);
struct View {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    doubleshot::device::Client output;
    std::atomic_bool blue_mode{},blue_open{};
    std::atomic_bool native_passthrough{};
    unsigned blue_page{};int blue_selected=-1;std::uint64_t blue_poll{};
    bool blue_autoresume{},blue_latched{};
    HWND pair_dialog{};
    doubleshot::device::PhysicalHostLifetime blue_lifetime;
    doubleshot::device::GamePadShortcut shortcuts;
    doubleshot::device::PhysicalNeutral physical_neutral;
    unsigned physical_buttons{},physical_home_presses{},physical_menu_holds{},physical_native_home{},physical_motion_samples{};
    std::atomic_uint automatic_capture_mask{};
    std::atomic_uint capture_demand_updates{};
    bool blue_fixture{},blue_retried{},blue_usb_paused{};unsigned blue_auth_count{};
    std::uint64_t blue_test_started{};std::filesystem::path blue_test_report;
    std::array<std::optional<doubleshot::desktop::Endpoint>,3> blue_hosts;
    std::optional<doubleshot::desktop::Endpoint> blue_endpoint;
    bool physical_rumble_page{};
    POINT physical_last_touch{};
    doubleshot::setup::Editor physical_editor;
    bool physical_setup_contact{},physical_code_reveal{},physical_forget_confirm{};
#endif
    HWND window{};
    HWND address_field{},code_field{},connect_button{},forget_button{},setup_button{},controls_button{},rumble_button{};
    HWND controller_choice{},swap_buttons{},home_button{};
    HWND swap_xy{};
    HWND rumble_popup{};
    std::atomic_uint rumble_strength{50};
    std::atomic_bool stop{},active{},painting{},panel{},setup{true},motion_enabled{true},rumble_enabled{true},linked{};
    std::atomic_bool show_home{},mic_enabled{};
    std::atomic_bool azahar{};
    std::atomic_bool melonds{};
#ifdef CEMUX_ALLY_CAMERA
    std::atomic_bool camera_enabled{};
    std::atomic_int camera_state{};
#endif
    std::atomic_bool overlay_open{};
    std::atomic_int mic_state{};
    std::atomic_uint mic_level{};
    std::atomic_uint64_t home_until{};
    std::atomic_int sensor_state{};
    std::atomic_uint presents{},connection{},motor_requests{},motor_failures{};
    std::atomic_uint64_t pulse_until{},rumble_until{};
    std::mutex mutex;
    std::shared_ptr<const std::vector<std::uint32_t>> pixels;
    std::shared_ptr<const std::vector<std::uint8_t>> native_yuv;
    std::uint64_t native_yuv_stamp{},native_yuv_generation{},published_yuv_stamp{};
    std::wstring status=L"Waiting for the CemuX host...";
    std::wstring device_name=L"No controller detected";
    Canvas canvas;
    ctl::Bindings bindings=ctl::Default;
    ctl::Bindings raw_bindings=ctl::RawDefault;
    ctl::Bindings azahar_bindings=ctl::Default;
    ctl::Bindings azahar_raw_bindings=ctl::RawDefault;
    ctl::Bindings melonds_bindings=ctl::Default,melonds_raw_bindings=ctl::RawDefault;
    ctl::Motion motion;
    std::uint64_t sampled{};
    std::filesystem::path preferences,pairing,legacy_pairing,controller_preferences;
    std::string ip,code;
    std::array<PairingRecord,3> saved_hosts;
    std::array<std::optional<PairingRecord>,3> host_drafts;
    std::array<HWND,3> host_tabs{};
    HWND import_pairing_button{};
    unsigned host_tab{};
    bool use_saved_hosts{};
    std::array<std::filesystem::path,nfc::FamilyCount> nfc_preferences,nfc_folders;
    std::array<unsigned,nfc::FamilyCount> nfc_slots{0,0,3,1};
    nfc::Family nfc_family=nfc::Family::Amiibo;
    std::vector<std::filesystem::path> amiibo_files;
    a::Bytes amiibo_to_send;
    std::filesystem::path amiibo_write_path;
    std::atomic_uint figure_write_caps{};
    unsigned SkySlotCount() const {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(blue_mode&&!melonds)return nfc::MaxSlots;
#endif
        return (figure_write_caps&nfc::Skylanders16)?nfc::MaxSlots:1;
    }
    struct SkyMount { std::filesystem::path path; a::Bytes bytes; };
    std::array<SkyMount,nfc::MaxSlots> sky_mounts;
    std::array<SkyMount,7> dimensions_mounts;
    std::array<SkyMount,9> infinity_mounts;
    bool infinity_grid{};
    std::array<std::uint8_t,10> dimensions_colors{};
    std::optional<std::array<unsigned,2>> dimensions_to_move;
    std::atomic_bool dimensions_pending{};
    bool dimensions_grid{};
    int dimensions_moving=-1;
    bool sky_slots_open{};
    bool amiibo_open{},nfc_categories{},nfc_paths{};
    std::array<std::filesystem::path,4> nfc_browser_dirs;
    std::vector<unsigned char> amiibo_kinds; // 0 file, 1 folder, 2 parent.
    std::size_t amiibo_start{};
    POINT amiibo_press{};
    int amiibo_row=-1;
    std::atomic_int amiibo_result{};
    std::atomic_uint64_t amiibo_message_until{};
    std::unique_ptr<ctl::Device> device;
    std::vector<ctl::Device::Choice> choices;
    ctl::DeviceState pad_state;
    std::uint64_t refresh_choices_at{};
    std::uint32_t bind_previous{};
    bool motor{};
    int selected=-1;
    bool touch{},pending_tap{},return_from_connection{};
    UINT32 pointer{};
    unsigned x=2048,y=2048;
    void Changed() {
        if (window && !painting.exchange(true) && !PostMessageW(window,NewPicture,0,0)) painting=false;
    }
    void Status(std::wstring s) {
        { std::lock_guard lock(mutex); status=std::move(s); }
        Changed();
    }
    void AmiiboStatus(int result) {
        amiibo_result=result;
        amiibo_message_until=result==int(nfc::Result::Scanned)?0:a::Now()+4000000;
        Changed();
    }
    bool EditsAzaharBindings() const {
#ifdef DOUBLE_SHOT_AZAHAR
        return azahar || (!linked && (host_tab==1 || host_tab==2));
#else
        return false;
#endif
    }
    std::filesystem::path RumblePath() const {
        return preferences.empty()?std::filesystem::path{}:preferences.parent_path()/L"Double-Shot-rumble.txt";
    }
    void LoadRumble() {
        std::ifstream file(RumblePath()); unsigned strength{};
        if (file>>strength && strength<=100) rumble_strength=strength;
    }
    void SaveRumble() {
        const auto path=RumblePath(); if(path.empty()) return;
        auto temp=path; temp+=L".tmp";
        std::ofstream file(temp); file<<rumble_strength.load()<<'\n'; file.close();
        if(file) MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    }
    std::filesystem::path OptionsPath() const {
        return preferences.empty()?std::filesystem::path{}:preferences.parent_path()/L"Double-Shot-options.txt";
    }
    void LoadOptions() {
        std::ifstream input(OptionsPath());
        a::Options options;
        if(!a::Options::Read(input,options)) return;
        show_home=options.home;mic_enabled=options.microphone;mic_state=options.microphone?1:0;
#ifdef CEMUX_ALLY_CAMERA
        camera_enabled=options.camera;camera_state=options.camera?1:0;
#endif
    }
    bool SaveOptions() {
        const auto path=OptionsPath();if(path.empty()) return true;
        auto temp=path;temp+=L".tmp";
        std::ofstream output(temp);
        a::Options options{show_home.load(),mic_enabled.load(),
#ifdef CEMUX_ALLY_CAMERA
            camera_enabled.load()
#else
            false
#endif
        };
        options.Write(output);output.close();
        const bool saved=output && MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
        if(!saved) Status(L"Options changed for this run, but could not be saved.");
        return saved;
    }
    bool CanEditBindings() const { return true; }
    ctl::Bindings& Bindings(bool raw,bool for_azahar) {
        if (for_azahar && (melonds || (!linked && host_tab==2)))
            return raw?melonds_raw_bindings:melonds_bindings;
        return for_azahar?(raw?azahar_raw_bindings:azahar_bindings):(raw?raw_bindings:bindings);
    }
    std::filesystem::path BindingsPath(bool raw,bool for_azahar) const {
        if (preferences.empty()) return {};
        if (HostProfile && !for_azahar)
            return preferences.parent_path()/(raw?L"Double-Shot-CemuX-raw-controls.txt":L"Double-Shot-CemuX-controls.txt");
        if (for_azahar && (melonds || (!linked && host_tab==2)))
            return preferences.parent_path()/(raw?L"Double-Shot-melonDSX-raw-controls.txt":L"Double-Shot-melonDSX-controls.txt");
        if (for_azahar) return preferences.parent_path()/
            (raw?L"Double-Shot-AzaharX-raw-controls.txt":L"Double-Shot-AzaharX-controls.txt");
        if (!raw) return preferences;
        return preferences.parent_path()/L"GamePad-Link-raw-controls.txt";
    }
    void LoadBindings(bool raw=false,bool for_azahar=false) {
        std::ifstream file(BindingsPath(raw,for_azahar));
        ctl::Bindings read{};
        for (auto& b:read) if (!(file>>b)) return;
        std::string extra;
        if (file>>extra || !ctl::Valid(read,raw?32:16)) return;
        Bindings(raw,for_azahar)=read;
    }
    void SaveBindings(bool raw=false,bool for_azahar=false) {
        const auto target=BindingsPath(raw,for_azahar);
        if (target.empty()) return;
        auto temp=target; temp+=L".tmp";
        std::ofstream file(temp);
        {
            std::lock_guard lock(mutex);
            for (auto b:Bindings(raw,for_azahar)) file<<b<<' ';
            file<<'\n';
        }
        file.close();
        if (!file || !MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            MessageBoxW(window,L"Controls changed for this run, but could not be saved.",L"GamePad controls",MB_OK);
    }
    void SaveController() {
        if (!device || controller_preferences.empty()) return;
        const auto path=device->SelectedPath();
        device->SetPreferredPath(path);
        std::ofstream file(controller_preferences,std::ios::trunc);
        file<<path<<'\n';
    }
    void LoadController() {
        if (!device || controller_preferences.empty()) return;
        std::ifstream file(controller_preferences);
        std::string path;
        if (std::getline(file,path) && path.size()<1024) device->SetPreferredPath(std::move(path));
    }
    static std::filesystem::path PairingFor(const std::filesystem::path& base,unsigned is_azahar) {
        return base.parent_path()/(is_azahar==2?L"Double-Shot-melonDSX-pairing.bin":is_azahar?L"Double-Shot-AzaharX-pairing.bin":
                                               L"Double-Shot-CemuX-pairing.bin");
    }
    std::filesystem::path PairingFor(unsigned is_azahar) const { return PairingFor(pairing,is_azahar); }
    bool WritePairing(const std::filesystem::path& target, const PairingRecord& data) {
        const auto plain=data.ip+"\n"+data.code;
        DATA_BLOB input{static_cast<DWORD>(plain.size()),reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))},output{};
        if (!CryptProtectData(&input,L"GamePad Link",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output)) return false;
        auto temp=target; temp+=L".tmp";
        std::ofstream file(temp,std::ios::binary);
        file.write(reinterpret_cast<const char*>(output.pbData),output.cbData);
        LocalFree(output.pbData);
        file.close();
        return file && MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    }
    void SavePairing(unsigned is_azahar) {
        PairingRecord current;
        {
            std::lock_guard guard(mutex);
#ifdef DOUBLE_SHOT_AZAHAR
            current=saved_hosts[is_azahar];
#else
            current={ip,code};
#endif
        }
        if (current.ip.empty() || current.code.empty()) return;
#ifdef DOUBLE_SHOT_AZAHAR
        if (!WritePairing(PairingFor(is_azahar),current) || !WritePairing(pairing,current))
            Status(L"Connected, but the pairing could not be saved.");
        if (!setup) {
#ifdef DOUBLE_SHOT_AZAHAR
            { std::lock_guard guard(mutex); host_drafts[is_azahar]=current; }
#endif
            SetWindowTextA(address_field,current.ip.c_str());
            SetWindowTextA(code_field,current.code.c_str());
        }
#else
        (void)is_azahar;
        WritePairing(pairing,current);
#endif
    }
    PairingRecord ReadPairing(const std::filesystem::path& path) {
        std::error_code ec;
        const auto size=std::filesystem::file_size(path,ec);
        if (ec || !size || size>4096) return {};
        a::Bytes packed(static_cast<std::size_t>(size));
        std::ifstream f(path,std::ios::binary);
        if (!f.read(reinterpret_cast<char*>(packed.data()),static_cast<std::streamsize>(packed.size()))) return {};
        DATA_BLOB in{static_cast<DWORD>(packed.size()),packed.data()},out{};
        if (!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out)) return {};
        const std::string data(reinterpret_cast<const char*>(out.pbData),out.cbData);
        SecureZeroMemory(out.pbData,out.cbData); LocalFree(out.pbData);
        const auto split=data.find('\n');
        if (split==std::string::npos || split>15 || !LanAddress(data.substr(0,split))) return {};
        try { a::ParseKey(data.substr(split+1)); return {data.substr(0,split),data.substr(split+1)}; }
        catch (...) { return {}; }
    }
    void LoadPairing() {
        const auto entry=ReadPairing(pairing);
        if (!entry.ip.empty()) { ip=entry.ip; code=entry.code; }
#ifdef DOUBLE_SHOT_AZAHAR
        for (unsigned i=0;i<saved_hosts.size();++i) {
            auto profile=ReadPairing(PairingFor(i));
            if (!profile.ip.empty()) saved_hosts[i]=std::move(profile);
        }
        if (ip.empty()) for (const auto& saved:saved_hosts) {
            if (!saved.ip.empty()) { ip=saved.ip; code=saved.code; break; }
        }
#endif
    }
};
void ReadMotion(View& v) {
    using namespace winrt::Windows::Devices::Sensors;
    try {
        winrt::init_apartment();
        struct Apartment { ~Apartment(){winrt::uninit_apartment();} } apartment;
        Accelerometer accel{nullptr}; Gyrometer gyro{nullptr};
        while (!v.stop) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            if(v.blue_mode||v.output.Enabled()){std::this_thread::sleep_for(std::chrono::milliseconds(8));continue;}
#endif
            if (v.motion_enabled && v.active && !v.panel) {
                if (!accel || !gyro) {
                    accel=Accelerometer::GetDefault(); gyro=Gyrometer::GetDefault();
                    if (!accel || !gyro) { v.sensor_state=-1; break; }
                    accel.ReportInterval(std::max(8u,accel.MinimumReportInterval()));
                    gyro.ReportInterval(std::max(8u,gyro.MinimumReportInterval()));
                }
                const auto ar=accel.GetCurrentReading();
                const auto gr=gyro.GetCurrentReading();
                if (ar && gr) {
                    constexpr auto rad=std::numbers::pi/180.0;
                    ctl::Motion sample;
                    sample.accel={ar.AccelerationX(),ar.AccelerationY(),ar.AccelerationZ()};
                    sample.gyro={gr.AngularVelocityX()*rad,gr.AngularVelocityY()*rad,gr.AngularVelocityZ()*rad};
                    {
                        std::lock_guard lock(v.mutex);
                        v.motion=sample; v.sampled=a::Now();
                    }
                    v.sensor_state=1;
                }
            } else if (accel || gyro) {
                accel.ReportInterval(0); gyro.ReportInterval(0);
                accel=nullptr; gyro=nullptr;
                std::lock_guard lock(v.mutex); v.sampled=0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    } catch (...) { v.sensor_state=-1; }
}
constexpr RECT FitCanvas(RECT bounds,bool bottom=false) {
    const auto w=std::max(0L,bounds.right),h=std::max(0L,bounds.bottom-(Overlay?0:78));
    const LONG wide=bottom?a::BottomWidth:Width, high=bottom?a::BottomHeight:Height;
    const auto dw=std::min(w,h*wide/high), dh=dw*high/wide;
    const auto x=(w-dw)/2,y=(Overlay?0:50)+(h-dh)/2;
    return {x,y,x+dw,y+dh};
}
RECT Destination(HWND window,bool bottom=false) {
    RECT bounds{};
    GetClientRect(window,&bounds);
    return FitCanvas(bounds,bottom);
}
RECT FrameDestination(RECT bounds,bool bottom,bool physicalGamePad=false) {
    // Physical3DS/DS uses the entire visible panel. Keep Handheld PC fitting
    // unchanged, and use this same destination for the inverse touch mapping.
    return physicalGamePad&&bottom?bounds:FitCanvas(bounds,bottom);
}
RECT InputBounds(View& view) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(view.output.Enabled())return {0,0,854,480};
#endif
    RECT bounds{};GetClientRect(view.window,&bounds);return bounds;
}
bool PaintFrame(HDC dc,RECT bounds,const std::vector<std::uint32_t>& pixels,bool bottom=false,bool physicalGamePad=false) {
    const LONG wide=bottom?a::BottomWidth:Width, high=bottom?a::BottomHeight:Height;
    if (pixels.size()!=static_cast<std::size_t>(wide)*high) return false;
    const auto dest=FrameDestination(bounds,bottom,physicalGamePad);
    if (dest.right<=dest.left || dest.bottom<=dest.top) return false;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),wide,-high,1,32,BI_RGB,0,0,0,0,0};
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    POINT origin{};
    GetBrushOrgEx(dc,&origin);
    const auto previous=SetStretchBltMode(dc,HALFTONE);
    SetBrushOrgEx(dc,0,0,nullptr);
#endif
    const auto painted=StretchDIBits(dc,dest.left,dest.top,dest.right-dest.left,dest.bottom-dest.top,0,0,
        wide,high,pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY)!=static_cast<int>(GDI_ERROR);
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    if (previous) SetStretchBltMode(dc,previous);
    SetBrushOrgEx(dc,origin.x,origin.y,nullptr);
#endif
    return painted;
}
void FitToWorkArea(HWND window,RECT r) {
    MONITORINFO info{}; info.cbSize=sizeof(info);
    if (!GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&info)) return;
    const auto& w=info.rcWork;
    const auto width=std::min(r.right-r.left,w.right-w.left);
    const auto height=std::min(r.bottom-r.top,w.bottom-w.top);
    if (width<=0 || height<=0) return;
    SetWindowPos(window,nullptr,std::clamp(r.left,w.left,w.right-width),
        std::clamp(r.top,w.top,w.bottom-height),width,height,SWP_NOACTIVATE|SWP_NOZORDER);
}
void FillDisplay(HWND window,RECT reference) {
    MONITORINFO info{}; info.cbSize=sizeof(info);
    if (!GetMonitorInfoW(MonitorFromRect(&reference,MONITOR_DEFAULTTONEAREST),&info)) return;
    const auto& r=info.rcMonitor;
    SetWindowPos(window,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOACTIVATE|SWP_NOZORDER);
}
RECT ControlRow(RECT bounds,unsigned index) {
    const LONG col=bounds.right/2;
    const LONG step=std::max(20L,(bounds.bottom-154)/8);
    const LONG x=12+static_cast<LONG>(index/8)*col;
    const LONG y=101+static_cast<LONG>(index%8)*step;
    return {x,y,x+col-24,y+step-3};
}
void PutText(HDC dc,RECT r,const std::wstring& s,COLORREF rgb) {
    SetTextColor(dc,rgb);
    SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,s.c_str(),-1,&r,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
}
LRESULT CALLBACK RumbleWindow(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* view = reinterpret_cast<View*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        view = static_cast<View*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(view));
    }
    if (view && message == WM_HSCROLL) {
        const auto slider = GetDlgItem(window,1);
        const auto strength = static_cast<unsigned>(SendMessageW(slider,TBM_GETPOS,0,0));
        view->rumble_strength = std::min(strength,100u);
        view->SaveRumble();
        SetWindowTextW(GetDlgItem(window,2),(L"Strength: " + std::to_wstring(view->rumble_strength.load()) +
            L"% (50% = original; 100% = maximum)").c_str());
        return 0;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && (LOWORD(wparam)==IDOK || LOWORD(wparam)==IDCANCEL))) {
        DestroyWindow(window); return 0;
    }
    if (view && message == WM_NCDESTROY && view->rumble_popup == window) view->rumble_popup = nullptr;
    return DefWindowProcW(window,message,wparam,lparam);
}
void ShowRumbleStrength(View& view) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(view.output.Enabled()){view.physical_rumble_page=!view.physical_rumble_page;view.overlay_open=false;view.Changed();return;}
#endif
    if (view.rumble_popup) { SetForegroundWindow(view.rumble_popup); return; }
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&controls)) return;
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.lpfnWndProc=RumbleWindow; cls.hInstance=instance; cls.lpszClassName=L"DoubleShotRumbleStrength";
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW); cls.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
    RECT owner{}; GetWindowRect(view.window,&owner);
    view.rumble_popup=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"Double Shot - Rumble strength",
        WS_CAPTION|WS_SYSMENU,owner.left+30,owner.top+50,440,175,view.window,nullptr,instance,&view);
    if (!view.rumble_popup) return;
    const auto label=CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE,16,12,405,24,
        view.rumble_popup,reinterpret_cast<HMENU>(2),instance,nullptr);
    const auto slider=CreateWindowW(TRACKBAR_CLASSW,L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|TBS_AUTOTICKS,
        12,42,405,40,view.rumble_popup,reinterpret_cast<HMENU>(1),instance,nullptr);
    (void)label;
    SendMessageW(slider,TBM_SETRANGE,TRUE,MAKELPARAM(0,100));
    SendMessageW(slider,TBM_SETTICFREQ,10,0);
    SendMessageW(slider,TBM_SETPOS,TRUE,view.rumble_strength.load());
    CreateWindowW(L"BUTTON",L"Close",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,320,92,90,28,
        view.rumble_popup,reinterpret_cast<HMENU>(IDOK),instance,nullptr);
    SendMessageW(view.rumble_popup,WM_HSCROLL,0,0);
    ShowWindow(view.rumble_popup,SW_SHOW);
}
constexpr auto OverlayCommands=[] {
#ifdef CEMUX_ALLY_CAMERA
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    return std::array<UINT,9>{ShowConnection,ShowControls,ToggleHome,ToggleMic,SetNfcPaths,ToggleCamera,RumbleStrength,PhysicalGamePad,WM_CLOSE};
#else
    return std::array<UINT,8>{ShowConnection,ShowControls,ToggleHome,ToggleMic,SetNfcPaths,ToggleCamera,RumbleStrength,WM_CLOSE};
#endif
#else
    if constexpr (AmiiboPicker) return std::array<UINT,7>{ShowConnection,ShowControls,ToggleHome,ToggleMic,SetNfcPaths,RumbleStrength,WM_CLOSE};
    else return std::array<UINT,6>{ShowConnection,ShowControls,ToggleHome,ToggleMic,RumbleStrength,WM_CLOSE};
#endif
}();
struct OverlayRects {
    RECT menu,home,panel,heading,status,amiibo,picker,pickerTitle,pickerFooter;
    std::array<RECT,OverlayCommands.size()> rows;
    LONG inset, rowHeight;
    std::size_t visible;
};
OverlayRects OverlayAreas(HWND window,RECT r) {
    const auto dpi=GetPropW(window,L"DoubleShotPhysicalOutput")?96:GetDpiForWindow(window);
    const auto px=[&](int n){return static_cast<LONG>(MulDiv(n,dpi?static_cast<int>(dpi):96,96));};
    const auto gap=px(8), chip=px(28), right=r.right-gap, homeSize=px(42);
    const auto homeLeft=(r.right-homeSize)/2, homeBottom=r.bottom-gap;
    const auto head=gap+chip+px(6), top=head+px(39), bottom=top+px(35)*static_cast<LONG>(OverlayCommands.size());
    const auto panelRight=std::min(right,gap+px(318));
    const auto rowHeight=px(35), pickerTop=head+px(39);
    const auto visible=std::clamp((homeBottom-homeSize-gap-pickerTop-px(35))/rowHeight,1L,8L);
    const auto footer=pickerTop+visible*rowHeight, pickerRight=std::min(right,gap+px(360));
    OverlayRects a{{gap,gap,gap+px(40),gap+chip},
        {homeLeft,homeBottom-homeSize,homeLeft+homeSize,homeBottom},{gap,head,panelRight,bottom+px(32)},
        {gap+px(12),head,panelRight-px(12),top},
        {gap+px(9),bottom,panelRight-px(9),bottom+px(30)},
        {gap,homeBottom-homeSize,gap+homeSize,homeBottom},
        {gap,head,pickerRight,footer+px(34)},{gap+px(12),head,pickerRight,pickerTop},
        {gap,footer,pickerRight,footer+px(34)},{},px(9),rowHeight,static_cast<std::size_t>(visible)};
    for (unsigned i=0;i<a.rows.size();++i) {
        const auto y=top+px(35)*static_cast<LONG>(i);
        a.rows[i]={gap,y,panelRight,y+px(35)};
    }
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    const auto* view=reinterpret_cast<View*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if(view&&view->blue_mode){
        a.menu={24,16,144,50};a.picker={24,70,r.right-24,r.bottom-50};
        a.pickerTitle={38,78,r.right-38,110};a.pickerFooter={24,r.bottom-86,r.right-24,r.bottom-50};
        a.rowHeight=35;a.inset=12;a.visible=std::size_t(std::max(1L,(a.pickerFooter.top-a.pickerTitle.bottom)/a.rowHeight));
        if(view->linked&&!view->setup&&!view->panel&&!view->blue_open&&!view->amiibo_open&&!view->overlay_open)
            a.menu=a.home=a.amiibo={0,0,0,0};
    }
#endif
    return a;
}
HRESULT CreateNfcFolderDialog(ComPtr<IFileOpenDialog>& dialog) {
    auto hr=CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog));
    FILEOPENDIALOGOPTIONS options{};
    if (SUCCEEDED(hr)) hr=dialog->GetOptions(&options);
    if (SUCCEEDED(hr)) hr=dialog->SetOptions(options|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR);
    return hr;
}
void PickAmiiboFolder(View& v,nfc::Family family) {
    const auto index=FamilyIndex(family);
    const auto title=std::wstring(L"Choose the ")+NfcNames[index]+L" folder on this PC";
    ComPtr<IFileOpenDialog> dialog;
    auto hr=CreateNfcFolderDialog(dialog);
    if (SUCCEEDED(hr)) hr=dialog->SetTitle(title.c_str());
    if (SUCCEEDED(hr) && !v.nfc_folders[index].empty()) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(v.nfc_folders[index].c_str(),nullptr,IID_PPV_ARGS(&folder))))
            dialog->SetFolder(folder.Get());
    }
    if (SUCCEEDED(hr)) {
        if (GetCapture()==v.window) ReleaseCapture();
        hr=dialog->Show(v.window);
        if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
    }
    ComPtr<IShellItem> item;
    if (SUCCEEDED(hr)) hr=dialog->GetResult(&item);
    PWSTR path=nullptr;
    if (SUCCEEDED(hr)) hr=item->GetDisplayName(SIGDN_FILESYSPATH,&path);
    if (SUCCEEDED(hr) && path) {
        v.nfc_folders[index]=path;v.nfc_browser_dirs[index].clear();v.amiibo_files.clear();v.amiibo_kinds.clear(); v.amiibo_start=0;
        auto temp=v.nfc_preferences[index]; temp+=L".tmp";
        std::ofstream file(temp,std::ios::binary|std::ios::trunc);
        const auto encoded=v.nfc_folders[index].u8string();
        file.write(reinterpret_cast<const char*>(encoded.data()),static_cast<std::streamsize>(encoded.size()));
        file.close();
        if (!file || !MoveFileExW(temp.c_str(),v.nfc_preferences[index].c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            v.AmiiboStatus(-4);
    } else v.AmiiboStatus(-6);
    CoTaskMemFree(path); v.Changed();
}
void LoadAmiiboList(View& v) {
    v.amiibo_files.clear();v.amiibo_kinds.clear(); v.amiibo_start=0; v.amiibo_row=-1;
    const auto& folder=v.nfc_folders[FamilyIndex(v.nfc_family)];
    if (folder.empty()) return;
    std::error_code ec;
    const auto options=std::filesystem::directory_options::skip_permission_denied;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.blue_mode){
        const auto root=std::filesystem::weakly_canonical(folder,ec);if(ec)return;
        auto& selected=v.nfc_browser_dirs[FamilyIndex(v.nfc_family)];
        auto current=selected.empty()?root:std::filesystem::weakly_canonical(selected,ec);
        const auto inside=[&](const auto& path){const auto relative=path.lexically_relative(root);return path==root||(!relative.empty()&&*relative.begin()!=L"..");};
        if(ec||!inside(current)||!std::filesystem::is_directory(current,ec)){ec.clear();current=root;}
        selected=current;std::vector<std::pair<std::filesystem::path,unsigned char>> entries;
        if(current!=root)entries.emplace_back(current.parent_path(),2);
        for(auto i=std::filesystem::directory_iterator(current,options,ec),end=decltype(i){};!ec&&i!=end&&entries.size()<4096;i.increment(ec)){
            std::error_code error;const auto canonical=std::filesystem::weakly_canonical(i->path(),error);if(error||!inside(canonical))continue;
            if(i->is_directory(error)){entries.emplace_back(i->path(),1);continue;}
            if(!i->is_regular_file(error))continue;
            const auto ext=i->path().extension().wstring();const auto is=[&](const wchar_t* s){return !_wcsicmp(ext.c_str(),s);};
            if(!(is(L".bin")||(v.nfc_family==nfc::Family::Amiibo&&(is(L".dat")||is(L".nfc")))||
                (v.nfc_family==nfc::Family::Skylanders&&(is(L".sky")||is(L".dump")||is(L".dmp")))))continue;
            const auto bytes=i->file_size(error);if(!error&&nfc::FigureSize(v.nfc_family,bytes))entries.emplace_back(i->path(),0);
        }
        std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.second!=b.second?a.second>b.second:_wcsicmp(a.first.filename().c_str(),b.first.filename().c_str())<0;});
        for(const auto& entry:entries){v.amiibo_files.push_back(entry.first);v.amiibo_kinds.push_back(entry.second);}return;
    }
#endif
    for (auto i=std::filesystem::recursive_directory_iterator(folder,options,ec),end=decltype(i){};
         !ec && i!=end && v.amiibo_files.size()<4096; i.increment(ec)) {
        std::error_code fileError;
        if (!i->is_regular_file(fileError)) continue;
        const auto ext=i->path().extension().wstring();
        const auto is=[&](const wchar_t* suffix){return !_wcsicmp(ext.c_str(),suffix);};
        if (!(is(L".bin") || (v.nfc_family==nfc::Family::Amiibo && (is(L".dat") || is(L".nfc"))) ||
            (v.nfc_family==nfc::Family::Skylanders && (is(L".sky") || is(L".dump") || is(L".dmp"))))) continue;
        const auto size=i->file_size(fileError);
        if (!fileError && nfc::FigureSize(v.nfc_family,size)) v.amiibo_files.push_back(i->path());
    }
    std::sort(v.amiibo_files.begin(),v.amiibo_files.end(),[](const auto& lhs,const auto& rhs) {
        const auto first=_wcsicmp(lhs.filename().c_str(),rhs.filename().c_str());
        return first==0?lhs<rhs:first<0;
    });
}
void ScrollAmiibo(View& v,const OverlayRects& a,int delta) {
    const auto max=v.amiibo_files.size()>a.visible?v.amiibo_files.size()-a.visible:0;
    v.amiibo_start=static_cast<std::size_t>(std::clamp(static_cast<int>(v.amiibo_start)+delta,0,static_cast<int>(max)));
    v.Changed();
}
void ScanAmiibo(View& v,std::optional<std::size_t> index) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.blue_mode&&index&&*index<v.amiibo_kinds.size()&&v.amiibo_kinds[*index]){
        v.nfc_browser_dirs[FamilyIndex(v.nfc_family)]=v.amiibo_files[*index];LoadAmiiboList(v);v.Changed();return;
    }
#endif
    if (!v.linked) { v.AmiiboStatus(-2); return; }
    if ((index && *index>=v.amiibo_files.size()) || v.amiibo_result==-1 || v.dimensions_pending) return;
    const auto savedSlot=v.nfc_slots[FamilyIndex(v.nfc_family)];
    const auto slot=v.azahar && v.nfc_family==nfc::Family::Infinity && savedSlot!=0?3u:savedSlot;
    if (slot>=nfc::Slots(v.nfc_family) ||
        (v.nfc_family==nfc::Family::Skylanders && slot && !(v.figure_write_caps&nfc::Skylanders16))) {
        v.AmiiboStatus(int(nfc::Result::NotReady)); return;
    }
    a::Bytes bytes{static_cast<std::uint8_t>(v.nfc_family),static_cast<std::uint8_t>(slot)};
    std::filesystem::path write_path;
    if (index) {
        const auto& path=v.amiibo_files[*index];
        if (v.figure_write_caps&nfc::Mask(v.nfc_family)) {
            if (!nfc::LocalFigureFile(path)) { v.AmiiboStatus(-10); return; }
            write_path=path;
        }
        std::ifstream file(path,std::ios::binary|std::ios::ate);
        const auto size=static_cast<std::streamoff>(file.tellg());
        if (size<0 || !nfc::FigureSize(v.nfc_family,static_cast<std::size_t>(size))) { v.AmiiboStatus(-3); return; }
        bytes.resize(2+static_cast<std::size_t>(size));
        file.seekg(0); file.read(reinterpret_cast<char*>(bytes.data()+2),size);
        if (!file) { v.AmiiboStatus(-3); return; }
    } else if (v.nfc_family==nfc::Family::Amiibo) return;
    {
        std::lock_guard lock(v.mutex);
        if (index && v.nfc_family!=nfc::Family::Amiibo) {
            for (unsigned i=0;i<nfc::Slots(v.nfc_family);++i) {
                const auto& mounted=v.nfc_family==nfc::Family::Skylanders?v.sky_mounts[i]:
                    v.nfc_family==nfc::Family::Infinity?v.infinity_mounts[i]:v.dimensions_mounts[i];
                if (i!=slot && !mounted.bytes.empty() &&
                    (nfc::SameFigure(v.nfc_family,mounted.bytes,std::span(bytes).subspan(2)) ||
                     _wcsicmp(mounted.path.lexically_normal().c_str(),v.amiibo_files[*index].lexically_normal().c_str())==0)) {
                    v.AmiiboStatus(int(nfc::Result::Busy)); return;
                }
            }
        }
        v.amiibo_to_send=std::move(bytes);
        v.amiibo_write_path=std::move(write_path);
        if (v.nfc_family==nfc::Family::Dimensions) v.dimensions_pending=true;
        v.AmiiboStatus(-1);
    }
    if (v.nfc_family==nfc::Family::Dimensions) { v.dimensions_grid=true; v.amiibo_row=-1; }
    else if (v.nfc_family==nfc::Family::Infinity) { v.infinity_grid=true; v.amiibo_row=-1; }
    else v.amiibo_open=false;
}
bool QueueDimensionsMove(View& v,unsigned from,unsigned to) {
    if (!v.linked || v.azahar || !(v.figure_write_caps&nfc::DimensionsPortal) || v.amiibo_result==-1 || v.dimensions_pending ||
        from>=7 || to>=7 || from==to) return false;
    std::lock_guard lock(v.mutex);
    if (v.dimensions_mounts[from].bytes.empty() || !v.dimensions_mounts[to].bytes.empty()) return false;
    v.dimensions_to_move=std::array{from,to};
    v.dimensions_pending=true;
    v.AmiiboStatus(-1);
    return true;
}
void CheckAutomaticFigureTap() {
    const auto scratch=std::filesystem::temp_directory_path()/
        (L"double-shot-nfc-check-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(a::Now()));
    if (!std::filesystem::create_directory(scratch))
        throw std::runtime_error("Could not create isolated NFC test directory");
    constexpr std::array sizes{532,1024,320,180};
    for (unsigned i=0;i<nfc::FamilyCount;++i) {
        const auto figure=scratch/(L"figure-"+std::to_wstring(i)+L".bin");
        const std::string fixture(sizes[i],'x');
        {
            std::ofstream file(figure,std::ios::binary);
            if (!file.write(fixture.data(),fixture.size()))
                throw std::runtime_error("Could not create NFC test figure");
        }
        View scan;
        scan.linked=true; scan.nfc_family=static_cast<nfc::Family>(i);
        scan.amiibo_files={figure}; scan.amiibo_open=true;
        scan.figure_write_caps=nfc::Mask(scan.nfc_family);
        ScanAmiibo(scan,0);
        const bool portal=scan.nfc_family==nfc::Family::Dimensions || scan.nfc_family==nfc::Family::Infinity;
        if (scan.amiibo_open!=portal || scan.amiibo_result!=-1 || scan.amiibo_write_path!=figure ||
            scan.amiibo_to_send.size()!=fixture.size()+2 || scan.amiibo_to_send[0]!=i ||
            !std::ranges::equal(fixture,std::span(scan.amiibo_to_send).subspan(2)))
            throw std::runtime_error("Figure tap did not queue write-back automatically");
        scan.figure_write_caps=0; scan.amiibo_result=0; scan.amiibo_open=true; scan.dimensions_pending=false;
        ScanAmiibo(scan,0);
        if (scan.amiibo_open!=portal || scan.amiibo_result!=-1 || !scan.amiibo_write_path.empty())
            throw std::runtime_error("Legacy host figure scan did not stay read-only");
        if (scan.nfc_family==nfc::Family::Skylanders) {
            scan.amiibo_result=0; scan.amiibo_to_send.clear();
            scan.nfc_slots[i]=15;
            ScanAmiibo(scan,0);
            if (!scan.amiibo_to_send.empty()) throw std::runtime_error("Legacy host accepted slot 16");
            scan.figure_write_caps=nfc::Mask(scan.nfc_family)|nfc::Skylanders16;
            scan.amiibo_result=0;
            ScanAmiibo(scan,0);
            if (scan.amiibo_to_send[1]!=15) throw std::runtime_error("Slot 16 not sent");
            scan.amiibo_to_send.clear(); scan.amiibo_result=0;
            scan.sky_mounts[0]={figure,a::Bytes(1024,'x')};
            ScanAmiibo(scan,0);
            if (!scan.amiibo_to_send.empty()) throw std::runtime_error("Duplicate figure accepted");
        }
        std::filesystem::remove(figure);
    }
    std::filesystem::remove(scratch);
    std::cout<<"All four figure types queue write-back with a single tap; legacy scans stay read-only.\n";
}
void OverlayShade(HDC dc,RECT r,COLORREF color,BYTE opacity) {
    HDC tint=CreateCompatibleDC(dc);
    if (!tint) return;
    HBITMAP pixel=CreateCompatibleBitmap(dc,1,1);
    if (pixel) {
        const auto old=SelectObject(tint,pixel);
        SetPixelV(tint,0,0,color);
        AlphaBlend(dc,r.left,r.top,r.right-r.left,r.bottom-r.top,tint,0,0,1,1,{AC_SRC_OVER,0,opacity,0});
        SelectObject(tint,old); DeleteObject(pixel);
    }
    DeleteDC(tint);
}
void Gloss(HDC dc,RECT r,COLORREF top,COLORREF bottom) {
    const auto vertex=[](LONG x,LONG y,COLORREF c) {
        return TRIVERTEX{x,y,static_cast<COLOR16>(GetRValue(c)*256),static_cast<COLOR16>(GetGValue(c)*256),
            static_cast<COLOR16>(GetBValue(c)*256),0};
    };
    TRIVERTEX v[]{vertex(r.left,r.top,top),vertex(r.right,r.bottom,bottom)};
    GRADIENT_RECT part{0,1};
    GradientFill(dc,v,2,&part,1,GRADIENT_FILL_RECT_V);
}
void HomeBadge(HDC dc,RECT r) {
    const auto x=[&](LONG n){return r.left+(r.right-r.left)*n/48;};
    const auto y=[&](LONG n){return r.top+(r.bottom-r.top)*n/48;};
    const auto saved=SaveDC(dc);
    SelectObject(dc,GetStockObject(NULL_PEN));
    const auto circle=[&](LONG inset,COLORREF color) {
        const auto brush=CreateSolidBrush(color);
        const auto old=SelectObject(dc,brush);
        Ellipse(dc,x(inset),y(inset),x(48-inset),y(48-inset));
        SelectObject(dc,old); DeleteObject(brush);
    };
    circle(1,RGB(198,209,217)); circle(5,RGB(73,89,100)); circle(7,RGB(248,251,253));
    const POINT house[]{{x(12),y(24)},{x(24),y(13)},{x(36),y(24)},{x(33),y(24)},
        {x(33),y(34)},{x(15),y(34)},{x(15),y(24)}};
    const auto blue=CreateSolidBrush(RGB(50,156,214));
    const auto old=SelectObject(dc,blue);
    Polygon(dc,house,static_cast<int>(std::size(house)));
    SelectObject(dc,old); DeleteObject(blue);
    const RECT window{x(21),y(25),x(27),y(31)};
    FillRect(dc,&window,static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    RestoreDC(dc,saved);
}
void AmiiboBadge(HDC dc,RECT r) {
    const auto state=SaveDC(dc);
    SelectObject(dc,GetStockObject(WHITE_BRUSH));
    SelectObject(dc,GetStockObject(BLACK_PEN));
    InflateRect(&r,-2,-2);
    Ellipse(dc,r.left,r.top,r.right,r.bottom);
    const auto font=CreateFontW(-(r.bottom-r.top)*2/5,0,0,0,FW_BOLD,0,0,0,
        DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    if (font) SelectObject(dc,font);
    SetTextColor(dc,RGB(0,0,0)); SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,L"NFC",3,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    RestoreDC(dc,state);
    if (font) DeleteObject(font);
}
RECT SkySlotRect(const OverlayRects& a,unsigned slot) {
    const auto w=(a.picker.right-a.picker.left-2*a.inset)/4;
    const auto h=(a.pickerFooter.top-a.pickerTitle.bottom)/4;
    const auto x=a.picker.left+a.inset+static_cast<LONG>(slot%4)*w;
    const auto y=a.pickerTitle.bottom+static_cast<LONG>(slot/4)*h;
    return {x,y,x+w,y+h};
}
RECT DimensionsSlotRect(const OverlayRects& a,unsigned slot) {
    constexpr std::array<std::array<LONG,4>,7> cells{{
        {0,38,44,57},{36,3,64,29},{56,38,100,57},
        {0,59,44,78},{0,80,44,99},{56,59,100,78},{56,80,100,99}}};
    const auto& c=cells[slot];
    const auto w=a.picker.right-a.picker.left-2*a.inset;
    const auto h=a.pickerFooter.top-a.pickerTitle.bottom;
    return {a.picker.left+a.inset+w*c[0]/100,a.pickerTitle.bottom+h*c[1]/100,
        a.picker.left+a.inset+w*c[2]/100,a.pickerTitle.bottom+h*c[3]/100};
}
RECT InfinitySlotRect(const OverlayRects& a,unsigned slot,bool azahar) {
    const auto w=a.picker.right-a.picker.left-2*a.inset;
    const auto h=a.pickerFooter.top-a.pickerTitle.bottom;
    LONG left{},right{},top{},bottom{};
    if (azahar) { left=slot==0?0:52; right=left+48; top=15; bottom=85; }
    else if (slot<3) { left=17; right=83; top=static_cast<LONG>(slot)*13; bottom=top+12; }
    else { left=slot<6?0:52; right=left+48; top=43+static_cast<LONG>((slot-3)%3)*19; bottom=top+18; }
    return {a.picker.left+a.inset+w*left/100,a.pickerTitle.bottom+h*top/100,
        a.picker.left+a.inset+w*right/100,a.pickerTitle.bottom+h*bottom/100};
}
void PaintAmiibo(View& v,HDC dc,const OverlayRects& a) {
    constexpr auto ink=RGB(45,68,84),blue=RGB(34,129,183);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(!v.blue_mode)
#endif
    AmiiboBadge(dc,a.amiibo);
    if (v.amiibo_open) {
        const auto state=SaveDC(dc);
        const auto clip=CreateRoundRectRgn(a.picker.left,a.picker.top,a.picker.right,a.picker.bottom,16,16);
        if (clip) { SelectClipRgn(dc,clip); DeleteObject(clip); }
        Gloss(dc,a.picker,RGB(250,253,255),RGB(223,235,243));
        auto header=a.picker; header.bottom=a.pickerTitle.bottom;
        Gloss(dc,header,RGB(234,249,255),RGB(183,226,249));
        const auto index=FamilyIndex(v.nfc_family);
        const auto slot=v.nfc_slots[index];
        const auto* label=v.nfc_family==nfc::Family::Infinity?(v.azahar?(slot==0?L"Play Set":L"Character"):InfinitySlots[slot]):
            v.nfc_family==nfc::Family::Dimensions?DimensionsSlots[slot]:L"";
        const bool dimensionsGrid=!v.nfc_categories && v.dimensions_grid && v.nfc_family==nfc::Family::Dimensions;
        const bool infinityGrid=!v.nfc_categories && v.infinity_grid && v.nfc_family==nfc::Family::Infinity;
        auto title=v.nfc_categories?(v.nfc_paths?L"Set NFC paths":L"NFC"):
            dimensionsGrid?std::wstring(v.dimensions_moving>=0?L"Move: tap empty spot":L"LEGO Toy Pad"):
            infinityGrid?std::wstring(L"Disney Infinity base"):
            std::wstring(v.nfc_family==nfc::Family::Amiibo?L"Scan ":L"Place ")+NfcNames[index];
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(v.blue_mode&&!v.nfc_categories&&!dimensionsGrid&&!infinityGrid&&!v.sky_slots_open){
            std::error_code error;const auto relative=std::filesystem::relative(v.nfc_browser_dirs[index],v.nfc_folders[index],error);
            title=std::wstring(NfcNames[index])+(error||relative.empty()||relative==L"."?L"":L" / "+relative.wstring());
        }
#endif
        auto titleRect=a.pickerTitle;
        if (!dimensionsGrid && !infinityGrid && !v.nfc_categories && nfc::Slots(v.nfc_family)>1) {
            auto slotRect=titleRect; slotRect.left=a.picker.left+(a.picker.right-a.picker.left)*3/5;
            titleRect.right=slotRect.left;
            PutText(dc,slotRect,v.nfc_family==nfc::Family::Skylanders?
                L"Slot "+std::to_wstring(slot+1)+L" / 16 >":std::wstring(label)+L" >",blue);
        }
        PutText(dc,titleRect,title,ink);
        const auto& folder=v.nfc_folders[index];
        const auto last=std::min(v.amiibo_start+a.visible,v.amiibo_files.size());
        const bool skyGrid=!v.nfc_categories && v.sky_slots_open && v.nfc_family==nfc::Family::Skylanders;
        if (skyGrid) {
            std::array<View::SkyMount,nfc::MaxSlots> mounts;
            { std::lock_guard lock(v.mutex); mounts=v.sky_mounts; }
            const unsigned count=v.SkySlotCount();
            for (unsigned i=0;i<count;++i) {
                auto cell=SkySlotRect(a,i);
                InflateRect(&cell,-2,-2);
                Gloss(dc,cell,i==slot?RGB(183,226,249):RGB(237,246,250),RGB(223,235,243));
                PutText(dc,cell,std::to_wstring(i+1)+L"  "+
                    (mounts[i].path.empty()?L"Empty":mounts[i].path.stem().wstring()),ink);
            }
        }
        if (dimensionsGrid) {
            std::array<View::SkyMount,7> mounts;
            std::array<std::uint8_t,10> colors;
            { std::lock_guard lock(v.mutex); mounts=v.dimensions_mounts; colors=v.dimensions_colors; }
            for (unsigned i=0;i<7;++i) {
                auto cell=DimensionsSlotRect(a,i);
                const bool selected=i==slot || static_cast<int>(i)==v.dimensions_moving;
                Gloss(dc,cell,selected?RGB(174,222,249):RGB(242,249,252),selected?RGB(186,219,238):RGB(222,234,243));
                const auto pen=CreatePen(PS_SOLID,selected?3:1,selected?blue:RGB(162,190,207));
                const auto old=SelectObject(dc,pen); const auto brush=SelectObject(dc,GetStockObject(NULL_BRUSH));
                RoundRect(dc,cell.left,cell.top,cell.right,cell.bottom,12,12);
                SelectObject(dc,brush); SelectObject(dc,old); DeleteObject(pen);
                const auto pad=nfc::DimensionsPads[i]-1;
                if (colors[0]&(1u<<pad)) {
                    const auto glow=CreateSolidBrush(RGB(colors[1+pad*3],colors[2+pad*3],colors[3+pad*3]));
                    const RECT band{cell.left+4,cell.top+2,cell.right-4,cell.top+5};
                    FillRect(dc,&band,glow); DeleteObject(glow);
                }
                InflateRect(&cell,-5,-1);
                auto name=cell; name.bottom=(cell.top+cell.bottom)/2;
                PutText(dc,name,DimensionsSlots[i],blue);
                cell.top=name.bottom;
                PutText(dc,cell,mounts[i].bytes.empty()?L"Empty":mounts[i].path.stem().wstring(),ink);
            }
        }
        if (infinityGrid) {
            std::array<View::SkyMount,9> mounts;
            { std::lock_guard lock(v.mutex); mounts=v.infinity_mounts; }
            for (unsigned i=0;i<9;++i) {
                if (v.azahar && i!=0 && i!=3) continue;
                auto cell=InfinitySlotRect(a,i,v.azahar);
                Gloss(dc,cell,i==slot?RGB(173,224,250):RGB(244,249,252),RGB(217,233,243));
                const auto pen=CreatePen(PS_SOLID,i==slot?3:1,i==slot?blue:RGB(155,183,202));
                const auto old=SelectObject(dc,pen),brush=SelectObject(dc,GetStockObject(NULL_BRUSH));
                RoundRect(dc,cell.left,cell.top,cell.right,cell.bottom,14,14);
                SelectObject(dc,brush); SelectObject(dc,old); DeleteObject(pen);
                InflateRect(&cell,-5,0);
                const auto name=mounts[i].bytes.empty()?L"Empty":mounts[i].path.stem().wstring();
                PutText(dc,cell,std::wstring(v.azahar?(i==0?L"Play Set":L"Character"):InfinitySlots[i])+L": "+name,ink);
            }
        }
        auto rows=(skyGrid || dimensionsGrid || infinityGrid)?0:v.nfc_categories?NfcNames.size():last-v.amiibo_start;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(!v.blue_mode&&v.output.Enabled()&&v.nfc_categories&&!v.nfc_paths&&!v.melonds)++rows;
#endif
        for (std::size_t i=0;i<rows;++i) {
            const auto y=a.pickerTitle.bottom+static_cast<LONG>(i)*a.rowHeight;
            const RECT row{a.picker.left+a.inset,y,a.picker.right-a.inset,y+a.rowHeight};
            if (i%2) Gloss(dc,row,RGB(237,246,250),RGB(229,240,247));
            if (v.nfc_categories) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                if(i==NfcNames.size()){PutText(dc,row,L"Physical amiibo (read-only)",ink);continue;}
#endif
                const auto status=v.nfc_paths?(v.nfc_folders[i].empty()?L"  (not set)":L"  (set)"):L"";
                const bool disabled=v.melonds || (v.azahar && i==FamilyIndex(nfc::Family::Dimensions));
                PutText(dc,row,std::wstring(NfcNames[i])+(disabled?L"  (unavailable)":status),disabled?RGB(120,140,152):ink);
            } else {
                const auto entry=v.amiibo_start+i;auto label=v.amiibo_files[entry].lexically_relative(folder).wstring();
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                if(v.blue_mode&&entry<v.amiibo_kinds.size())label=v.amiibo_kinds[entry]==2?L"< Up one folder":
                    (v.amiibo_kinds[entry]==1?L"[Folder] ":L"")+v.amiibo_files[entry].filename().wstring();
#endif
                PutText(dc,row,label,ink);
            }
        }
        if (!skyGrid && !dimensionsGrid && !infinityGrid && !v.nfc_categories && v.amiibo_files.empty()) {
            const RECT row{a.picker.left+a.inset,a.pickerTitle.bottom,a.picker.right-a.inset,a.pickerTitle.bottom+a.rowHeight};
            PutText(dc,row,folder.empty()?L"Choose a folder first":L"No supported figure files found",ink);
        }
        auto footer=a.pickerFooter; footer.left+=a.inset; footer.right-=a.inset;
        const auto w=(footer.right-footer.left)/4;
        if (infinityGrid) {
            constexpr std::array labels{L"< Back",L"Place",L"Remove"};
            const auto step=(footer.right-footer.left)/3;
            for (unsigned i=0;i<3;++i) PutText(dc,{footer.left+static_cast<LONG>(i)*step,footer.top,
                footer.left+static_cast<LONG>(i+1)*step,footer.bottom},labels[i],blue);
        }
        else if (dimensionsGrid) {
            constexpr std::array labels{L"< Back",L"Place",L"Move",L"Remove"};
            for (unsigned i=0;i<4;++i) {
                const auto action=i==2 && v.dimensions_moving>=0?L"Cancel":labels[i];
                PutText(dc,{footer.left+static_cast<LONG>(i)*w,footer.top,footer.left+static_cast<LONG>(i+1)*w,footer.bottom},action,blue);
            }
        }
        else if (skyGrid) PutText(dc,footer,L"Choose a slot, then a figure. Each SWAP half uses one slot.",blue);
        else if (v.nfc_categories) PutText(dc,footer,L"< Back",blue);
        else {
            PutText(dc,{footer.left,footer.top,footer.left+w,footer.bottom},L"< Back",blue);
            const auto left=v.amiibo_files.empty()?L"Set path":v.amiibo_start?L"Previous":L"";
            PutText(dc,{footer.left+w,footer.top,footer.left+2*w,footer.bottom},left,blue);
            PutText(dc,{footer.left+2*w,footer.top,footer.left+3*w,footer.bottom},last<v.amiibo_files.size()?L"Next >":L"",blue);
            if (v.nfc_family!=nfc::Family::Amiibo) PutText(dc,{footer.left+3*w,footer.top,footer.right,footer.bottom},L"Remove",blue);
        }
        RestoreDC(dc,state);
    }
    if (a::Now()<v.amiibo_message_until) {
        using Result=gamepad::link_amiibo::Result;
        const int result=v.amiibo_result;
        const auto message=result==int(Result::Invalid)?L"Invalid figure file":
            result==int(Result::NotReady)?L"Open the game's figure prompt first":result==int(Result::Busy)?L"Reader busy or slot occupied":
            result==int(Result::EnableReader)?L"Enable the reader in CemuX first":result==int(Result::Removed)?L"Figure removed":
            result==-1?L"Sending...":result==-2?L"Connect to the emulator first":
            result==-3?L"Couldn't open figure file":result==-4?L"Couldn't save NFC path":
            result==-6?L"Couldn't open the folder picker":result==-7?L"Figure file changed; write not saved":
            result==-8?L"Couldn't save the figure":result==-9?L"Figure changes saved":
            result==-10?L"Use a local figure file for saving":L"No reply. Try again.";
        RECT toast{a.amiibo.right+a.inset,a.amiibo.top,a.home.left-a.inset,a.amiibo.bottom};
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(v.blue_mode)toast={24,a.picker.bottom+4,a.picker.right,a.picker.bottom+43};
#endif
        if (result!=int(Result::Scanned) && toast.right>toast.left) {
            OverlayShade(dc,toast,RGB(244,251,255),232); PutText(dc,toast,message,ink);
        }
    }
}
void PaintOverlay(View& v,HDC dc,RECT r,const std::wstring& status) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.blue_mode&&!v.amiibo_open&&!v.overlay_open)return;
#endif
    const auto a=OverlayAreas(v.window,r);
    constexpr auto ink=RGB(45,68,84), blue=RGB(34,129,183), rim=RGB(154,185,202);
    const auto font=CreateFontW(-std::max(14L,a.inset*16/9),0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,
        DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    const auto oldFont=font?SelectObject(dc,font):nullptr;
    const auto trim=std::max(6L,a.inset);
    const auto saved=SaveDC(dc);
    const auto chip=CreateRoundRectRgn(a.menu.left,a.menu.top,a.menu.right,a.menu.bottom,trim,trim);
    if (chip) { SelectClipRgn(dc,chip); DeleteObject(chip); }
    OverlayShade(dc,a.menu,RGB(237,247,253),220);
    const auto centerX=(a.menu.left+a.menu.right)/2,centerY=(a.menu.top+a.menu.bottom)/2;
    const auto pen=CreatePen(PS_SOLID,std::max(1L,a.inset/4),blue);
    SelectObject(dc,pen);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.blue_mode)PutText(dc,a.menu,L"< Menu",blue);
    else
#endif
    if (v.overlay_open || v.amiibo_open) {
        MoveToEx(dc,centerX-4,centerY-4,nullptr); LineTo(dc,centerX+5,centerY+5);
        MoveToEx(dc,centerX-4,centerY+4,nullptr); LineTo(dc,centerX+5,centerY-5);
    } else for (const int dy:{-5,0,5}) {
        MoveToEx(dc,centerX-a.inset,centerY+dy,nullptr); LineTo(dc,centerX+a.inset,centerY+dy);
    }
    RestoreDC(dc,saved); DeleteObject(pen);
    if (v.show_home
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        &&!v.blue_mode
#endif
    ) HomeBadge(dc,a.home);
    if constexpr (AmiiboPicker) PaintAmiibo(v,dc,a);
    if (v.overlay_open) {
        const auto panelState=SaveDC(dc);
        const auto shape=CreateRoundRectRgn(a.panel.left,a.panel.top,a.panel.right,a.panel.bottom,trim*2,trim*2);
        if (shape) { SelectClipRgn(dc,shape); DeleteObject(shape); }
        Gloss(dc,a.panel,RGB(250,253,255),RGB(223,235,243));
        RECT header=a.panel; header.bottom=a.heading.bottom;
        Gloss(dc,header,RGB(234,249,255),RGB(183,226,249));
        PutText(dc,a.heading,QuickMenuTitle,ink);
        const auto mic=v.mic_state.load();
        const std::array labels{L"Connection",L"Controllers",L"Show HOME button",
            mic==2?L"Microphone (live)":L"Microphone",AmiiboPicker?L"Set NFC paths":ExitLabel,
#ifdef CEMUX_ALLY_CAMERA
            v.camera_state==2?L"Camera (live)":v.camera_state==-2?L"Camera (stock profile needed)":v.camera_state<0?L"Camera (retrying)":v.camera_enabled?L"Camera (waiting)":L"Camera",
#endif
            L"Rumble strength",
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            L"Physical Wii U GamePad...",
#endif
            ExitLabel};
        const auto border=CreateSolidBrush(rim);
        const auto highlight=CreateSolidBrush(blue);
        for (unsigned i=0;i<a.rows.size();++i) {
            auto row=a.rows[i]; row.left+=a.inset+2; row.right-=a.inset;
            const RECT divider{row.left,row.bottom-1,row.right,row.bottom};
            FillRect(dc,&divider,border);
            const bool camera=OverlayCommands[i]==ToggleCamera;
            if (i==2 || i==3 || camera) {
                const LONG side=(row.bottom-row.top)*45/100;
                const LONG top=(row.top+row.bottom-side)/2;
                const RECT check{row.left,top,row.left+side,top+side};
                FillRect(dc,&check,static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
                FrameRect(dc,&check,border);
                bool checked=i==2?v.show_home.load():v.mic_enabled.load();
#ifdef CEMUX_ALLY_CAMERA
                if (camera) checked=v.camera_enabled;
#endif
                if (checked) {
                    RECT mark=check; InflateRect(&mark,-3,-3);
                    FillRect(dc,&mark,highlight);
                }
                row.left+=side+a.inset;
            }
            PutText(dc,row,labels[i],ink);
        }
        DeleteObject(highlight); DeleteObject(border);
        const auto micStatus=mic<0?L"Mic unavailable (Windows settings)":mic==2?
            L"Mic peak: "+std::to_wstring(v.mic_level.load()*100/32768)+L"%":mic==1?L"Waiting for microphone samples...":std::wstring(status);
        PutText(dc,a.status,micStatus,mic<0?RGB(154,65,29):blue);
        RestoreDC(dc,panelState);
    }
    if (oldFont) SelectObject(dc,oldFont);
    if (font) DeleteObject(font);
}
void EndTouch(View& v,bool cancel);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
void OpenBlueMenu(View& v,unsigned page);
#endif
bool OverlayPress(View& v,POINT p) {
    if (!Overlay || v.setup || v.panel) return false;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.blue_mode&&!v.amiibo_open)return false;
#endif
    const auto bounds=InputBounds(v);
    const auto a=OverlayAreas(v.window,bounds);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.blue_mode&&PtInRect(&a.menu,p)){OpenBlueMenu(v,0);return true;}
#endif
    if (PtInRect(&a.menu,p)) { v.amiibo_open=false; v.overlay_open=!v.overlay_open; v.Changed(); return true; }
    if constexpr (AmiiboPicker) {
        if (
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            !v.blue_mode&&
#endif
            PtInRect(&a.amiibo,p)) {
            v.overlay_open=false; v.amiibo_open=!v.amiibo_open;
            v.nfc_categories=true; v.nfc_paths=false; v.amiibo_row=-1;
            v.Changed(); return true;
        }
    }
    if (v.show_home &&
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        !v.blue_mode&&
#endif
        PtInRect(&a.home,p)) {
        v.amiibo_open=false; v.overlay_open=false; SendMessageW(v.window,WM_COMMAND,PulseHome,0); v.Changed(); return true;
    }
    if (v.amiibo_open) {
        const auto row=(p.y-a.pickerTitle.bottom)/a.rowHeight;
        if (!v.nfc_categories && v.infinity_grid && v.nfc_family==nfc::Family::Infinity) {
            for (unsigned i=0;i<9;++i) {
                if (v.azahar && i!=0 && i!=3) continue;
                const auto cell=InfinitySlotRect(a,i,v.azahar);
                if (PtInRect(&cell,p)) { v.nfc_slots[2]=i; v.Changed(); return true; }
            }
            if (PtInRect(&a.pickerFooter,p)) {
                const auto width=(a.picker.right-a.picker.left-2*a.inset)/3;
                const auto part=std::clamp((p.x-a.picker.left-a.inset)/width,0L,2L);
                if (part==0) v.nfc_categories=true;
                else if (part==1) { v.infinity_grid=false; v.amiibo_row=-1; LoadAmiiboList(v); }
                else ScanAmiibo(v,std::nullopt);
            } else if (!PtInRect(&a.picker,p)) v.amiibo_open=false;
            v.Changed(); return true;
        }
        if (!v.nfc_categories && v.dimensions_grid && v.nfc_family==nfc::Family::Dimensions) {
            auto& slot=v.nfc_slots[FamilyIndex(nfc::Family::Dimensions)];
            for (unsigned i=0;i<7;++i) {
                const auto cell=DimensionsSlotRect(a,i);
                if (!PtInRect(&cell,p)) continue;
                if (v.dimensions_moving>=0) {
                    if (!QueueDimensionsMove(v,static_cast<unsigned>(v.dimensions_moving),i)) v.AmiiboStatus(int(nfc::Result::Busy));
                    else { slot=i; v.dimensions_moving=-1; }
                } else slot=i;
                v.Changed(); return true;
            }
            if (PtInRect(&a.pickerFooter,p)) {
                const auto width=(a.picker.right-a.picker.left-2*a.inset)/4;
                const auto part=std::clamp((p.x-a.picker.left-a.inset)/width,0L,3L);
                if (part==0) { v.nfc_categories=true; v.dimensions_moving=-1; }
                else if (part==1 && !v.dimensions_pending) { v.dimensions_grid=false; v.dimensions_moving=-1; v.amiibo_row=-1; LoadAmiiboList(v); }
                else if (part==2) {
                    if (v.dimensions_moving>=0) v.dimensions_moving=-1;
                    else {
                        std::lock_guard lock(v.mutex);
                        if (!v.dimensions_pending && (v.figure_write_caps&nfc::DimensionsPortal) && !v.dimensions_mounts[slot].bytes.empty())
                            v.dimensions_moving=static_cast<int>(slot);
                        else v.AmiiboStatus(int(nfc::Result::Busy));
                    }
                } else if (part==3) { v.dimensions_moving=-1; ScanAmiibo(v,std::nullopt); }
            } else if (!PtInRect(&a.picker,p)) { v.amiibo_open=false; v.dimensions_moving=-1; }
            v.Changed(); return true;
        }
        if (!v.nfc_categories && v.sky_slots_open && v.nfc_family==nfc::Family::Skylanders) {
            const unsigned count=v.SkySlotCount();
            for (unsigned i=0;i<count;++i) {
                const auto cell=SkySlotRect(a,i);
                if (PtInRect(&cell,p)) {
                    v.nfc_slots[FamilyIndex(nfc::Family::Skylanders)]=i;
                    v.sky_slots_open=false; v.amiibo_row=-1; v.Changed(); return true;
                }
            }
            if (PtInRect(&a.pickerFooter,p)) { v.nfc_categories=true; v.sky_slots_open=false; }
            else if (!PtInRect(&a.picker,p)) v.amiibo_open=false;
            v.Changed(); return true;
        }
        if (PtInRect(&a.pickerFooter,p)) {
            const auto width=(a.picker.right-a.picker.left-2*a.inset)/4;
            const auto part=std::clamp((p.x-a.picker.left-a.inset)/width,0L,3L);
            if (v.nfc_categories) v.amiibo_open=false;
            else if (part==0) {
                if (v.nfc_family==nfc::Family::Dimensions) v.dimensions_grid=true;
                else if (v.nfc_family==nfc::Family::Infinity) v.infinity_grid=true;
                else v.nfc_categories=true;
            }
            else if (part==1 && v.amiibo_files.empty()) { PickAmiiboFolder(v,v.nfc_family); LoadAmiiboList(v); }
            else if (part==1 || part==2) ScrollAmiibo(v,a,(part==1?-1:1)*static_cast<int>(a.visible));
            else ScanAmiibo(v,std::nullopt);
        } else if (PtInRect(&a.picker,p) && p.y>=a.pickerTitle.bottom) {
            if (!v.nfc_categories) { v.amiibo_press=p; v.amiibo_row=static_cast<int>(v.amiibo_start)+row; }
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            else if(row==int(NfcNames.size())&&!v.blue_mode&&v.output.Enabled()&&!v.nfc_paths&&!v.melonds){
                v.Status(v.output.ScanPhysical()?L"Hold an amiibo to the GamePad. Read-only scan started.":L"Physical NFC is unavailable or a scan is already running.");
            }
#endif
            else if (static_cast<std::size_t>(row)<NfcNames.size()) {
                const auto family=static_cast<nfc::Family>(row);
                if (v.melonds || (v.azahar && family==nfc::Family::Dimensions)) return true;
                if (v.nfc_paths) PickAmiiboFolder(v,family);
                else { v.nfc_family=family; v.nfc_categories=false;
                    v.dimensions_grid=family==nfc::Family::Dimensions; v.dimensions_moving=-1;
                    v.infinity_grid=family==nfc::Family::Infinity;
                    v.sky_slots_open=family==nfc::Family::Skylanders; LoadAmiiboList(v); }
            }
        } else if (!v.nfc_categories && PtInRect(&a.pickerTitle,p) && p.x>=a.picker.left+(a.picker.right-a.picker.left)*3/5) {
            auto& slot=v.nfc_slots[FamilyIndex(v.nfc_family)];
            if (v.nfc_family==nfc::Family::Skylanders) v.sky_slots_open=true;
            else if (v.nfc_family==nfc::Family::Dimensions) v.dimensions_grid=true;
            else if (v.nfc_family==nfc::Family::Infinity) v.infinity_grid=true;
            else slot=v.azahar && v.nfc_family==nfc::Family::Infinity?(slot==0?3u:0u):(slot+1)%nfc::Slots(v.nfc_family);
        } else if (!PtInRect(&a.picker,p)) v.amiibo_open=false;
        v.Changed(); return true;
    }
    if (v.overlay_open) {
        for (unsigned i=0;i<a.rows.size();++i) if (PtInRect(&a.rows[i],p)) {
            const auto cmd=OverlayCommands[i];
            if (cmd==WM_CLOSE) PostMessageW(v.window,WM_CLOSE,0,0);
            else SendMessageW(v.window,WM_COMMAND,cmd,0);
            return true;
        }
        if (!PtInRect(&a.panel,p)) { v.overlay_open=false; v.Changed(); }
        return true;
    }
    return false;
}
void AmiiboPointer(View& v,POINT p,bool release) {
    if (v.amiibo_row==-1) return;
    const auto bounds=InputBounds(v);
    const auto a=OverlayAreas(v.window,bounds);
    const auto delta=v.amiibo_press.y-p.y;
    if (v.amiibo_row==-2) {
        const auto rows=delta/a.rowHeight;
        if (rows) { ScrollAmiibo(v,a,rows); v.amiibo_press.y-=rows*a.rowHeight; }
    } else if (std::abs(delta)>=a.rowHeight/2) {
        ScrollAmiibo(v,a,delta/a.rowHeight+(delta>0?1:-1));
        v.amiibo_press.y=p.y; v.amiibo_row=-2;
    } else if (release && PtInRect(&a.picker,p) && p.y>=a.pickerTitle.bottom && p.y<a.pickerFooter.top) {
        const auto row=static_cast<int>(v.amiibo_start)+(p.y-a.pickerTitle.bottom)/a.rowHeight;
        if (row==v.amiibo_row) ScanAmiibo(v,static_cast<std::size_t>(row));
    }
    if (release) v.amiibo_row=-1;
}
#ifdef DOUBLE_SHOT_GAMEPAD_C5
bool BlueVisible(const View& v);
void OpenBlueMenu(View& v,unsigned page=0);
void DrawBlueMenu(View& v,HDC dc);
bool BlueMenuPointer(View& v,POINT p,bool start);
void MaintainBlueMenu(View& v);
#endif
void PointerAt(View& v,POINT p,bool start) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.blue_mode){
        RECT r{};GetClientRect(v.window,&r);
        POINT bluePoint{p.x*854/std::max(1L,r.right),p.y*480/std::max(1L,r.bottom)};
        if(BlueMenuPointer(v,bluePoint,start))return;
    }
#endif
    if (v.setup) return;
    if (v.panel) {
        if (!v.CanEditBindings()) return;
        if (!start) return;
        const auto bounds=InputBounds(v);
        for (unsigned i=0;i<ctl::Default.size();++i) {
            const auto row=ControlRow(bounds,i);
            if (PtInRect(&row,p)) {
                v.selected=static_cast<int>(i); v.bind_previous=v.pad_state.buttons; v.Changed(); return;
            }
        }
        return;
    }
    if (start && OverlayPress(v,p)) { EndTouch(v,true); return; }
    if (!start && v.amiibo_open) { AmiiboPointer(v,p,false); return; }
    bool physicalGamePad=false;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    physicalGamePad=v.blue_mode;
#endif
    const auto dst=FrameDestination(InputBounds(v),v.azahar,physicalGamePad);
    std::lock_guard lock(v.mutex);
    if (!start && !v.touch) return;
    if (auto xy=ctl::TouchAt(p.x-dst.left,p.y-dst.top,dst.right-dst.left,dst.bottom-dst.top,!start)) {
        v.x=xy->x; v.y=xy->y;
        if (start) v.touch=v.pending_tap=true;
    }
}
void EndTouch(View& v,bool cancel) {
    std::lock_guard lock(v.mutex);
    v.touch=false;
    if (cancel) v.pending_tap=false;
}
#ifdef DOUBLE_SHOT_GAMEPAD_C5
bool PhysicalSetupTouch(View& v,POINT p,bool start);
void FinishPhysicalEdit(View& v,bool commit);
void DrawPhysicalSetup(View& v,HDC dc,const std::wstring& status);
#endif
void RefreshControllers(View& v,std::uint64_t now) {
    if (!v.panel || !v.controller_choice || now<v.refresh_choices_at ||
        SendMessageW(v.controller_choice,CB_GETDROPPEDSTATE,0,0)) return;
    v.refresh_choices_at=now+250000;
    auto list=v.device?v.device->Choices():std::vector<ctl::Device::Choice>{};
    if (list!=v.choices) {
        SendMessageW(v.controller_choice,CB_RESETCONTENT,0,0);
        for (const auto& item:list) {
            std::wstring name(item.name.begin(),item.name.end());
            name+=L"  (#"+std::to_wstring(item.id)+L")";
            const auto row=SendMessageW(v.controller_choice,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name.c_str()));
            if (row>=0) SendMessageW(v.controller_choice,CB_SETITEMDATA,static_cast<WPARAM>(row),item.id);
        }
        v.choices=std::move(list);
        EnableWindow(v.controller_choice,!v.choices.empty());
    }
    const auto id=v.device?v.device->ID():0;
    const auto selected=std::find_if(v.choices.begin(),v.choices.end(),[&](const auto& item){return item.id==id;});
    if (selected!=v.choices.end())
        SendMessageW(v.controller_choice,CB_SETCURSEL,static_cast<WPARAM>(selected-v.choices.begin()),0);
}
void CaptureBinding(View& v,const ctl::DeviceState& state) {
    if (!v.panel || v.setup || v.selected<0) return;
    if (!v.CanEditBindings()) { v.selected=-1; return; }
    const auto pressed=ctl::Pressed(v.bind_previous,state.buttons);
    v.bind_previous=state.buttons;
    if (!state.connected || !std::has_single_bit(pressed)) return;
    const bool for_azahar=v.EditsAzaharBindings();
    {
        std::lock_guard lock(v.mutex);
        ctl::Assign(v.Bindings(state.raw,for_azahar),static_cast<unsigned>(v.selected),
                    static_cast<unsigned>(std::countr_zero(pressed)),state.raw?32:16);
    }
    v.selected=-1;
    v.SaveBindings(state.raw,for_azahar);
}

void UpdateControls(View& v,std::uint64_t physicalNow=0) {
    const auto now=a::Now();
    v.active=GetForegroundWindow()==v.window;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.output.Enabled()) {
        v.output.Maintain();
        v.active=true;
        const auto sample=v.output.Read();
        unsigned irResult{};if(v.output.TakeIrResult(irResult))v.Status(L"IR read-only probe finished (status "+std::to_wstring(irResult)+L"). Peer/base compatibility is not verified; no figures were written.");
        std::array<std::uint8_t,540> tag{};unsigned tagError{};
        if(!v.blue_mode&&v.output.TakeTag(tag,tagError)){
            if(tagError)v.Status(L"Physical NFC read failed ("+std::to_wstring(tagError)+L"). No tag was written.");
            else{
                {std::lock_guard guard(v.mutex);v.amiibo_to_send.assign(2+tag.size(),0);std::copy(tag.begin(),tag.end(),v.amiibo_to_send.begin()+2);v.amiibo_write_path.clear();}
                v.Status(L"Physical amiibo read; sending read-only snapshot. Physical write-back is disabled.");
            }
        }
        ctl::DeviceState state;
        const auto now=physicalNow?physicalNow:doubleshot::device::Now();
        if(sample.stamp) {
            state.connected=state.sensors=state.sensor_sample=state.rumble=true;
            const auto& b=sample.raw;const auto buttons=(unsigned(b[80])<<16)|(unsigned(b[2])<<8)|b[3];
            constexpr std::array<unsigned,16> masks{0x8000,0x4000,0x2000,0x1000,0x20,0x10,0x80,0x40,8,4,0x200,0x100,0x800,0x400,0x800000,0x400000};
            for(unsigned i=0;i<masks.size();++i)if(buttons&masks[i])state.buttons|=1u<<i;
            for(unsigned i=0;i<4;++i){const auto raw=unsigned(b[6+2*i])|(unsigned(b[7+2*i])<<8);state.axes[i]=doubleshot::device::PhysicalNeutral::Axis(raw);}
            const auto physicalMotion=doubleshot::device::PhysicalMotion::Decode(b);
            state.motion.accel=physicalMotion.accel;
            state.motion.gyro=physicalMotion.gyro;
            v.physical_neutral.Apply(state.motion.accel,state.motion.gyro,sample.stamp);
            if((buttons&2)&&!(v.physical_buttons&2))++v.physical_home_presses;
            v.physical_buttons=buttons;
            if(std::ranges::any_of(state.motion.gyro,[](double n){return std::abs(n)>0.02;}))++v.physical_motion_samples;
            auto gesture=v.blue_mode?v.shortcuts.Poll(buttons&2,buttons&0x200000u,now):v.output.Gestures().Poll(buttons&2,now);
            if(gesture.menu)++v.physical_menu_holds;
            if(gesture.home)++v.physical_native_home;
            if(gesture.home&&v.setup&&v.physical_editor.Active()){
                FinishPhysicalEdit(v,false);v.Changed();
            }
            if(gesture.menu&&v.blue_mode){OpenBlueMenu(v);gesture.menu=false;}
            if(gesture.menu){
                FinishPhysicalEdit(v,true);
                if(v.setup)SendMessageW(v.window,WM_COMMAND,ShowConnection,0);
                const bool was_panel=v.panel.exchange(false);
                v.selected=-1;v.overlay_open=was_panel||!v.overlay_open;v.amiibo_open=false;v.physical_rumble_page=false;
                EndTouch(v,true);v.Changed();
            }
            if(gesture.home){
                if(v.blue_mode){v.blue_latched=false;v.blue_open=false;v.blue_autoresume=false;}
                v.physical_code_reveal=v.physical_forget_confirm=false;
                if(v.setup&&v.linked)SendMessageW(v.window,WM_COMMAND,ShowConnection,0);
                v.panel=false;v.selected=-1;v.overlay_open=false;v.amiibo_open=false;v.physical_rumble_page=false;
                EndTouch(v,true);v.home_until=a::Now()+125000;v.Changed();
            }
            unsigned x=0,y=0,pressure=0;
            for(unsigned i=0;i<10;++i){x+=b[36+4*i]|((b[37+4*i]&15u)<<8);y+=b[38+4*i]|((b[39+4*i]&15u)<<8);}
            for(unsigned i=0;i<4;++i)pressure|=((b[37+2*i]>>4)&7u)<<(3*i);
            const POINT point{LONG(std::clamp((int(x/10)-100)*853/3895,0,853)),LONG(std::clamp((3895-int(y/10))*479/3695,0,479))};
            if(v.physical_rumble_page){
                if(pressure&&!v.output.Touching()){
                    if(point.x<130||point.x>724||point.y<120||point.y>320)v.physical_rumble_page=false;
                    else {const auto level=unsigned(std::clamp((point.x-160)*100/534,0L,100L));v.rumble_strength=level;v.SaveRumble();}
                    v.Changed();
                }
            }else if(pressure){
                v.physical_last_touch=point;
                if(!BlueMenuPointer(v,point,!v.output.Touching())&&!PhysicalSetupTouch(v,point,!v.output.Touching()))PointerAt(v,point,!v.output.Touching());
            }
            else if(v.output.Touching()){
                const bool setup_contact=v.physical_setup_contact;
                v.physical_setup_contact=false;
                if(v.amiibo_open&&!setup_contact)AmiiboPointer(v,v.physical_last_touch,true);
                EndTouch(v,false);
            }
            v.output.Touching()=pressure!=0;
        }else{
            v.shortcuts.Silence(now);v.physical_neutral.Reset();v.output.Gestures().Reset();EndTouch(v,true);v.output.Touching()=false;v.physical_setup_contact=false;
        }
        {std::lock_guard guard(v.mutex);v.pad_state=state;}
        v.device_name=L"Wii U GamePad via ESP32-C5";
        const bool want=v.rumble_enabled&&(v.pulse_until>a::Now()||(v.linked&&!v.setup&&!v.panel&&v.rumble_until>a::Now()));
        v.output.Rumble(want,v.rumble_strength);CaptureBinding(v,state);
        if(v.output.Simulated()||!sample.stamp){
            std::wstring text(sample.status.begin(),sample.status.end());
            if(sample.code<256){text+=L" | SYNC code: ";constexpr const wchar_t* names[]{L"spade",L"heart",L"diamond",L"club"};for(int shift=6;shift>=0;shift-=2){text+=names[(sample.code>>shift)&3];text+=L" ";}}
            if(!sample.stamp)v.Status(text);
        }
        if(v.panel||v.setup)v.Changed();
        return;
    }
    if(v.blue_mode){
        // GamePad mode must never silently read a virtual Xbox/handheld source.
        std::lock_guard guard(v.mutex);v.pad_state={};v.device_name=L"Waiting for ESP32-C5 GamePad input";return;
    }
#endif
    ctl::DeviceState state;
    if (v.device) {
        state=v.device->Poll(now);
        const auto& name=v.device->Name();
        v.device_name=(state.connected || state.direct)?std::wstring(name.begin(),name.end()):L"No controller detected";
        const bool want=v.pulse_until>now || (v.active && v.linked && !v.panel && !v.setup &&
            v.rumble_enabled && v.rumble_until>now);
        if (want!=v.motor) ++v.motor_requests;
        if (!v.device->Rumble(want,now,v.rumble_strength) && want!=v.motor) ++v.motor_failures;
        v.motor=want;
    }
    {
        std::lock_guard lock(v.mutex);
        v.pad_state=state;
    }
    RefreshControllers(v,now);
    CaptureBinding(v,state);
    if (v.panel || v.setup) v.Changed();
}
#ifdef DOUBLE_SHOT_GAMEPAD_C5
void DrawControls(View& v,HDC dc,RECT r);
bool PublishNativeDeviceFrame(View& v){
    if(!v.native_passthrough||v.blue_open||v.setup||v.panel||v.overlay_open)return false;
    // Both the receiving thread and UI resume path can publish. Serialize the
    // stamp with the immutable frame so an older UI snapshot cannot replace a
    // newer source frame. Non-atomic menu flags are read only by the UI below.
    std::lock_guard guard(v.mutex);
    if(v.native_yuv_generation!=v.connection||!v.native_yuv)return false;
    if(v.native_yuv_stamp!=v.published_yuv_stamp&&v.output.PublishI420(*v.native_yuv,v.native_yuv_stamp))v.published_yuv_stamp=v.native_yuv_stamp;
    return true;
}
void PublishDeviceView(View& v) {
    if(!v.output.Enabled())return;
    v.native_passthrough=v.blue_mode&&!v.azahar&&!BlueVisible(v)&&!v.setup&&!v.panel&&!v.overlay_open&&!v.amiibo_open&&!v.physical_rumble_page;
    static std::uint64_t due=0;const auto now=doubleshot::device::Now();
    if(now<due)return;due+=16683;if(due<now)due=now+16683;
    if(PublishNativeDeviceFrame(v))return;
    static doubleshot::device::DeviceCanvas canvas;
    if(!canvas.Prepare())return;
    RECT bounds{0,0,854,480};FillRect(canvas.dc,&bounds,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    std::shared_ptr<const std::vector<std::uint32_t>> frame;std::wstring status;
    {std::lock_guard guard(v.mutex);frame=v.pixels;status=v.status;}
    if(BlueVisible(v))DrawBlueMenu(v,canvas.dc);
    else if(v.setup)DrawPhysicalSetup(v,canvas.dc,status);
    else if(v.panel)DrawControls(v,canvas.dc,bounds);
    else{
        if(v.blue_mode&&v.amiibo_open)Gloss(canvas.dc,bounds,RGB(8,77,151),RGB(4,32,86));
        else if(frame)PaintFrame(canvas.dc,bounds,*frame,v.azahar,v.blue_mode);
        else PutText(canvas.dc,{30,210,824,270},status,RGB(220,245,255));
        PaintOverlay(v,canvas.dc,bounds,status);
    }
    if(v.physical_rumble_page){
        RECT area{130,120,724,320};Gloss(canvas.dc,area,RGB(250,253,255),RGB(210,232,245));
        PutText(canvas.dc,{160,140,694,180},L"Rumble strength: "+std::to_wstring(v.rumble_strength.load())+L"%",RGB(40,70,90));
        RECT track{160,205,694,242};FillRect(canvas.dc,&track,static_cast<HBRUSH>(GetStockObject(LTGRAY_BRUSH)));
        track.right=160+534*LONG(v.rumble_strength.load())/100;const auto blue=CreateSolidBrush(RGB(40,150,210));FillRect(canvas.dc,&track,blue);DeleteObject(blue);
        PutText(canvas.dc,{160,263,694,300},L"Tap the bar to adjust; tap outside to close",RGB(40,70,90));
    }
    RECT padding{854,0,864,480};FillRect(canvas.dc,&padding,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    GdiFlush();v.output.Publish(canvas.Pixels());
    const auto sample=v.output.Read();
    if(sample.state==doubleshot::device::State::Streaming&&!v.output.Simulated()&&!v.setup&&!v.panel&&
        (!v.blue_mode||(!v.blue_open&&!v.amiibo_open)))ShowWindow(v.window,SW_HIDE);
}
#endif
void DrawControls(View& v,HDC dc,RECT r) {
    constexpr auto white=RGB(217,241,252);
    RECT line{12,74,r.right-12,100};
    const bool editable=v.CanEditBindings();
    const bool for_azahar=v.EditsAzaharBindings();
    PutText(dc,line,!editable?L"Choose the source here. Map buttons and sticks in the emulator's controller settings.":
        v.selected>=0?L"Press the new button to assign.":for_azahar?
        L"Tap a game action, then press the button to assign.":HostProfile?
        L"Tap a virtual button to assign. CemuX Input Settings maps these positions to game actions.":L"Tap an action to remap it.",white);
    const auto pressed=v.pad_state.buttons;
    ctl::Bindings map;
    { std::lock_guard lock(v.mutex); map=v.Bindings(v.pad_state.raw,for_azahar); }
    if (!editable) map=v.pad_state.raw?ctl::RawDefault:ctl::Default;
    for (unsigned i=0;i<map.size();++i) {
        auto cell=ControlRow(r,i);
        const bool held=(pressed&(1u<<map[i]))!=0;
        const bool selected=v.selected==static_cast<int>(i);
        auto brush=CreateSolidBrush(held?RGB(30,112,65):selected?RGB(23,81,125):RGB(25,36,47));
        FillRect(dc,&cell,brush); DeleteObject(brush);
        cell.left+=8;
        PutText(dc,cell,!editable?ctl::SourceName(map[i],v.pad_state.raw):
            std::wstring(HostProfile&&!for_azahar?ctl::CemuTargetNames[i]:ctl::TargetNames[i])+L"  <-  "+ctl::SourceName(map[i],v.pad_state.raw),white);
    }
    const auto& p=v.pad_state.axes;
    const auto sticks=!v.pad_state.connected?L"No gamepad detected. Check Handheld Companion's virtual controller.":
        v.device_name+L"   |   L: "+std::to_wstring(p[0])+L", "+std::to_wstring(p[1])+L"   R: "+
        std::to_wstring(p[2])+L", "+std::to_wstring(p[3]);
    line={12,r.bottom-53,r.right-12,r.bottom-29};
    PutText(dc,line,sticks,white);
    line.top+=24; line.bottom+=24;
    const auto motion=v.pad_state.sensor_sample?L"Controller motion: live":v.sensor_state>0?L"Windows motion: live":
        v.pad_state.sensors?L"Controller motion: waiting for data":L"Controller motion: not exposed";
    std::wstring backend=v.pad_state.xinput?L"   |   XInput (original)":
        v.pad_state.direct?L"   |   HID reports: "+std::to_wstring(v.pad_state.reports):
        v.device && v.device->WindowsPath()?L"   |   Windows input":L"   |   SDL input";
    if (v.pad_state.read_error) backend+=L"   |   HID read: "+std::to_wstring(v.pad_state.read_error);
    if (v.pad_state.write_error) backend+=L"   |   HID rumble: "+std::to_wstring(v.pad_state.write_error);
    PutText(dc,line,std::wstring(motion)+(v.pad_state.rumble?L"   |   Rumble available":L"   |   Rumble not reported")+backend,white);
    if constexpr (HostProfile) {
        std::wstring extras=L"Extra buttons:";
        for (unsigned i=0;i<ctl::ExtraNames.size();++i)
            if (pressed&gamepad::link_buttons::Bit(gamepad::link_buttons::Guide+i)) {
                extras+=L"  "; extras+=ctl::ExtraNames[i];
            }
        if (extras==L"Extra buttons:") extras+=L"  none pressed";
        PutText(dc,{12,r.bottom-76,r.right-12,r.bottom-54},extras,white);
    }
}
void Layout(View& v) {
    RECT r{}; GetClientRect(v.window,&r);
    const LONG col=std::max(16L,(r.right-480)/2);
    MoveWindow(v.setup_button,12,9,110,32,TRUE);
    MoveWindow(v.controls_button,130,9,110,32,TRUE);
    MoveWindow(v.rumble_button,248,9,124,32,TRUE);
    ShowWindow(v.rumble_button,v.panel?SW_SHOW:SW_HIDE);
    MoveWindow(v.swap_buttons,380,9,116,32,TRUE);
    ShowWindow(v.swap_buttons,v.panel && v.CanEditBindings()?SW_SHOW:SW_HIDE);
#ifdef DOUBLE_SHOT_AZAHAR
    MoveWindow(v.swap_xy,504,9,116,32,TRUE);
    ShowWindow(v.swap_xy,v.panel && v.CanEditBindings()?SW_SHOW:SW_HIDE);
#endif
    if constexpr (HostProfile && !Overlay) {
        MoveWindow(v.home_button,248,9,82,32,TRUE);
        ShowWindow(v.home_button,v.show_home && !v.panel && !v.setup?SW_SHOW:SW_HIDE);
    }
    MoveWindow(v.controller_choice,12,46,std::max(300L,r.right-24),240,TRUE);
    ShowWindow(v.controller_choice,v.panel?SW_SHOW:SW_HIDE);
#ifdef DOUBLE_SHOT_AZAHAR
    for (unsigned i=0;i<v.host_tabs.size();++i) {
        MoveWindow(v.host_tabs[i],col+static_cast<int>(i)*160,125,156,34,TRUE);
        ShowWindow(v.host_tabs[i],v.setup?SW_SHOW:SW_HIDE);
        SendMessageW(v.host_tabs[i],BM_SETCHECK,i==v.host_tab?BST_CHECKED:BST_UNCHECKED,0);
    }
    constexpr int setup_offset=40;
    const bool supported=v.host_tab<v.saved_hosts.size();
    EnableWindow(v.address_field,supported);
    EnableWindow(v.code_field,supported);
    EnableWindow(v.connect_button,supported);
    EnableWindow(v.forget_button,supported);
    MoveWindow(v.import_pairing_button,col+312,312,168,37,TRUE);
    ShowWindow(v.import_pairing_button,SW_HIDE);
#else
    constexpr int setup_offset=0;
#endif
    MoveWindow(v.address_field,col,161+setup_offset,480,32,TRUE);
    MoveWindow(v.code_field,col,221+setup_offset,480,32,TRUE);
    MoveWindow(v.connect_button,col,272+setup_offset,145,37,TRUE);
    MoveWindow(v.forget_button,col+156,272+setup_offset,145,37,TRUE);
    for (auto child:{v.address_field,v.code_field,v.connect_button,v.forget_button}) ShowWindow(child,v.setup?SW_SHOW:SW_HIDE);
    if constexpr (Overlay) {
        ShowWindow(v.setup_button,v.setup?SW_SHOW:SW_HIDE);
        ShowWindow(v.controls_button,v.panel?SW_SHOW:SW_HIDE);
        MoveWindow(v.controls_button,12,9,110,32,TRUE);
    }
    SetWindowTextW(v.controls_button,v.panel?L"Done":L"Controls");
    SetWindowTextW(v.setup_button,v.setup?L"Game view":L"Connection");
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(v.blue_mode&&!v.panel){
        for(auto child:{v.setup_button,v.controls_button,v.rumble_button,v.swap_buttons,v.swap_xy,v.controller_choice,
            v.address_field,v.code_field,v.connect_button,v.forget_button,v.home_button})ShowWindow(child,SW_HIDE);
        for(auto tab:v.host_tabs)ShowWindow(tab,SW_HIDE);
    }
#endif
    v.Changed();
}
std::string Field(HWND field) {
    wchar_t input[80]{};
    GetWindowTextW(field,input,80);
    std::wstring text(input);
    const auto end=text.find_last_not_of(L" \r\n\t");
    if (end==std::wstring::npos) return {};
    const auto begin=text.find_first_not_of(L" \r\n\t");
    text=text.substr(begin,end-begin+1);
    std::string ascii;
    for (auto ch:text) {
        if (ch>127) return {};
        ascii.push_back(static_cast<char>(ch));
    }
    return ascii;
}
bool LanAddress(const std::string& ip) {
    unsigned a0=0,b=0,c=0,d=0;
    int length=0;
    return sscanf_s(ip.c_str(),"%3u.%3u.%3u.%3u%n",&a0,&b,&c,&d,&length)==4 &&
        static_cast<std::size_t>(length)==ip.size() && c<=255 && d<=255 &&
        ((a0==10 && b<=255) || (a0==192 && b==168) || (a0==172 && b>=16 && b<=31) ||
         (a0==127 && b==0 && c==0 && d>=1 && d<=3));
}
void StartLink(View& view,bool automatic=false) {
#ifdef DOUBLE_SHOT_AZAHAR
    if (view.host_tab>=view.saved_hosts.size()) return;
#endif
    const auto ip=Field(view.address_field), code=Field(view.code_field);
    try {
        if (!LanAddress(ip)) throw std::runtime_error("Use the host's private LAN IPv4 address.");
        a::ParseKey(code);
        { std::lock_guard lock(view.mutex); view.ip=ip; view.code=code;
#ifdef DOUBLE_SHOT_AZAHAR
          view.host_drafts[view.host_tab]=PairingRecord{ip,code};
#endif
          view.use_saved_hosts=automatic; ++view.connection; }
        view.setup=false; view.panel=false; view.overlay_open=false; view.linked=false; EndTouch(view,true);
        view.Status(L"Looking for the saved host...");
        Layout(view); SetFocus(view.window);
    } catch (const std::exception& e) {
        const std::string s=e.what();
        view.Status(std::wstring(s.begin(),s.end()));
    }
}
#ifdef DOUBLE_SHOT_AZAHAR
void SelectHostTab(View& view,unsigned tab,bool reload=false) {
    if (!reload && tab==view.host_tab) return;
    PairingRecord saved;
    {
        std::lock_guard guard(view.mutex);
        if (!reload && view.host_tab<view.host_drafts.size())
            view.host_drafts[view.host_tab]=PairingRecord{Field(view.address_field),Field(view.code_field)};
        if (tab<view.saved_hosts.size()) saved=view.host_drafts[tab].value_or(view.saved_hosts[tab]);
    }
    view.host_tab=tab;
    SetWindowTextA(view.address_field,saved.ip.c_str());
    SetWindowTextA(view.code_field,saved.code.c_str());
    view.Status(saved.ip.empty()?
        L"On the PC, open File > Set up Double Shot.":L"Saved pairing. Connect to use this host.");
    Layout(view);
}

#ifdef DOUBLE_SHOT_GAMEPAD_C5
void FinishPhysicalEdit(View& v,bool commit){
    if(!v.physical_editor.Active())return;
    const auto field=v.physical_editor.field;
    v.physical_editor.Finish(commit);
    SetWindowTextA(field==doubleshot::setup::Field::Address?v.address_field:v.code_field,v.physical_editor.value.c_str());
    v.Changed();
}
bool PhysicalSetupTouch(View& v,POINT p,bool start){
    namespace s=doubleshot::setup;
    if(!start&&v.physical_setup_contact)return true;
    if(!v.setup)return false;
    v.physical_setup_contact=true;
    if(!start)return true;
    EndTouch(v,true);
    for(unsigned i=0;i<3;++i)if(s::Tab(i).Contains(p.x,p.y)){
        FinishPhysicalEdit(v,true);v.physical_code_reveal=v.physical_forget_confirm=false;
        SelectHostTab(v,i);return true;
    }
    if(s::Menu.Contains(p.x,p.y)){
        FinishPhysicalEdit(v,true);v.physical_code_reveal=v.physical_forget_confirm=false;
        SendMessageW(v.window,WM_COMMAND,ShowConnection,0);v.overlay_open=true;v.Changed();return true;
    }
    if(s::Address.Contains(p.x,p.y)||s::Code.Contains(p.x,p.y)){
        const auto field=s::Address.Contains(p.x,p.y)?s::Field::Address:s::Field::Code;
        FinishPhysicalEdit(v,true);v.physical_forget_confirm=false;
        v.physical_editor.Begin(field,Field(field==s::Field::Address?v.address_field:v.code_field));v.Changed();return true;
    }
    if(s::Reveal.Contains(p.x,p.y)){v.physical_forget_confirm=false;v.physical_code_reveal=!v.physical_code_reveal;v.Changed();return true;}
    if(v.physical_editor.Active()){
        for(const auto& key:s::Keyboard)if(key.area.Contains(p.x,p.y)){
            const auto field=v.physical_editor.field;
            if(v.physical_editor.Apply(key)){
                SetWindowTextA(field==s::Field::Address?v.address_field:v.code_field,v.physical_editor.value.c_str());
                v.Changed();
            }
            return true;
        }
        return true;
    }
    if(s::Connect.Contains(p.x,p.y)){
        v.physical_forget_confirm=v.physical_code_reveal=false;
        SendMessageW(v.window,WM_COMMAND,ConnectHost,0);
    }else if(s::Disconnect.Contains(p.x,p.y)){
        {std::lock_guard guard(v.mutex);if(v.host_tab<v.host_drafts.size())v.host_drafts[v.host_tab]=PairingRecord{Field(v.address_field),Field(v.code_field)};
            v.ip.clear();v.code.clear();v.use_saved_hosts=false;++v.connection;v.pixels.reset();}
        v.linked=false;v.return_from_connection=false;v.home_until=v.rumble_until=0;
        v.physical_forget_confirm=v.physical_code_reveal=false;v.output.Capture(0);
        v.Status(L"Disconnected. Saved pairing retained; tap Connect to reconnect.");
    }else if(s::Forget.Contains(p.x,p.y)){
        if(v.physical_forget_confirm){v.physical_forget_confirm=false;SendMessageW(v.window,WM_COMMAND,ForgetHost,0);}
        else{v.physical_forget_confirm=true;v.Status(L"Tap Confirm forget again to remove only this emulator's saved pairing.");}
    }else v.physical_forget_confirm=false;
    v.Changed();return true;
}
template<class Tap> void TypePhysicalField(View& v,doubleshot::setup::Field field,const std::string& text,Tap&& tap){
    namespace s=doubleshot::setup;
    tap(field==s::Field::Address?s::Address:s::Code);
    tap(s::Keyboard[41].area);
    for(char c:text){
        const bool upper=c>='A'&&c<='Z',letter=upper||(c>='a'&&c<='z');
        if(letter&&v.physical_editor.capitals!=upper)tap(s::Keyboard[30].area);
        const char lower=upper?char(c-'A'+'a'):c;
        const auto found=std::ranges::find_if(s::Keyboard,[&](const auto& key){return key.action==s::Action::Character&&key.value==lower;});
        if(found==s::Keyboard.end())throw std::runtime_error("Unsupported touch-keyboard fixture character");
        tap(found->area);
    }
    tap(s::Keyboard[43].area);
    if(Field(field==s::Field::Address?v.address_field:v.code_field)!=text)
        throw std::runtime_error("Touch keyboard did not preserve exact typed text");
}
void Put16(std::uint8_t* p,unsigned v);
void PhysicalSetupSelfTest(View& v,const std::filesystem::path& directory){
    namespace s=doubleshot::setup;
    const auto audit=directory/(L"physical-setup-"+std::to_wstring(GetTickCount64()));
    if(!std::filesystem::create_directory(audit))throw std::runtime_error("Fresh physical setup test directory unavailable");
    const auto oldPairing=v.pairing;v.pairing=audit/L"GamePad-Link-pairing.bin";
    v.physical_rumble_page=false;v.overlay_open=false;v.amiibo_open=false;v.setup=true;v.panel=false;v.linked=false;v.home_until=0;
    v.saved_hosts={};v.host_drafts={};v.host_tab=0;SetWindowTextW(v.address_field,L"");SetWindowTextW(v.code_field,L"");
    std::array<std::uint8_t,128> raw{};for(unsigned i=0;i<4;++i)Put16(raw.data()+6+2*i,2050);
    const auto feed=[&]{if(!v.output.TestInput(raw))throw std::runtime_error("Physical setup input injection failed");UpdateControls(v);};
    const auto tap=[&](s::Rect area){
        const auto x=(area.left+area.right)/2,y=(area.top+area.bottom)/2;
        const auto rx=100+x*3895/853,ry=3895-y*3695/479;
        for(unsigned i=0;i<10;++i){Put16(raw.data()+36+4*i,unsigned(rx));Put16(raw.data()+38+4*i,unsigned(ry));}
        raw[37]|=0x10;feed();
        if(v.touch||v.pending_tap)throw std::runtime_error("Connection-screen touch leaked into the game");
        raw[37]&=0x0f;feed();
    };
    constexpr std::array<const char*,3> codes{"F04EB1C928DFD13910DB57EE61CAA112","8E6xySjf0TkQ21fuYcqhEg","AF4EB1C928D7459810ADB57EE6DCA112"};
    v.amiibo_open=true;v.nfc_categories=false;v.amiibo_row=0;
    const auto tag_before=v.amiibo_to_send;tap(s::Address);
    if(v.amiibo_row!=0||v.amiibo_to_send!=tag_before)throw std::runtime_error("Setup release leaked into the NFC browser");
    v.amiibo_open=false;v.amiibo_row=-1;
    for(unsigned i=0;i<3;++i){tap(s::Tab(i));TypePhysicalField(v,s::Field::Address,"127.0.0.1",tap);TypePhysicalField(v,s::Field::Code,codes[i],tap);}
    for(unsigned i=0;i<3;++i){tap(s::Tab(i));if(Field(v.address_field)!="127.0.0.1"||Field(v.code_field)!=codes[i])
        throw std::runtime_error("Physical emulator tab lost its draft");}
    tap(s::Code);tap(s::Keyboard[41].area);tap(s::Keyboard[42].area);
    if(Field(v.code_field)!=codes[2]||v.physical_editor.Active())throw std::runtime_error("Keyboard Cancel lost the prior code");
    const auto capture=[&](const wchar_t* name){
        Canvas canvas;const auto screen=GetDC(nullptr);const bool ready=canvas.Prepare(screen,854,480);ReleaseDC(nullptr,screen);
        if(!ready)throw std::runtime_error("Physical setup render fixture failed");
        DrawPhysicalSetup(v,canvas.dc,L"Offline preview: select a host and enter its connection code.");
        std::vector<std::uint32_t> pixels(854*480);BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=854;info.bmiHeader.biHeight=-480;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        SelectObject(canvas.dc,canvas.old);const auto lines=GetDIBits(canvas.dc,canvas.bitmap,0,480,pixels.data(),&info,DIB_RGB_COLORS);SelectObject(canvas.dc,canvas.bitmap);
        if(lines!=480)throw std::runtime_error("Physical setup pixels were not rendered");
        BITMAPFILEHEADER file{};file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(info.bmiHeader);file.bfSize=file.bfOffBits+DWORD(pixels.size()*4);
        std::ofstream out(directory/name,std::ios::binary);out.write(reinterpret_cast<const char*>(&file),sizeof(file));
        out.write(reinterpret_cast<const char*>(&info.bmiHeader),sizeof(info.bmiHeader));
        out.write(reinterpret_cast<const char*>(pixels.data()),std::streamsize(pixels.size()*4));
        if(!out)throw std::runtime_error("Could not save physical setup render evidence");
    };
    capture(L"physical-connection-preview.bmp");
    tap(s::Code);capture(L"physical-keyboard-preview.bmp");tap(s::Keyboard[43].area);
    tap(s::Code);tap(s::Keyboard[41].area);v.linked=true;
    raw[3]=2;feed();raw[3]=0;feed();
    if(v.setup||v.physical_editor.Active()||Field(v.code_field)!=codes[2]||v.home_until<=a::Now())
        throw std::runtime_error("Short HOME did not cancel editing and retain native HOME behavior");
    v.setup=true;v.linked=false;v.home_until=0;
    TypePhysicalField(v,s::Field::Code,"bad",tap);
    const auto invalid_generation=v.connection.load();tap(s::Connect);
    if(!v.setup||v.connection!=invalid_generation||Field(v.code_field)!="bad"||std::filesystem::exists(v.PairingFor(2)))
        throw std::runtime_error("Invalid on-pad code was cleared or trusted");
    TypePhysicalField(v,s::Field::Code,codes[2],tap);
    const auto before=v.connection.load();tap(s::Connect);
    if(v.setup||v.connection!=before+1||v.ip!="127.0.0.1"||v.code!=codes[2]||std::filesystem::exists(v.PairingFor(2)))
        throw std::runtime_error("On-pad Connect failed or trusted a pairing before authentication");
    // A held setup contact remains swallowed after Connect changes the page.
    v.physical_setup_contact=true;
    if(!PhysicalSetupTouch(v,{427,240},false)||v.touch)throw std::runtime_error("Held setup contact leaked after page transition");
    v.physical_setup_contact=false;v.setup=true;
    const PairingRecord saved{"127.0.0.1",codes[2]},other{"127.0.0.1",codes[0]};
    v.saved_hosts[2]=saved;v.saved_hosts[0]=other;
    if(!v.WritePairing(v.PairingFor(2),saved)||!v.WritePairing(v.PairingFor(0),other))throw std::runtime_error("Physical pairing fixtures could not be saved");
    tap(s::Disconnect);
    if(!v.ip.empty()||!v.code.empty()||Field(v.code_field)!=codes[2]||v.ReadPairing(v.PairingFor(2))!=saved)
        throw std::runtime_error("Disconnect erased the saved profile or kept automatic attempts active");
    tap(s::Forget);
    if(v.ReadPairing(v.PairingFor(2))!=saved||!v.physical_forget_confirm)throw std::runtime_error("Forget was not confirmed separately");
    tap(s::Forget);
    if(std::filesystem::exists(v.PairingFor(2))||v.ReadPairing(v.PairingFor(0))!=other)
        throw std::runtime_error("Forget did not isolate the selected emulator");
    v.pairing=oldPairing;
    v.saved_hosts={};v.host_drafts={};v.host_tab=0;v.physical_code_reveal=false;
    v.physical_editor={};v.physical_setup_contact=false;v.setup=true;v.linked=false;
    SetWindowTextW(v.address_field,L"");SetWindowTextW(v.code_field,L"");
}
void DrawPhysicalSetup(View& v,HDC dc,const std::wstring& status){
    namespace s=doubleshot::setup;
    constexpr auto ink=RGB(35,65,80),blue=RGB(30,140,200);
    Gloss(dc,{0,0,854,480},RGB(249,252,254),RGB(217,235,244));
    const auto font=CreateFontW(-21,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    const auto old=font?SelectObject(dc,font):nullptr;
    const auto rect=[](s::Rect r){return RECT{r.left,r.top,r.right,r.bottom};};
    const auto button=[&](s::Rect area,const std::wstring& text,bool selected=false,bool enabled=true){
        auto r=rect(area);Gloss(dc,r,selected?RGB(64,171,223):RGB(255,255,255),selected?RGB(28,132,190):RGB(226,238,244));
        const auto border=CreateSolidBrush(enabled?RGB(126,170,192):RGB(200,210,215));FrameRect(dc,&r,border);DeleteObject(border);
        const auto saved=SaveDC(dc);SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,enabled?(selected?RGB(255,255,255):ink):RGB(165,180,188));
        DrawTextW(dc,text.c_str(),int(text.size()),&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        RestoreDC(dc,saved);
    };
    if(const auto icon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101)))DrawIconEx(dc,20,16,icon,32,32,0,nullptr,DI_NORMAL);
    PutText(dc,{62,10,690,54},L"Double Shot - GamePad connection",ink);button(s::Menu,L"Menu");
    constexpr std::array labels{L"CemuX",L"AzaharX",L"melonDSX"};
    for(unsigned i=0;i<3;++i)button(s::Tab(i),labels[i],i==v.host_tab);
    PutText(dc,{20,111,676,137},L"PC address",ink);
    PutText(dc,{20,183,676,208},L"Pairing code (case-sensitive when using the short code)",ink);
    const auto field=[&](s::Rect area,s::Field which,HWND edit){
        auto r=rect(area);const auto value=Field(edit);const bool focus=v.physical_editor.field==which;
        FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        const auto border=CreateSolidBrush(focus?blue:RGB(126,170,192));FrameRect(dc,&r,border);DeleteObject(border);
        r.left+=12;r.right-=12;
        const auto shown=which==s::Field::Code&&!v.physical_code_reveal?std::string(value.size(),'*'):value;
        PutText(dc,r,value.empty()?L"Tap to enter":std::wstring(shown.begin(),shown.end()),value.empty()?RGB(140,158,169):ink);
    };
    field(s::Address,s::Field::Address,v.address_field);field(s::Code,s::Field::Code,v.code_field);
    button(s::Reveal,v.physical_code_reveal?L"Hide":L"Show");
    if(v.physical_editor.Active()){
        for(const auto& key:s::Keyboard){const auto label=v.physical_editor.Label(key);
            button(key.area,std::wstring(label.begin(),label.end()),key.action==s::Action::Shift&&v.physical_editor.capitals,v.physical_editor.Enabled(key));}
    }else{
        button(s::Connect,L"Connect");button(s::Disconnect,L"Disconnect");button(s::Forget,v.physical_forget_confirm?L"Confirm forget":L"Forget pairing");
        PutText(dc,{20,330,834,408},status,ink);
        PutText(dc,{20,416,834,442},L"On PC: File > Double Shot Setup for the address and code.",blue);
        PutText(dc,{20,446,834,474},L"Short HOME: native HOME. Hold HOME 5 seconds: Double Shot.",blue);
    }
    if(old)SelectObject(dc,old);if(font)DeleteObject(font);
}
#endif

#ifdef DOUBLE_SHOT_GAMEPAD_C5
#include "BlueGamePadMenu.inc"
#include "GamePadPairing.inc"
#endif
struct PairingInvite { unsigned tab{}; PairingRecord record; };
std::optional<PairingInvite> ReadPairingInvite(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    const auto size=file.tellg();
    if (size<=0 || size>256) return {};
    file.seekg(0);
    std::string content(static_cast<std::size_t>(size),'\0');
    if (!file.read(content.data(),static_cast<std::streamsize>(content.size()))) return {};
    std::istringstream lines(std::move(content));
    std::array<std::string,4> values;
    for (auto& line:values) {
        if (!std::getline(lines,line)) return {};
        if (!line.empty() && line.back()=='\r') line.pop_back();
    }
    if (lines.peek()!=std::char_traits<char>::eof() || values[0]!="DoubleShot/1" ||
        (values[1]!="CemuX" && values[1]!="AzaharX") || !LanAddress(values[2])) return {};
    try { a::ParseKey(values[3]); } catch (const std::runtime_error&) { return {}; }
    return PairingInvite{values[1]=="AzaharX"?1u:0u,{std::move(values[2]),std::move(values[3])}};
}
bool LoadPairingInvite(View& view,const std::filesystem::path& path) {
    const auto invite=ReadPairingInvite(path);
    if (!invite) { view.Status(L"Invalid pairing file. Use a fresh private file from the PC host."); return false; }
    {
        std::lock_guard guard(view.mutex);
        ++view.connection; view.use_saved_hosts=false;
        view.ip.clear(); view.code.clear(); view.pixels.reset();
    }
    view.linked=false; view.rumble_until=0;
    SelectHostTab(view,invite->tab);
    SetWindowTextA(view.address_field,invite->record.ip.c_str());
    SetWindowTextA(view.code_field,invite->record.code.c_str());
    {
        std::lock_guard guard(view.mutex);
        view.host_drafts[invite->tab]=invite->record;
    }
    view.setup=true; view.panel=false; view.overlay_open=false;
    EndTouch(view,true); Layout(view);
    view.Status(L"Pairing file loaded. Select Connect to verify and remember it.");
    return true;
}
void ImportInvite(View& view) {
    ComPtr<IFileOpenDialog> dialog;
    auto hr=CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog));
    if (SUCCEEDED(hr)) {
        const COMDLG_FILTERSPEC formats[]={{L"Double Shot pairing file",L"*.dshot"}};
        hr=dialog->SetFileTypes(1,formats);
    }
    if (SUCCEEDED(hr)) hr=dialog->SetOptions(FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_NOCHANGEDIR);
    if (SUCCEEDED(hr)) hr=dialog->Show(view.window);
    if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
    ComPtr<IShellItem> item;
    if (SUCCEEDED(hr)) hr=dialog->GetResult(&item);
    PWSTR path=nullptr;
    if (SUCCEEDED(hr)) hr=item->GetDisplayName(SIGDN_FILESYSPATH,&path);
    if (SUCCEEDED(hr) && path) LoadPairingInvite(view,path);
    else view.Status(L"Could not open the pairing file.");
    CoTaskMemFree(path);
}

#endif
LRESULT CALLBACK Window(HWND window,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCCREATE) {
        const auto* create=reinterpret_cast<const CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* view=reinterpret_cast<View*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (!view) return DefWindowProcW(window,msg,w,l);
    switch (msg) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    case WM_WINDOWPOSCHANGING:
        if(view->blue_mode){reinterpret_cast<WINDOWPOS*>(l)->flags&=~SWP_SHOWWINDOW;}
        return DefWindowProcW(window,msg,w,l);
    case doubleshot::build::QueryMessage:return doubleshot::build::Revision;
    case doubleshot::build::RootQueryMessage:return view&&view->blue_mode?
        doubleshot::build::RootToken(doubleshot::desktop::Root()):0;
    case doubleshot::menu::WakeMessage:
        if(w==4)return 0; // Obsolete country wake: installer now owns region setup.
        view->blue_mode=true;
        ShowWindow(window,SW_HIDE);
        view->mic_enabled=false;view->camera_enabled=false;
        if(w==3){view->blue_lifetime.Own();MaintainBlueMenu(*view);return 0;}
        if(w==1){ShowGamePadPairing(*view);return 0;}
        OpenBlueMenu(*view,w==2?1:w==1?2:0);
        if(w==2){ShowWindow(window,SW_HIDE);PickAmiiboFolder(*view,nfc::Family::Amiibo);return 0;}
        return 0;
#endif
    case WM_GETMINMAXINFO: {
        auto* size=reinterpret_cast<MINMAXINFO*>(l);
        size->ptMinTrackSize={640,420}; return 0;
    }
    case WM_COMMAND:
#ifdef DOUBLE_SHOT_AZAHAR
        if (LOWORD(w)>=FirstHostTab && LOWORD(w)<FirstHostTab+view->host_tabs.size()) {
            if (HIWORD(w)==BN_CLICKED) SelectHostTab(*view,LOWORD(w)-FirstHostTab);
            return 0;
        }
#endif
        switch (LOWORD(w)) {
        case ToggleHome:
            view->show_home=!view->show_home;
            CheckMenuItem(GetMenu(window),ToggleHome,MF_BYCOMMAND|(view->show_home?MF_CHECKED:MF_UNCHECKED));
            if (!view->show_home) view->home_until=0;
            view->SaveOptions();
            Layout(*view); return 0;
        case PulseHome:
            if (view->show_home && view->linked && !view->panel && !view->setup) {
                SetFocus(window);
                view->home_until=a::Now()+125000;
            }
            return 0;
        case FitWindow: {
            RECT r{}; if (GetWindowRect(window,&r)) FitToWorkArea(window,r);
            return 0;
        }
        case ToggleMic:
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            if(view->output.Enabled()&&!(view->output.Read().capabilities&doubleshot::device::Microphone)){view->mic_enabled=false;view->Status(L"Microphone needs accessory-enabled firmware and a paired GamePad. No PC microphone will be substituted.");return 0;}
#endif
            view->mic_enabled=!view->mic_enabled;
            view->mic_state=view->mic_enabled?1:0;
            CheckMenuItem(GetMenu(window),ToggleMic,MF_BYCOMMAND|(view->mic_enabled?MF_CHECKED:MF_UNCHECKED));
            view->SaveOptions();
            view->Changed(); return 0;
        case RumbleStrength: ShowRumbleStrength(*view); return 0;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        case PhysicalGamePad: {
            const auto port=doubleshot::device::ChoosePort(window,(view->output.Read().capabilities&doubleshot::device::IrReadOnlyProbe)!=0);
            if(port==L"IR-PROBE"){
                view->Status(view->output.ProbeIr()?L"IR read-only probe started; no application packets or figure writes will be sent.":L"IR probe is unavailable or busy.");return 0;
            }
            if(port==L"OFF") {
                view->blue_usb_paused=true;
                view->blue_mode=false;view->blue_open=false;view->blue_latched=false;view->blue_autoresume=false;
                view->output.Stop();RemovePropW(window,L"DoubleShotPhysicalOutput");
                {std::lock_guard guard(view->mutex);++view->connection;view->ip.clear();}
                view->linked=false;view->setup=true;view->panel=false;view->overlay_open=false;Layout(*view);ShowWindow(window,SW_SHOW);
                view->Status(L"GamePad bridge disconnected. Saved address/code retained in the form; emulator's local view can return.");
            }
            else if(!port.empty()) {
                view->blue_usb_paused=false;
                if(!view->output.Start(port,doubleshot::device::ExecutableDirectory()))view->Status(L"Could not start private GamePad bridge. Check GamePad-bridge.log.");
                else {
                    view->blue_mode=true;OpenBlueMenu(*view);
                    if(view->blue_mode){
                        for(const auto& p:doubleshot::device::NativePorts())if(p.name==port){
                            std::wofstream save(doubleshot::desktop::Root()/L"native-adapter.txt");save<<p.identity;
                        }
                    }
                    view->mic_enabled=false;view->camera_enabled=false;
                    SetPropW(window,L"DoubleShotPhysicalOutput",reinterpret_cast<HANDLE>(1));
                    SetWindowPos(window,nullptr,0,0,854,480,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                }
            }
            return 0;
        }
#endif
#ifdef CEMUX_ALLY_CAMERA
        case ToggleCamera:
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            if(view->output.Enabled()){
                if(!(view->output.Read().capabilities&doubleshot::device::CameraEncoded)){view->camera_enabled=false;view->Status(L"Camera receive needs accessory-enabled firmware and a paired GamePad.");return 0;}
                view->camera_enabled=!view->camera_enabled;view->camera_state=view->camera_enabled?1:0;
                view->Status(view->camera_enabled?L"GamePad camera enabled; waiting for the emulator to request a frame.":L"GamePad camera disabled.");view->Changed();return 0;
            }
#endif
            view->camera_enabled=!view->camera_enabled;
            view->camera_state=view->camera_enabled?1:0;
            view->SaveOptions();
            view->Changed(); return 0;
#endif
        case SetNfcPaths:
            if constexpr (AmiiboPicker) {
                view->overlay_open=false; view->amiibo_open=true; view->nfc_categories=true; view->nfc_paths=true;
                view->amiibo_row=-1; view->Changed();
            }
            return 0;
        case ControllerChoice:
            if (HIWORD(w)==CBN_SELCHANGE && view->device) {
                const auto row=SendMessageW(view->controller_choice,CB_GETCURSEL,0,0);
                if (row!=CB_ERR) {
                    const auto id=SendMessageW(view->controller_choice,CB_GETITEMDATA,static_cast<WPARAM>(row),0);
                    if (id!=CB_ERR && view->device->Select(static_cast<SDL_JoystickID>(id))) view->SaveController();
                }
                view->selected=-1; UpdateControls(*view);
            }
            return 0;
        case ShowConnection:
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            if(view->output.Enabled()){
                FinishPhysicalEdit(*view,true);view->physical_code_reveal=view->physical_forget_confirm=false;
            }
#endif
            view->setup=!view->setup; view->panel=false; view->overlay_open=false; view->selected=-1;
            EndTouch(*view,true); Layout(*view); SetFocus(window); return 0;
        case ConnectHost: StartLink(*view); return 0;
#ifdef DOUBLE_SHOT_AZAHAR
        case ImportPairing: return 0;
#endif
        case ForgetHost:
#ifdef DOUBLE_SHOT_AZAHAR
            if (view->host_tab<view->saved_hosts.size()) {
                const auto tab=view->host_tab;
                const auto record=view->PairingFor(tab);
                bool current=false;
                PairingRecord forgotten;
                {
                    std::lock_guard lock(view->mutex);
                    forgotten=std::exchange(view->saved_hosts[tab],{});
                    view->host_drafts[tab].reset();
                    current=!forgotten.ip.empty() && forgotten==PairingRecord{view->ip,view->code};
                    if (current) {
                        view->ip.clear(); view->code.clear(); ++view->connection; view->pixels.reset();
                    }
                }
                DeleteFileW(record.c_str());
                if (!forgotten.ip.empty() && view->ReadPairing(view->pairing)==forgotten)
                    DeleteFileW(view->pairing.c_str());
                if (!view->legacy_pairing.empty() && view->legacy_pairing!=view->pairing) {
                    DeleteFileW(View::PairingFor(view->legacy_pairing,tab).c_str());
                    if (!forgotten.ip.empty() && view->ReadPairing(view->legacy_pairing)==forgotten)
                        DeleteFileW(view->legacy_pairing.c_str());
                }
                if (current) {
                    view->linked=false; view->rumble_until=0;
                }
                SelectHostTab(*view,tab,true);
            }
            return 0;
#else
            {
                std::lock_guard lock(view->mutex);
                view->ip.clear(); view->code.clear(); ++view->connection; view->pixels.reset();
                view->saved_hosts={};
            }
            view->linked=false; view->rumble_until=0; view->setup=true;
            DeleteFileW(view->pairing.c_str());
#ifdef DOUBLE_SHOT_AZAHAR
            DeleteFileW(view->PairingFor(false).c_str());
            DeleteFileW(view->PairingFor(true).c_str());
            DeleteFileW(view->PairingFor(2u).c_str());
#endif
            if (!view->legacy_pairing.empty() && view->pairing!=view->legacy_pairing)
                DeleteFileW(view->legacy_pairing.c_str());
            SetWindowTextW(view->address_field,L""); SetWindowTextW(view->code_field,L"");
            view->Status(L"Host forgotten. Enter a new address and code."); Layout(*view); return 0;
#endif
        case ShowControls:
            view->panel=!view->panel; view->setup=false; view->overlay_open=false; view->selected=-1; EndTouch(*view,true);
            view->refresh_choices_at=0;
            UpdateControls(*view); Layout(*view); SetFocus(window); return 0;
        case NextController:
            if (view->device) { view->device->SelectNext(); view->SaveController(); }
            UpdateControls(*view); return 0;
        case ResetBindings:
            if (!view->CanEditBindings()) return 0;
            { std::lock_guard lock(view->mutex);
              view->Bindings(view->pad_state.raw,view->EditsAzaharBindings())=
                  view->pad_state.raw?ctl::RawDefault:ctl::Default; }
            view->selected=-1;
            view->SaveBindings(view->pad_state.raw,view->EditsAzaharBindings());
            view->Changed(); return 0;
        case SwapFaceButtons:
        case SwapXY: {
            const bool for_azahar=view->EditsAzaharBindings();
            if (!view->CanEditBindings()) return 0;
            const bool raw=view->pad_state.raw;
            const unsigned first=LOWORD(w)==SwapXY?2:0;
            {
                std::lock_guard lock(view->mutex);
                auto& bindings=view->Bindings(raw,for_azahar);
                std::swap(bindings[first],bindings[first+1]);
            }
            view->selected=-1; view->SaveBindings(raw,for_azahar); view->Changed(); return 0;
        }
        case ToggleMotion:
            view->motion_enabled=!view->motion_enabled;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            if(view->motion_enabled)view->physical_neutral.Reset();
#endif
            CheckMenuItem(GetMenu(window),ToggleMotion,MF_BYCOMMAND|(view->motion_enabled?MF_CHECKED:MF_UNCHECKED));
            view->Changed(); return 0;
        case ToggleRumble:
            view->rumble_enabled=!view->rumble_enabled;
            CheckMenuItem(GetMenu(window),ToggleRumble,MF_BYCOMMAND|(view->rumble_enabled?MF_CHECKED:MF_UNCHECKED));
            view->Changed(); return 0;
        case PulseRumble:
            view->pulse_until=a::Now()+300000; return 0;
        case CheckDevices: {
            UINT32 microphones=0,cameras=0;
            const auto mic=a::CaptureDeviceCount(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID,microphones);
            const auto camera=a::CaptureDeviceCount(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID,cameras);
            const auto text=L"Microphones: "+(SUCCEEDED(mic)?std::to_wstring(microphones):L"Unavailable")+
                L"\nCameras: "+(SUCCEEDED(camera)?std::to_wstring(cameras):L"Unavailable")+
                L"\n\nThis only checks what Windows can see. No audio or pictures were captured or sent.";
            MessageBoxW(window,text.c_str(),L"GamePad capture device check",MB_OK);
            return 0;
        }
        }
        break;
    case WM_TIMER:
        if(w==2&&view->blue_fixture){
            const auto elapsed=GetTickCount64()-view->blue_test_started;
            if(view->linked&&!view->blue_retried&&elapsed>=6000&&view->blue_selected>=0){
                view->blue_retried=true;SelectBlueHost(*view,unsigned(view->blue_selected));
            }
            if(elapsed>=18000){
                const auto expected=a::Env("DOUBLE_SHOT_PRIVATE_EXPECT_HOST");
                const unsigned index=expected=="AzaharX"?1:expected=="melonDSX"?2:0;
                bool frame=false;{std::lock_guard guard(view->mutex);frame=bool(view->pixels);}
                const bool slots=index==2||(view->figure_write_caps&nfc::Skylanders16);
                const bool ok=view->linked&&view->blue_selected==int(index)&&view->blue_auth_count>=2&&frame&&slots&&view->capture_demand_updates>0&&
                    view->azahar==(index>0)&&view->melonds==(index==2);
                std::ofstream report(view->blue_test_report);
                report<<"passed="<<ok<<"\nhost="<<expected<<"\nauthenticated_sessions="<<view->blue_auth_count
                    <<"\nframe="<<frame<<"\nreconnect="<<view->blue_retried<<"\n";
                report<<"selected="<<view->blue_selected<<"\nregistrations="<<bool(view->blue_hosts[0])<<bool(view->blue_hosts[1])<<bool(view->blue_hosts[2])<<"\n";
                report<<"accessory_demand_updates="<<view->capture_demand_updates<<"\n";
                report<<"figure_capabilities="<<view->figure_write_caps<<"\nskylanders_slots="<<(slots&&index!=2?16:0)<<"\n";
                {std::lock_guard guard(view->mutex);report<<"status="<<std::string(view->status.begin(),view->status.end())<<"\n";}
                report.close();KillTimer(window,2);SendMessageW(window,WM_CLOSE,0,0);
            }
            return 0;
        }
        if (w==1) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            MaintainBlueMenu(*view);
#endif
            UpdateControls(*view);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            PublishDeviceView(*view);
#endif
            return 0; }
        break;
    case WM_KEYDOWN:
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(w==VK_ESCAPE&&view->blue_mode){OpenBlueMenu(*view);return 0;}
#endif
        if (w==VK_F1 && !(l&(1ll<<30))) { SendMessageW(window,WM_COMMAND,ShowControls,0); return 0; }
        if constexpr (Overlay) if (w==VK_ESCAPE) {
            if (view->amiibo_open) { view->amiibo_open=false; view->amiibo_row=-1; view->Changed(); return 0; }
            if (view->setup) SendMessageW(window,WM_COMMAND,ShowConnection,0);
            else if (view->panel) SendMessageW(window,WM_COMMAND,ShowControls,0);
            else { view->overlay_open=!view->overlay_open; EndTouch(*view,true); view->Changed(); }
            return 0;
        }
        break;
    case WM_SETFOCUS: view->active=true; return 0;
    case WM_KILLFOCUS:
        view->active=false; view->pointer=0; EndTouch(*view,true);
        view->amiibo_row=-1;
        if (GetCapture()==window) ReleaseCapture();
        return 0;
    case WM_POINTERDOWN: case WM_POINTERUPDATE: case WM_POINTERUP: case WM_POINTERCAPTURECHANGED: {
        const auto id=GET_POINTERID_WPARAM(w);
        POINTER_INPUT_TYPE type{};
        if (view->pointer!=id && (!GetPointerType(id,&type) || type!=PT_TOUCH)) break;
        if (msg==WM_POINTERDOWN) {
            if (view->pointer) return 0;
            view->pointer=id; SetFocus(window);
        }
        if (view->pointer!=id) return 0;
        if (msg==WM_POINTERUP || msg==WM_POINTERCAPTURECHANGED || IS_POINTER_CANCELED_WPARAM(w)) {
            if (msg==WM_POINTERUP && view->amiibo_open && !IS_POINTER_CANCELED_WPARAM(w)) {
                POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)}; ScreenToClient(window,&p);
                AmiiboPointer(*view,p,true);
            }
            view->amiibo_row=-1;
            EndTouch(*view,msg!=WM_POINTERUP); view->pointer=0; return 0;
        }
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)}; ScreenToClient(window,&p);
        PointerAt(*view,p,msg==WM_POINTERDOWN);
        return 0;
    }
    case WM_LBUTTONUP:
        if (view->pointer) return 0;
        if (view->amiibo_open) AmiiboPointer(*view,{GET_X_LPARAM(l),GET_Y_LPARAM(l)},true);
        view->amiibo_row=-1;
        EndTouch(*view,false);
        if (GetCapture()==window) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED: view->amiibo_row=-1; EndTouch(*view,false); return 0;
    case WM_MOUSEWHEEL:
        if (view->amiibo_open && !view->nfc_categories) {
            RECT bounds{}; GetClientRect(window,&bounds);
            ScrollAmiibo(*view,OverlayAreas(window,bounds),-3*GET_WHEEL_DELTA_WPARAM(w)/WHEEL_DELTA);
            return 0;
        }
        break;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: {
        if (view->pointer) return 0;
        const POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (msg==WM_LBUTTONDOWN) { SetFocus(window); if (!view->panel) SetCapture(window); }
        PointerAt(*view,p,msg==WM_LBUTTONDOWN);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: if (view->setup_button) Layout(*view); return 0;
    case WM_DPICHANGED: {
        const auto* r=reinterpret_cast<const RECT*>(l);
        if constexpr (Overlay) FillDisplay(window,*r);
        else FitToWorkArea(window,*r);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        if constexpr (Overlay) {
            RECT r{}; if (GetWindowRect(window,&r)) FillDisplay(window,r);
            return 0;
        }
        break;
    case NewPicture:
        view->painting=false; InvalidateRect(window,nullptr,FALSE); return 0;
#ifdef DOUBLE_SHOT_AZAHAR
    case PairingNeedsAttention:
        if (view->connection==w && !view->linked) {
            view->setup=true; view->panel=false; view->overlay_open=false;
            view->return_from_connection=false;
            EndTouch(*view,true); Layout(*view);
            view->Status(L"Pairing rejected. Enter the host's current connection code.");
        }
        return 0;
#endif
    case Paired:
        if(view->connection==w&&view->blue_fixture)++view->blue_auth_count;
        if (view->connection==w) {
#ifdef DOUBLE_SHOT_AZAHAR
            if (!view->setup) view->host_tab=static_cast<unsigned>(l);
            if (view->panel) { view->selected=-1; Layout(*view); }
#endif
            view->SavePairing(static_cast<unsigned>(l));
        }
        return 0;
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    case StreamEnded:
        if (view->connection==w && !view->linked) {
            view->return_from_connection=true;
            view->setup=true; view->panel=false; view->overlay_open=false; view->amiibo_open=false;
            EndTouch(*view,true); Layout(*view); view->Changed();
        }
        return 0;
    case StreamReady:
        if (view->connection==w && view->linked && std::exchange(view->return_from_connection,false)) {
            view->setup=false; Layout(*view); view->Changed();
        }
        return 0;
    case StreamIdle:
        if (view->connection==w && view->linked) {
            view->return_from_connection=true;
            view->setup=true; view->panel=false; view->overlay_open=false; view->amiibo_open=false;
            view->home_until=0; view->rumble_until=0;
            EndTouch(*view,true); Layout(*view); view->Changed();
        }
        return 0;
#endif
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto target=BeginPaint(window,&ps);
        RECT r{}; GetClientRect(window,&r);
        if (!view->canvas.Prepare(target,r.right,r.bottom)) { EndPaint(window,&ps); return 0; }
        const auto dc=view->canvas.dc;
        const auto background=CreateSolidBrush(Overlay && !view->setup && !view->panel?RGB(0,0,0):RGB(16,24,33));
        FillRect(dc,&r,background); DeleteObject(background);
        bool has_video=false;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(BlueVisible(*view)){
            static Canvas blue;blue.Prepare(dc,854,480);DrawBlueMenu(*view,blue.dc);
            StretchBlt(dc,0,0,r.right,r.bottom,blue.dc,0,0,854,480,SRCCOPY);
        }else
#endif
        if (view->setup) {
            const LONG left=std::max(16L,(r.right-480)/2);
            const auto title=CreateFontW(29,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
            const auto old=SelectObject(dc,title);
            PutText(dc,{left,53,r.right-12,90},HostProfile?ProfileTitle:L"GamePad Link",RGB(219,244,250));
            SelectObject(dc,old); DeleteObject(title);
            PutText(dc,{left,94,r.right-12,123},L"Private second-screen play on your home LAN",RGB(114,205,215));
#ifdef DOUBLE_SHOT_AZAHAR
            constexpr LONG setup_offset=40;
#else
            constexpr LONG setup_offset=0;
#endif
            PutText(dc,{left,133+setup_offset,r.right-12,158+setup_offset},L"Host address",RGB(219,244,250));
            PutText(dc,{left,193+setup_offset,r.right-12,219+setup_offset},L"Pairing code",RGB(219,244,250));
            std::lock_guard lock(view->mutex);
            PutText(dc,{left,345+setup_offset,r.right-12,374+setup_offset},view->status,RGB(219,244,250));
        } else if (view->panel) DrawControls(*view,dc,r);
        else {
            std::shared_ptr<const std::vector<std::uint32_t>> frame;
            std::wstring statusLine;
            bool motion;
            { std::lock_guard lock(view->mutex); frame=view->pixels; statusLine=view->status; motion=view->pad_state.sensor_sample; }
            if(view->blue_mode&&view->amiibo_open)Gloss(dc,r,RGB(8,77,151),RGB(4,32,86));
            else has_video=frame && PaintFrame(dc,r,*frame,view->azahar);
            if constexpr (Overlay) {
                if (!has_video) PutText(dc,{24,r.bottom/2,r.right-24,r.bottom/2+30},statusLine,RGB(217,241,252));
                PaintOverlay(*view,dc,r,statusLine);
            } else {
                const RECT status{8,std::max(0L,r.bottom-28),r.right-8,r.bottom};
                const auto sensor=!view->motion_enabled?L"  |  Motion off":motion?L"  |  DS4 motion":
                    view->sensor_state>0?L"  |  Windows motion":L"  |  No motion data";
                PutText(dc,status,statusLine+L"  |  "+view->device_name+sensor,RGB(217,241,252));
            }
        }
        if (BitBlt(target,0,0,r.right,r.bottom,dc,0,0,SRCCOPY) && has_video) ++view->presents;
        EndPaint(window,&ps); return 0;
    }
    case WM_CLOSE:
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        view->stop=true;
        if(IsWindow(view->pair_dialog))DestroyWindow(view->pair_dialog);
        if(view->blue_mode){view->blue_usb_paused=true;view->output.Capture(0);}
#endif
        view->SaveOptions(); view->stop=true; DestroyWindow(window); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window,msg,w,l);
}
void Put16(std::uint8_t* p,unsigned v) {
    p[0]=static_cast<std::uint8_t>(v); p[1]=static_cast<std::uint8_t>(v>>8);
}
struct Input {
    unsigned sequence{};
    std::array<std::uint8_t,a::ReportBytes> Poll(View& view,bool check,unsigned leg,std::uint64_t ms) {
        std::array<std::uint8_t,a::ReportBytes> raw{};
        Put16(raw.data(),++sequence);
        ctl::Motion motion;
        unsigned buttons=0,x=2034,y=2300;
        std::uint32_t extra_buttons=0;
        bool touch=false, motion_available=false;
        std::array<int,4> axes{};
        bool physical_setup=false;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        physical_setup=view.output.Enabled()&&(view.setup||(view.blue_mode&&(view.blue_open||view.amiibo_open)));
#endif
        if (check) {
            const auto phase=ms%2000;
            const bool native_home_check=a::Env("CEMUX_ALLY_BIND")=="127.0.0.1" &&
                a::Env("DOUBLE_SHOT_NATIVE_HOME_CHECK")=="1";
            if constexpr (Overlay) {
                static const bool home_check=a::Env("CEMUX_ALLY_BIND")=="127.0.0.1" && a::Env("CEMUX_ALLY_HOME_CHECK")=="1";
                if (home_check && ((ms>=9000 && ms<9230) || (ms>=16000 && ms<16230)))
                    extra_buttons|=gamepad::link_buttons::Bit(gamepad::link_buttons::DigitalHome);
            }
            if (phase<200 || ((leg>1 || ms>=20000) && phase<1750)) buttons|=0x8000;
            if (leg>1 && ms>=9000 && phase>=1750 && phase<1880) buttons|=0x4000;
            if (leg==1 && ms>=30500) { buttons|=0x8080; axes[0]=20480; touch=true; }
            if (leg>1 && ms>=900 && phase>=550 && phase<750) touch=true;
            if (leg>1 && ms>=3500 && phase<1300) axes[0]=-22000;
            if (leg>1 && ms>=3500 && phase<1300) {
                axes[2]=phase<700?24000:-24000;
                motion.accel[0]=0.25; motion.gyro[2]=1.0;
                motion_available=true;
            }
            if (native_home_check) {
                buttons=(ms<25000 && phase<200) || (ms>=40000 && ms<40200)?0x8000:0;
                touch=false; axes={}; motion={};
                motion_available=false;
                if ((ms>=30000 && ms<33000) || (ms>=50000 && ms<53000))
                    extra_buttons|=gamepad::link_buttons::Bit(gamepad::link_buttons::DigitalHome);
                if (const auto path=a::Env("DOUBLE_SHOT_HOME_TEST_COMMAND");!path.empty()) {
                    std::string command;
                    std::ifstream file(std::filesystem::u8path(path));
                    file>>command;
                    buttons=command=="A"?0x8000:command=="B"?0x4000:command=="X"?0x2000:command=="PLUS"?8:
                        command=="RIGHT"?0x0400:command=="LEFT"?0x0800:
                        command=="UP"?0x0200:command=="DOWN"?0x0100:0;
                    if (command=="TOUCH") {
                        unsigned px{},py{};
                        if (file>>px>>py && px<320 && py<240) {
                            touch=true;x=92+3883*px/320;y=3841-3440*py/240;
                        }
                    }
                    extra_buttons=command=="HOME"?gamepad::link_buttons::Bit(gamepad::link_buttons::DigitalHome):0;
                }
            }
        } else if (!physical_setup && view.active && !view.panel && !view.overlay_open &&
                   (!view.setup || (view.linked && view.azahar))) {
            bool controller=false;
            {
                std::lock_guard lock(view.mutex);
                controller=view.pad_state.connected;
                if constexpr (HostProfile) {
                    const auto& layout=view.Bindings(view.pad_state.raw,view.azahar);
                    buttons=ctl::Map(view.pad_state.buttons,layout);
                    if (!view.pad_state.raw) extra_buttons=view.pad_state.buttons;
                } else
                    buttons=ctl::Map(view.pad_state.buttons,view.pad_state.raw?view.raw_bindings:view.bindings);
                axes=view.pad_state.axes;
                touch=view.touch || view.pending_tap; view.pending_tap=false; x=view.x; y=view.y;
                if (view.motion_enabled) {
                    if (view.pad_state.sensor_sample) { motion=view.pad_state.motion; motion_available=true; }
                    else if (view.sampled && a::Now()-view.sampled<100000) { motion=view.motion; motion_available=true; }
                }
            }
            if constexpr (!HostProfile) if (!controller) {
                const auto key=[](int k){return (GetAsyncKeyState(k)&0x8000)!=0;};
                if (key(VK_RETURN)) buttons|=0x8000;
                if (key(VK_ESCAPE)) buttons|=0x4000;
                if (key(VK_LEFT)) axes[0]=-32768;
                if (key(VK_RIGHT)) axes[0]=32767;
                if (key(VK_DOWN)) axes[1]=-32768;
                if (key(VK_UP)) axes[1]=32767;
            }
            if constexpr (HostProfile) if (a::Now()<view.home_until)
                extra_buttons|=gamepad::link_buttons::Bit(Overlay?gamepad::link_buttons::DigitalHome:gamepad::link_buttons::Guide);
        }
        ctl::PackMotion(raw.data(),motion);
#ifdef DOUBLE_SHOT_AZAHAR
        gamepad::link_state::Write(raw.data(),motion_available);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if((view.blue_mode&&(view.output.Enabled()||view.blue_fixture))||
            (check&&a::Env("DOUBLE_SHOT_NATIVE_HOME_CHECK")=="1"))raw[gamepad::link_state::Offset+3]|=4;
        if(view.blue_mode&&view.output.Enabled())raw[gamepad::link_state::Offset+3]|=8;
        if(view.blue_mode&&view.output.Enabled()&&(view.output.Read().capabilities&doubleshot::device::NativeIr))raw[gamepad::link_state::Offset+3]|=16;
        if(view.blue_mode&&view.output.Enabled()&&(view.output.Read().capabilities&doubleshot::device::PhysicalNfcWrite))raw[gamepad::link_state::Offset+3]|=32;
#endif
#endif
        if constexpr (HostProfile) gamepad::link_buttons::Write(raw.data(),extra_buttons);
        if (buttons&0x00040000u) raw[80]|=0x80;
        if (buttons&0x00020000u) raw[80]|=0x40;
        raw[2]=static_cast<std::uint8_t>(buttons>>8); raw[3]=static_cast<std::uint8_t>(buttons);
        for (unsigned i=0;i<axes.size();++i)
            Put16(raw.data()+6+2*i,static_cast<unsigned>(2048+axes[i]*1536/32768));
        if (touch) {
            for (unsigned i=0;i<10;++i) { Put16(raw.data()+36+4*i,x); Put16(raw.data()+38+4*i,y); }
            raw[37]|=0x50;
        }
        return raw;
    }
};
#ifdef DOUBLE_SHOT_GAMEPAD_C5
void WritePhysicalTestRecord(View& view,std::ostream& out){
    Input input;const auto report=input.Poll(view,false,0,0);
    out.write(reinterpret_cast<const char*>(report.data()),report.size());
}
void WritePhysicalTestReport(View& view,const std::filesystem::path& path){
    std::ofstream out(path,std::ios::binary);WritePhysicalTestRecord(view,out);
}
#endif
#ifdef DOUBLE_SHOT_AZAHAR
bool AzaharMappingSelfTest(View& view) {
    const auto scratch=std::filesystem::temp_directory_path()/
        (L"double-shot-azahar-controls-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(a::Now()));
    if (!std::filesystem::create_directory(scratch)) return false;
    view.preferences=scratch/L"GamePad-Link-controls.txt";
    view.setup=false; view.panel=true; view.overlay_open=false; view.linked=true; view.active=true;
    view.selected=-1;
    view.pad_state={}; view.pad_state.connected=true; view.pad_state.raw=true;
    RECT bounds{}; GetClientRect(view.window,&bounds);
    const auto row=ControlRow(bounds,0);
    const POINT bind{(row.left+row.right)/2,(row.top+row.bottom)/2};
    view.azahar=false;
    PointerAt(view,bind,true);
    if (view.selected!=0) return false;
    view.azahar=true;
    PointerAt(view,bind,true);
    if (view.selected!=0) return false;
    view.pad_state.buttons=gamepad::link_buttons::Bit(ctl::RawDefault[1]);
    CaptureBinding(view,view.pad_state);
    if (view.selected>=0 || view.azahar_raw_bindings[0]!=ctl::RawDefault[1] ||
        view.raw_bindings!=ctl::RawDefault) return false;
    SendMessageW(view.window,WM_COMMAND,SwapXY,0);
    if (view.azahar_raw_bindings[2]!=ctl::RawDefault[3] || view.azahar_raw_bindings[3]!=ctl::RawDefault[2])
        return false;
    view.panel=false;
    const auto mapped=Input{}.Poll(view,false,1,0);
    view.azahar=false;
    const auto cemu=Input{}.Poll(view,false,1,0);
    if (mapped[2]!=0x80 || cemu[2]!=0x40 || mapped[3]!=0 || cemu[3]!=0) return false;
    wchar_t report_path[MAX_PATH]{};
    const auto length=GetEnvironmentVariableW(L"DOUBLE_SHOT_MAPPING_TEST_REPORT",report_path,MAX_PATH);
    if (length && length<MAX_PATH) {
        std::ofstream report(std::filesystem::path(report_path),std::ios::binary);
        if (!report.write(reinterpret_cast<const char*>(mapped.data()),mapped.size())) return false;
    }
    View restarted;
    restarted.preferences=view.preferences;
    restarted.LoadBindings(true,true);
    if (restarted.azahar_raw_bindings!=view.azahar_raw_bindings || restarted.raw_bindings!=ctl::RawDefault ||
        std::filesystem::exists(view.BindingsPath(true,false))) return false;
    const auto mount=view.sky_mounts[0];
    view.sky_mounts[0].path=L"unchanged-portal-slot";
    view.azahar=true;
    SendMessageW(view.window,StreamIdle,view.connection,0);
    const auto idle_input=Input{}.Poll(view,false,1,0);
    if (!view.setup || !view.linked || !view.return_from_connection ||
        view.sky_mounts[0].path!=L"unchanged-portal-slot" || idle_input[2]!=0x80) return false;
    SendMessageW(view.window,StreamReady,view.connection,0);
    if (view.setup || view.return_from_connection || !view.linked) return false;
    view.sky_mounts[0]=mount;
    view.azahar=false;
    std::filesystem::remove(view.BindingsPath(true,true));
    std::filesystem::remove(scratch);
    return true;
}
#endif

#ifdef DOUBLE_SHOT_AZAHAR
bool CemuMappingSelfTest(View& view) {
    const auto scratch=std::filesystem::temp_directory_path()/
        (L"Double-Shot-Cemu-mapping-"+std::to_wstring(a::Now()));
    std::filesystem::create_directory(scratch);
    view.preferences=scratch/L"GamePad-Link-controls.txt";
    view.azahar=false;view.melonds=false;view.host_tab=0;
    view.setup=false;view.panel=true;view.overlay_open=false;view.linked=true;view.active=true;
    view.raw_bindings=ctl::RawDefault;view.bindings=ctl::Default;
    const auto azahar=view.azahar_raw_bindings,melonds=view.melonds_raw_bindings;
    view.pad_state={};view.pad_state.connected=true;view.pad_state.raw=true;
    SendMessageW(view.window,WM_COMMAND,SwapFaceButtons,0);
    SendMessageW(view.window,WM_COMMAND,SwapXY,0);
    if(view.raw_bindings[1]!=ctl::RawDefault[0]||view.raw_bindings[2]!=ctl::RawDefault[3])return false;
    RECT bounds{};GetClientRect(view.window,&bounds);
    const auto row=ControlRow(bounds,4);
    PointerAt(view,{row.left+8,row.top+8},true);
    if(view.selected!=4)return false;
    view.pad_state.buttons=1u<<7;CaptureBinding(view,view.pad_state);
    if(view.selected>=0||view.raw_bindings[4]!=7)return false;
    view.pad_state.buttons=(1u<<7)|(1u<<ctl::RawDefault[0]);
    view.panel=false;view.touch=true;view.x=3975;view.y=401;
    const auto packet=Input{}.Poll(view,false,1,0);
    if(packet[2]!=0x40||packet[3]!=0x20||!(packet[37]&0x40))return false;
    if(view.azahar_raw_bindings!=azahar||view.melonds_raw_bindings!=melonds)return false;
    View reload;reload.preferences=view.preferences;reload.LoadBindings(true);
    if(reload.raw_bindings!=view.raw_bindings)return false;
    if(const auto file=a::Env("DOUBLE_SHOT_CEMU_MAPPING_TEST_REPORT");!file.empty()) {
        std::ofstream out(std::filesystem::u8path(file),std::ios::binary);
        out.write(reinterpret_cast<const char*>(packet.data()),packet.size());if(!out)return false;
    }
    view.pad_state.raw=false;view.pad_state.buttons=0;view.bindings=ctl::Default;view.panel=true;
    SendMessageW(view.window,WM_COMMAND,SwapFaceButtons,0);
    SendMessageW(view.window,WM_COMMAND,SwapXY,0);
    if(view.bindings[1]!=ctl::Default[0]||view.bindings[2]!=ctl::Default[3])return false;
    const auto standard_row=ControlRow(bounds,5);
    PointerAt(view,{standard_row.left+8,standard_row.top+8},true);
    view.pad_state.buttons=1;CaptureBinding(view,view.pad_state);
    view.panel=false;
    const auto standard_packet=Input{}.Poll(view,false,1,0);
    reload.LoadBindings(false);
    if(view.selected>=0||standard_packet[2]||standard_packet[3]!=0x10||reload.bindings!=view.bindings)return false;
    view.pad_state.raw=true;view.pad_state.buttons=(1u<<7)|(1u<<ctl::RawDefault[0]);
    view.touch=true;view.x=3975;view.y=401;
    return true;
}
#endif

bool OverlaySelfTest(View& view) {
    const auto click=[&](RECT r){PointerAt(view,{(r.left+r.right)/2,(r.top+r.bottom)/2},true);};
    if (GetMenu(view.window) || !(GetWindowLongPtrW(view.window,GWL_STYLE)&WS_POPUP)) return false;
    SendMessageW(view.window,WM_COMMAND,ShowConnection,0);
    RECT bounds{}; GetClientRect(view.window,&bounds);
    const auto a=OverlayAreas(view.window,bounds);
#ifdef CEMUX_ALLY_CAMERA
    if (view.camera_enabled || OverlayCommands[5]!=ToggleCamera) return false;
    click(a.menu); click(a.rows[5]);
    if (!view.camera_enabled || view.camera_state!=1 || view.touch) return false;
    click(a.rows[5]); click(a.menu);
    if (view.camera_enabled || view.camera_state || view.touch) return false;
    {
        namespace cam=gamepad::link_camera;
        auto inbox=std::make_unique<cam::Inbox>();
        auto frame=std::make_unique<cam::Frame>();
        const std::array<std::uint8_t,4> red{0,0,255,0};
        cam::PackRgb(*frame,red.data(),4,1,1);
        std::vector<std::uint8_t> surface(gamepad::ally::capture::GuestSurfaceBytes,0xaa);
        if (inbox->Read(surface,1) || inbox->Push(std::array<std::uint8_t,2>{0,1},1)) return false;
        for (unsigned i=0;i<cam::Chunks;++i) {
            if (inbox->Read(surface,1)) return false;
            a::Bytes chunk{static_cast<std::uint8_t>(i)};
            chunk.insert(chunk.end(),frame->data()+i*cam::Chunk,frame->data()+i*cam::Chunk+cam::Payload(i));
            if (!inbox->Push(chunk,1)) return false;
        }
        constexpr auto uv=gamepad::ally::capture::CameraPitch*gamepad::ally::capture::CameraHeight;
        if (!inbox->Read(surface,2) || surface[0]!=82 || surface[uv]!=90 || surface[uv+1]!=240 ||
            inbox->Read(surface,1+cam::Expiry)) return false;
        inbox->Clear();
        if (inbox->Read(surface,2)) return false;
    }
#endif
    click(a.menu);
    if (!view.overlay_open || view.touch || view.show_home || view.mic_enabled) return false;
    click(a.rows[2]); click(a.rows[3]);
    if (!view.show_home || !view.mic_enabled || view.touch || view.mic_state!=1) return false;
    click(a.rows[3]);
    if (view.mic_enabled || view.mic_state!=0) return false;
    click(a.rows[1]);
    if (!view.panel || view.overlay_open) return false;
    SendMessageW(view.window,WM_COMMAND,ShowControls,0);
    click(a.menu); click(a.rows[0]);
    if (!view.setup || view.overlay_open) return false;
    SendMessageW(view.window,WM_COMMAND,ShowConnection,0);
    view.linked=true;
    click(a.home);
    view.active=true;
    auto packet=Input{}.Poll(view,false,1,0);
    if (view.touch || !(gamepad::link_buttons::Read(packet.data())&
        gamepad::link_buttons::Bit(gamepad::link_buttons::DigitalHome))) return false;
    click(a.menu); click(a.rows[2]); click(a.menu);
    packet=Input{}.Poll(view,false,1,0);
    if (view.show_home || view.overlay_open || gamepad::link_buttons::Read(packet.data())) return false;
    const auto video=FitCanvas(bounds);
    click(a.menu);
    PointerAt(view,{video.right-1,video.bottom/2},true);
    if (view.overlay_open || view.touch) return false;
    PointerAt(view,{video.right-1,video.bottom/2},true);
    if (!view.touch || view.x<3970 || view.x>3975) return false;
    EndTouch(view,true);
    if constexpr (AmiiboPicker) {
        if (OverlayCommands[4]!=SetNfcPaths || a.amiibo.right-a.amiibo.left!=a.home.right-a.home.left) return false;
        std::cerr<<"UI: NFC categories and scrolling\n";
        ComPtr<IFileOpenDialog> dialog;
        FILEOPENDIALOGOPTIONS options{};
        if (FAILED(CreateNfcFolderDialog(dialog)) || FAILED(dialog->GetOptions(&options)) || !(options&FOS_PICKFOLDERS)) return false;
        if (a.amiibo.left!=a.menu.left || a.amiibo.bottom!=a.home.bottom || a.amiibo.right>=a.home.left) return false;
        click(a.amiibo);
        if (!view.amiibo_open || !view.nfc_categories || view.overlay_open || view.touch) return false;
        for (std::size_t i=0;i<NfcNames.size();++i) {
            view.nfc_categories=true;
            const auto y=a.pickerTitle.bottom+static_cast<LONG>(i)*a.rowHeight;
            click({a.picker.left,y,a.picker.right,y+a.rowHeight});
            if (view.nfc_categories || FamilyIndex(view.nfc_family)!=i || view.touch) return false;
        }
        view.nfc_family=nfc::Family::Amiibo; view.dimensions_grid=false; view.infinity_grid=false;
        view.amiibo_files.assign(a.visible+5,L"Fixture.bin");
        const POINT p{a.picker.left+10,a.pickerTitle.bottom+a.rowHeight*2};
        PointerAt(view,p,true);
        PointerAt(view,{p.x,p.y-a.rowHeight},false);
        AmiiboPointer(view,{p.x,p.y-a.rowHeight},true);
        if (!view.amiibo_start || view.amiibo_row!=-1 || !view.amiibo_to_send.empty() || view.touch) return false;
        click(a.amiibo);
        if (view.amiibo_open || view.touch) return false;
        view.amiibo_files.clear();
        view.nfc_categories=false; view.nfc_family=nfc::Family::Skylanders;
        view.amiibo_open=true; view.sky_slots_open=true; view.figure_write_caps=nfc::Skylanders16;
        click(SkySlotRect(a,15));
        if (view.sky_slots_open || view.nfc_slots[1]!=15 || view.amiibo_row!=-1 || view.touch) return false;
        view.nfc_family=nfc::Family::Dimensions; view.dimensions_grid=true;
        std::cerr<<"UI: LEGO seven-position hit targets\n";
        view.figure_write_caps=nfc::Mask(nfc::Family::Dimensions)|nfc::DimensionsPortal;
        for (unsigned i=0;i<7;++i) {
            const auto cell=DimensionsSlotRect(a,i);
            if (cell.left<a.picker.left || cell.right>a.picker.right || cell.top<a.pickerTitle.bottom ||
                cell.bottom>a.pickerFooter.top || cell.bottom<=cell.top || cell.right<=cell.left) return false;
            for (unsigned j=0;j<i;++j) {
                RECT overlap{}; const auto other=DimensionsSlotRect(a,j);
                if (IntersectRect(&overlap,&cell,&other)) return false;
            }
            click(cell);
            if (view.nfc_slots[3]!=i || !view.amiibo_to_send.empty() || view.touch) return false;
        }
        view.dimensions_mounts[0]={L"Batman.bin",a::Bytes(180,4)};
        std::cerr<<"UI: LEGO move controls\n";
        view.dimensions_mounts[2]={L"Batmobile.bin",a::Bytes(180,5)};
        click(DimensionsSlotRect(a,0));
        const auto fw=(a.picker.right-a.picker.left-2*a.inset)/4;
        const RECT moveButton{a.picker.left+a.inset+2*fw,a.pickerFooter.top,a.picker.left+a.inset+3*fw,a.pickerFooter.bottom};
        click(moveButton);
        if (view.dimensions_moving!=0) return false;
        click(DimensionsSlotRect(a,2));
        if (view.dimensions_to_move || view.dimensions_mounts[2].path!=L"Batmobile.bin") return false;
        click(DimensionsSlotRect(a,1));
        if (!view.dimensions_to_move || *view.dimensions_to_move!=std::array{0u,1u} || !view.dimensions_pending || view.touch) return false;
        if (QueueDimensionsMove(view,2,5)) return false;
        std::cerr<<"UI: LEGO occupied target and in-flight guards passed\n";
        view.dimensions_to_move.reset(); view.dimensions_pending=false; view.amiibo_result=0; view.amiibo_message_until=0;
        view.dimensions_mounts={}; view.dimensions_moving=-1;
        view.nfc_family=nfc::Family::Infinity; view.infinity_grid=true;
        for (unsigned i=0;i<9;++i) {
            const auto cell=InfinitySlotRect(a,i,false);
            for (unsigned j=0;j<i;++j) {
                RECT overlap{}; const auto other=InfinitySlotRect(a,j,false);
                if (IntersectRect(&overlap,&cell,&other)) return false;
            }
            click(cell);
            if (view.nfc_slots[2]!=i || view.touch) return false;
        }
        view.azahar=true;
        click(InfinitySlotRect(a,0,true));
        if (view.nfc_slots[2]!=0) return false;
        click(InfinitySlotRect(a,3,true));
        if (view.nfc_slots[2]!=3 || view.touch) return false;
        view.azahar=false; view.infinity_grid=false;
        view.amiibo_open=false;
    }
#ifdef DOUBLE_SHOT_AZAHAR
    view.azahar=true;
    click(a.amiibo);
    const auto lego=a.pickerTitle.bottom+3*a.rowHeight;
    click({a.picker.left,lego,a.picker.right,lego+a.rowHeight});
    if (!view.amiibo_open || !view.nfc_categories || view.touch) return false;
    const auto sky=a.pickerTitle.bottom+a.rowHeight;
    click({a.picker.left,sky,a.picker.right,sky+a.rowHeight});
    if (view.nfc_categories || view.nfc_family!=nfc::Family::Skylanders) return false;
    click(a.amiibo);
    const auto bottom=FitCanvas({0,0,1280,720},true);
    if (bottom.left!=160 || bottom.right!=1120 || bottom.bottom!=720) return false;
    view.azahar=false;
#endif
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    view.linked=false;
    SendMessageW(view.window,StreamEnded,view.connection,0);
    if (!view.setup || !view.return_from_connection || view.overlay_open) return false;
    view.linked=true;
    SendMessageW(view.window,StreamReady,view.connection,0);
    if (view.setup || view.return_from_connection) return false;
#endif

    constexpr RECT testBounds{0,0,1280,720};
    const auto dest=FitCanvas(testBounds);
    Canvas test;
    const auto dc=GetDC(view.window);
    const bool made=dc && test.Prepare(dc,testBounds.right,testBounds.bottom);
    if (dc) ReleaseDC(view.window,dc);
    if (!made) return false;
    std::vector<std::uint32_t> fixture(Width*Height,0x00549495u);
    for (int y=0;y<Height;++y) std::fill_n(fixture.begin()+y*Width+Width-8,8,0x00fc2010u);
    if (!PaintFrame(test.dc,testBounds,fixture) || GetPixel(test.dc,dest.right-1,dest.bottom/2)!=RGB(252,32,16)) return false;
    const auto menu=OverlayAreas(view.window,testBounds).menu;
    const auto sampleX=menu.left+4,sampleY=(menu.top+menu.bottom)/2;
    const auto before=GetPixel(test.dc,sampleX,sampleY);
    PaintOverlay(view,test.dc,testBounds,L"Connected");
    const auto after=GetPixel(test.dc,sampleX,sampleY);
    const auto a2=OverlayAreas(view.window,testBounds);
    if (std::abs(a2.home.left+a2.home.right-testBounds.right)>1 ||
        a2.home.bottom<=testBounds.bottom*9/10 || a2.home.bottom>testBounds.bottom) return false;
    if constexpr (AmiiboPicker) {
        const auto x=a2.home.left-2*a2.inset, y=a2.amiibo.top+2;
        const auto clear=GetPixel(test.dc,x,y);
        view.AmiiboStatus(int(nfc::Result::Invalid));
        PaintOverlay(view,test.dc,testBounds,L"Connected");
        if (GetPixel(test.dc,x,y)==clear) return false;
        view.AmiiboStatus(int(nfc::Result::Scanned));
        if (!PaintFrame(test.dc,testBounds,fixture)) return false;
        PaintOverlay(view,test.dc,testBounds,L"Connected");
        if (GetPixel(test.dc,x,y)!=clear) return false;
    }
    view.show_home=true; view.overlay_open=true;
    PaintOverlay(view,test.dc,testBounds,L"Connected");
    const auto homeBlue=GetPixel(test.dc,a2.home.left+(a2.home.right-a2.home.left)/2,a2.home.top+(a2.home.bottom-a2.home.top)*18/48);
    const auto previewPath=a::Env("DOUBLE_SHOT_PORTAL_PREVIEW");
    if (!previewPath.empty()) {
        Canvas preview;
        if (!preview.Prepare(test.dc,testBounds.right,testBounds.bottom)) return false;
        Gloss(preview.dc,testBounds,RGB(233,243,249),RGB(191,213,227));
        view.overlay_open=false; view.amiibo_open=true; view.nfc_categories=false;
        view.nfc_family=nfc::Family::Dimensions; view.dimensions_grid=true; view.nfc_slots[3]=1;
        view.dimensions_mounts[0]={L"Batman.bin",a::Bytes(180,4)};
        view.dimensions_mounts[1]={L"Batmobile.bin",a::Bytes(180,5)};
        view.dimensions_mounts[2]={L"Gandalf.bin",a::Bytes(180,6)};
        view.dimensions_colors={7,0,128,255,255,128,0,180,40,220};
        if (a::Env("DOUBLE_SHOT_INFINITY_PREVIEW")=="1") {
            view.nfc_family=nfc::Family::Infinity; view.infinity_grid=true; view.nfc_slots[2]=3;
            view.infinity_mounts[0]={L"Incredibles Play Set.bin",a::Bytes(320,4)};
            view.infinity_mounts[3]={L"Mr Incredible.bin",a::Bytes(320,5)};
            view.infinity_mounts[6]={L"Elastigirl.bin",a::Bytes(320,6)};
        }
        PaintOverlay(view,preview.dc,testBounds,L"Portal layout fixture");
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(preview.width)*preview.height*4);
        BITMAPINFO info{};
        info.bmiHeader={sizeof(BITMAPINFOHEADER),preview.width,-preview.height,1,32,BI_RGB,0,0,0,0,0};
        SelectObject(preview.dc,preview.old);
        if (!GetDIBits(preview.dc,preview.bitmap,0,static_cast<UINT>(preview.height),pixels.data(),&info,DIB_RGB_COLORS)) return false;
        SelectObject(preview.dc,preview.bitmap);
        const BITMAPFILEHEADER header{0x4d42,static_cast<DWORD>(sizeof(BITMAPFILEHEADER)+sizeof(BITMAPINFOHEADER)+pixels.size()),0,0,
            sizeof(BITMAPFILEHEADER)+sizeof(BITMAPINFOHEADER)};
        std::ofstream file(previewPath,std::ios::binary);
        file.write(reinterpret_cast<const char*>(&header),sizeof(header));
        file.write(reinterpret_cast<const char*>(&info.bmiHeader),sizeof(info.bmiHeader));
        if (!file.write(reinterpret_cast<const char*>(pixels.data()),pixels.size())) return false;
    }
    return after!=CLR_INVALID && after!=before && after!=RGB(237,247,253) &&
        homeBlue==RGB(50,156,214) && GetPixel(test.dc,dest.right-1,dest.bottom/2)==RGB(252,32,16);
}
struct Metrics {
    unsigned mic_sent{},mic_dropped{},mic_peak{},mic_error{};
    unsigned amiibo_placements{};
    int amiibo_reply{};
#ifdef CEMUX_ALLY_CAMERA
    unsigned camera_frames{};
    const char* camera_error="none";
    HRESULT camera_error_code{};
#endif
    unsigned sessions{},video{},changes{},audio{},nonzero{},rumble{},played{},dropped{},inputs{},rtts{},auth_fail{};
    unsigned audio_underruns{},audio_prerolls{},audio_max_queued{};
    unsigned bottom_frames{},bottom_changed{},bottom_nonblank{};
    unsigned stream_idle{},stream_active{};
    std::uint64_t rtt_sum{},rtt_max{},reconnect_us{},first_video_us{};
    std::uint64_t video_max_gap{};
    unsigned video_gaps{},dark_frames{},presents{},motor_requests{},motor_failures{};
    unsigned delayed_pongs{},unmatched_pongs{},send_stalls{},receive_timeouts{};
    unsigned decode_queue_resets{},decoder_test_stalls{},decoder_failures{};
    unsigned local_raw_frames{},coded_video_frames{},physical_camera_received{},physical_camera_decoded{},pc_camera_starts{};
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    unsigned nfc_demands{},nfc_starts{},nfc_cancels{},nfc_read_errors{},nfc_last_error{},nfc_forwarded{},nfc_accepted{};
    unsigned physical_camera_requests{},physical_camera_capture_ticks{},physical_camera_invalid{},physical_camera_needs_profile{},physical_camera_decode_errors{};
#endif
    int sensors{};
    std::array<unsigned,2> video_leg{},audio_leg{};
    void Write(const std::filesystem::path& path) const {
        std::ofstream f(path);
        f<<"sessions="<<sessions<<"\nvideo_frames="<<video<<"\nvideo_changes="<<changes
         <<"\nbottom_frames="<<bottom_frames<<"\nbottom_changed="<<bottom_changed<<"\nbottom_nonblank="<<bottom_nonblank
         <<"\nstream_idle="<<stream_idle<<"\nstream_active="<<stream_active
         <<"\nfirst_video_frames="<<video_leg[0]<<"\nreconnected_video_frames="<<video_leg[1]
         <<"\naudio_packets="<<audio<<"\nnonzero_audio_packets="<<nonzero
         <<"\nfirst_audio_packets="<<audio_leg[0]<<"\nreconnected_audio_packets="<<audio_leg[1]
         <<"\nrumble_packets="<<rumble<<"\naudio_submitted="<<played<<"\naudio_dropped="<<dropped
         <<"\naudio_underruns="<<audio_underruns<<"\naudio_prerolls="<<audio_prerolls<<"\naudio_max_queued="<<audio_max_queued
         <<"\ninputs="<<inputs<<"\nrtt_samples="<<rtts<<"\nrtt_avg_us="<<(rtts?rtt_sum/rtts:0)
         <<"\nrtt_max_us="<<rtt_max<<"\nfirst_video_us="<<first_video_us<<"\nreconnect_us="<<reconnect_us
         <<"\nvideo_gap_max_us="<<video_max_gap<<"\nvideo_gaps_over_80ms="<<video_gaps
         <<"\nmostly_black_decoded_frames="<<dark_frames<<"\nvideo_presents="<<presents
         <<"\ndelayed_pongs="<<delayed_pongs<<"\nunmatched_pongs="<<unmatched_pongs
         <<"\nsend_stalls="<<send_stalls<<"\nreceive_timeouts="<<receive_timeouts
         <<"\ndecode_queue_resets="<<decode_queue_resets<<"\ndecoder_test_stalls="<<decoder_test_stalls
         <<"\ndecoder_failures="<<decoder_failures
         <<"\nlocal_raw_frames="<<local_raw_frames
         <<"\ncoded_video_frames="<<coded_video_frames
         <<"\nphysical_camera_received="<<physical_camera_received<<"\nphysical_camera_decoded="<<physical_camera_decoded<<"\npc_camera_starts="<<pc_camera_starts
         <<"\nrumble_requests="<<motor_requests<<"\nrumble_failures="<<motor_failures
         <<"\nsensor_state="<<sensors<<"\nauth_failures="<<auth_fail
         <<"\nmic_sent="<<mic_sent<<"\nmic_dropped="<<mic_dropped<<"\nmic_peak="<<mic_peak<<"\nmic_error="<<mic_error
         <<"\namiibo_reply="<<amiibo_reply<<"\namiibo_placements="<<amiibo_placements<<'\n';
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        f<<"physical_nfc_demand_messages="<<nfc_demands<<"\nphysical_nfc_scans_started="<<nfc_starts
         <<"\nphysical_nfc_cancels="<<nfc_cancels<<"\nphysical_nfc_read_errors="<<nfc_read_errors<<"\nphysical_nfc_last_error="<<nfc_last_error
         <<"\nphysical_nfc_forwarded="<<nfc_forwarded<<"\nphysical_nfc_accepted="<<nfc_accepted<<'\n';
        f<<"physical_camera_request_renewals="<<physical_camera_requests<<"\nphysical_camera_capture_ticks="<<physical_camera_capture_ticks
         <<"\nphysical_camera_invalid_frames="<<physical_camera_invalid<<"\nphysical_camera_needs_profile="<<physical_camera_needs_profile
         <<"\nphysical_camera_decode_errors="<<physical_camera_decode_errors<<'\n';
#endif
#ifdef CEMUX_ALLY_CAMERA
        f<<"camera_frames_sent="<<camera_frames<<"\ncamera_error="<<camera_error<<"\ncamera_error_code="<<camera_error_code<<'\n';
#endif
        if (!f) throw std::runtime_error("Could not write the diagnostic report");
    }
};

class VideoWorker {
    using Pixels=std::vector<std::uint32_t>;
    struct Picture { a::Bytes bytes; std::uint64_t stamp; unsigned epoch; bool idr; };
public:
    VideoWorker(View& view,Metrics& stats,unsigned generation,unsigned leg,std::uint64_t connected,
                std::uint64_t disconnected,bool test)
        :view_(view),stats_(stats),generation_(generation),leg_(leg),connected_(connected),disconnected_(disconnected),
         test_(test),thread_([this]{Run();}) {}
    ~VideoWorker() {
        { std::lock_guard guard(lock_); stop_=true; pictures_.clear(); }
        ready_.notify_one(); thread_.join();
    }
    bool Failed() const { return failed_; }
    bool Push(std::span<const std::uint8_t> bytes,bool idr,std::uint64_t now) {
        std::lock_guard guard(lock_);
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
        constexpr unsigned maxQueue=2, maxAge=65000;
#else
        constexpr unsigned maxQueue=3, maxAge=90000;
#endif
        if (pictures_.size()>=maxQueue || (!pictures_.empty() && now-pictures_.front().stamp>=maxAge)) {
            pictures_.clear(); waiting_idr_=true; ++epoch_; ++stats_.decode_queue_resets;
        }
        if (waiting_idr_ && !idr) return !std::exchange(requested_,true);
        if (idr) { waiting_idr_=false; requested_=false; }
        pictures_.push_back({a::Bytes(bytes.begin(),bytes.end()),now,epoch_.load(),idr});
        ready_.notify_one();
        return false;
    }
private:
    void Run() noexcept {
        try {
            Media media;
            std::array<std::shared_ptr<Pixels>,3> pool;
            for (auto& frame:pool) frame=std::make_shared<Pixels>(Width*Height);
            Pixels scratch(Width*Height);
            const bool retainPixels=view_.window ||
                (a::Env("CEMUX_ALLY_BIND")=="127.0.0.1" && !a::Env("DOUBLE_SHOT_RECEIVER_FRAME").empty());
            std::unique_ptr<Decoder> decoder;
            unsigned decoderEpoch=0;
            std::uint64_t prevHash=0,lastDecoded=0;
            for (;;) {
                Picture picture;
                {
                    std::unique_lock guard(lock_);
                    ready_.wait(guard,[&]{return stop_ || !pictures_.empty();});
                    if (stop_) return;
                    picture=std::move(pictures_.front()); pictures_.pop_front();
                }
                if (!decoder || decoderEpoch!=picture.epoch) {
                    if (!picture.idr) continue;
                    decoder=std::make_unique<Decoder>(); decoderEpoch=picture.epoch;
                }
                if (test_ && stats_.video_leg[leg_]==60 && !stats_.decoder_test_stalls) {
                    ++stats_.decoder_test_stalls;
                    std::this_thread::sleep_for(std::chrono::milliseconds(280));
                }
                decoder->Feed(picture.bytes,picture.idr,[&](IMFSample* sample){
                    if (picture.epoch!=epoch_) return;
                    const auto slot=std::find_if(pool.begin(),pool.end(),[](const auto& f){return f.use_count()==1;});
                    auto& pixels=slot==pool.end()?scratch:**slot;
                    decoder->Copy(sample,pixels);
                    if (picture.epoch!=epoch_) return;
                    std::uint64_t hash=0;
                    unsigned dark=0,total=0;
                    for (std::size_t i=0;i<pixels.size();i+=791) {
                        const auto pixel=pixels[i]; hash=hash*131+pixel;
                        dark+=((pixel&0xfcfcfcu)==0); ++total;
                    }
                    stats_.dark_frames+=dark>total*98/100;
                    const auto now=a::Now();
                    if (lastDecoded) {
                        stats_.video_max_gap=std::max(stats_.video_max_gap,now-lastDecoded);
                        stats_.video_gaps+=now-lastDecoded>80000;
                    }
                    lastDecoded=now;
                    if (hash!=prevHash) ++stats_.changes;
                    prevHash=hash;
                    if (++stats_.video_leg[leg_]==1) {
                        if (!leg_) stats_.first_video_us=now-connected_;
                        else if (disconnected_) stats_.reconnect_us=now-disconnected_;
                    }
                    ++stats_.video;
                    if (retainPixels && slot!=pool.end()) {
                        { std::lock_guard guard(view_.mutex); if (view_.connection==generation_) view_.pixels=*slot; }
                        view_.Changed();
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
                        if (view_.window && !announced_) { announced_=true; PostMessageW(view_.window,StreamReady,generation_,0); }
#endif
                    }
                });
            }
        } catch (...) { failed_=true; }
    }
    View& view_;
    Metrics& stats_;
    const unsigned generation_,leg_;
    const std::uint64_t connected_,disconnected_;
    const bool test_;
    std::mutex lock_;
    std::condition_variable ready_;
    std::deque<Picture> pictures_;
    bool stop_{},waiting_idr_{true},requested_{};
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    bool announced_{};
#endif
    std::atomic_bool failed_{};
    std::atomic_uint epoch_{};
    std::thread thread_;
};

void Receive(View& view,const std::string& ip,a::Key key,const std::filesystem::path& report,unsigned seconds,
             unsigned generation=0, std::string code={}) {
    Media media;
    a::Sockets sockets;
    Input input;
    Metrics m;
    const bool diagnostic=seconds!=0;
#ifdef CEMUX_ALLY_CAMERA
    namespace cam=gamepad::link_camera;
    const bool camera_test=diagnostic && ip=="127.0.0.1" && a::Env("CEMUX_ALLY_CAMERA_CHECK")=="1";
    const bool synthetic_camera=camera_test && a::Env("CEMUX_ALLY_CAMERA_DEVICE")!="1";
    std::unique_ptr<a::CameraCapture> camera;
    bool camera_stopping=false;
    const auto stopCamera=[&] {
        if (camera && !camera_stopping) { camera->Stop(); camera_stopping=true; }
    };
#endif
#ifdef CEMUX_ALLY_AMIIBO
    const bool amiibo_test=diagnostic && ip=="127.0.0.1" && a::Env("CEMUX_ALLY_AMIIBO_CHECK")=="1";
    const auto probe=diagnostic && ip=="127.0.0.1"?a::Env("CEMUX_ALLY_FIGURE_CHECK"):std::string{};
    const int figure_test=probe.size()==1 && probe[0]>='1' && probe[0]<='3'?probe[0]-'0':0;
#endif
    const bool decode_test=diagnostic && ip=="127.0.0.1" && a::Env("CEMUX_ALLY_DECODER_CHECK")=="1";
    const bool mic_test=diagnostic && ip=="127.0.0.1" && a::Env("CEMUX_ALLY_MIC_CHECK")=="1";
    const auto collectAudio=[&](const std::unique_ptr<Audio>& audio) {
        if (!audio) return;
        m.played+=audio->written;m.dropped+=audio->dropped;
        m.audio_underruns+=audio->underruns;m.audio_prerolls+=audio->prerolls;
        m.audio_max_queued=std::max(m.audio_max_queued,audio->max_queued);
    };
    const auto collectMic=[&](const std::unique_ptr<Microphone>& mic) {
        if (!mic) return;
        m.mic_sent+=mic->sent; m.mic_dropped+=mic->dropped; m.mic_peak=std::max(m.mic_peak,mic->peak);
        if (mic->error) m.mic_error=mic->error;
    };
    const auto started=a::Now();
    std::uint64_t next_screenshot=30000000;
    unsigned screenshot_index=0;
    const auto finished=[&]{return view.stop || view.connection!=generation ||
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        !view.output.LinkReady() ||
#endif
        (diagnostic && a::Now()-started>seconds*1000000ull);};
    std::uint64_t disconnected=0;
    std::vector<PairingRecord> candidates{{ip,code}};
#ifdef DOUBLE_SHOT_AZAHAR
    std::vector<std::uint64_t> auth_retry_after(1);
    const auto add_saved_hosts=[&](bool force) {
        std::lock_guard guard(view.mutex);
        if (view.connection!=generation || (!force && !view.use_saved_hosts)) return;
        for (const auto& entry:view.saved_hosts) {
            if (LanAddress(entry.ip) && std::ranges::find(candidates,entry)==candidates.end()) {
                candidates.push_back(entry);
                auth_retry_after.push_back(0);
            }
        }
    };
    if (!diagnostic || ip=="127.0.0.1") add_saved_hosts(false);
#endif
    std::size_t attempt=0;
    const auto connect_start=a::Now();
    bool waiting_reported=false;
    while (!finished()) {
        a::Peer peer;
        const auto trial=attempt;
        const auto& target=candidates[trial];
        attempt=(attempt+1)%candidates.size();
#ifdef DOUBLE_SHOT_AZAHAR
        if (!diagnostic && auth_retry_after[trial]>a::Now()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(75));
            continue;
        }
#endif
        const auto attempt_key=target.code.empty()?key:a::ParseKey(target.code);
        if (!peer.Connect(target.ip)) {
#ifdef DOUBLE_SHOT_AZAHAR
            if (!diagnostic && !waiting_reported && a::Now()-connect_start>3000000) {
                waiting_reported=true;
                view.Status(L"No reply from host. Check its IP, that hosting is on, and Windows Firewall.");
            }
#else
            (void)connect_start; (void)waiting_reported;
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(75));
            continue;
        }
        waiting_reported=false;
        if (!peer.Open() || finished()) break;
        a::Key nonce{};
        bool challenged=false, ready=false;
        std::uint64_t connected=0, previous_video=0, next_input=0, next_ping=0, next_mic=0, last_rx=a::Now();
        std::uint64_t amiibo_expiry=0;
        struct WritableMount {
            std::filesystem::path path;
            a::Bytes bytes;
            std::uint64_t id{},revision{};
        };
        std::array<std::array<WritableMount,nfc::MaxSlots>,nfc::FamilyCount> writable_mounts;
        WritableMount offered_mount;
        unsigned offered_family{},offered_slot{};
        std::optional<unsigned> offered_move_from;
        std::uint64_t mount_id{},move_id{};
        a::PingHistory pings;
        bool got_video=false;
        bool media_active=true, media_state_known=false;
        bool remembered=false;
        const auto remember=[&](unsigned is_azahar) {
            if (remembered || !view.window || view.connection!=generation) return;
            {
                std::lock_guard guard(view.mutex);
                if (view.connection!=generation) return;
                view.ip=target.ip; view.code=target.code;
#ifdef DOUBLE_SHOT_AZAHAR
                view.saved_hosts[is_azahar]=target;
#endif
            }
            remembered=true;
            PostMessageW(view.window,Paired,generation,is_azahar);
        };
#ifdef DOUBLE_SHOT_AZAHAR
        struct BottomDecoder {
            DECOMPRESSOR_HANDLE handle{};
            ~BottomDecoder(){if(handle) CloseDecompressor(handle);}
        } bottom;
        std::uint64_t previous_bottom_time=0;
#endif
#ifdef CEMUX_ALLY_CAMERA
        bool camera_offered=false,camera_wanted=false;
        a::CameraRetry camera_retry;
        std::unique_ptr<cam::Frame> camera_frame;
        std::uint64_t camera_due=0,camera_until=0;
        unsigned camera_part=0;
#endif
        std::unique_ptr<Audio> audio;
        std::unique_ptr<Microphone> microphone;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        doubleshot::capture::Demand capture_demand;
        doubleshot::nfc::Demand nfc_demand;bool physical_placement=false;
        bool ir_host=false,ir_lease=false;std::uint64_t ir_lease_until{},ir_status_due{};
        unsigned ir_net_id{},ir_ipc_id{};
        std::array<std::uint8_t,2> last_ir_state{255,255};
        unsigned physical_generation{},write_net_id{},write_ipc_id{},last_write_net_id{};
        std::uint64_t write_deadline{};
        doubleshot::physical_nfc::Tag physical_current{},physical_updated{};
        const auto writeReply=[&](unsigned id,unsigned error){
            std::array<std::uint8_t,6> body{};doubleshot::accessory::Put32(body.data(),id);Put16(body.data()+4,error);
            return peer.Queue(a::Type::PhysicalAmiiboWritten,a::SignedFigure(attempt_key,nonce,a::Type::PhysicalAmiiboWritten,body));
        };
        const auto irReply=[&](unsigned id,unsigned error,std::span<const std::uint8_t> bytes){
            if(bytes.size()>520)return false;a::Bytes body(8+bytes.size());
            doubleshot::accessory::Put32(body.data(),id);Put16(body.data()+4,error);Put16(body.data()+6,unsigned(bytes.size()));
            std::copy(bytes.begin(),bytes.end(),body.begin()+8);return peer.Queue(a::Type::IrReply,body);
        };
#endif
        bool physical_mic_active=false;
        std::unique_ptr<VideoWorker> video;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        doubleshot::local_frame::Reader local_frames;
        std::vector<std::uint8_t> local_picture;
        std::uint64_t previous_local=0;
        doubleshot::camera::Decoder physical_camera;
        bool physical_camera_seen=false;
        std::unique_ptr<cam::Frame> physical_camera_pending;
#endif
        const bool was_open=peer.Open();
        while (peer.Open() && !finished()) {
            const auto now=a::Now();
            if (video && video->Failed()) { ++m.decoder_failures; break; }
            if (ready && now>=next_input) {
                auto input_report=input.Poll(view,diagnostic,m.sessions,(now-connected)/1000);
                if constexpr (AmiiboPicker)
                    std::copy(nfc::WriteMarker.begin(),nfc::WriteMarker.end(),input_report.begin()+nfc::WriteMarkerOffset);
                if (!peer.Queue(a::Type::Input,input_report)) break;
                ++m.inputs; next_input=now+8300;
            }
            if (ready && now>=next_ping) {
                std::array<std::uint8_t,8> p{};
                a::Put64(p.data(),now);
                if (!peer.Queue(a::Type::Ping,p)) break;
                pings.Sent(now); next_ping=now+250000;
            }
            if (!peer.Poll([&](a::Type type,std::span<const std::uint8_t> p) {
                last_rx=a::Now();
                if (!ready) {
                    if (type==a::Type::Challenge && !challenged) {
                        std::copy(p.begin(),p.end(),nonce.begin()); challenged=true;
                        return peer.Queue(a::Type::Proof,a::Proof(attempt_key,nonce,1));
                    }
                    if (type!=a::Type::Ready || !challenged || !a::Same(p,a::Proof(attempt_key,nonce,2))) return false;
                    ready=true; connected=a::Now(); ++m.sessions;
#ifdef DOUBLE_SHOT_AZAHAR
                    auth_retry_after[trial]=0;
#endif
                    attempt=trial;
                    if (view.window && view.connection==generation) {
                        view.linked=true;
#ifndef DOUBLE_SHOT_AZAHAR
                        remember(false);
#endif
                    }
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    audio=std::make_unique<Audio>(false,!view.output.Enabled());
                    if(view.output.Enabled()&&peer.SameComputer())local_frames.Start(nonce);
#else
                    audio=std::make_unique<Audio>();
#endif
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    if(!view.output.Enabled())
#endif
                    video=std::make_unique<VideoWorker>(view,m,generation,m.sessions==1?0u:1u,connected,disconnected,decode_test);
                    view.Status(L"Connected. Waiting for GamePad video...");
                    return true;
                }
                const auto leg=m.sessions==1?0u:1u;
#ifdef DOUBLE_SHOT_AZAHAR
                if (type==a::Type::HostMode) {
                    if (got_video || (p[0]!=a::AzaharHostMode && p[0]!=2)) return false;
                    view.azahar=true;
                    view.melonds=p[0]==2;
                    collectAudio(audio);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    audio=std::make_unique<Audio>(true,!view.output.Enabled());
#else
                    audio=std::make_unique<Audio>(true);
#endif
                    remember(p[0]);
                    view.Status(view.melonds?L"Connected to melonDSX. Waiting for the DS bottom screen...":L"Connected to AzaharX. Waiting for the 3DS bottom screen...");
                    return true;
                }
                if (type==a::Type::StreamState) {
                    if (!view.azahar || p[0]>1) return false;
                    media_state_known=true;
                    media_active=p[0]!=0;
                    if (!media_active) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                        if(view.output.Enabled())view.output.AudioStop();
#endif
                        ++m.stream_idle;
                        got_video=false;
                        collectAudio(audio);audio.reset(); video.reset();
                        collectMic(microphone); microphone.reset();
                        view.mic_state=view.mic_enabled?1:0;
                        {std::lock_guard guard(view.mutex); view.pixels.reset();}
                        if (view.window) PostMessageW(view.window,StreamIdle,generation,0);
                        view.Status(view.melonds?L"Connected to melonDSX. Waiting for software...":L"Connected to AzaharX. Waiting for software...");
                    } else {
                        ++m.stream_active;
                        if (!audio) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                            audio=std::make_unique<Audio>(true,!view.output.Enabled());
#else
                            audio=std::make_unique<Audio>(true);
#endif
                        }
                        view.Status(view.melonds?L"Connected to melonDSX. Waiting for the DS bottom screen...":L"Connected to AzaharX. Waiting for the 3DS bottom screen...");
                    }
                    return true;
                }
                if (type==a::Type::BottomScreen) {
                    if (media_state_known && !media_active) return true;
                    if (!view.azahar || p[0]>1) return false;
                    auto pixels=std::make_shared<std::vector<std::uint32_t>>(a::BottomWidth*a::BottomHeight);
                    if (p[0]) {
                        SIZE_T actual=0;
                        if ((!bottom.handle && !CreateDecompressor(COMPRESS_ALGORITHM_XPRESS,nullptr,&bottom.handle)) ||
                            !Decompress(bottom.handle,const_cast<std::uint8_t*>(p.data()+1),p.size()-1,pixels->data(),a::BottomBytes,&actual) ||
                            actual!=a::BottomBytes) return false;
                    } else {
                        if (p.size()!=a::BottomBytes+1) return false;
                        std::memcpy(pixels->data(),p.data()+1,a::BottomBytes);
                    }
                    ++m.video; ++m.video_leg[leg];
                    ++m.bottom_frames;
                    const auto frame_time=a::Now();
                    if(previous_bottom_time){
                        m.video_max_gap=std::max(m.video_max_gap,frame_time-previous_bottom_time);
                        m.video_gaps+=frame_time-previous_bottom_time>80000;
                    }
                    previous_bottom_time=frame_time;
                    if(m.video_leg[leg]==1){
                        if(!leg)m.first_video_us=frame_time-connected;
                        else if(disconnected)m.reconnect_us=frame_time-disconnected;
                    }
                    if (!report.empty()) {
                        std::shared_ptr<const std::vector<std::uint32_t>> previous;
                        {std::lock_guard guard(view.mutex);previous=view.pixels;}
                        if (!previous || *previous != *pixels) ++m.bottom_changed;
                        if (std::ranges::any_of(*pixels,[](auto pixel){return (pixel&0x00ffffffu)!=0;}))
                            ++m.bottom_nonblank;
                    }
                    if (!got_video) {
                        if (view.window) PostMessageW(view.window,StreamReady,generation,0);
                        got_video=true;
                    }
                    {std::lock_guard guard(view.mutex); view.pixels=std::move(pixels);}
                    view.Changed(); return true;
                }
#endif
#ifdef CEMUX_ALLY_CAMERA
                if(type==a::Type::MicWant){
                    if(p[0]>1)return false;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    if(view.blue_mode)++view.capture_demand_updates;
                    if(view.blue_mode&&view.output.Enabled())capture_demand.Microphone(p[0]!=0,a::Now());
#endif
                    return true;
                }
                if (type==a::Type::CameraWant) {
                    if (p[0]>1) return false;
                    if (camera_offered) camera_wanted=p[0]!=0;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    if(view.blue_mode&&p[0])++m.physical_camera_requests;
                    if(view.blue_mode&&view.output.Enabled())capture_demand.Camera(camera_wanted,a::Now());
#endif
                    return true;
                }
#endif
                if (type==a::Type::Video) {
                    if (media_state_known && !media_active) return true;
                    ++m.coded_video_frames;
                    if (!video) video=std::make_unique<VideoWorker>(view,m,generation,leg,connected,disconnected,decode_test);
                    remember(false);
                    const auto sequence=a::Get64(p.data());
                    if ((!got_video && p[8]!=1) || (got_video && sequence!=previous_video+1) || p[8]>1)
                        return false;
                    got_video=true; previous_video=sequence;
                    return !video->Push(p.subspan(9),p[8]!=0,last_rx) || peer.Queue(a::Type::VideoRefresh,{});
                }
                if (type==a::Type::Audio) {
                    if (media_state_known && !media_active) return true;
                    ++m.audio; ++m.audio_leg[leg];
                    m.nonzero+=std::any_of(p.begin()+1,p.end(),[](auto b){return b!=0;});
                    m.rumble+=p[0]!=0;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    if(view.output.Enabled())view.output.Audio(p.subspan(1));else
#endif
                    audio->Write(p.subspan(1));
                    if (!diagnostic) view.rumble_until=p[0]?a::Now()+90000:0;
                    return true;
                }
                if (type==a::Type::Pong) {
                    const auto sample=pings.Received(a::Get64(p.data()),last_rx);
                    if (!sample) { ++m.unmatched_pongs; return true; }
                    const auto rtt=*sample;
                    m.delayed_pongs+=rtt>=250000;
                    ++m.rtts; m.rtt_sum+=rtt; m.rtt_max=std::max(rtt,m.rtt_max);
                    if (view.window) {
                        const auto mic=view.mic_state.load();
                        const auto connected_to=view.melonds?L"Connected to melonDSX":view.azahar?L"Connected to AzaharX":L"Connected";
                        if (!view.azahar || got_video) view.Status(connected_to+std::wstring(L"  |  RTT ")+std::to_wstring(rtt/1000)+L" ms (avg "+
                            std::to_wstring(m.rtt_sum/m.rtts/1000)+L", peak "+std::to_wstring(m.rtt_max/1000)+L")"+
                            (mic==2?L"  |  MIC LIVE":mic<0?L"  |  MIC unavailable":mic?L"  |  MIC starting":L""));
                    }
                    return true;
                }
                if constexpr (AmiiboPicker) if (type==a::Type::FigureWriteCaps) {
                    view.figure_write_caps=p[0]&(((1u<<nfc::FamilyCount)-1)|nfc::Skylanders16|nfc::DimensionsPortal);
                    if (view.figure_write_caps&nfc::DimensionsPortal) {
                        constexpr std::uint8_t watch=1;
                        if (!peer.Queue(a::Type::PortalWatch,{&watch,1})) return false;
                    }
                    return true;
                }
                if constexpr (AmiiboPicker) if (type==a::Type::PortalColors) {
                    if (!(view.figure_write_caps&nfc::DimensionsPortal) || p[0]>7) return false;
                    { std::lock_guard lock(view.mutex); std::ranges::copy(p,view.dimensions_colors.begin()); }
                    view.Changed(); return true;
                }
                if constexpr (AmiiboPicker) if (type==a::Type::FigureSaved) {
                    if (!a::VerifyFigure(attempt_key,nonce,type,p)) return false;
                    const auto id=a::Get64(p.data()), revision=a::Get64(p.data()+8);
                    for (unsigned family=0;family<nfc::FamilyCount;++family) for (auto& saved:writable_mounts[family]) {
                        if (!id || id!=saved.id || revision<=saved.revision) continue;
                        const auto body=p.subspan(nfc::SaveHeader,p.size()-nfc::SaveHeader-nfc::MacBytes);
                        switch (nfc::SaveFigureFile(saved.path,static_cast<nfc::Family>(family),saved.bytes,body)) {
                        case nfc::SaveStatus::Saved:
                            saved.bytes.assign(body.begin(),body.end()); saved.revision=revision;
                            if (family==FamilyIndex(nfc::Family::Dimensions)) {
                                const auto slot=static_cast<unsigned>(&saved-writable_mounts[family].data());
                                std::lock_guard lock(view.mutex);
                                view.dimensions_mounts[slot]={saved.path,saved.bytes};
                            } else if (family==FamilyIndex(nfc::Family::Infinity)) {
                                const auto slot=static_cast<unsigned>(&saved-writable_mounts[family].data());
                                std::lock_guard lock(view.mutex); view.infinity_mounts[slot]={saved.path,saved.bytes};
                            }
                            view.AmiiboStatus(-9);
                            break;
                        case nfc::SaveStatus::Conflict: view.AmiiboStatus(-7); break;
                        case nfc::SaveStatus::Failed: view.AmiiboStatus(-8); break;
                        }
                        return true;
                    }
                    return true;
                }
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                if(type==a::Type::PhysicalAmiiboWrite){
                    namespace acc=doubleshot::accessory;
                    if(!a::VerifyFigure(attempt_key,nonce,type,p))return false;
                    const auto id=acc::Le32(p.data()),generation=acc::Le32(p.data()+4);
                    if(!id||id<=last_write_net_id)return false;last_write_net_id=id;
                    if(write_net_id)return writeReply(id,acc::Busy);
                    const auto before=p.subspan(8,532),after=p.subspan(540,532);
                    if(!view.blue_mode||!view.output.Enabled()||!physical_generation||generation!=physical_generation||
                        !std::equal(before.begin(),before.end(),physical_current.begin())||!doubleshot::physical_nfc::Update(before,after))return writeReply(id,acc::NotReady);
                    try{
                        const auto path=doubleshot::desktop::Root()/L"physical-nfc-backups"/
                            (std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(id)+L".bin");
                        if(!doubleshot::desktop::AtomicWrite(path,reinterpret_cast<const char*>(before.data()),before.size()))return writeReply(id,acc::NotReady);
                    }catch(...){return writeReply(id,acc::NotReady);}
                    std::copy(after.begin(),after.end(),physical_updated.begin());
                    write_ipc_id=view.output.BeginPhysicalWrite(physical_current,physical_updated);
                    if(!write_ipc_id)return writeReply(id,acc::Busy);
                    write_net_id=id;write_deadline=a::Now()+50'000'000;return true;
                }
                if(type==a::Type::IrLease){
                    if(p[0]>1)return false;
                    // This message is also the host's protocol offer. An old
                    // host never receives an unsolicited new message type.
                    ir_host=true;ir_lease=p[0]!=0;ir_lease_until=a::Now()+600'000;return true;
                }
                if(type==a::Type::IrRequest){
                    const auto id=doubleshot::accessory::Le32(p.data()),n=doubleshot::accessory::Le16(p.data()+4);
                    if(!ir_host||!id||n+6!=p.size()||!doubleshot::ir_transport::Request(p.data()+6,n))return false;
                    if(ir_net_id)return irReply(id,doubleshot::accessory::Busy,{});
                    if(!view.blue_mode||!view.output.Enabled())return irReply(id,doubleshot::accessory::NotReady,{});
                    ir_ipc_id=view.output.BeginNativeIr(p.subspan(6));
                    if(!ir_ipc_id)return irReply(id,doubleshot::accessory::Busy,{});
                    ir_net_id=id;return true;
                }
                if(type==a::Type::NfcWant){
                    if(!view.blue_mode||!view.output.Enabled()||p[0]>1)return false;
                    const auto id=std::uint32_t(p[1])|(std::uint32_t(p[2])<<8)|(std::uint32_t(p[3])<<16)|(std::uint32_t(p[4])<<24);
                    ++m.nfc_demands;nfc_demand.Observe(p[0]!=0,id,a::Now());return true;
                }
#endif
                if constexpr (AmiiboPicker) if (type==a::Type::AmiiboResult) {
                    if (p[0]<1 || p[0]>static_cast<std::uint8_t>(nfc::Result::Removed)) return false;
                    if (amiibo_expiry) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                        if(physical_placement){m.nfc_accepted+=p[0]==int(nfc::Result::Scanned);nfc_demand.Placement(p[0]==int(nfc::Result::Scanned),a::Now());physical_placement=false;}
                        else if(p[0]==int(nfc::Result::Scanned))nfc_demand.Digital();
#endif
                        if (p[0]==int(nfc::Result::Scanned) || p[0]==int(nfc::Result::Removed)) {
                            if (offered_move_from) {
                                auto& mounts=writable_mounts[offered_family];
                                mounts[offered_slot]=std::exchange(mounts[*offered_move_from],{});
                                std::lock_guard lock(view.mutex);
                                view.dimensions_mounts[offered_slot]=std::exchange(view.dimensions_mounts[*offered_move_from],{});
                            } else if (offered_family==FamilyIndex(nfc::Family::Skylanders)) {
                                std::lock_guard lock(view.mutex);
                                view.sky_mounts[offered_slot]={offered_mount.path,offered_mount.bytes};
                            } else if (offered_family==FamilyIndex(nfc::Family::Dimensions)) {
                                std::lock_guard lock(view.mutex);
                                view.dimensions_mounts[offered_slot]={offered_mount.path,offered_mount.bytes};
                            } else if (offered_family==FamilyIndex(nfc::Family::Infinity)) {
                                std::lock_guard lock(view.mutex);
                                view.infinity_mounts[offered_slot]={offered_mount.path,offered_mount.bytes};
                            }
                            if (!offered_move_from) writable_mounts[offered_family][offered_slot]=std::move(offered_mount);
                        }
                        offered_move_from.reset(); view.dimensions_pending=false;
                        offered_mount={};
                        amiibo_expiry=0; m.amiibo_reply=p[0]; view.AmiiboStatus(p[0]);
                        m.amiibo_placements+=p[0]==static_cast<std::uint8_t>(nfc::Result::Scanned);
                    }
                    return true;
                }
                return false;
            },4)) { m.send_stalls+=peer.SendStalled(); break; }
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            if(ready&&view.output.Enabled()&&!view.azahar){
                std::uint64_t captured{};
                if(local_frames.Take(local_picture,captured)){
                    const bool native=view.blue_mode;
                    auto pixels=native?std::shared_ptr<std::vector<std::uint32_t>>{}:std::make_shared<std::vector<std::uint32_t>>(doubleshot::local_frame::Bgra(local_picture));
                    const auto at=a::Now();const unsigned leg=m.sessions==1?0u:1u;
                    ++m.video;++m.video_leg[leg];++m.local_raw_frames;
                    if(previous_local){m.video_max_gap=std::max(m.video_max_gap,at-previous_local);m.video_gaps+=at-previous_local>80000;}
                    previous_local=at;
                    if(m.video_leg[leg]==1){if(!leg)m.first_video_us=at-connected;else if(disconnected)m.reconnect_us=at-disconnected;}
                    {std::lock_guard guard(view.mutex);
                        if(native){if(!view.native_yuv||*view.native_yuv!=local_picture)++m.changes;view.native_yuv=std::make_shared<std::vector<std::uint8_t>>(std::move(local_picture));view.native_yuv_stamp=captured;view.native_yuv_generation=generation;}
                        else{if(!view.pixels||*view.pixels!=*pixels)++m.changes;view.pixels=std::move(pixels);}
                    }
                    remember(false);
                    if(!got_video&&view.window)PostMessageW(view.window,StreamReady,generation,0);
                    got_video=true;view.Changed();
                    // A native frame is ready now; do not wait for WM_TIMER's
                    // desktop UI cadence to make it available to the worker.
                    if(native)PublishNativeDeviceFrame(view);
                }
            }
#endif
            if (a::Now()-last_rx>2000000) { ++m.receive_timeouts; break; }
            if (ready && now>=connected) {
                if(diagnostic && ip=="127.0.0.1" && now-started>=next_screenshot) {
                    if(const auto path=a::Env("DOUBLE_SHOT_RECEIVER_FRAME");!path.empty()) {
                        std::shared_ptr<const std::vector<std::uint32_t>> frame;
                        {std::lock_guard lock(view.mutex);frame=view.pixels;}
                        const int width=view.azahar?int(a::BottomWidth):int(Width);
                        const int height=view.azahar?int(a::BottomHeight):int(Height);
                        if(frame && frame->size()==std::size_t(width)*height) {
                            BITMAPFILEHEADER file{};BITMAPINFOHEADER info{};
                            file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(info);
                            file.bfSize=file.bfOffBits+static_cast<DWORD>(frame->size()*4);
                            info.biSize=sizeof(info);info.biWidth=width;info.biHeight=-height;
                            info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
                            auto destination=std::filesystem::u8path(path);
                            if(screenshot_index) destination.replace_filename(destination.stem().wstring()+L"-"+
                                std::to_wstring(screenshot_index)+destination.extension().wstring());
                            std::ofstream output(destination,std::ios::binary);
                            output.write(reinterpret_cast<const char*>(&file),sizeof(file));
                            output.write(reinterpret_cast<const char*>(&info),sizeof(info));
                            output.write(reinterpret_cast<const char*>(frame->data()),static_cast<std::streamsize>(frame->size()*4));
                            if(output) {++screenshot_index;next_screenshot+=15000000;}
                        }
                    }
                }
#ifdef CEMUX_ALLY_CAMERA
                bool physicalCapture=false;bool automaticCapture=false;unsigned requestedCapture=0;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                physicalCapture=view.output.Enabled();
                automaticCapture=physicalCapture&&view.blue_mode;
                if(physicalCapture){
                    const auto caps=view.output.Read().capabilities;
                    const unsigned available=((caps&doubleshot::device::Microphone)?1u:0u)|((caps&doubleshot::device::CameraEncoded)?2u:0u);
                    // Requests handled by peer.Poll carry a timestamp newer than
                    // the start of this loop. Evaluate their lease after polling.
                    requestedCapture=automaticCapture?capture_demand.Mask(a::Now(),media_active,available):
                        media_active?((view.mic_enabled?1u:0u)|(view.camera_enabled?2u:0u)):0u;
                    view.automatic_capture_mask=automaticCapture?requestedCapture:0;
                    view.output.Capture(requestedCapture);
                }
                if(physicalCapture&&media_active&&(requestedCapture&2)){
                    ++m.physical_camera_capture_ticks;
                    std::vector<std::uint8_t> coded;
                    if(view.output.TakeCamera(coded)){
                        physical_camera_seen=true;++m.physical_camera_received;
                        if(!doubleshot::camera::Inspect(coded).valid)++m.physical_camera_invalid;
                        if(auto decoded=physical_camera.Feed(coded,a::Now())){
                            // Decode every coded picture for H.264 references,
                            // but finish sending the active NV12 image first.
                            physical_camera_pending=std::move(decoded);++m.physical_camera_decoded;
                        }else{
                            using State=doubleshot::camera::Decoder::Status;
                            m.physical_camera_needs_profile+=physical_camera.State()==State::NeedsProfile;
                            m.physical_camera_decode_errors+=physical_camera.State()==State::Rejected;
                            if(!physical_camera.Ready(a::Now())){camera_frame.reset();physical_camera_pending.reset();camera_part=0;}
                        }
                    }
                }else{physical_camera.Reset();physical_camera_seen=false;physical_camera_pending.reset();}
#endif
                bool offer=!physicalCapture && media_active && (camera_test || (!diagnostic && view.camera_enabled.load()));
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                if(physicalCapture)offer=media_active&&(automaticCapture?
                    bool(view.output.Read().capabilities&doubleshot::device::CameraEncoded):view.camera_enabled&&physical_camera.Ready(now));
                if(automaticCapture&&!(requestedCapture&2))camera_wanted=false;
#endif
                if (offer!=camera_offered) {
                    const std::uint8_t value=offer;
                    if (!peer.Queue(a::Type::CameraOffer,{&value,1})) break;
                    camera_offered=offer;
                    if (!offer) camera_wanted=false;
                }
                if (camera && camera_stopping && camera->Done()) { camera.reset(); camera_stopping=false; }
                const auto cameraStatus=[&](int value) { if (view.camera_state.exchange(value)!=value) view.Changed(); };
                if (!camera_wanted) {
                    stopCamera(); camera_frame.reset(); camera_part=0; camera_retry.Reset();
                    int state=offer?1:0;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    if(physicalCapture&&(automaticCapture||view.camera_enabled))state=offer?1:physical_camera_seen?-2:1;
#endif
                    cameraStatus(state);
                } else {
                    if (!physicalCapture && !synthetic_camera && !camera && camera_retry.Ready(now)) {
                        camera=std::make_unique<a::CameraCapture>();++m.pc_camera_starts;cameraStatus(1);
                    }
                    if (camera && !camera_stopping && camera->Error()) {
                        m.camera_error=camera->Error(); m.camera_error_code=camera->ErrorCode();
                        stopCamera();camera_retry.Failed(now);cameraStatus(-1);
                        camera_frame.reset();camera_part=0;
                    }
                    if (camera_frame && now>=camera_until) { camera_frame.reset(); camera_part=0; }
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    if(physicalCapture&&!camera_frame&&physical_camera_pending&&now>=camera_due){
                        camera_frame=std::move(physical_camera_pending);camera_part=0;
                        // Chunked transport may take longer than one capture
                        // interval. Keep a bounded frame through the wire lease.
                        camera_until=a::Now()+cam::Expiry;camera_due=a::Now()+cam::Interval;
                    }
#endif
                    if (!camera_frame && now>=camera_due) {
                        if (!physicalCapture && synthetic_camera) { camera_frame=std::make_unique<cam::Frame>(); camera_frame->fill(96); }
                        else if (!physicalCapture && camera && !camera_stopping) camera_frame=camera->Take();
                        if (camera_frame) {
                            camera_until=now+cam::Interval;camera_due=camera_until;
                            camera_retry.Reset();m.camera_error="none";m.camera_error_code=S_OK;
                        }
                    }
                    if (camera_frame) {
                        std::array<std::uint8_t,cam::Chunk+1> packet;
                        const auto n=cam::Payload(camera_part);
                        packet[0]=static_cast<std::uint8_t>(camera_part);
                        std::copy_n(camera_frame->data()+camera_part*cam::Chunk,n,packet.data()+1);
                        if (peer.QueueCamera(std::span(packet).first(n+1)) && ++camera_part==cam::Chunks) {
                            camera_frame.reset(); camera_part=0; ++m.camera_frames; cameraStatus(2);
                        }
                    }
                }
#endif
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                if(ir_host){
                    const auto adapter=view.output.Read();const bool fresh=adapter.stamp&&now>=adapter.stamp&&now-adapter.stamp<100'000;
                    const bool available=view.blue_mode&&view.output.Enabled()&&(adapter.capabilities&doubleshot::device::NativeIr)&&fresh&&
                        (adapter.state==doubleshot::device::State::Ready||adapter.state==doubleshot::device::State::Streaming);
                    view.output.NativeIrLease(available&&ir_lease&&now<ir_lease_until);
                    const std::array<std::uint8_t,2> ir_state{std::uint8_t(available),std::uint8_t(available?((adapter.raw[81]&3)|(adapter.raw[80]&0x10)):0)};
                    if(now>=ir_status_due||ir_state!=last_ir_state){
                        if(!peer.Queue(a::Type::IrState,ir_state))break;last_ir_state=ir_state;ir_status_due=now+50'000;}
                    unsigned error{};std::vector<std::uint8_t> bytes;
                    if(ir_net_id&&view.output.TakeNativeIr(ir_ipc_id,error,bytes)){
                        if(!irReply(ir_net_id,error,bytes))break;ir_net_id=ir_ipc_id=0;
                    }
                }
                if(view.blue_mode&&view.output.Enabled()){
                    if(write_net_id){
                        unsigned error{},pages{};
                        if(view.output.TakePhysicalWrite(write_ipc_id,error,pages)){
                            if(!error)physical_current=physical_updated;else physical_generation=0;
                            if(!writeReply(write_net_id,error))break;write_net_id=write_ipc_id=0;
                        }else if(now>=write_deadline){
                            view.output.CancelPhysicalWrite();physical_generation=0;
                            if(!writeReply(write_net_id,doubleshot::accessory::Timeout))break;write_net_id=write_ipc_id=0;
                        }
                    }
                    bool digital_pending=false;{std::lock_guard lock(view.mutex);digital_pending=!view.amiibo_to_send.empty();}
                    if(digital_pending){nfc_demand.Digital();physical_generation=0;}
                    const auto adapter=view.output.Read();
                    const bool available=bool(adapter.capabilities&doubleshot::device::PhysicalNfc)&&
                        (adapter.state==doubleshot::device::State::Ready||adapter.state==doubleshot::device::State::Streaming);
                    const bool start=nfc_demand.Ready(now,media_active,available,amiibo_expiry||digital_pending||write_net_id);
                    if(nfc_demand.CancelNeeded()&&view.output.CancelPhysicalScan()){nfc_demand.Cancelled();++m.nfc_cancels;}
                    if(start){if(const auto id=view.output.BeginPhysicalScan()){nfc_demand.Started(id,now);++m.nfc_starts;}}
                    std::array<std::uint8_t,540> tag{};unsigned error{},request{},bytes{};
                    if(view.output.TakeTag(tag,error,&request,&bytes)){
                        if(!error&&bytes!=532&&bytes!=540)error=doubleshot::accessory::Unsupported;
                        if(error){++m.nfc_read_errors;m.nfc_last_error=error;}
                        if(const auto id=nfc_demand.Complete(request,error,now)){
                            physical_generation=bytes==532?id:0;
                            if(physical_generation)std::copy_n(tag.begin(),532,physical_current.begin());
                            a::Bytes body(4+bytes);for(unsigned i=0;i<4;++i)body[i]=std::uint8_t(id>>(8*i));
                            std::copy_n(tag.begin(),bytes,body.begin()+4);
                            if(!peer.Queue(a::Type::PhysicalAmiibo,body))break;
                            offered_family=0;offered_slot=0;offered_mount={};offered_move_from.reset();
                            physical_placement=true;amiibo_expiry=now+4000000;++m.nfc_forwarded;
                        }
                    }
                }
#endif
                if constexpr (AmiiboPicker) {
                    if (amiibo_expiry && now>=amiibo_expiry) break;
                    if (!amiibo_expiry) {
                        a::Bytes tag;
                        std::filesystem::path path;
                        std::optional<std::array<unsigned,2>> move;
                        {
                            std::lock_guard lock(view.mutex);
                            tag=std::exchange(view.amiibo_to_send,{});
                            path=std::exchange(view.amiibo_write_path,{});
                            move=std::exchange(view.dimensions_to_move,{});
                        }
                        if (move) {
                            offered_family=static_cast<unsigned>(FamilyIndex(nfc::Family::Dimensions));
                            offered_move_from=(*move)[0]; offered_slot=(*move)[1];
                            const auto id=writable_mounts[offered_family][*offered_move_from].id;
                            if (!id || !(view.figure_write_caps&nfc::DimensionsPortal)) break;
                            a::Bytes body(18); a::Put64(body.data(),++move_id); a::Put64(body.data()+8,id);
                            body[16]=static_cast<std::uint8_t>(*offered_move_from); body[17]=static_cast<std::uint8_t>(offered_slot);
                            if (!peer.Queue(a::Type::FigureMove,a::SignedFigure(attempt_key,nonce,a::Type::FigureMove,body))) break;
                            amiibo_expiry=now+4000000;
                        }
#ifdef CEMUX_ALLY_AMIIBO
                        if (amiibo_test && !m.amiibo_reply && got_video) tag.assign(542,0);
                        if (figure_test && got_video && (!m.amiibo_reply || m.amiibo_reply==int(nfc::Result::Scanned))) {
                            const std::array<std::size_t,4> sizes{0,1024,320,180};
                            tag.assign(m.amiibo_reply?2:sizes[figure_test]+2,0);
                            tag[0]=static_cast<std::uint8_t>(figure_test);
                            tag[1]=figure_test==2?3:figure_test==3?1:0;
                            if (!m.amiibo_reply) tag[2]=0x04;
                        }
#endif
                        if (!tag.empty()) {
                            if (tag[0]>=nfc::FamilyCount || tag[1]>=nfc::Slots(static_cast<nfc::Family>(tag[0]))) break;
                            offered_family=tag[0]; offered_slot=tag[1];
                            amiibo_expiry=now+4000000;
                            if (!path.empty()) {
                                if (!(view.figure_write_caps&(1u<<offered_family))) break;
                                offered_mount={std::move(path),a::Bytes(tag.begin()+2,tag.end()),++mount_id,0};
                                a::Bytes body(8);
                                a::Put64(body.data(),mount_id);
                                body.insert(body.end(),tag.begin(),tag.end());
                                if (!peer.Queue(a::Type::WritableFigure,
                                    a::SignedFigure(attempt_key,nonce,a::Type::WritableFigure,body))) break;
                            } else {
                                const bool isAmiibo=tag[0]==static_cast<std::uint8_t>(nfc::Family::Amiibo);
                                if (!peer.Queue(isAmiibo?a::Type::Amiibo:a::Type::Figure,std::span(tag).subspan(isAmiibo?2:0))) break;
                            }
                        }
                    }
                }
                if (mic_test && now>=next_mic) {
                    std::array<std::uint8_t,gamepad::link_mic::Bytes> signal{};
                    for (unsigned i=0;i<gamepad::link_mic::Samples;++i) Put16(signal.data()+i*2,i%16<8?8192:57344);
                    if (peer.QueueMedia(a::Type::Microphone,signal)) ++m.mic_sent;
                    else ++m.mic_dropped;
                    next_mic=now+10000;
                }
                if constexpr (HostProfile) if (!diagnostic) {
                    bool physicalMic=false;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    physicalMic=view.output.Enabled();
                    if(physicalMic){
                        if(microphone){collectMic(microphone);microphone.reset();}
                        const bool active=media_active&&(automaticCapture?bool(requestedCapture&1):view.mic_enabled.load());
                        if(physical_mic_active&&!active&&!peer.Queue(a::Type::Microphone,{}))break;
                        physical_mic_active=active;
                        view.mic_state=active?2:automaticCapture?1:0;
                        for(const auto& pcm:view.output.TakeMic())if(active){
                            if(peer.QueueMedia(a::Type::Microphone,pcm)){++m.mic_sent;view.mic_state=2;}else ++m.mic_dropped;
                        }
                    }
#endif
                    if (!physicalMic && media_active && view.mic_enabled && !microphone && view.mic_state>=0) {
                        microphone=std::make_unique<Microphone>();
                        if (!microphone->Start()) { collectMic(microphone); microphone.reset(); view.mic_state=-1; }
                    } else if ((!media_active || !view.mic_enabled) && microphone) {
                        collectMic(microphone); microphone.reset(); view.mic_state=0;
                        if (!peer.Queue(a::Type::Microphone,{})) break;
                    }
                    if (!physicalMic && microphone && !microphone->Pump(peer)) break;
                    if (microphone && microphone->sent) { view.mic_state=2; view.mic_level=microphone->peak; }
                }
                if (diagnostic && m.sessions==1 && seconds>=55 && now-connected>31000000 &&
                    a::Env("DOUBLE_SHOT_NATIVE_HOME_CHECK")!="1") {
                    disconnected=a::Now();
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        collectAudio(audio);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        nfc_demand.Disconnect();if(view.blue_mode&&view.output.Enabled()){view.output.CancelPhysicalScan();if(write_net_id)view.output.CancelPhysicalWrite();view.output.NativeIrLease(false);}
        view.automatic_capture_mask=0;
        if(view.output.Enabled())view.output.Capture(0);
#endif
        collectMic(microphone); microphone.reset();
        if (view.mic_state==2) view.mic_state=view.mic_enabled?1:0;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(view.output.Enabled())view.output.AudioStop();
#endif
        peer.Close(); view.rumble_until=0; view.home_until=0; view.linked=false; audio.reset(); video.reset();
        view.azahar=false;view.melonds=false;
#ifdef CEMUX_ALLY_CAMERA
        stopCamera(); view.camera_state=view.camera_enabled?1:0;
#endif
        if constexpr (AmiiboPicker) {
            std::lock_guard lock(view.mutex);
            view.amiibo_to_send.clear();
            view.amiibo_write_path.clear(); view.figure_write_caps=0;
            view.sky_mounts={};
            view.dimensions_mounts={}; view.dimensions_colors={}; view.dimensions_to_move.reset(); view.dimensions_pending=false;
            view.infinity_mounts={};
            if (view.amiibo_result==-1) view.AmiiboStatus(-5);
        }
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
        if (ready && view.window && !finished()) {
            { std::lock_guard guard(view.mutex); if (view.connection==generation) view.pixels.reset(); }
            PostMessageW(view.window,StreamEnded,generation,0);
        }
#endif
        if (was_open && !ready && !finished()) ++m.auth_fail;
#ifdef DOUBLE_SHOT_AZAHAR
        if (remembered && !finished()) add_saved_hosts(true);
        if (!diagnostic && challenged && !ready && !finished()) {
            const auto now=a::Now();
            auth_retry_after[trial]=now+12000000;
            if (std::ranges::all_of(auth_retry_after,[now](auto t){return t>now;})) {
                if (view.window) PostMessageW(view.window,PairingNeedsAttention,generation,0);
                break;
            }
            view.Status(L"One saved code was rejected. Checking the other saved host.");
            continue;
        }
#endif
        if (!finished()) {
            view.Status(ready?L"Connection lost. Reconnecting...":L"Host reached, but pairing failed. Check the connection code.");
            std::this_thread::sleep_for(std::chrono::milliseconds(diagnostic?550:220));
        }
    }
    m.presents=view.presents; m.motor_requests=view.motor_requests; m.motor_failures=view.motor_failures;
    m.sensors=view.sensor_state;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(view.blue_mode){
        // Empty reconnect attempts must not erase the last game's evidence.
        if(m.sessions){
            m.Write(report);
            m.Write(report.parent_path()/(L"GamePad-Link-session-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L".txt"));
        }
    }else
#endif
    m.Write(report);
}
#ifdef DOUBLE_SHOT_AZAHAR
void PairingUiSelfTest(View& view,const std::filesystem::path& audit) {
    if (!std::filesystem::create_directory(audit)) throw std::runtime_error("Use a new pairing test directory");
    view.pairing=audit/L"GamePad-Link-pairing.bin";
    view.legacy_pairing.clear();
    const PairingRecord correct{"127.0.0.1","8E6xySjf0TkQ21fuYcqhEg"};
    const PairingRecord wrong{"127.0.0.1","F34EB1C928D7459810ADB57EE6DCA112"};
    const PairingRecord cemu{"192.168.1.32","F34EB1C928D7459810ADB57EE6DCA112"};
    view.saved_hosts={cemu,wrong};
    if (!view.WritePairing(view.PairingFor(false),cemu)) throw std::runtime_error("Could not stage isolated CemuX pairing");
    SelectHostTab(view,1);
    SetWindowTextA(view.address_field,"192.168.1.26");
    SetWindowTextA(view.code_field,correct.code.c_str());
    SendMessageW(view.window,WM_COMMAND,MAKEWPARAM(FirstHostTab+1,BN_SETFOCUS),0);
    if (Field(view.address_field)!="192.168.1.26" || Field(view.code_field)!=correct.code)
        throw std::runtime_error("REGRESSION: tab focus erased a newly entered IP/code");
    SendMessageW(view.host_tabs[1],BM_CLICK,0,0);
    if (Field(view.address_field)!="192.168.1.26" || Field(view.code_field)!=correct.code)
        throw std::runtime_error("REGRESSION: selecting the active tab erased a newly entered IP/code");
    SelectHostTab(view,0); SelectHostTab(view,1);
    if (Field(view.address_field)!="192.168.1.26" || Field(view.code_field)!=correct.code)
        throw std::runtime_error("REGRESSION: switching tabs lost the unverified replacement code");
    SetWindowTextW(view.code_field,L"  8E6xySjf0TkQ21fuYcqhEg  ");
    if (Field(view.code_field)!=correct.code) throw std::runtime_error("REGRESSION: pasted code whitespace was not trimmed");

    a::Sockets sockets;
    auto host=std::make_unique<a::Host>(correct.ip,a::ParseKey(correct.code));
    std::atomic_uint accepted{},denied{};
    std::jthread server([&,host=std::move(host)](std::stop_token stop) {
        bool announced=false;
        while (!stop.stop_requested()) {
            host->Poll(true); accepted=host->Connections(); denied=host->Denied();
            if (!host->Ready()) announced=false;
            if (host->Ready() && !announced) {
                const std::uint8_t mode=a::AzaharHostMode;
                if (host->Publish(a::Type::HostMode,{&mode,1})) announced=true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    const auto pumpUntil=[&](auto predicate) {
        const auto deadline=a::Now()+8000000;
        while (!predicate() && a::Now()<deadline) {
            MSG message{};
            while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
                if (message.message==WM_QUIT) throw std::runtime_error("Pairing test window closed unexpectedly");
                TranslateMessage(&message); DispatchMessageW(&message);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (!predicate()) throw std::runtime_error("Pairing UI/transport check timed out");
    };
    const auto attempt=[&](const PairingRecord& entered,bool automatic,const wchar_t* report,bool expect_ready) {
        SetWindowTextA(view.address_field,entered.ip.c_str());
        SetWindowTextA(view.code_field,entered.code.c_str());
        StartLink(view,automatic);
        const auto generation=view.connection.load();
        std::jthread receiver([&] {
            Receive(view,entered.ip,a::ParseKey(entered.code),audit/report,0,generation,entered.code);
        });
        try {
            pumpUntil([&] {
                if (expect_ready) return view.linked.load() && view.ReadPairing(view.PairingFor(true))==correct;
                return view.setup.load() && denied.load()!=0;
            });
            if (Field(view.address_field)!=entered.ip || Field(view.code_field)!=entered.code)
                throw std::runtime_error("Pairing completion/rejection replaced the user's connection fields");
        } catch (...) { ++view.connection; receiver.join(); throw; }
        ++view.connection; receiver.join();
    };
    attempt(wrong,false,L"rejected.txt",false);
    if (view.ReadPairing(view.PairingFor(true))!=PairingRecord{})
        throw std::runtime_error("An unverified code was saved as trusted");
    attempt(correct,false,L"replaced.txt",true);
    View restarted;
    restarted.pairing=view.pairing; restarted.LoadPairing();
    if (restarted.saved_hosts[1]!=correct || restarted.saved_hosts[0]!=cemu)
        throw std::runtime_error("Replacement code was not saved independently of CemuX");
    {
        std::lock_guard guard(view.mutex);
        view.saved_hosts=restarted.saved_hosts;
    }
    attempt(restarted.saved_hosts[1],true,L"reconnected.txt",true);
    if (accepted<2 || !denied) throw std::runtime_error("Native authentication replacement/reconnect was not exercised");
    std::cout<<"PASS: actual connection form preserves typed/pasted values through focus, tabs, rejection, manual replacement and saved reconnect; wrong key rejected; CemuX pairing preserved\n";
}
void LivePairingFormTest(View& view,PairingInvite request,const std::filesystem::path& audit,
                         bool direct,const std::filesystem::path& file={}) {
    if (!std::filesystem::create_directory(audit)) throw std::runtime_error("Use a new import test directory");
    if (direct) {
        if (request.record.code.size()!=32) throw std::runtime_error("Direct test expects the canonical host display code");
        for (std::size_t i=0;i<request.record.code.size();i+=2)
            if (request.record.code[i]>='A' && request.record.code[i]<='F') request.record.code[i]+='a'-'A';
    }
    const auto invite=std::optional<PairingInvite>{std::move(request)};
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    const bool native_frames=direct&&invite->tab==0&&invite->record.ip=="127.0.0.1"&&a::Env("DOUBLE_SHOT_NATIVE_FRAME_CHECK")=="1";
    const bool camera_frames=direct&&invite->record.ip=="127.0.0.1"&&a::Env("DOUBLE_SHOT_CAMERA_ANNEXB_CHECK")=="1";
    std::vector<std::uint8_t> camera_fixture;
    if(camera_frames){
        std::ifstream fixture(doubleshot::device::ExecutableDirectory()/L"camera-keyframe.h264",std::ios::binary);
        camera_fixture.assign(std::istreambuf_iterator<char>(fixture),{});
        if(!doubleshot::camera::Inspect(camera_fixture).valid)throw std::runtime_error("Generated camera codec fixture is missing or invalid");
        view.camera_enabled=true;
    }
    if((native_frames||camera_frames)&&!view.output.Start(L"SIMULATE",doubleshot::device::ExecutableDirectory()))
        throw std::runtime_error("Could not start simulated GamePad encoder for native-frame check");
    const bool physical_setup=direct&&invite->record.ip=="127.0.0.1"&&a::Env("DOUBLE_SHOT_PHYSICAL_SETUP_CHECK")=="1";
    const auto physical_tap=[&](doubleshot::setup::Rect area){
        view.physical_setup_contact=false;
        if(!PhysicalSetupTouch(view,{(area.left+area.right)/2,(area.top+area.bottom)/2},true))
            throw std::runtime_error("Physical setup action did not reach the actual connection form");
        view.physical_setup_contact=false;
    };
#endif
    view.pairing=audit/L"GamePad-Link-pairing.bin";
    view.legacy_pairing.clear();
    const PairingRecord other{invite->record.ip,"F34EB1C928D7459810ADB57EE6DCA112"};
    const auto other_tab=(invite->tab+1)%view.saved_hosts.size();
    view.saved_hosts[other_tab]=other;
    if (!view.WritePairing(view.PairingFor(other_tab),other)) throw std::runtime_error("Could not stage independent pairing fixture");
    const auto typeField=[&](HWND field,const std::string& text) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(physical_setup){
            view.setup=true;
            TypePhysicalField(view,field==view.address_field?doubleshot::setup::Field::Address:doubleshot::setup::Field::Code,text,physical_tap);
            return;
        }
#endif
        SetWindowTextW(field,L"");
        for (const unsigned char character:text) SendMessageW(field,WM_CHAR,character,1);
    };
    if (direct) {
        view.saved_hosts[invite->tab]=other;
        if (!view.WritePairing(view.PairingFor(invite->tab),other)) throw std::runtime_error("Could not stage obsolete saved pairing");
        SelectHostTab(view,invite->tab,true);
        typeField(view.address_field,invite->record.ip);
        typeField(view.code_field,invite->record.code);
        SendMessageW(view.window,WM_COMMAND,MAKEWPARAM(FirstHostTab+invite->tab,BN_SETFOCUS),0);
        SendMessageW(view.host_tabs[invite->tab],BM_CLICK,0,0);
        if (Field(view.address_field)!=invite->record.ip || Field(view.code_field)!=invite->record.code ||
            view.ReadPairing(view.PairingFor(invite->tab))!=other)
            throw std::runtime_error("Direct typing was altered or trusted before authenticating");
    } else if (!LoadPairingInvite(view,file) || view.host_tab!=invite->tab ||
               Field(view.address_field)!=invite->record.ip || Field(view.code_field)!=invite->record.code ||
               !IsWindowEnabled(view.connect_button) || std::filesystem::exists(view.PairingFor(invite->tab)))
        throw std::runtime_error("Imported connection did not populate the actual form without trusting it");
    const auto pump=[&] {
        MSG message{};
        while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
            if (message.message==WM_QUIT) throw std::runtime_error("Import test window closed unexpectedly");
            TranslateMessage(&message); DispatchMessageW(&message);
        }
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(native_frames||camera_frames){
            static std::uint64_t next_camera=0;
            if(camera_frames&&a::Now()>=next_camera){
                if(!view.output.TestCamera(camera_fixture))throw std::runtime_error("Simulated encoded-camera injection failed");next_camera=a::Now()+200000;
            }
            UpdateControls(view);PublishDeviceView(view);
        }
#endif
        if(invite->tab==0 && a::Env("DOUBLE_SHOT_CEMU_SETUP_CHECK")=="1" && view.linked) {
            std::lock_guard guard(view.mutex);
            view.touch=true;view.x=3975;view.y=401;
        }
    };
    for (unsigned pass=0;pass<2;++pass) {
        if (pass) {
            View reloaded; reloaded.pairing=view.pairing; reloaded.LoadPairing();
            if (reloaded.saved_hosts[invite->tab]!=invite->record || reloaded.saved_hosts[other_tab]!=other)
                throw std::runtime_error("Imported pairing did not survive reload independently");
            view.saved_hosts=reloaded.saved_hosts;
            typeField(view.address_field,reloaded.ip);
            typeField(view.code_field,reloaded.code);
        }
        // Use the same Connect command, worker and native callbacks as the normal app.
        if (pass && direct) StartLink(view,true);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        else if(physical_setup)physical_tap(doubleshot::setup::Connect);
#endif
        else SendMessageW(view.connect_button,BM_CLICK,0,0);
        const auto generation=view.connection.load();
        const auto address=Field(view.address_field),code=Field(view.code_field);
        const auto report=audit/(pass?L"saved-reconnect.txt":L"import-connect.txt");
        std::jthread worker([&] { Receive(view,address,a::ParseKey(code),report,0,generation,code); });
        try {
            const auto deadline=a::Now()+18000000;
            std::uint64_t streaming=0;
            while (a::Now()<deadline) {
                pump();
                bool picture=false;
                { std::lock_guard guard(view.mutex); picture=view.pixels && !view.pixels->empty(); }
                if (view.linked && picture && view.ReadPairing(view.PairingFor(invite->tab))==invite->record) {
                    if (!streaming) streaming=a::Now();
                    if (a::Now()-streaming>=4000000) break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            if (!streaming || !view.linked) throw std::runtime_error("Imported form did not authenticate and receive the real host video");
        } catch (...) { ++view.connection; worker.join(); throw; }
        ++view.connection; worker.join();
        pump();
        std::shared_ptr<const std::vector<std::uint32_t>> picture;
        {std::lock_guard guard(view.mutex);picture=view.pixels;}
        if(picture){
            std::ofstream image(audit/(pass?L"reconnect.ppm":L"typed-connect.ppm"),std::ios::binary);
            const bool bottom=picture->size()==a::BottomWidth*a::BottomHeight;
            image<<"P6\n"<<(bottom?a::BottomWidth:Width)<<' '<<(bottom?a::BottomHeight:Height)<<"\n255\n";
            for(const auto p:*picture){const char rgb[]{char(p>>16),char(p>>8),char(p)};image.write(rgb,3);}
        }
    }
    if (view.ReadPairing(view.PairingFor(other_tab))!=other)
        throw std::runtime_error("Import overwrote the other emulator's pairing");
#ifdef DOUBLE_SHOT_GAMEPAD_C5
    if(physical_setup)std::cout<<"PASS on-pad touch-keyboard and Connect event path used native authentication; no radio/input-hardware claim.\n";
    if(native_frames||camera_frames)view.output.Stop();
    if(native_frames)std::cout<<"PASS native local frames routed into simulated GamePad media worker; no physical radio claim.\n";
    if(camera_frames)std::cout<<"PASS generated encoded-camera frames exercised the physical IPC/decoder/host wire path; no stock-camera or webcam claim.\n";
#endif
    std::cout<<(direct?"PASS: directly typed case-insensitive code replaced an obsolete pairing through the native form; no import; ":
                       "PASS: diagnostic pairing-file path; ")
             <<"native host authentication, live picture, encrypted save, automatic saved reconnect and other-emulator preservation verified\n";
}
#endif
bool SelfTest() {
    if (a::ParseKey("8E6xySjf0TkQ21fuYcqhEg")!=a::ParseKey("F04EB1C928DFD13910DB57EE61CAA112")) return false;
    try { a::ParseKey("8E6xySjf0TkQ21fuYcqhEh"); return false; } catch (const std::runtime_error&) {}
    a::PingHistory timing;
    timing.Sent(1000000); timing.Sent(1250000);
    if (timing.Received(1000000,1350000)!=350000 || timing.Received(1000000,1360000) ||
        timing.Received(1250000,1400000)!=150000 || !a::MediaQueueRoom(65536,4,20000) ||
        a::MediaQueueRoom(262144,4,0) || a::MediaQueueRoom(1024,24,0) || a::MediaQueueRoom(1024,1,90000) ||
        a::WriteStalled(850000,100000) || !a::WriteStalled(1100000,100000)) return false;
    for (const auto size:{RECT{0,0,640,420},RECT{0,0,900,600},RECT{0,0,1920,1080},RECT{0,0,721,512}}) {
        const auto r=FitCanvas(size);
        if (r.left<0 || r.top<(Overlay?0:50) || r.right>size.right || r.bottom>size.bottom-(Overlay?0:28) ||
            std::abs((r.right-r.left)*Height-(r.bottom-r.top)*Width)>=Width) return false;
    }
    if constexpr (Overlay) {
        const auto r=FitCanvas({0,0,1920,1080});
        if (r.left>1 || r.right<1919 || r.top>1 || r.bottom<1079) return false;
    }
    auto binding=ctl::Default;
    ctl::Assign(binding,0,1);
    XINPUT_GAMEPAD p{};
    p.wButtons=XINPUT_GAMEPAD_B|XINPUT_GAMEPAD_RIGHT_THUMB;
    p.bLeftTrigger=255;
    const auto mapped=ctl::Map(ctl::Physical(p),binding);
    const auto corner=ctl::TouchAt(-4,499,854,480,true);
    ctl::Motion motion;
    motion.accel[0]=-0.5; motion.gyro[2]=1.0;
    std::array<std::uint8_t,a::ReportBytes> raw{};
    ctl::PackMotion(raw.data(),motion);
    Canvas front,back;
    const auto screen=GetDC(nullptr);
    if (!screen) return false;
    const bool made=front.Prepare(screen,8,8) && back.Prepare(screen,8,8);
    ReleaseDC(nullptr,screen);
    const RECT full{0,0,8,8};
    if (made) {
        FillRect(front.dc,&full,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        FillRect(back.dc,&full,static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    }
    return ctl::Valid(binding) && ctl::Pressed(0x40,0x41)==1 && ctl::Pressed(0x41,0x40)==0 &&
        mapped==(0x8000u|0x80u|0x20000u) && corner &&
        corner->x==92 && corner->y==401 && !ctl::TouchAt(855,30,854,480,false) &&
        raw[15]==0 && raw[16]==0xfe && raw[19]==0 && raw[20]==4 && raw[28]==16 &&
        made && GetPixel(front.dc,4,4)==RGB(0,0,0) &&
        BitBlt(front.dc,0,0,8,8,back.dc,0,0,SRCCOPY) && GetPixel(front.dc,4,4)==RGB(255,255,255);
}
bool ControllerSelfTest(bool windows_path) {
#ifdef CEMUX_ALLY_SDL2
    struct Motor { unsigned on{},off{},low{},high{}; } motor;
    ctl::Device device(windows_path);
    SDL_VirtualJoystickDesc fixture{};
    fixture.version=SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    fixture.type=SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    fixture.naxes=SDL_CONTROLLER_AXIS_MAX; fixture.nbuttons=SDL_CONTROLLER_BUTTON_MAX;
    fixture.vendor_id=0x054c; fixture.product_id=0x05c4; fixture.name="DualShock 4 fixture";
    fixture.userdata=&motor;
    fixture.Rumble=[](void* user,Uint16 low,Uint16 high) {
        auto& m=*static_cast<Motor*>(user);
        m.low=low; m.high=high;
        if (low || high) ++m.on; else ++m.off;
        return 0;
    };
    auto built_in=fixture;
    built_in.vendor_id=0x045e; built_in.product_id=0x028e; built_in.name="Built-in Xbox fixture";
    const auto built_in_index=SDL_JoystickAttachVirtualEx(&built_in);
    const auto started=a::Now();
    if (built_in_index<0 || !device.Select(ctl::Device::ChoiceID(built_in_index),false)) return false;
    device.Poll(started);
    const auto index=SDL_JoystickAttachVirtualEx(&fixture);
    if (index<0) return false;
    const auto preferred=ctl::Device::ChoiceID(index);
    if (windows_path) {
        device.Poll(started+260000);
        if (device.ID()!=preferred) return false;
    } else if (!device.Select(preferred)) return false;
    auto* pad=SDL_JoystickOpen(index);
    if (!pad) return false;
    const bool injected=SDL_JoystickSetVirtualButton(pad,SDL_CONTROLLER_BUTTON_A,1)==0 &&
        SDL_JoystickSetVirtualAxis(pad,SDL_CONTROLLER_AXIS_LEFTX,20000)==0 &&
        SDL_JoystickSetVirtualAxis(pad,SDL_CONTROLLER_AXIS_RIGHTY,-21000)==0;
    const auto now=a::Now();
    const auto state=device.Poll(now);
    const bool sent=device.Rumble(true,now,50) && motor.low==32000 && motor.high==24000 &&
        device.Rumble(true,now+1000,100) && motor.low==65535 && motor.high==65535 &&
        device.Rumble(true,now+2000,0) && !motor.low && !motor.high && device.Rumble(false,now+3000);
    SDL_JoystickClose(pad);
    SDL_JoystickDetachVirtual(index);
    SDL_JoystickDetachVirtual(built_in_index);
    return injected && state.connected && !state.raw && state.buttons==1 &&
        state.axes[0]>10000 && state.axes[3]>10000 && sent && motor.on && motor.off;
#else
    ctl::Device device(windows_path);
    struct Motor { unsigned on{},off{}; } motor;
    constexpr SDL_VirtualJoystickSensorDesc sensors[]{{SDL_SENSOR_ACCEL,120},{SDL_SENSOR_GYRO,120}};
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type=SDL_JOYSTICK_TYPE_GAMEPAD; desc.vendor_id=0x054c; desc.product_id=0x05c4;
    desc.naxes=SDL_GAMEPAD_AXIS_COUNT; desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT; desc.nsensors=2;
    desc.sensors=sensors; desc.name="DualShock 4 fixture"; desc.userdata=&motor;
    desc.Rumble=[](void* user,Uint16 low,Uint16 high) {
        auto& state=*static_cast<Motor*>(user);
        if (low || high) ++state.on; else ++state.off;
        return true;
    };
    desc.SetSensorsEnabled=[](void*,bool){return true;};
    auto builtin=desc;
    builtin.vendor_id=0x045e; builtin.product_id=0x028e;
    builtin.name="Built-in Xbox fixture"; builtin.nsensors=0; builtin.sensors=nullptr;
    const auto other=SDL_AttachVirtualJoystick(&builtin);
    if (!other || !device.Select(other)) return false;
    const auto id=SDL_AttachVirtualJoystick(&desc);
    if (!id) return false;
    const auto list=device.Choices();
    if (std::none_of(list.begin(),list.end(),[&](auto& entry){return entry.id==id;}) || !device.Select(id)) return false;
    auto* js=SDL_OpenJoystick(id);
    if (!js) return false;
    constexpr float accel[]{-2.4525f,0,9.81f},gyro[]{0,0,-1};
    const auto now=a::Now();
    const auto time=SDL_GetTicksNS();
    const bool injected=SDL_SetJoystickVirtualButton(js,SDL_GAMEPAD_BUTTON_SOUTH,true) &&
        SDL_SetJoystickVirtualAxis(js,SDL_GAMEPAD_AXIS_LEFTX,20000) &&
        SDL_SetJoystickVirtualAxis(js,SDL_GAMEPAD_AXIS_RIGHTY,-21000) &&
        SDL_SendJoystickVirtualSensorData(js,SDL_SENSOR_ACCEL,time,accel,3) &&
        SDL_SendJoystickVirtualSensorData(js,SDL_SENSOR_GYRO,time,gyro,3);
    const auto state=device.Poll(now);
    const bool sent=device.Rumble(true,now) && device.Rumble(false,now+1000);
    SDL_CloseJoystick(js);
    SDL_DetachVirtualJoystick(id);
    SDL_DetachVirtualJoystick(other);
    return injected && state.connected && state.buttons==1 && state.axes[0]>10000 && state.axes[3]>10000 &&
        state.sensor_sample && std::abs(state.motion.accel[0]-0.25)<0.001 && state.motion.gyro[2]==1 &&
        sent && motor.on && motor.off;
#endif
}
#ifdef CEMUX_ALLY_DS4
bool DirectDs4IoTest() {
    struct Handle {
        HANDLE value;
        ~Handle(){if (value && value!=INVALID_HANDLE_VALUE) CloseHandle(value);}
    };
    const auto name=L"\\\\.\\pipe\\GamePadLink-DS4-test-"+std::to_wstring(GetCurrentProcessId());
    Handle server{CreateNamedPipeW(name.c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE|PIPE_READMODE_MESSAGE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,1024,1024,0,nullptr)};
    Handle event{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    if (server.value==INVALID_HANDLE_VALUE || !event.value) return false;
    const auto await=[&](OVERLAPPED& op,DWORD& count) {
        if (GetOverlappedResultEx(server.value,&op,&count,500,FALSE)) return true;
        CancelIoEx(server.value,&op);
        GetOverlappedResult(server.value,&op,&count,TRUE);
        return false;
    };
    OVERLAPPED accept{};
    accept.hEvent=event.value;
    const bool pending=!ConnectNamedPipe(server.value,&accept);
    if (pending && GetLastError()!=ERROR_IO_PENDING) return false;
    ctl::ds4::UsbDevice client({name,64,32});
    DWORD count=0;
    if ((pending && !await(accept,count)) || !client.Open() || !client.Writable()) return false;
    const auto send_or_read=[&](std::span<std::uint8_t> data,bool write) {
        OVERLAPPED op{};
        op.hEvent=event.value;
        ResetEvent(event.value);
        DWORD bytes=0;
        const auto size=static_cast<DWORD>(data.size());
        const auto ok=write?WriteFile(server.value,data.data(),size,&bytes,&op):
            ReadFile(server.value,data.data(),size,&bytes,&op);
        return (ok || (GetLastError()==ERROR_IO_PENDING && await(op,bytes))) && bytes==size;
    };
    const auto now=a::Now();
    client.Poll(now); // Leave an overlapped read pending before the first report.
    std::array<std::uint8_t,64> input{};
    input[0]=1; input[1]=200; input[2]=input[3]=input[4]=128; input[5]=0x28;
    if (!send_or_read(input,true)) return false;
    auto sample=client.Poll(now+1000);
    if (!sample || sample->axes[0]<=0 || sample->buttons!=1 || client.Reports()!=1) return false;
    if (client.Poll(now+260000)) return false; // Expired reports must not hold controls.
    std::array<std::uint8_t,32> output{};
    if (!client.Rumble(true) || !send_or_read(output,false) || output[0]!=5 || output[4]==0 || output[5]==0)
        return false;
    if (!client.Rumble(true,100) || !send_or_read(output,false) || output[4]!=255 || output[5]!=255)
        return false;
    if (!client.Rumble(true,0) || !send_or_read(output,false) || output[4] || output[5]) return false;
    return client.Rumble(false) && send_or_read(output,false) && output[0]==5 && output[4]==0 && output[5]==0;
}
bool DirectDs4SelfTest() {
    std::array<std::uint8_t,64> report{};
    report[0]=1;
    std::fill(report.begin()+1,report.begin()+5,std::uint8_t{128});
    report[5]=8;
    const auto neutral=ctl::ds4::Decode(report);
    if (!neutral || neutral->buttons || neutral->motion_present || neutral->axes!=std::array<int,4>{}) return false;
    for (unsigned button=0;button<16;++button) {
        auto packet=report;
        switch (button) {
        case 0: packet[5]|=0x20; break;
        case 1: packet[5]|=0x40; break;
        case 2: packet[5]|=0x10; break;
        case 3: packet[5]|=0x80; break;
        case 4: packet[6]=1; break;
        case 5: packet[6]=2; break;
        case 6: packet[8]=255; break;
        case 7: packet[9]=255; break;
        case 8: packet[6]=0x20; break;
        case 9: packet[6]=0x10; break;
        case 10: packet[5]=0; break;
        case 11: packet[5]=4; break;
        case 12: packet[5]=6; break;
        case 13: packet[5]=2; break;
        case 14: packet[6]=0x40; break;
        case 15: packet[6]=0x80; break;
        }
        const auto pressed=ctl::ds4::Decode(packet);
        if (!pressed || ctl::Map(pressed->buttons,ctl::Default)!=ctl::TargetBits[button]) return false;
    }
    {
        auto packet=report;
        packet[7]=3;
        const auto pressed=ctl::ds4::Decode(packet);
        const auto expected=gamepad::link_buttons::Bit(gamepad::link_buttons::Guide) |
            gamepad::link_buttons::Bit(gamepad::link_buttons::Touchpad);
        std::array<std::uint8_t,a::ReportBytes> wire{};
        if (!pressed || pressed->buttons!=expected || gamepad::link_buttons::Read(wire.data())) return false;
        gamepad::link_buttons::Write(wire.data(),pressed->buttons);
        if (gamepad::link_buttons::Read(wire.data())!=expected) return false;
    }
    report[1]=0; report[2]=0; report[3]=255; report[4]=255;
    report[13]=0xA0; report[14]=0x05; // 90 degrees/sec.
    report[24]=0x20; // 8192 counts / g.
    const auto moving=ctl::ds4::Decode(report);
    if (!moving || moving->axes!=std::array<int,4>{-32768,32767,32767,-32768} ||
        !moving->motion_present || moving->motion.accel[2]!=1 || std::abs(moving->motion.gyro[0]-std::numbers::pi/2)>1e-6)
        return false;
    const auto on=ctl::ds4::MotorReport(true),off=ctl::ds4::MotorReport(false);
    report[0]=0x11;
    return !ctl::ds4::Decode(report) && !ctl::ds4::Decode(std::span(report).first(9)) &&
        on[0]==5 && on[1]==1 && on[4]!=0 && on[5]!=0 && off[0]==5 && off[1]==1 && off[4]==0 && off[5]==0 &&
        DirectDs4IoTest();
}
#endif
}

#ifdef DOUBLE_SHOT_GAMEPAD_C5
bool CheckPhysicalBottomFill() {
    doubleshot::device::DeviceCanvas canvas;if(!canvas.Prepare())return false;
    const RECT bounds{0,0,854,480};
    const auto physical=FrameDestination(bounds,true,true),handheld=FrameDestination(bounds,true,false);
    if(!EqualRect(&physical,&bounds)||handheld.left<=0||handheld.right>=854)return false;
    const auto cemu=FrameDestination(bounds,false,true),priorCemu=FitCanvas(bounds,false);
    if(!EqualRect(&cemu,&priorCemu))return false;
    constexpr std::array<std::uint32_t,4> colors{0x00ff2020,0x0020ff20,0x002020ff,0x00ffe020};
    std::vector<std::uint32_t> frame(a::BottomWidth*a::BottomHeight);
    for(unsigned y=0;y<a::BottomHeight;++y)for(unsigned x=0;x<a::BottomWidth;++x)
        frame[y*a::BottomWidth+x]=colors[(x>=a::BottomWidth/2)+2*(y>=a::BottomHeight/2)];
    for(unsigned host=0;host<2;++host){
        FillRect(canvas.dc,&bounds,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        if(!PaintFrame(canvas.dc,bounds,frame,true,true))return false;GdiFlush();
        for(const POINT point:{POINT{0,0},POINT{853,0},POINT{0,479},POINT{853,479},POINT{426,240}}){
            const unsigned quadrant=(point.x>=427)+2*(point.y>=240);
            if(point.x!=426&&(canvas.Pixels()[point.y*864+point.x]&0xffffff)!=colors[quadrant])return false;
            const auto touch=ctl::TouchAt(point.x-physical.left,point.y-physical.top,physical.right-physical.left,physical.bottom-physical.top,false);
            if(!touch)return false;
            const auto sourceX=std::min(319u,(touch->x-92)*320u/3883u),sourceY=std::min(239u,(3841-touch->y)*240u/3440u);
            if(std::abs(int(sourceX)-point.x*320/854)>1||std::abs(int(sourceY)-point.y*240/480)>1)return false;
        }
        if(ctl::TouchAt(-1,240,854,480,false)||ctl::TouchAt(854,240,854,480,false))return false;
    }
    FillRect(canvas.dc,&bounds,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    if(!PaintFrame(canvas.dc,bounds,frame,true,false))return false;GdiFlush();
    if((canvas.Pixels()[240*864]&0xffffff)!=0)return false;
    std::cout<<"PASS physical3DS/DS bottom fill: actual GDI output covers854x480 corners; same viewport inverse-maps touch; complete320x240 image retained. Handheld4:3 fit and native Cemu route unchanged. No radio claim.\n";
    return true;
}
#endif

int wmain(int argc,wchar_t** argv) {
    try {
        if (argc==2 && std::wstring_view(argv[1])==L"--self-test") {
            if constexpr (AmiiboPicker) CheckAutomaticFigureTap();
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            if(!CheckPhysicalBottomFill())throw std::runtime_error("Physical bottom fill/touch check failed");
#endif
            if (!SelfTest()) throw std::runtime_error("Controls, touch, motion or canvas self-test failed");
            if (!ControllerSelfTest(false) || !ControllerSelfTest(true))
                throw std::runtime_error("SDL controller fixture failed");
#ifdef CEMUX_ALLY_DS4
            if (!DirectDs4SelfTest()) throw std::runtime_error("Direct DS4 report test failed");
            std::cout<<"Direct DS4 fixtures passed: 16 controls, four axes, motion, motor on/off, malformed reports and overlapped I/O.\n";
#endif
#ifdef CEMUX_ALLY_XINPUT
            XINPUT_GAMEPAD native{};
            native.wButtons=XINPUT_GAMEPAD_A|XINPUT_GAMEPAD_DPAD_LEFT;
            native.sThumbLX=24000; native.sThumbRY=-24000;
            const auto state=ctl::Device::NativeState(native);
            if (!state.xinput || state.axes[0]<=0 || state.axes[3]>=0 ||
                ctl::Map(state.buttons,ctl::Default)!=0x8800)
                throw std::runtime_error("Original XInput state did not reach the Wii U mapping");
            std::cout<<"Original XInput state check passed: face button, D-pad and both sticks.\n";
#endif
            std::cout<<"Controls, touch, motion, canvas and both controller backend fixtures passed\n";
            return 0;
        }
        if (argc==2 && std::wstring_view(argv[1])==L"--capture-devices") {
            Media media;
            UINT32 microphones=0,cameras=0;
            Check(a::CaptureDeviceCount(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID,microphones),"Microphone enumeration");
            Check(a::CaptureDeviceCount(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID,cameras),"Camera enumeration");
            std::cout<<"Windows capture devices: "<<microphones<<" microphone(s), "<<cameras<<" camera(s). No capture started.\n";
            return 0;
        }
        const bool check=argc==4 && std::wstring_view(argv[1])==L"--check";
        const bool gamepad_ui_check=argc==2 && std::wstring_view(argv[1])==L"--gamepad-ui-test";
        const bool ui_check=argc==2 && (std::wstring_view(argv[1])==L"--ui-test"||gamepad_ui_check);
        const bool pairing_check=argc==3 && std::wstring_view(argv[1])==L"--pairing-ui-test";
        const bool import_check=argc==4 && std::wstring_view(argv[1])==L"--pairing-import-test";
        const bool direct_check=argc==3 && std::wstring_view(argv[1])==L"--direct-pairing-test";
        if(argc==2&&std::wstring_view(argv[1])==L"--gamepad-country"){std::cout<<"Country selection is part of the firmware installer.\n";return 0;}
        const bool gamepad_start=argc==3&&std::wstring_view(argv[1])==L"--gamepad";
        const bool gamepad_auto=argc==2&&(std::wstring_view(argv[1])==L"--gamepad-auto"||
            std::wstring_view(argv[1])==L"--gamepad-setup"||std::wstring_view(argv[1])==L"--gamepad-folders");
        const bool symbol_check=argc==3&&std::wstring_view(argv[1])==L"--gamepad-pair-ui-test";
        const bool blue_check=argc==3&&std::wstring_view(argv[1])==L"--blue-menu-test";
        const bool auto_check=argc==3&&std::wstring_view(argv[1])==L"--private-auto-test";
        const bool lifetime_check=argc==2&&std::wstring_view(argv[1])==L"--private-lifetime-test";
        if (argc!=1 && !check && !ui_check && !pairing_check && !import_check && !direct_check && !gamepad_start && !gamepad_auto && !blue_check && !auto_check && !lifetime_check && !symbol_check) throw std::runtime_error(
#ifdef CEMUX_ALLY_DOUBLE_SHOT
            "Usage: Double Shot.exe"
#else
            "Usage: GamePad-Link.exe"
#endif
        );
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        doubleshot::device::TimingScope timer;
#else
        struct Timer { Timer(){timeBeginPeriod(1);} ~Timer(){timeEndPeriod(1);} } timer;
#endif
        View view;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        struct Instance{HANDLE mutex{};~Instance(){if(mutex)CloseHandle(mutex);}} instanceLock;
        if(!check&&!ui_check&&!pairing_check&&!import_check&&!direct_check&&!blue_check&&!auto_check&&!lifetime_check&&!symbol_check){
            const bool wantsGamePad=gamepad_auto||gamepad_start||argc==1;
            if(wantsGamePad)doubleshot::desktop::RegisterReceiver();
            const auto requestedRoot=wantsGamePad?doubleshot::build::RootToken(doubleshot::desktop::Root()):0u;
            instanceLock.mutex=CreateMutexW(nullptr,FALSE,doubleshot::build::MutexName);
            if(GetLastError()==ERROR_ALREADY_EXISTS){
                const auto existing=FindWindowW(doubleshot::build::WindowClass,nullptr);
                if(!existing)throw std::runtime_error("Private Double Shot is still starting. Open this build again in a moment.");
                if(doubleshot::build::ReuseOrClose(existing,gamepad_auto&&std::wstring_view(argv[1])==L"--gamepad-folders"?2:
                    gamepad_auto&&std::wstring_view(argv[1])==L"--gamepad-setup"?1:3,requestedRoot))return 0;
                CloseHandle(instanceLock.mutex);
                instanceLock.mutex=CreateMutexW(nullptr,FALSE,doubleshot::build::MutexName);
            }
        }
        view.blue_mode=symbol_check||gamepad_auto||blue_check||auto_check||lifetime_check||gamepad_start||
            argc==1;
        view.blue_open=view.blue_mode.load();
        view.blue_fixture=symbol_check||auto_check||lifetime_check;
        // Explicit offline integration tests exercise normal native auto-launch
        // with a simulated USB worker. Normal launches never select this path.
        const bool native_usb_fixture=gamepad_auto&&
            a::Env("DOUBLE_SHOT_PRIVATE_TEST_ADAPTER")=="SIMULATE"&&
            !a::Env("DOUBLE_SHOT_PRIVATE_ROOT").empty();
        if(native_usb_fixture)view.blue_fixture=true;
        if(auto_check){view.blue_test_report=argv[2];view.blue_test_started=GetTickCount64();}
#endif
        if (check) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
            if(a::Env("DOUBLE_SHOT_VIDEO_PIPELINE_CHECK")=="1"){
                if(!view.output.Start(L"SIMULATE",doubleshot::device::ExecutableDirectory()))throw std::runtime_error("Private simulated video worker did not start");
                view.blue_mode=true;view.blue_open=false;view.setup=false;view.panel=false;view.overlay_open=false;view.linked=true;view.native_passthrough=true;
            }
#endif
            const auto address=a::Env("CEMUX_ALLY_BIND");
            auto code=a::Env("CEMUX_ALLY_CODE");
#ifdef DOUBLE_SHOT_AZAHAR
            if (const auto first=a::Env("DOUBLE_SHOT_TEST_FIRST_CODE");address=="127.0.0.1" && !first.empty()) {
                a::ParseKey(code);
                view.saved_hosts[1]={address,code};
                view.use_saved_hosts=true;
                code=first;
            }
#endif
            Receive(view,address,a::ParseKey(code),argv[2],
                std::clamp(static_cast<unsigned>(std::stoul(argv[3])),1u,120u),0,code);
            return 0;
        }
        Media ui_media(AmiiboPicker?COINIT_APARTMENTTHREADED:COINIT_MULTITHREADED);
        const auto instance=GetModuleHandleW(nullptr);
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        std::array<wchar_t,32768> exe_path{};
        const auto n=GetModuleFileNameW(nullptr,exe_path.data(),static_cast<DWORD>(exe_path.size()));
        if (!n || n==exe_path.size()) throw std::runtime_error("Could not locate receiver settings directory");
        const auto directory=std::filesystem::path(exe_path.data()).parent_path();
        auto settings=directory;
        if (!ui_check && !pairing_check && !import_check && !direct_check && !blue_check && !symbol_check) {
            wchar_t appdata[MAX_PATH]{};
            const auto length=GetEnvironmentVariableW(L"LOCALAPPDATA",appdata,MAX_PATH);
            if (length && length<MAX_PATH) {
                std::error_code ec;
                auto candidate=view.blue_mode?doubleshot::desktop::Root():std::filesystem::path(appdata)/AppDataFolder;
                std::filesystem::create_directories(candidate,ec);
                if (!ec) settings=std::move(candidate);
            }
            view.preferences=directory/L"GamePad-Link-controls.txt";
            view.pairing=directory/L"GamePad-Link-pairing.bin";
            view.legacy_pairing=view.pairing;
            view.LoadBindings(); view.LoadPairing();
            view.preferences=settings/L"GamePad-Link-controls.txt";
            view.pairing=settings/L"GamePad-Link-pairing.bin";
            view.controller_preferences=settings/
#ifdef CEMUX_ALLY_XINPUT
                L"GamePad-Link-controller-xinput.txt";
#elif defined(CEMUX_ALLY_DS4)
                L"GamePad-Link-controller-ds4.txt";
#else
                L"GamePad-Link-controller.txt";
#endif
            if (settings!=directory) { view.LoadBindings(); view.LoadPairing(); }
            view.LoadBindings(true);
#ifdef DOUBLE_SHOT_AZAHAR
            view.LoadBindings(false,true);
            view.LoadBindings(true,true);
            view.host_tab=2;
            view.LoadBindings(false,true); view.LoadBindings(true,true);
            view.host_tab=0;
#endif
            if constexpr (AmiiboPicker) {
                for (std::size_t i=0;i<NfcPathFiles.size();++i) {
                    auto& pref=view.nfc_preferences[i]; pref=settings/NfcPathFiles[i];
                    std::error_code ec;
                    if (const auto size=std::filesystem::file_size(pref,ec); !ec && size && size<4096) {
                        std::u8string path(static_cast<std::size_t>(size),u8'\0');
                        std::ifstream file(pref,std::ios::binary);
                        if (file.read(reinterpret_cast<char*>(path.data()),static_cast<std::streamsize>(path.size()))) {
                            try { view.nfc_folders[i]=std::filesystem::path(path); }
                            catch (const std::filesystem::filesystem_error&) {}
                        }
                    }
                }
            }
        }
        try {
#ifdef CEMUX_ALLY_SDL2
            view.device=std::make_unique<ctl::Device>(true);
#else
            view.device=std::make_unique<ctl::Device>(!ui_check && HandheldCompanionRunning());
#endif
        }
        catch (...) { view.device_name=L"Could not initialize the SDL controller backend"; }
        view.LoadController();
        view.LoadRumble();
        view.LoadOptions();
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(view.blue_mode){view.show_home=false;view.mic_enabled=false;view.camera_enabled=false;}
#endif
        WNDCLASSW cls{};
        cls.lpfnWndProc=Window; cls.hInstance=instance; cls.lpszClassName=L"CemuXAllyGamePad";
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        if constexpr (HostProfile) cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(!ui_check&&!pairing_check&&!import_check&&!direct_check&&!blue_check&&!symbol_check)cls.lpszClassName=doubleshot::build::WindowClass;
#endif
        if (!RegisterClassW(&cls)) throw std::runtime_error("Could not register GamePad window");
        const auto title=
#if defined(CEMUX_ALLY_DOUBLE_SHOT)
            ProfileTitle;
#elif defined(CEMUX_ALLY_OVERLAY)
            L"CafePad Link | Fullscreen";
#elif defined(CEMUX_ALLY_HOST_PROFILE)
            L"CafePad Link | CemuX Profile";
#elif defined(CEMUX_ALLY_XINPUT)
            L"GamePad Link | Original XInput";
#elif defined(CEMUX_ALLY_DS4)
            L"GamePad Link | Direct DS4 test";
#elif defined(CEMUX_ALLY_SDL2)
            L"GamePad Link | SDL2 controller test";
#else
            L"GamePad Link | Private test";
#endif
        view.window=CreateWindowExW(0,cls.lpszClassName,title,
            (Overlay?WS_POPUP:WS_OVERLAPPEDWINDOW)|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,900,600,nullptr,nullptr,instance,&view);
        if (!view.window) throw std::runtime_error("Could not open GamePad window");
#ifdef CEMUX_ALLY_DOUBLE_SHOT
        if (ui_check || pairing_check || import_check || direct_check) {
            wchar_t caption[32]{};
            if (!cls.hIcon || !GetWindowTextW(view.window,caption,static_cast<int>(std::size(caption))) ||
                std::wstring_view(caption)!=ProfileTitle)
                throw std::runtime_error("Double Shot window title or embedded icon did not load");
        }
#endif
        const auto child=[&](const wchar_t* kind,const wchar_t* label,DWORD style,UINT id) {
            const auto control=CreateWindowExW(0,kind,label,WS_CHILD|WS_TABSTOP|style,0,0,0,0,
                view.window,reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),instance,nullptr);
            if (!control) throw std::runtime_error("Could not open connection controls");
            SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
            return control;
        };
        view.setup_button=child(L"BUTTON",L"Connection",WS_VISIBLE,ShowConnection);
#ifdef DOUBLE_SHOT_AZAHAR
        constexpr std::array labels{L"CemuX",L"AzaharX",L"melonDSX"};
        for (unsigned i=0;i<labels.size();++i) {
            view.host_tabs[i]=child(L"BUTTON",labels[i],BS_PUSHLIKE|BS_RADIOBUTTON|WS_TABSTOP|(i==0?WS_GROUP:0),FirstHostTab+i);
        }
        for(unsigned tab=0;tab<view.saved_hosts.size();++tab)
            if(view.saved_hosts[tab]==PairingRecord{view.ip,view.code} && !view.ip.empty()) view.host_tab=tab;
#endif
        view.controls_button=child(L"BUTTON",L"Controls",WS_VISIBLE|WS_GROUP,ShowControls);
        view.rumble_button=child(L"BUTTON",L"Test rumble",0,PulseRumble);
        view.swap_buttons=child(L"BUTTON",L"Swap A/B",0,SwapFaceButtons);
#ifdef DOUBLE_SHOT_AZAHAR
        view.swap_xy=child(L"BUTTON",L"Swap X/Y",0,SwapXY);
#endif
        if constexpr (HostProfile && !Overlay) view.home_button=child(L"BUTTON",L"HOME",0,PulseHome);
        view.controller_choice=child(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL,ControllerChoice);
        const std::wstring saved_ip(view.ip.begin(),view.ip.end()),saved_code(view.code.begin(),view.code.end());
        view.address_field=child(L"EDIT",saved_ip.c_str(),WS_BORDER|ES_AUTOHSCROLL,AddressField);
        view.code_field=child(L"EDIT",saved_code.c_str(),WS_BORDER|ES_AUTOHSCROLL|ES_PASSWORD,CodeField);
        SendMessageW(view.address_field,EM_LIMITTEXT,15,0);
        SendMessageW(view.code_field,EM_LIMITTEXT,32,0);
        view.connect_button=child(L"BUTTON",L"Connect",BS_DEFPUSHBUTTON,ConnectHost);
#ifdef DOUBLE_SHOT_AZAHAR
        view.import_pairing_button=child(L"BUTTON",L"Import pairing",0,ImportPairing);
#endif
        view.forget_button=child(L"BUTTON",
#ifdef DOUBLE_SHOT_AZAHAR
            L"Forget pairing",
#else
            L"Forget host",
#endif
            0,ForgetHost);
        if constexpr (!Overlay) {
        const auto menu=CreateMenu(), controls=CreatePopupMenu();
        AppendMenuW(controls,MF_STRING,ShowControls,L"Test or remap buttons\tF1");
        AppendMenuW(controls,MF_STRING,NextController,L"Use next detected controller");
        if (!HostProfile) {
            AppendMenuW(controls,MF_STRING,ResetBindings,L"Reset button mappings");
            AppendMenuW(controls,MF_STRING,SwapFaceButtons,L"Swap A and B");
        }
        AppendMenuW(controls,MF_SEPARATOR,0,nullptr);
        AppendMenuW(controls,MF_STRING|MF_CHECKED,ToggleMotion,L"Enable controller motion");
        AppendMenuW(controls,MF_STRING|MF_CHECKED,ToggleRumble,L"Enable game rumble");
        AppendMenuW(controls,MF_STRING,PulseRumble,L"Test rumble");
        AppendMenuW(controls,MF_STRING,RumbleStrength,L"Rumble strength...");
        AppendMenuW(controls,MF_SEPARATOR,0,nullptr);
        AppendMenuW(controls,MF_STRING,CheckDevices,L"Check microphone and camera availability");
        if constexpr (HostProfile) {
            AppendMenuW(controls,MF_STRING,ToggleHome,L"Show on-screen HOME button");
            AppendMenuW(controls,MF_STRING,ToggleMic,L"Send default microphone to emulator");
            AppendMenuW(controls,MF_STRING,FitWindow,L"Fit window to this display");
        }
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(controls),L"&Controls");
        SetMenu(view.window,menu);
        }
        RECT initial{};
        if (GetWindowRect(view.window,&initial)) {
            if constexpr (Overlay) FillDisplay(view.window,initial);
            else FitToWorkArea(view.window,initial);
        }
        Layout(view);
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if(symbol_check){GamePadPairingSelfTest(view,argv[2]);DestroyWindow(view.window);return 0;}
        if(blue_check){BlueMenuSelfTest(view,argv[2]);DestroyWindow(view.window);return 0;}
        if(gamepad_ui_check){
            if(!view.output.Start(L"SIMULATE",directory))throw std::runtime_error("Simulated worker launch failed");
            SetPropW(view.window,L"DoubleShotPhysicalOutput",reinterpret_cast<HANDLE>(1));
            SetWindowPos(view.window,nullptr,0,0,854,480,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            view.setup=false;view.panel=false;view.linked=true;view.azahar=false;
            std::array<std::uint8_t,128> raw{};for(unsigned i=0;i<4;++i)Put16(raw.data()+6+2*i,2050);
            Put16(raw.data()+19,8000);
            const auto feed=[&]{if(!view.output.TestInput(raw))throw std::runtime_error("Physical input fixture failed");UpdateControls(view);};
            feed();if(!view.pad_state.connected||view.pad_state.axes[0])throw std::runtime_error("Neutral GamePad state failed");
            raw[3]=0;raw[2]=0x80;feed();Input input;
            auto report=input.Poll(view,false,0,0);if(report[2]!=0x80)throw std::runtime_error("GamePad A did not reach emulator report");
            PointerAt(view,{427,240},true);
            const auto expected_touch=ctl::TouchAt(427,240,854,480,false);
            if(!expected_touch||!view.touch||view.x!=expected_touch->x||view.y!=expected_touch->y)
                throw std::runtime_error("GamePad touch incorrectly followed the PC window dimensions");
            EndTouch(view,true);
            raw[2]=0;raw[80]=0x20;feed();if(view.overlay_open||view.home_until)throw std::runtime_error("TV incorrectly triggered Double Shot or native HOME");
            const auto hold_home=[&]{
                raw[80]=0;raw[3]=2;view.output.Gestures().Reset();
                view.output.Gestures().Poll(true,doubleshot::device::Now()-doubleshot::device::MenuGesture::HoldUs);
                feed();raw[3]=0;feed();
            };
            hold_home();if(!view.overlay_open||view.home_until)throw std::runtime_error("Long HOME did not exclusively open Double Shot");
            report=input.Poll(view,false,0,0);if(report[2]||report[3])throw std::runtime_error("Menu leaked game buttons");
            hold_home();if(view.overlay_open)throw std::runtime_error("Second long HOME did not close menu");
            view.panel=true;hold_home();
            if(view.panel||!view.overlay_open)throw std::runtime_error("Long HOME could not exit the GamePad controls page");
            hold_home();
            view.overlay_open=true;
            raw[80]=0;raw[3]=2;feed();if(view.home_until)throw std::runtime_error("HOME forwarded before release");
            raw[3]=0;feed();if(view.home_until<=a::Now())throw std::runtime_error("Short HOME release not forwarded");
            if(view.overlay_open)throw std::runtime_error("Short HOME remained trapped behind Double Shot menu");
            report=input.Poll(view,false,0,0);if(!(gamepad::link_buttons::Read(report.data())&gamepad::link_buttons::Bit(gamepad::link_buttons::DigitalHome)))
                throw std::runtime_error("Native HOME extension missing");
            ShowRumbleStrength(view);if(!view.physical_rumble_page||view.rumble_popup)throw std::runtime_error("Rumble menu was not rendered for GamePad");
            view.mic_enabled=true;view.camera_enabled=true;
            SendMessageW(view.window,WM_COMMAND,ToggleMic,0);SendMessageW(view.window,WM_COMMAND,ToggleCamera,0);
            if(view.mic_enabled||view.camera_enabled)throw std::runtime_error("Unsupported GamePad capture fell through to PC devices");
            if(!view.output.TestInput(raw,doubleshot::device::Now()-200000))throw std::runtime_error("Stale fixture failed");
            UpdateControls(view);if(view.pad_state.connected)throw std::runtime_error("Stale GamePad input was retained");
            PhysicalSetupSelfTest(view,directory);
            view.azahar=true;view.linked=true;raw[2]=0x80;Put16(raw.data()+6,3000);feed();
            report=input.Poll(view,false,0,0);
            if(report[2]||report[3]||(unsigned(report[6])|(unsigned(report[7])<<8))!=2048)
                throw std::runtime_error("Physical setup buttons/stick leaked through the 3DS setup exception");
            view.azahar=false;view.linked=false;
            for(unsigned i=0;i<10;++i){PublishDeviceView(view);Sleep(20);}
            view.output.Stop();DestroyWindow(view.window);
            std::cout<<"PASS physical-backend UI fixtures: raw A/sticks, HOME/TV policy, on-pad keyboard/three-host drafts/Connect/Disconnect/confirmed Forget, held-contact suppression, rumble, stale neutralization and no PC capture substitution. Simulated input only.\n";
            return 0;
        }
#endif
#ifdef DOUBLE_SHOT_AZAHAR
        if (direct_check) {
            const auto system=a::Env("DOUBLE_SHOT_UI_HOST_SYSTEM");
            if (system!="CemuX" && system!="AzaharX" && system!="melonDSX") throw std::runtime_error("Select an explicit private test host");
            if(system=="CemuX" && a::Env("DOUBLE_SHOT_CEMU_SETUP_CHECK")=="1") {
                if(!CemuMappingSelfTest(view))throw std::runtime_error("CemuX remapping setup check failed");
                view.setup=true;view.linked=false;view.active=false;view.touch=false;Layout(view);
            }
            LivePairingFormTest(view,{system=="melonDSX"?2u:system=="AzaharX"?1u:0u,{a::Env("CEMUX_ALLY_BIND"),a::Env("CEMUX_ALLY_CODE")}},argv[2],true);
            DestroyWindow(view.window);
            return 0;
        }
        if (import_check) {
            const auto invite=ReadPairingInvite(argv[2]);
            if (!invite) throw std::runtime_error("Invalid diagnostic pairing file");
            LivePairingFormTest(view,*invite,argv[3],false,argv[2]);
            DestroyWindow(view.window);
            return 0;
        }
        if (pairing_check) {
            PairingUiSelfTest(view,argv[2]);
            DestroyWindow(view.window);
            return 0;
        }
#endif
        if (ui_check) {
            ShowRumbleStrength(view);
            if (!view.rumble_popup || !GetDlgItem(view.rumble_popup,1))
                throw std::runtime_error("Rumble slider did not open");
            SendMessageW(GetDlgItem(view.rumble_popup,1),TBM_SETPOS,TRUE,85);
            SendMessageW(view.rumble_popup,WM_HSCROLL,0,0);
            if (view.rumble_strength!=85) throw std::runtime_error("Rumble slider did not change strength");
            SendMessageW(view.rumble_popup,WM_CLOSE,0,0);
            if (view.rumble_popup) throw std::runtime_error("Rumble slider did not close");
            view.rumble_strength=50;
            if constexpr (Overlay) {
                if (!OverlaySelfTest(view)) throw std::runtime_error("Fullscreen overlay UI check failed");
#ifdef DOUBLE_SHOT_AZAHAR
                if (!AzaharMappingSelfTest(view)) throw std::runtime_error("AzaharX Ally mapping check failed");
                std::cout<<"AzaharX Controls capture, saved layout, and mapped report passed; CemuX unchanged.\n";
                if (!CemuMappingSelfTest(view)) throw std::runtime_error("CemuX Controls capture/swap/touch check failed");
                std::cout<<"CemuX Controls capture, A/B/X/Y swaps, saved layout and touch report passed.\n";
#endif
                DestroyWindow(view.window);
                std::cout<<"Fullscreen UI check passed: edge pixels, transparent menu, HOME, microphone, controller and connection controls.\n";
                return 0;
            }
            wchar_t label[32]{};
#ifdef CEMUX_ALLY_SDL2
            SDL_VirtualJoystickDesc pad{};
            pad.version=SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
            pad.type=SDL_JOYSTICK_TYPE_GAMECONTROLLER;
            pad.naxes=SDL_CONTROLLER_AXIS_MAX; pad.nbuttons=SDL_CONTROLLER_BUTTON_MAX;
            pad.name="Built-in controller test";
            const auto builtin_index=SDL_JoystickAttachVirtualEx(&pad);
            pad.type=SDL_JOYSTICK_TYPE_UNKNOWN; pad.nbuttons=24; pad.nhats=1;
            pad.name="Handheld Companion raw controller test";
            const auto companion_index=SDL_JoystickAttachVirtualEx(&pad);
            const auto builtin=ctl::Device::ChoiceID(builtin_index);
            const auto companion=ctl::Device::ChoiceID(companion_index,true);
#else
            SDL_VirtualJoystickDesc pad{};
            SDL_INIT_INTERFACE(&pad);
            pad.type=SDL_JOYSTICK_TYPE_GAMEPAD;
            pad.naxes=SDL_GAMEPAD_AXIS_COUNT; pad.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
            pad.name="Built-in controller test";
            const auto builtin=SDL_AttachVirtualJoystick(&pad);
            pad.name="Handheld Companion controller test";
            const auto companion=SDL_AttachVirtualJoystick(&pad);
#endif
            if (!builtin || !companion || !view.device || !view.device->Select(builtin))
                throw std::runtime_error("Controller fixtures not available");
            SendMessageW(view.controls_button,BM_CLICK,0,0);
            GetWindowTextW(view.controls_button,label,32);
            if (!view.panel || std::wstring_view(label)!=L"Done") throw std::runtime_error("Controls did not open");
            const auto row=std::find_if(view.choices.begin(),view.choices.end(),[&](const auto& item){return item.id==companion;});
            if (row==view.choices.end()) throw std::runtime_error("Controller picker did not list the second device");
            SendMessageW(view.controller_choice,CB_SETCURSEL,static_cast<WPARAM>(row-view.choices.begin()),0);
            SendMessageW(view.window,WM_COMMAND,MAKEWPARAM(ControllerChoice,CBN_SELCHANGE),
                reinterpret_cast<LPARAM>(view.controller_choice));
#ifdef CEMUX_ALLY_SDL2
            auto* joystick=SDL_JoystickOpen(companion_index);
            if (view.device->ID()!=companion || !joystick || SDL_JoystickSetVirtualButton(joystick,7,1)!=0)
#else
            auto* joystick=SDL_OpenJoystick(companion);
            if (view.device->ID()!=companion || !joystick || !SDL_SetJoystickVirtualAxis(joystick,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,22000))
#endif
                throw std::runtime_error("Controller picker did not select the second device");
            UpdateControls(view);
            RECT bounds{}; GetClientRect(view.window,&bounds);
            const auto bind=ControlRow(bounds,0);
            PointerAt(view,{bind.left+5,bind.top+5},true);
#ifdef CEMUX_ALLY_SDL2
            if (SDL_JoystickSetVirtualButton(joystick,19,1)!=0)
#else
            if (!SDL_SetJoystickVirtualButton(joystick,SDL_GAMEPAD_BUTTON_EAST,true))
#endif
                throw std::runtime_error("Could not send the remap fixture");
            UpdateControls(view);
#ifdef CEMUX_ALLY_SDL2
            if (view.selected>=0 || view.raw_bindings[0]!=19 || !view.pad_state.raw)
                throw std::runtime_error("Remap did not capture a new raw button while another was held");
            SendMessageW(view.swap_buttons,BM_CLICK,0,0);
            if (view.raw_bindings[0]!=ctl::RawDefault[1] || view.raw_bindings[1]!=19)
                throw std::runtime_error("A/B swap did not update the active mapping");
            if (SDL_JoystickSetVirtualHat(joystick,0,SDL_HAT_LEFT)!=0)
                throw std::runtime_error("Could not send raw D-pad");
            UpdateControls(view);
            if (!(ctl::Map(view.pad_state.buttons,view.raw_bindings)&0x0800))
                throw std::runtime_error("Raw D-pad did not reach the Wii U mapping");
            SDL_JoystickClose(joystick);
            SDL_JoystickDetachVirtual(companion_index);
            SDL_JoystickDetachVirtual(builtin_index);
#else
            if (view.selected>=0 || view.bindings[0]!=1)
                throw std::runtime_error("Remap did not capture a new button with a trigger held");
            SDL_CloseJoystick(joystick);
            SDL_DetachVirtualJoystick(companion);
            SDL_DetachVirtualJoystick(builtin);
#endif
            SendMessageW(view.controls_button,BM_CLICK,0,0);
            if (view.panel) throw std::runtime_error("Done did not close Controls");
            SendMessageW(view.setup_button,BM_CLICK,0,0);
#ifdef DOUBLE_SHOT_AZAHAR
            view.saved_hosts[0]={"127.0.0.1","F34EB1C928D7459810ADB57EE6DCA112"};
            view.saved_hosts[1]={"192.168.1.10","8E6xySjf0TkQ21fuYcqhEg"};
            SendMessageW(view.host_tabs[1],BM_CLICK,0,0);
            if (view.host_tab!=1 || Field(view.address_field)!="192.168.1.10" || !IsWindowEnabled(view.connect_button))
                throw std::runtime_error("AzaharX tab did not load its saved pairing");
            SendMessageW(view.host_tabs[2],BM_CLICK,0,0);
            if (view.host_tab!=2 || !IsWindowEnabled(view.connect_button))
                throw std::runtime_error("melonDSX tab did not enable its native host connection");
            SendMessageW(view.host_tabs[0],BM_CLICK,0,0);
            if (view.host_tab!=0 || Field(view.address_field)!="127.0.0.1")
                throw std::runtime_error("CemuX pairing was not preserved when switching tabs");
            const auto scratch=std::filesystem::temp_directory_path()/
                (L"double-shot-pairing-check-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(a::Now()));
            if (!std::filesystem::create_directory(scratch))
                throw std::runtime_error("Could not create isolated pairing test directory");
            view.pairing=scratch/L"GamePad-Link-pairing.bin";
            view.setup=false;
            SendMessageW(view.window,PairingNeedsAttention,view.connection.load(),0);
            if (!view.setup || view.host_tab!=0 || Field(view.address_field)!="127.0.0.1")
                throw std::runtime_error("Pairing rejection did not restore the selected connection form");
            view.SavePairing(false);
            view.SavePairing(true);
            View restarted;
            restarted.pairing=view.pairing;
            restarted.LoadPairing();
            const auto azahar=view.saved_hosts[1];
            if (restarted.saved_hosts!=view.saved_hosts || restarted.ip!=azahar.ip || restarted.code!=azahar.code)
                throw std::runtime_error("Pairings or the last-connected host did not survive restart");
            SetWindowTextW(view.address_field,L"192.168.1.12");
            SendMessageW(view.window,Paired,view.connection.load(),1);
            if (view.host_tab!=0 || Field(view.address_field)!="192.168.1.12")
                throw std::runtime_error("AzaharX reconnect overwrote a CemuX draft");
            SendMessageW(view.forget_button,BM_CLICK,0,0);
            View forgotten;
            forgotten.pairing=view.pairing;
            forgotten.LoadPairing();
            if (!forgotten.saved_hosts[0].ip.empty() || forgotten.saved_hosts[1]!=azahar ||
                forgotten.ip!=azahar.ip || forgotten.code!=azahar.code)
                throw std::runtime_error("Forgetting CemuX altered the saved AzaharX pairing");
            for (const auto& path:{view.pairing,view.PairingFor(false),view.PairingFor(true)})
                std::filesystem::remove(path);
            std::filesystem::remove(scratch);
#endif
            SetWindowTextW(view.address_field,L"127.0.0.1");
            SetWindowTextW(view.code_field,L"F34EB1C928D7459810ADB57EE6DCA112");
            SendMessageW(view.connect_button,BM_CLICK,0,0);
            if (view.setup || view.connection!=1 || view.ip!="127.0.0.1")
                throw std::runtime_error("Connection form did not accept the host");
            const auto dest=Destination(view.window);
            PointerAt(view,{dest.left,dest.top},true);
            if (view.y!=3841 || !view.touch) throw std::runtime_error("Top touch failed");
            EndTouch(view,false);
            PointerAt(view,{dest.right-1,dest.bottom-1},true);
            if (view.y>425 || !view.touch) throw std::runtime_error("Bottom touch failed");
            DestroyWindow(view.window);
            std::cout<<"Hidden UI check passed: controller picker, remapping with trigger held, Done, Connect and touch.\n";
            return 0;
        }
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
        SetTimer(view.window,1,8,nullptr);
#else
        SetTimer(view.window,1,12,nullptr);
#endif
#ifdef DOUBLE_SHOT_GAMEPAD_C5
        if((lifetime_check||native_usb_fixture)&&!view.output.Start(L"SIMULATE",doubleshot::device::ExecutableDirectory()))throw std::runtime_error("Private fixture worker did not start");
        if(gamepad_auto||auto_check||lifetime_check||(argc==1&&view.blue_mode)){
            SetWindowPos(view.window,nullptr,0,0,854,480,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            OpenBlueMenu(view,gamepad_auto&&std::wstring_view(argv[1])==L"--gamepad-folders"?1:gamepad_auto&&std::wstring_view(argv[1])==L"--gamepad-setup"?2:0);
            if(gamepad_auto&&std::wstring_view(argv[1])==L"--gamepad-setup")ShowGamePadPairing(view);
            view.blue_latched=gamepad_auto&&std::wstring_view(argv[1])!=L"--gamepad-auto";
            if(gamepad_auto&&std::wstring_view(argv[1])==L"--gamepad-auto")view.blue_lifetime.Own();
            MaintainBlueMenu(view);
            if(gamepad_auto&&std::wstring_view(argv[1])!=L"--gamepad-auto")OpenBlueMenu(view,std::wstring_view(argv[1])==L"--gamepad-folders"?1:2);
            if(auto_check)SetTimer(view.window,2,250,nullptr);
        }
        if(gamepad_start){
            if(!view.output.Start(argv[2],doubleshot::device::ExecutableDirectory()))throw std::runtime_error("Could not start private GamePad backend");
            view.mic_enabled=false;view.camera_enabled=false;
            SetPropW(view.window,L"DoubleShotPhysicalOutput",reinterpret_cast<HANDLE>(1));
            SetWindowPos(view.window,nullptr,0,0,854,480,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        }
#endif
        if (!view.ip.empty()&&!view.blue_mode) StartLink(view,true);
        else if(!view.blue_mode)view.Status(L"Enter the code from the PC host once to pair.");
        const bool foldersOnly=gamepad_auto&&std::wstring_view(argv[1])==L"--gamepad-folders";
        ShowWindow(view.window,(view.blue_mode||auto_check||foldersOnly)?SW_HIDE:SW_SHOW);
        if(foldersOnly)PostMessageW(view.window,doubleshot::menu::WakeMessage,2,0);
        std::jthread sensors([&](std::stop_token token){
            std::stop_callback callback(token,[&]{view.stop=true;});
            ReadMotion(view);
        });
        std::thread worker([&]{
            unsigned last=0;
            while (!view.stop) {
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                if(!view.output.LinkReady()){std::this_thread::sleep_for(std::chrono::milliseconds(20));continue;}
#endif
                unsigned next=0;
                std::string ip,code;
                {
                    std::lock_guard lock(view.mutex);
                    next=view.connection;
                    bool retry_device=false;
#ifdef DOUBLE_SHOT_GAMEPAD_C5
                    retry_device=view.output.Enabled();
#endif
                    if (next!=last || retry_device) { ip=view.ip; code=view.code; last=next; }
                }
                if (ip.empty()) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
                try { Receive(view,ip,a::ParseKey(code),directory/L"GamePad-Link-last-run.txt",0,next,code); }
                catch (const std::exception& e) {
                    const std::string message=e.what();
                    view.linked=false; view.rumble_until=0;
                    view.Status(std::wstring(message.begin(),message.end()));
                }
            }
        });
        MSG msg{};
        while (GetMessageW(&msg,nullptr,0,0)>0) {
            if (view.rumble_popup) {
                if (msg.message==WM_KEYDOWN && msg.wParam==VK_ESCAPE) {
                    SendMessageW(view.rumble_popup,WM_CLOSE,0,0); continue;
                }
                if (IsDialogMessageW(view.rumble_popup,&msg)) continue;
            }
            if (msg.message==WM_KEYDOWN && msg.wParam==VK_RETURN && view.setup) { StartLink(view); continue; }
            if (msg.message==WM_KEYDOWN && msg.wParam==VK_F1) { SendMessageW(view.window,WM_COMMAND,ShowControls,0); continue; }
            if constexpr (Overlay) if (msg.message==WM_KEYDOWN && msg.wParam==VK_ESCAPE) {
                SendMessageW(view.window,WM_KEYDOWN,VK_ESCAPE,msg.lParam); continue;
            }
            if (!IsDialogMessageW(view.window,&msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        view.stop=true; worker.join();
        return 0;
    } catch (const std::exception& e) {
        if (argc==1) MessageBoxA(nullptr,e.what(),DialogTitle,MB_OK|MB_ICONERROR);
        else std::cerr<<e.what()<<'\n';
        return 1;
    }
}
