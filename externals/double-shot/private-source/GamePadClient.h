// SPDX-License-Identifier: MIT
#pragma once
#include "DeviceIpc.h"
#include "CountryWire.h"
#include "MenuGesture.h"
#include "ReconnectPolicy.h"
#include "C5Recovery.h"
#include "AdapterSelection.h"
#include "IrProbeWire.h"
#include "IrTransport.h"
#include <filesystem>
#include <atomic>
#include <vector>
#include <mutex>
#include <setupapi.h>
#include <devguid.h>

namespace doubleshot::device {
struct NativePort {std::wstring name,identity;};
inline std::vector<NativePort> NativePorts(){
    std::vector<NativePort> ports;
    const auto devices=SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS,nullptr,nullptr,DIGCF_PRESENT);
    if(devices==INVALID_HANDLE_VALUE)return ports;
    for(unsigned i=0;;++i){
        SP_DEVINFO_DATA info{sizeof(info)};if(!SetupDiEnumDeviceInfo(devices,i,&info))break;
        wchar_t id[1024]{},name[512]{},instance[1024]{};
        if(!SetupDiGetDeviceRegistryPropertyW(devices,&info,SPDRP_HARDWAREID,nullptr,reinterpret_cast<BYTE*>(id),sizeof(id),nullptr))continue;
        if(std::wstring_view(id).find(L"VID_303A&PID_1001")==std::wstring_view::npos)continue;
        if(!SetupDiGetDeviceRegistryPropertyW(devices,&info,SPDRP_FRIENDLYNAME,nullptr,reinterpret_cast<BYTE*>(name),sizeof(name),nullptr)||
            !SetupDiGetDeviceInstanceIdW(devices,&info,instance,DWORD(std::size(instance)),nullptr))continue;
        std::wstring label(name);const auto begin=label.rfind(L"(COM"),end=label.rfind(L')');
        if(begin!=std::wstring::npos&&end>begin+4)ports.push_back({label.substr(begin+1,end-begin-1),instance});
    }
    SetupDiDestroyDeviceInfoList(devices);return ports;
}
struct Sample {
    std::array<std::uint8_t,128> raw{};
    std::uint64_t stamp{};
    State state{};
    unsigned code=0xffffffffu,capabilities{};
    unsigned country{},countryConfigured{},countryRequest{},countryResult{},countryError{},countryRestarting{};
    std::uint64_t countryStamp{};
    std::string status;
};
class Client {
public:
    ~Client(){Stop();}
    bool Enabled() const {return enabled_;}
    bool Simulated() const {return simulated_;}
    std::wstring AdapterIdentity(){std::lock_guard guard(lock_);return reconnect_.Identity();}
    bool LinkReady() {
        if(!enabled_||simulated_)return true;
        const auto sample=Read();return sample.state==State::Streaming||sample.state==State::Ready;
    }
    bool Start(const std::wstring& port,const std::filesystem::path& directory) {
        Stop();std::lock_guard guard(lock_);
        simulated_=port==L"SIMULATE";directory_=directory;
        if(!simulated_){
            const auto ports=NativePorts();const auto found=std::ranges::find(ports,port,&NativePort::name);
            if(found==ports.end())return false;
            reconnect_.Arm(found->identity,Now());
        }
        if(!Spawn(port)){reconnect_.Cancel();return false;}
        enabled_=true;return true;
    }
    void Maintain(){
        if(!enabled_||simulated_)return;
        std::unique_lock guard(lock_,std::try_to_lock);if(!guard.owns_lock())return;
        const auto now=Now();if(now<nextCheck_)return;nextCheck_=now+250'000;
        if(process_&&WaitForSingleObject(process_,0)!=WAIT_OBJECT_0){
            ipc_.With([&](Shared& s){
                if(s.state==State::Ready||s.state==State::Streaming)reconnect_.Healthy(now);
                // The C5 keeps answering even when the GamePad is powered off.
                // This budget therefore depends on adapter health, not video.
                recovery_.Observe((s.capabilities&AdapterIdentified)&&s.state!=State::Lost&&s.state!=State::Fault,now);
            },0);
            return;
        }
        if(process_){
            DWORD result{};GetExitCodeProcess(process_,&result);
            if(result==C5ResetAttemptedExit||result==C5ResetFailedExit)recovery_.Attempted(now);
            else recovery_.Observe(false,now);
            CloseHandle(std::exchange(process_,nullptr));ipc_.Close();gestures_.Reset();touching_=false;reconnect_.Retry(now);
        }
        if(!reconnect_.Due(now))return;
        const auto ports=NativePorts();
        if(const auto selected=SelectNativeAdapter(ports,reconnect_.Identity())){
            const auto& port=ports[*selected];
            if(!reconnect_.Matches(port.identity)){reconnect_.Arm(port.identity,now);recovery_.Clear();}
            if(!Spawn(port.name))reconnect_.Retry(now);
            return;
        }
        reconnect_.Retry(now);
    }
private:
    bool Spawn(const std::wstring& port){
        ipc_.Close();tagRead_=cameraRead_=irRead_=0;
        const auto name=L"Local\\DoubleShotDevice-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
        if(!ipc_.Open(name,true))return false;
        const auto exe=directory_/L"GamePadBridge.exe",encoder=directory_/L"encoder.exe";
        if(!std::filesystem::is_regular_file(exe)||!std::filesystem::is_regular_file(encoder)){ipc_.Close();return false;}
        auto args=L"\""+exe.wstring()+L"\" \""+name+L"\" \""+port+L"\" \""+encoder.wstring()+L"\" 0";
        if(!simulated_&&recovery_.Allowed(Now()))args+=L" --allow-c5-reset";
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        const auto log=CreateFileW((directory_/L"GamePad-bridge.log").c_str(),GENERIC_WRITE,FILE_SHARE_READ,&sa,simulated_?CREATE_ALWAYS:OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(!simulated_&&log!=INVALID_HANDLE_VALUE)SetFilePointer(log,0,nullptr,FILE_END);
        const auto nul=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        STARTUPINFOW si{sizeof(si)};si.dwFlags=STARTF_USESHOWWINDOW|STARTF_USESTDHANDLES;si.wShowWindow=SW_HIDE;
        si.hStdInput=nul;si.hStdOutput=log;si.hStdError=log;
        PROCESS_INFORMATION pi{};
        const bool started=log!=INVALID_HANDLE_VALUE&&nul!=INVALID_HANDLE_VALUE&&CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,directory_.c_str(),&si,&pi);
        if(log!=INVALID_HANDLE_VALUE)CloseHandle(log);if(nul!=INVALID_HANDLE_VALUE)CloseHandle(nul);
        if(!started){ipc_.Close();return false;}
        process_=pi.hProcess;CloseHandle(pi.hThread);return true;
    }
public:
    void Stop() {
        enabled_=false;std::lock_guard guard(lock_);
        ipc_.With([](Shared& s){s.stop=1;s.rumble=0;s.irLease=0;},50);
        if(process_){if(WaitForSingleObject(process_,4500)==WAIT_TIMEOUT)TerminateProcess(process_,2);CloseHandle(std::exchange(process_,nullptr));}
        ipc_.Close();gestures_.Reset();touching_=false;reconnect_.Cancel();recovery_.Clear();nextCheck_=0;
    }
    Sample Read() {
        Sample out;std::lock_guard guard(lock_);
        const bool available=ipc_.With([&](Shared& s){
            out.raw=s.input;out.stamp=s.inputStamp;out.state=s.state;out.code=s.pairingCode;out.capabilities=s.capabilities;
            out.status=std::string(s.status.data(),strnlen_s(s.status.data(),s.status.size()));
            out.country=s.countryCode;out.countryConfigured=s.countryConfigured;out.countryRequest=s.countryRequest;
            out.countryResult=s.countryResult;out.countryError=s.countryError;out.countryRestarting=s.countryRestarting;out.countryStamp=s.countryStamp;
            if(s.workerHeartbeat&&Now()-s.workerHeartbeat>4'000'000){out.stamp=0;out.state=State::Lost;out.status="Bridge worker timed out";}
        },1);
        if(!available&&enabled_&&!process_){out.state=State::Lost;out.status="Waiting for the same ESP32-C5 adapter to reconnect";}
        if(process_&&WaitForSingleObject(process_,0)==WAIT_OBJECT_0){out.stamp=0;out.state=State::Fault;out.status="Bridge worker exited";}
        if(out.stamp&&Now()-out.stamp>100000)out.stamp=0;
        return out;
    }
    void Publish(std::span<const std::uint32_t> pixels) {
        if(!enabled_||pixels.size()!=Pixels)return;std::lock_guard guard(lock_);
        ipc_.With([&](Shared& s){
            if(s.frameSequence!=s.frameConsumed)++s.frameReplaced;
            std::copy(pixels.begin(),pixels.end(),s.pixels.begin());s.frameWidth=Width;s.frameHeight=Height;
            s.frameFormat=0;
            s.frameStamp=Now();++s.frameSequence;
        },1);
    }
    bool PublishI420(std::span<const std::uint8_t> frame,std::uint64_t stamp){
        if(!enabled_||frame.size()!=I420Bytes)return false;std::lock_guard guard(lock_);
        return ipc_.With([&](Shared& s){
            if(s.frameSequence!=s.frameConsumed)++s.frameReplaced;
            std::memcpy(s.pixels.data(),frame.data(),frame.size());s.frameWidth=Width;s.frameHeight=Height;s.frameFormat=1;
            s.frameStamp=stamp;++s.frameSequence;
        },1);
    }
    void Audio(std::span<const std::uint8_t> pcm) {
        if(!enabled_)return;std::lock_guard guard(lock_);
        ipc_.With([&](Shared& s){PushAudio(s,pcm,Now());},1);
    }
    void AudioStop(){if(!enabled_)return;std::lock_guard guard(lock_);ipc_.With([](Shared& s){StopAudio(s);},10);}
    void Rumble(bool on,unsigned strength) {
        std::lock_guard guard(lock_);ipc_.With([&](Shared& s){s.rumble=on;s.rumbleStrength=std::min(strength,100u);},1);
    }
    void Capture(unsigned mask){std::lock_guard guard(lock_);ipc_.With([&](Shared& s){s.captureMask=mask&3;},1);}
    unsigned BeginPhysicalScan(){std::lock_guard guard(lock_);unsigned id=0;ipc_.With([&](Shared& s){
        if((s.capabilities&PhysicalNfc)&&s.nfcRequest==s.nfcResult&&s.nfcCancelRequest==s.nfcCancelled){
            if(!++s.nfcRequest)++s.nfcRequest;s.nfcError=0;id=s.nfcRequest;}
    },10);return id;}
    bool ScanPhysical(){return BeginPhysicalScan()!=0;}
    unsigned BeginPhysicalWrite(const std::array<std::uint8_t,532>& before,const std::array<std::uint8_t,532>& after){
        std::lock_guard guard(lock_);unsigned id{};ipc_.With([&](Shared& s){
            if(!(s.capabilities&PhysicalNfcWrite)||s.nfcWriteRequest!=s.nfcWriteResult||s.nfcRequest!=s.nfcResult)return;
            s.nfcWriteBefore=before;s.nfcWriteAfter=after;s.nfcWriteError=s.nfcWritePages=0;
            if(!++s.nfcWriteRequest)++s.nfcWriteRequest;id=s.nfcWriteRequest;
        },10);return id;
    }
    bool TakePhysicalWrite(unsigned id,unsigned& error,unsigned& pages){
        std::lock_guard guard(lock_);bool ready=false;ipc_.With([&](Shared& s){if(s.nfcWriteResult==id){error=s.nfcWriteError;pages=s.nfcWritePages;ready=true;}},1);return ready;
    }
    void CancelPhysicalWrite(){std::lock_guard guard(lock_);ipc_.With([](Shared& s){++s.nfcWriteCancel;},10);}
    bool CancelPhysicalScan(){std::lock_guard guard(lock_);return ipc_.With([](Shared& s){++s.nfcCancelRequest;},10);}
    bool SetCountry(unsigned code){
        if(ds_country_index(code)<0)return false;
        std::lock_guard guard(lock_);bool ok=false;
        ipc_.With([&](Shared& s){if(!(s.capabilities&CountryConfig)||s.countryRequest!=s.countryResult)return;
            s.newCountryCode=code;s.countryError=0;if(!++s.countryRequest)++s.countryRequest;ok=true;},10);return ok;
    }
    bool PairNew(unsigned code){
        std::lock_guard guard(lock_);bool ok=false;
        ipc_.With([&](Shared& s){if(s.pairRequest!=s.pairHandled)return;
            s.newPairCode=code&255;++s.pairRequest;ok=true;},10);return ok;
    }
    bool TakeTag(std::array<std::uint8_t,540>& tag,unsigned& error,unsigned* request=nullptr,unsigned* bytes=nullptr){std::lock_guard guard(lock_);bool ok=false;ipc_.With([&](Shared& s){
        if(s.nfcResult&&s.nfcResult!=tagRead_){tagRead_=s.nfcResult;if(request)*request=s.nfcResult;error=s.nfcError;tag=s.physicalTag;if(bytes)*bytes=s.nfcBytes;ok=true;}
    },1);return ok;}
    unsigned BeginNativeIr(std::span<const std::uint8_t> command){
        if(!ir_transport::Request(command.data(),unsigned(command.size())))return 0;
        std::lock_guard guard(lock_);unsigned id=0;ipc_.With([&](Shared& s){
            if(!(s.capabilities&NativeIr)||s.irRequest!=s.irResult)return;
            s.irBytes=unsigned(command.size());std::copy(command.begin(),command.end(),s.irCommand.begin());s.irError=s.irReplyBytes=0;
            if(!++s.irRequest)++s.irRequest;id=s.irRequest;
        },10);return id;
    }
    bool TakeNativeIr(unsigned id,unsigned& error,std::vector<std::uint8_t>& reply){
        std::lock_guard guard(lock_);bool done=false;ipc_.With([&](Shared& s){
            if(!id||s.irResult!=id)return;error=s.irError;
            if(s.irReplyBytes>s.irReply.size()){error=0xff02;reply.clear();}else reply.assign(s.irReply.begin(),s.irReply.begin()+s.irReplyBytes);
            done=true;
        },1);return done;
    }
    void NativeIrLease(bool value){std::lock_guard guard(lock_);ipc_.With([&](Shared& s){s.irLease=value;},1);}
    std::vector<std::array<std::uint8_t,640>> TakeMic(){
        std::lock_guard guard(lock_);std::vector<std::array<std::uint8_t,640>> result;
        ipc_.With([&](Shared& s){while(s.micRead!=s.micWrite){const auto& slot=s.microphone[s.micRead++%6];
            if(slot.bytes!=640||Now()-slot.stamp>60000)continue;
            result.emplace_back();std::copy_n(slot.data.begin(),640,result.back().begin());
        }},1);return result;
    }
    bool TakeCamera(std::vector<std::uint8_t>& bytes){
        std::lock_guard guard(lock_);bool have=false;const auto now=Now();
        ipc_.With([&](Shared& s){
            if(s.cameraSequence==cameraRead_)return;cameraRead_=s.cameraSequence;
            if(!s.cameraBytes||s.cameraBytes>s.cameraCoded.size()||!s.cameraChunks||s.cameraChunks>s.cameraEnds.size()||
               s.cameraStamp>now||now-s.cameraStamp>300000)return;
            unsigned previous=0;for(unsigned i=0;i<s.cameraChunks;++i){if(s.cameraEnds[i]<=previous||s.cameraEnds[i]>s.cameraBytes)return;previous=s.cameraEnds[i];}
            if(previous!=s.cameraBytes)return;
            bytes.assign(s.cameraCoded.begin(),s.cameraCoded.begin()+s.cameraBytes);have=true;
        },1);return have;
    }
    bool ProbeIr(){
        std::lock_guard guard(lock_);bool accepted=false;
        ipc_.With([&](Shared& s){if(!(s.capabilities&IrReadOnlyProbe)||(s.reserved&ir_probe::RequestBit))return;
            auto next=((s.reserved>>16)+1)&0x7fff;if(!next)next=1;s.reserved=ir_probe::RequestBit|(next<<16);accepted=true;
        },10);return accepted;
    }
    bool TakeIrResult(unsigned& result){
        std::lock_guard guard(lock_);bool have=false;ipc_.With([&](Shared& s){
            const auto id=(s.reserved>>16)&0x7fff;if(!(s.reserved&ir_probe::RequestBit)&&id&&id!=irRead_){irRead_=id;result=s.reserved&0xffff;have=true;}
        },1);return have;
    }
    bool TestCamera(std::span<const std::uint8_t> bytes){
        if(!enabled_||!simulated_||bytes.empty()||bytes.size()>65536)return false;
        std::lock_guard guard(lock_);return ipc_.With([&](Shared& s){
            s.capabilities|=CameraEncoded;s.cameraBytes=unsigned(bytes.size());s.cameraChunks=1;s.cameraEnds[0]=s.cameraBytes;
            s.cameraStamp=Now();++s.cameraSequence;std::copy(bytes.begin(),bytes.end(),s.cameraCoded.begin());
        },20);
    }
    MenuGesture& Gestures(){return gestures_;}
    bool& Touching(){return touching_;}
    bool TestInput(std::span<const std::uint8_t> raw,std::uint64_t stamp=0) {
        if(!enabled_||!simulated_||raw.size()!=128)return false;
        std::lock_guard guard(lock_);return ipc_.With([&](Shared& s){std::copy(raw.begin(),raw.end(),s.input.begin());s.inputStamp=stamp?stamp:Now();},50);
    }
    bool TestRegion(bool configured){
        if(!enabled_||!simulated_)return false;
        std::lock_guard guard(lock_);return ipc_.With([&](Shared& s){s.capabilities|=CountryConfig;s.countryStamp=Now();s.countryCode=ds_country_pack("US");s.countryConfigured=configured;},50);
    }
private:
    std::atomic_bool enabled_{},simulated_{};bool touching_{};std::mutex lock_;Ipc ipc_;HANDLE process_{};MenuGesture gestures_;
    std::filesystem::path directory_;ReconnectPolicy reconnect_;C5Recovery recovery_;std::uint64_t nextCheck_{};unsigned tagRead_{},cameraRead_{},irRead_{};
};
inline std::filesystem::path ExecutableDirectory(){
    std::wstring path(32768,L'\0');const auto n=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));path.resize(n);return std::filesystem::path(path).parent_path();
}
inline std::wstring ChoosePort(HWND owner,bool irProbe=false) {
    const auto menu=CreatePopupMenu();AppendMenuW(menu,MF_STRING,1,L"Windows handheld only / disconnect GamePad");
    const auto ports=NativePorts();
    if(irProbe)AppendMenuW(menu,MF_STRING,3,L"IR read-only connection probe (no figure import/writes)");
    for(unsigned i=0;i<ports.size();++i)AppendMenuW(menu,MF_STRING,10+i,ports[i].name.c_str());
    if(ports.empty())AppendMenuW(menu,MF_STRING|MF_GRAYED,2,L"No serial ports detected - connect the C5 native USB port");
    POINT at{};GetCursorPos(&at);const auto choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,at.x,at.y,0,owner,nullptr);DestroyMenu(menu);
    if(choice==1)return L"OFF";
    if(choice==3)return L"IR-PROBE";
    if(choice>=10&&choice<10+ports.size())return ports[choice-10].name;return {};
}
}
