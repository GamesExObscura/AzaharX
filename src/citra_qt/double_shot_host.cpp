// SPDX-License-Identifier: GPL-2.0-only
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>
#include <iphlpapi.h>
#include <wincrypt.h>
#include <ws2tcpip.h>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QTimer>
#include <QTemporaryDir>
#include "AllyLan.h"
#include "PrivateGamePadHost.h"
#include "GamePadDeviceChoiceQt.h"
#include "AllyControls.h"
#include "LinkInputState.h"
#include "LinkAmiibo.h"
#include "LinkNfcWrite.h"
#include "LinkMic.h"
#include "LinkNfcDemand.h"
#include "common/double_shot.h"
#include "common/double_shot_layout.h"
#include "common/file_util.h"
#include "common/logging/log.h"
#include "core/core.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/service/ir/ir_infinity_base.h"
#include "core/hle/service/ir/ir_portal.h"
#include "core/hle/service/nfc/nfc.h"
#include "core/hle/service/sm/sm.h"
#include "citra_qt/camera/double_shot_camera.h"
#include "input_common/double_shot_input.h"
#include "citra_qt/double_shot_host.h"
#include "citra_qt/configuration/config.h"

namespace DoubleShot {
namespace {
namespace wire = gamepad::ally;
namespace nfc = gamepad::link_amiibo;

// A normal Windows install can share the emulator user directory with other
// copies. Scope the new connection records to this installation. Keep the
// existing user directory for read-only program folders and portable profiles.
QString ConnectionPrefix() {
    const auto location = QCoreApplication::applicationDirPath().toCaseFolded().toUtf8();
    const auto id = QCryptographicHash::hash(location, QCryptographicHash::Sha256).toHex().left(32);
    return QString::fromStdString(FileUtil::GetUserPath(FileUtil::UserPath::ConfigDir)) +
           QStringLiteral("azaharx-connection-") + QString::fromLatin1(id);
}

QString PairingPath() {
    return ConnectionPrefix() + QStringLiteral(".key");
}

QString DeviceChoicePath() {
    return ConnectionPrefix() + QStringLiteral(".txt");
}

bool SelectedGamePad(const QString& path) {
    QFile choice(path);
    return choice.open(QIODevice::ReadOnly) && choice.size() <= 32 &&
           choice.readAll().trimmed() == "gamepad";
}

void SaveDeviceChoice(const QString& path, bool gamepad, bool disabled = false) {
    QSaveFile file(path);
    const QByteArray mode = disabled ? "off\n" : gamepad ? "gamepad\n" : "handheld\n";
    if (!file.open(QIODevice::WriteOnly) || file.write(mode) != mode.size() || !file.commit())
        throw std::runtime_error("Could not save the Double Shot device for this AzaharX profile");
}

bool AutoGamePad() {
    return SelectedGamePad(DeviceChoicePath()) && doubleshot::desktop::Enabled(1);
}

// GamePad Edition can connect locally before the C5 is attached. Its receiver
// only sends reports with the physical output flag while the bridge is enabled
// and the link is ready. Handheld PC clients still use the original handshake.
bool ReceiverOutputReady(bool physical_session, std::span<const std::uint8_t> report) {
    constexpr std::uint8_t physical_output = 0x08;
    return !physical_session || (gamepad::link_state::Present(report) &&
                        (report[gamepad::link_state::Offset + 3] & physical_output));
}

wire::Key LoadOrCreateKey() {
    const auto path=PairingPath();
    QFile saved(path);
    wire::Key key{};
    if (saved.exists()) {
        if (!saved.open(QIODevice::ReadOnly) || saved.size()<=0 || saved.size()>4096)
            throw std::runtime_error("Could not read the saved AzaharX connection code");
        auto encrypted=saved.readAll();
        DATA_BLOB input{static_cast<DWORD>(encrypted.size()),reinterpret_cast<BYTE*>(encrypted.data())},plain{};
        if (!CryptUnprotectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain))
            throw std::runtime_error("The saved connection code cannot be opened by this Windows account");
        const bool valid=plain.cbData==key.size();
        if (valid) std::copy_n(plain.pbData,key.size(),key.begin());
        SecureZeroMemory(plain.pbData,plain.cbData); LocalFree(plain.pbData);
        if (!valid) throw std::runtime_error("The saved AzaharX connection code is invalid");
        return key;
    }
    if (BCryptGenRandom(nullptr,key.data(),static_cast<ULONG>(key.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)
        throw std::runtime_error("Could not generate a connection code");
    DATA_BLOB input{static_cast<DWORD>(key.size()),key.data()},encrypted{};
    if (!CryptProtectData(&input,L"Double Shot for AzaharX",nullptr,nullptr,nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN,&encrypted))
        throw std::runtime_error("Could not protect the AzaharX connection code");
    QSaveFile output(path);
    const bool ok=output.open(QIODevice::WriteOnly) &&
        output.write(reinterpret_cast<const char*>(encrypted.pbData),encrypted.cbData)==encrypted.cbData &&
        output.commit();
    LocalFree(encrypted.pbData);
    if (!ok) throw std::runtime_error("Could not save the AzaharX connection code");
    return key;
}

QStringList LanAddresses() {
    ULONG size=16384;
    std::vector<std::uint8_t> buffer(size);
    constexpr ULONG flags=GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_MULTICAST|
                          GAA_FLAG_SKIP_DNS_SERVER|GAA_FLAG_INCLUDE_GATEWAYS;
    auto* adapters=reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    auto status=GetAdaptersAddresses(AF_INET,flags,nullptr,adapters,&size);
    if (status==ERROR_BUFFER_OVERFLOW) {
        buffer.resize(size);
        adapters=reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        status=GetAdaptersAddresses(AF_INET,flags,nullptr,adapters,&size);
    }
    QStringList routed, direct;
    if (status!=NO_ERROR) return routed;
    for (auto* nic=adapters;nic;nic=nic->Next) {
        if (nic->OperStatus!=IfOperStatusUp || nic->IfType==IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto* address=nic->FirstUnicastAddress;address;address=address->Next) {
            const auto* socket=address->Address.lpSockaddr;
            if (!socket || socket->sa_family!=AF_INET) continue;
            const auto ip=reinterpret_cast<const sockaddr_in*>(socket)->sin_addr.S_un.S_addr;
            const auto host=ntohl(ip);
            if ((host>>24)!=10 && (host>>20)!=0xac1 && (host>>16)!=0xc0a8) continue;
            const auto display=QStringLiteral("%1.%2.%3.%4").arg(host>>24).arg((host>>16)&255)
                                    .arg((host>>8)&255).arg(host&255);
            (nic->FirstGatewayAddress?routed:direct).append(display);
        }
    }
    routed.append(direct);
    routed.removeDuplicates();
    return routed;
}

class Sender {
public:
    void ResetPhase() { phase=0; }
    Sender() { CreateCompressor(COMPRESS_ALGORITHM_XPRESS, nullptr, &compressor); }
    ~Sender() { if (compressor) CloseCompressor(compressor); }
    bool Picture(wire::Host& host) {
        std::shared_ptr<DoubleShot::Picture> frame;
        { std::lock_guard lock(FrameMutex); frame=std::move(CurrentFrame); }
        if (!frame) return false;
        wire::Bytes packet(wire::BottomBytes+1);
        SIZE_T size=0;
        if (compressor && Compress(compressor,frame->data(),wire::BottomBytes,packet.data()+1,wire::BottomBytes,&size) && size<wire::BottomBytes) {
            packet[0]=1;
            packet.resize(size+1);
        } else {
            std::memcpy(packet.data()+1,frame->data(),wire::BottomBytes);
        }
        return host.Publish(wire::Type::BottomScreen,packet);
    }
    void Sound(wire::Host& host) {
        std::array<std::uint8_t,wire::PcmBytes+1> packet{};
        constexpr unsigned count=wire::PcmBytes/4, sourceRate=32728, outputRate=48000;
        {
            std::lock_guard lock(AudioMutex);
            if (Audio.size()<count*sourceRate/outputRate+2) return;
            for (unsigned i=0;i<count;++i) {
                for (unsigned ch=0;ch<2;++ch) {
                    const auto first=std::int64_t(Audio[0][ch]), second=std::int64_t(Audio[1][ch]);
                    const auto sample=static_cast<std::uint16_t>((first*(outputRate-phase)+second*phase)/outputRate);
                    packet[1+4*i+2*ch]=static_cast<std::uint8_t>(sample);
                    packet[2+4*i+2*ch]=static_cast<std::uint8_t>(sample>>8);
                }
                phase+=sourceRate;
                if (phase>=outputRate) { phase-=outputRate; Audio.pop_front(); }
            }
        }
        host.Publish(wire::Type::Audio,packet);
    }
private:
    COMPRESSOR_HANDLE compressor{};
    unsigned phase{};
};

// Keep the local profile by name. Profile indices change when users add,
// remove or reorder profiles. Never write a remote mapping over a local one.
bool RemoteProfile(const Settings::InputProfile& profile) {
    const auto remote=[](const std::string& binding) {
        return binding.find("engine:double_shot") != std::string::npos;
    };
    return profile.name == AllyProfileName || profile.name == "Double Shot" ||
           std::ranges::all_of(profile.buttons, remote) ||
           (remote(profile.motion_device) && remote(profile.touch_device));
}

std::string LastLocalName() {
    QFile file(DeviceChoicePath() + QStringLiteral(".local-profile"));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4096) return {};
    return file.readAll().toStdString();
}

void RememberLocal(const std::string& name) {
    QSaveFile file(DeviceChoicePath() + QStringLiteral(".local-profile"));
    if (file.open(QIODevice::WriteOnly) &&
        file.write(name.data(), static_cast<qint64>(name.size())) == static_cast<qint64>(name.size()))
        file.commit();
}

bool LoadLocalProfile(const std::string& name) {
    auto& values=Settings::values;
    if (!RemoteProfile(values.current_input_profile)) return false;
    auto& profiles=values.input_profiles;
    auto local=std::ranges::find_if(profiles,[&](const auto& p){
        return p.name==name && !RemoteProfile(p);
    });
    if (local==profiles.end()) local=std::ranges::find_if_not(profiles, RemoteProfile);
    if (local==profiles.end()) {
        // A profile imported from a remote-only installation needs real
        // keyboard, mouse and touch bindings. Keep the remote profile intact.
        auto fresh=values.current_input_profile;
        fresh.name="Local controls";
        for (std::size_t i=0;i<fresh.buttons.size();++i)
            fresh.buttons[i]=InputCommon::GenerateKeyboardParam(QtConfig::default_buttons[i]);
        for (std::size_t i=0;i<fresh.analogs.size();++i) {
            const auto& keys=QtConfig::default_analogs[i];
            fresh.analogs[i]=InputCommon::GenerateAnalogParamFromKeys(
                keys[0],keys[1],keys[2],keys[3],keys[4],0.5f);
        }
        fresh.motion_device="engine:motion_emu,update_period:100,sensitivity:0.01,tilt_clamp:90.0";
        fresh.touch_device="engine:emu_window";
        fresh.controller_touch_device.clear();
        fresh.use_touchpad=false;
        fresh.use_touch_from_button=false;
        fresh.touch_from_button_map_index=0;
        profiles.push_back(std::move(fresh));
        local=std::prev(profiles.end());
    }
    Settings::LoadProfile(static_cast<int>(local-profiles.begin()));
    return true;
}

bool LoadGamePadProfile() {
    const auto& profiles=Settings::values.input_profiles;
    if (RemoteProfile(Settings::values.current_input_profile)) return false;
    const auto pad=std::ranges::find(profiles,AllyProfileName,&Settings::InputProfile::name);
    if (pad==profiles.end()) return false;
    Settings::LoadProfile(static_cast<int>(pad-profiles.begin()));
    return true;
}

bool RestoreBothScreens() {
    if (Settings::values.layout_option.GetValue()!=Settings::LayoutOption::SingleScreen)
        return false;
    Settings::values.layout_option=Settings::LayoutOption::Default;
    return true;
}

class Controller final : public QObject {
public:
    Controller(QWidget& owner_,Core::System& system_,std::function<void(bool)> changed)
        : QObject(&owner_),owner(owner_),system(system_),presentation_changed(std::move(changed)) {}
    ~Controller() override { Stop(false); }
    void Stop(bool notify = true) {
        gamepad::link_nfc::HostDemand.Stop();
        worker.request_stop();
        if (worker.joinable()) worker.join();
        running=false;
        if (gamepad_session) doubleshot::desktop::UnregisterApplication(1);
        gamepad_session = false;
        smoke_camera.reset();
        Reset();
        if (notify) UpdatePresentation();
        LOG_INFO(Frontend, "Double Shot: PC presentation remote_top_only={} restored_bottom={}",
                 PcRemoteFrames.load(), PcRestoredFrames.load());
    }
    void TurnOff() {
        SaveDeviceChoice(DeviceChoicePath(),false,true);
        Stop(false);
        pc_bottom_remote=false;
        temporary_pad_profile=false;
        const bool profile_changed=LoadLocalProfile(local_name);
        const bool layout_changed=RestoreBothScreens();
        if (system.IsPoweredOn() && (profile_changed || layout_changed)) system.ApplySettings();
        presentation_changed(true);
        for (auto* details:owner.findChildren<QMessageBox*>(QStringLiteral("DoubleShotConnectionDetails")))
            details->close();
    }
    bool UsingGamePad() const { return running && gamepad_session; }
    void Start(const QByteArray& loopback_code = {}, bool use_gamepad = false,
               bool show_connection = true) {
        if (running) return;
        const bool loopback_test = !loopback_code.isEmpty();
        if (!loopback_test && !RemoteProfile(Settings::values.current_input_profile)) {
            local_name=Settings::values.current_input_profile.name;
            RememberLocal(local_name);
        }
        auto ip=QStringLiteral("127.0.0.1");
        gamepad_session = !loopback_test && use_gamepad;
        if (gamepad_session) ip = QString::fromLatin1(doubleshot::desktop::Addresses[1]);
        if (!loopback_test && !gamepad_session) {
            const auto addresses=LanAddresses();
            if (const auto manual=qEnvironmentVariable("DOUBLE_SHOT_BIND").trimmed();!manual.isEmpty()) {
                ip=manual;
            } else if (addresses.empty()) {
                LOG_WARNING(Frontend,"Double Shot: no active private IPv4 address detected");
                QMessageBox::warning(&owner,tr("Double Shot"),tr("No private LAN address was found. Connect the PC and handheld to the same network, then choose File > Double Shot > Set up/Pair GamePad."));
                return;
            } else {
                ip=addresses.front();
            }
        }
        try {
            const auto key=loopback_test?wire::ParseKey(loopback_code.toStdString()):LoadOrCreateKey();
            const QByteArray key_bytes(reinterpret_cast<const char*>(key.data()),static_cast<qsizetype>(key.size()));
            const auto direct_code=QString::fromLatin1(key_bytes.toHex().toUpper());
            if (wire::ParseKey(direct_code.toStdString())!=key)
                throw std::runtime_error("Displayed connection code does not match the host key");
            constexpr auto writable=nfc::Mask(nfc::Family::Amiibo)|nfc::Mask(nfc::Family::Skylanders)|
                nfc::Mask(nfc::Family::Infinity);
            auto host=std::make_unique<wire::Host>(ip.toStdString(),key,writable);
            LOG_INFO(Frontend,"Double Shot: listening on {}:{} ({})",ip.toStdString(),wire::Port,loopback_test?"loopback test":"LAN");
            if (loopback_test && !qEnvironmentVariableIsSet("DOUBLE_SHOT_CAMERA_NATIVE_GUEST")) {
                smoke_camera = Camera::CreateCamera("blank",{},Service::CAM::Flip::NoFlip);
                smoke_camera->SetFormat(Service::CAM::OutputFormat::RGB565);
                smoke_camera->StartCapture();
            }
            running=true;
            worker=std::jthread([this, physical=gamepad_session, host=std::move(host)](std::stop_token stop) {
                try {
                    const std::uint8_t mode=wire::AzaharHostMode;
                    Sender sender;
                    bool paired=false;
                    bool sent_picture=false;
                    bool stream_state_supported=false;
                    std::optional<bool> announced_stream_state;
                    unsigned reported_denials=0;
                    while (!stop.stop_requested()) {
                        host->Poll(true);
                        if (host->Denied()!=reported_denials) {
                            reported_denials=host->Denied();
                            if (reported_denials==1 || reported_denials%20==0)
                                LOG_WARNING(Frontend,"Double Shot: connection code rejected ({} total)",reported_denials);
                        }
                        if (host->Ready()) {
                            if (!paired) {
                                if (!host->Publish(wire::Type::HostMode,{&mode,1})) { host->Drop(); continue; }
                                paired=true;
                                Connected=ReceiverOutputReady(physical, {});
                                sent_picture=false;
                                stream_state_supported=false;
                                announced_stream_state.reset();
                                LOG_INFO(Frontend,"Double Shot: receiver paired");
                            }
                            auto input=host->TakeInput();
                            if (!input.empty()) {
                                stream_state_supported |= gamepad::link_state::StreamState(input);
                                const bool available = ReceiverOutputReady(physical, input);
                                if (!available && Connected) {
                                    Reset();
                                    gamepad::link_mic::HostBuffer.Clear();
                                    sender.ResetPhase();
                                    sent_picture=false;
                                } else if (available) {
                                    Connected=true;
                                    PutInput(input);
                                }
                            }
                            const bool active=MediaActive.load();
                            if (stream_state_supported && announced_stream_state!=active) {
                                const std::uint8_t state=active?1:0;
                                if (!host->Publish(wire::Type::StreamState,{&state,1})) {
                                    host->Drop(); continue;
                                }
                                announced_stream_state=active;
                                sender.ResetPhase();
                                gamepad::link_mic::HostBuffer.Clear();
                                LOG_INFO(Frontend,"Double Shot: media {}",active?"active":"idle; connection preserved");
                            }
                            if (active && Connected) sender.Sound(*host);
                            if (active && Connected && sender.Picture(*host) && !sent_picture) {
                                sent_picture=true;
                                LOG_INFO(Frontend,"Double Shot: first 3DS bottom-screen frame queued");
                            }
                        } else if (paired) {
                            paired=false;
                            Reset(); gamepad::link_mic::HostBuffer.Clear();
                            LOG_INFO(Frontend,"Double Shot: receiver disconnected");
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    }
                } catch (const std::exception& error) {
                    LOG_ERROR(Frontend,"Double Shot: host worker stopped: {}",error.what());
                }
                LOG_INFO(Frontend,"Double Shot: host stopped");
                gamepad::link_mic::HostBuffer.Clear(); Reset(); running=false;
            });
            if (!loopback_test) {
                address=ip;
                code=direct_code;
                LOG_INFO(Frontend,"Double Shot: direct hexadecimal code round-trip verified; saved host key unchanged");
                if (gamepad_session) {
                    doubleshot::desktop::RegisterApplication(1);doubleshot::desktop::Publish(1,direct_code.toStdString());
                    if(!doubleshot::desktop::OpenReceiver(show_connection))throw std::runtime_error("Private Double Shot folder is missing beside the emulator folders");
                }else if (show_connection) ShowConnection();
            }
        } catch (const std::exception& error) {
            Stop();
            LOG_ERROR(Frontend,"Double Shot: could not start on {}: {}",ip.toStdString(),error.what());
            if (loopback_test) {
                qWarning("Double Shot loopback: %s", error.what());
            } else if (!use_gamepad || show_connection) {
                QMessageBox::warning(&owner,tr("Double Shot"),QString::fromUtf8(error.what()));
            }
        }
    }
    void ShowConnection() {
        if (!running || code.isEmpty()) return;
        if (UsingGamePad()) { doubleshot::desktop::OpenReceiver(true); return; }
        auto* details=new QMessageBox(QMessageBox::Information,tr("Double Shot for AzaharX"),
            tr("Host IP: %1\nCode: %2")
                .arg(address,code),QMessageBox::Ok,&owner);
        details->setObjectName(QStringLiteral("DoubleShotConnectionDetails"));
        if (qEnvironmentVariableIsSet("DOUBLE_SHOT_STARTUP_UI_CHECK"))
            details->setAttribute(Qt::WA_DontShowOnScreen);
        details->setAttribute(Qt::WA_DeleteOnClose);
        details->setTextInteractionFlags(Qt::TextSelectableByMouse|Qt::TextSelectableByKeyboard);
        details->show();
    }
    void Poll() {
        UpdatePresentation();
        if(!UsingGamePad()||!system.IsPoweredOn())gamepad::link_nfc::HostDemand.Stop();
        else {
            std::unique_lock lock(system.Kernel().GetHLELock(),std::try_to_lock);
            // An unavailable lock is not evidence that a scan stopped.
            if(lock){auto service=system.ServiceManager().GetService<Service::NFC::Module::Interface>("nfc:u");
                if(service&&service->IsSearchingForAmiibos())gamepad::link_nfc::HostDemand.Start();
                else gamepad::link_nfc::HostDemand.Stop();}
        }
        if (smoke_camera && remote_camera::FramesReceived) {
            const auto image = smoke_camera->ReceiveFrame();
            if (std::ranges::any_of(image, [](u16 pixel) { return pixel != 0; })) {
                qInfo("Double Shot loopback: camera frame reached the 3DS camera source");
                smoke_camera.reset();
            }
        }
        if (auto request=nfc::HostInbox.Take()) {
            auto result=nfc::Result::NotReady;
            if (system.IsPoweredOn()) {
                std::unique_lock lock(system.Kernel().GetHLELock(), std::try_to_lock);
                if (lock) result=Place(*request);
            }
            if (request->family==nfc::Family::Amiibo) {
                const char* outcome=result==nfc::Result::Scanned?"accepted by 3DS NFC":
                    result==nfc::Result::NotReady?"3DS not on an amiibo scan screen":"rejected by 3DS NFC";
                LOG_INFO(Frontend,"Double Shot: amiibo scan {}",outcome);
            }
            nfc::HostInbox.Finish(request->ticket,result);
        }
    }
    std::atomic_bool running{};
private:
    void UpdatePresentation() {
        const bool connected = Connected;
        if (connected == pc_bottom_remote) return;
        pc_bottom_remote = connected;
        bool profile_changed=false;
        if (connected && UsingGamePad() && !RemoteProfile(Settings::values.current_input_profile)) {
            local_name=Settings::values.current_input_profile.name;
            RememberLocal(local_name);
            temporary_pad_profile=profile_changed=LoadGamePadProfile();
        } else if (!connected && temporary_pad_profile) {
            temporary_pad_profile=false;
            profile_changed=LoadLocalProfile(local_name);
        }
        if (profile_changed && system.IsPoweredOn()) system.ApplySettings();
        presentation_changed(false);
        LOG_INFO(Frontend, "Double Shot: PC bottom screen {}",
                 connected ? "handed to receiver" : "restored to saved layout");
    }
    nfc::Result Place(nfc::Inbox::Request& r) {
        using enum nfc::Result;
        std::function<bool(std::span<const u8>)> writer;
        if(r.family==nfc::Family::Amiibo){
            if(r.physical_generation){
                if(const auto token=gamepad::link_nfc_write::HostMailbox.Mount(r.physical_generation,r.tag))
                    writer=[token](std::span<const u8> bytes){return gamepad::link_nfc_write::Save(token,bytes);};
            }else gamepad::link_nfc_write::HostMailbox.Unmount();
        }
        if (r.id) {
            if (!nfc::HostInbox.Arm(r)) return NotReady;
            writer=[ticket=r.ticket,family=r.family,slot=r.slot](std::span<const u8> bytes) {
                const bool queued=nfc::HostInbox.Commit(ticket,family,slot,bytes);
                LOG_DEBUG(Frontend,"Double Shot: figure write family={} slot={} queued={}",
                          static_cast<unsigned>(family),slot,queued);
                return queued;
            };
        }
        if (r.family==nfc::Family::Amiibo) {
            if(r.physical_generation&&!gamepad::link_nfc::HostDemand.Matches(r.physical_generation))return NotReady;
            auto service=system.ServiceManager().GetService<Service::NFC::Module::Interface>("nfc:u");
            if (!service || !service->IsSearchingForAmiibos()) return NotReady;
            if (std::ranges::all_of(r.tag,[](auto b){return b==0;})) return Invalid;
            return service->LoadAmiiboData(r.tag,std::move(writer))?Scanned:Invalid;
        }
        if (r.family==nfc::Family::Skylanders) {
            auto& portal=Service::IR::g_skyportal;
            if (!portal.IsActivated()) return NotReady;
            if (!r.tag.empty() && std::ranges::all_of(r.tag,[](auto b){return b==0;})) return Invalid;
            if (!portal.PlaceRemoteSkylander(static_cast<u8>(r.slot),r.tag,std::move(writer))) return Busy;
            return r.tag.empty()?Removed:Scanned;
        }
        if (r.family==nfc::Family::Infinity) {
            auto& base=Service::IR::g_infinity_base;
            if (!base.IsActivated()) return NotReady;
            if (r.slot!=0 && r.slot!=3) return Invalid;
            const u8 pad=r.slot==0?1:2;
            if (!r.tag.empty() && std::ranges::all_of(r.tag,[](auto b){return b==0;})) return Invalid;
            if (base.HasFigure(pad) && !base.RemoveFigure(pad, true)) return Busy;
            if (r.tag.empty()) return Removed;
            base.SetFigure(pad,r.tag,{},std::move(writer));
            return Scanned;
        }
        return Invalid;
    }
    QWidget& owner;
    Core::System& system;
    std::function<void(bool)> presentation_changed;
    bool gamepad_session{};
    bool pc_bottom_remote{};
    bool temporary_pad_profile{};
    std::string local_name=LastLocalName();
    std::jthread worker;
    std::unique_ptr<Camera::CameraInterface> smoke_camera;
    QString address, code;
};
}

void InstallHost(QMenu& file,QMenu& tools,QWidget& owner,Core::System& system,
                 std::function<void(bool)> presentation_changed) {
    InstallProfile();
    // If the previous process closed with a temporary GamePad profile,
    // restore the keyboard/controller while waiting for the next real link.
    QFile saved(DeviceChoicePath());
    if (saved.open(QIODevice::ReadOnly) && saved.size()<=32) {
        const auto name=saved.readAll().trimmed();
        if (name=="off" || name=="gamepad") LoadLocalProfile(LastLocalName());
    } else if (RemoteProfile(Settings::values.current_input_profile)) {
        // An imported remote-only profile must not take local input on first launch.
        LoadLocalProfile({});
    }
    InstallCameraRouting();
    auto* menu=file.addMenu(QObject::tr("Double Shot"));
    menu->setObjectName(QStringLiteral("DoubleShotMenu"));
    auto* control=new Controller(owner,system,std::move(presentation_changed));
    const auto pair_gamepad=[control]{
        try{
            if (!control->UsingGamePad()) {
                control->Stop();
                doubleshot::desktop::SetMode(1,true);
                control->Start({},true,true);
                if (!control->UsingGamePad()) return;
            }else if(!doubleshot::desktop::OpenReceiver(true)){
                throw std::runtime_error("DoubleShot GamePad Edition was not found. Place its release folder beside the emulator folder, or run its firmware installer once.");
            }
            SaveDeviceChoice(DeviceChoicePath(), true);
        }catch(const std::exception& e){QMessageBox::warning(nullptr,QObject::tr("Double Shot"),QString::fromUtf8(e.what()));}
    };
    auto* setup=menu->addAction(QObject::tr("Set up/Pair GamePad..."));
    setup->setObjectName(QStringLiteral("DoubleShotSetup"));
    QObject::connect(setup,&QAction::triggered,control,[control,pair_gamepad]{
        const int mode=doubleshot::desktop::ChooseDevice(QApplication::activeWindow(), AutoGamePad());
        if(mode<0)return;
        try{
            const bool gamepad=mode==1;
            if(gamepad){pair_gamepad();return;}
            if (mode == 2) {
                control->TurnOff();
                return;
            }
            control->Stop();
            doubleshot::desktop::SetMode(1,false);
            SaveDeviceChoice(DeviceChoicePath(),false);
            control->Start({},false,true);
        }catch(const std::exception& e){QMessageBox::warning(nullptr,QObject::tr("Double Shot"),QString::fromUtf8(e.what()));}
    });
    auto* timer=new QTimer(control);
    if(const auto diagnostic=qEnvironmentVariable("DOUBLE_SHOT_PRIVATE_UI_REPORT");!diagnostic.isEmpty()){
        auto* capture=new QTimer(control);
        QObject::connect(capture,&QTimer::timeout,control,[diagnostic]{
            QString text;
            for(auto* widget:QApplication::topLevelWidgets()){
                if(auto* message=qobject_cast<QMessageBox*>(widget))
                    text+=message->windowTitle()+QStringLiteral("\n")+message->text()+QStringLiteral("\n")+message->informativeText()+QStringLiteral("\n");
            }
            QFile file(diagnostic);if(file.open(QIODevice::WriteOnly))file.write(text.toUtf8());
        });capture->start(500);
    }
    QObject::connect(timer,&QTimer::timeout,control,[control]{control->Poll();});
    timer->start(30);
    QObject::connect(QCoreApplication::instance(),&QCoreApplication::aboutToQuit,control,[control]{
        if (control->UsingGamePad()) control->Stop(false);
    });
    if (const auto probe = qgetenv("DOUBLE_SHOT_LOOPBACK_CODE"); !probe.isEmpty()) {
        for (std::size_t i = 0; i < Settings::values.input_profiles.size(); ++i) {
            if (Settings::values.input_profiles[i].name == AllyProfileName) {
                Settings::LoadProfile(static_cast<int>(i));
                break;
            }
        }
        QTimer::singleShot(0, control, [control, probe] { control->Start(probe); });
    } else if (const bool gamepad = AutoGamePad();
               gamepad || qEnvironmentVariableIntValue("DOUBLE_SHOT_AUTO_HOST")==1) {
        QTimer::singleShot(0,control,[control,gamepad]{control->Start({},gamepad,false);});
        const auto check=qEnvironmentVariable("DOUBLE_SHOT_STARTUP_UI_CHECK");
        if (!check.isEmpty() && qEnvironmentVariableIntValue("DOUBLE_SHOT_TEST_EXIT_MS")>=2000) {
            owner.setAttribute(Qt::WA_DontShowOnScreen);
            QTimer::singleShot(1000,control,[control,&owner,check]{
                const auto name=QStringLiteral("DoubleShotConnectionDetails");
                const bool silent=owner.findChildren<QMessageBox*>(name).isEmpty();
                control->ShowConnection();
                const auto dialogs=owner.findChildren<QMessageBox*>(name);
                const bool passed=control->running && silent && dialogs.size()==1 &&
                                  dialogs.front()->isVisible();
                for (auto* dialog:dialogs) dialog->accept();
                QSaveFile report(check);
                if (report.open(QIODevice::WriteOnly)) {
                    report.write(passed?"PASS automatic startup silent; manual details visible\n":
                                        "FAIL automatic/manual connection details\n");
                    report.commit();
                }
            });
        }
    }
}
}
