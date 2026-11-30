// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "AllyControls.h"
#include "AllyRumble.h"
#ifdef CEMUX_ALLY_DS4
#include "AllyDs4Usb.h"
#endif
#include <stdexcept>
#include <utility>
#include <vector>

namespace gamepad::ally::controls {
struct DeviceState {
    std::uint32_t buttons{};
    std::array<int,4> axes{};
    Motion motion;
    bool sensors{}, sensor_sample{}, rumble{}, connected{}, raw{}, direct{}, xinput{};
    unsigned reports{}, read_error{}, write_error{};
};
class Device {
public:
    struct Choice {
        SDL_JoystickID id;
        std::string name;
        bool operator==(const Choice&) const = default;
    };
    explicit Device(bool windows_path):windows_path_(windows_path) {
        SDL_SetMainReady();
        const auto hint=[](const char* name,const char* value) {
            SDL_SetHintWithPriority(name,value,SDL_HINT_OVERRIDE);
        };
        hint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
        hint(SDL_HINT_JOYSTICK_HIDAPI_PS4,windows_path?"0":"1");
#ifdef CEMUX_ALLY_HOST_PROFILE
        hint(SDL_HINT_JOYSTICK_HIDAPI_XBOX,"1");
#else
        hint(SDL_HINT_JOYSTICK_HIDAPI_XBOX,windows_path?"0":"1");
#endif
        hint(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE,windows_path?"0":"1");
        hint(SDL_HINT_JOYSTICK_RAWINPUT,"0");
        hint(SDL_HINT_JOYSTICK_WGI,"0");
        hint(SDL_HINT_XINPUT_ENABLED,"1");
        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_THREAD,"1",SDL_HINT_DEFAULT);
        if (SDL_Init(SDL_INIT_GAMECONTROLLER)<0) throw std::runtime_error(SDL_GetError());
        SDL_JoystickEventState(SDL_ENABLE);
    }
    ~Device() { Close(); SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER); }
    Device(const Device&)=delete;
    Device& operator=(const Device&)=delete;
    bool WindowsPath() const { return windows_path_; }
    const std::string& Name() const { return name_; }
    SDL_JoystickID ID() const { return id_; }
    void SetPreferredPath(std::string path) { preferred_=std::move(path); }
    std::string SelectedPath() const { return Path(id_); }
    static SDL_JoystickID ChoiceID(int index,bool raw=false) {
        const auto instance=SDL_JoystickGetDeviceInstanceID(index);
        return instance>=0?(instance+1)|(raw?RawFlag:0):0;
    }
    std::vector<Choice> Choices() const {
        std::vector<Choice> choices;
#ifdef CEMUX_ALLY_XINPUT
        for (DWORD slot=0;slot<XUSER_MAX_COUNT;++slot) {
            XINPUT_STATE state{};
            if (XInputGetState(slot,&state)==ERROR_SUCCESS)
                choices.push_back({XInputId+static_cast<SDL_JoystickID>(slot),"XInput controller "+std::to_string(slot+1)});
        }
#endif
#ifdef CEMUX_ALLY_DS4
        for (const auto& c:direct_choices_) choices.push_back({c.id,"DualShock 4 (Direct HID)"});
#endif
        for (int i=0,n=SDL_NumJoysticks();i<n;++i) {
            const auto* name=SDL_JoystickNameForIndex(i);
            const std::string display=name?name:"Unknown controller";
            const bool mapped=SDL_IsGameController(i)==SDL_TRUE;
            if (mapped) choices.push_back({ChoiceID(i),display});
            if (!mapped || windows_path_) choices.push_back({ChoiceID(i,true),display+" [raw buttons]"});
        }
        return choices;
    }
    bool Select(SDL_JoystickID id,bool explicit_choice=true) {
        if (Connected() && id_==id) { manual_=manual_ || explicit_choice; return true; }
#ifdef CEMUX_ALLY_XINPUT
        if (IsXInput(id)) {
            const auto slot=static_cast<DWORD>(id-XInputId);
            XINPUT_STATE state{};
            if (XInputGetState(slot,&state)!=ERROR_SUCCESS) return false;
            Close();
            xinput_=slot; id_=id; manual_=explicit_choice;
            name_="XInput controller "+std::to_string(slot+1);
            return true;
        }
#endif
#ifdef CEMUX_ALLY_DS4
        if (const auto* choice=Direct(id)) {
            auto next=std::make_unique<ds4::UsbDevice>(choice->candidate);
            if (!next->Open()) { direct_error_=next->ReadError(); return false; }
            Close();
            direct_=std::move(next); id_=id; manual_=explicit_choice; opened_=0; direct_error_=0;
            name_="DualShock 4 (Direct HID)";
            return true;
        }
#endif
        const int index=Index(id);
        if (index<0) return false;
        const bool raw=IsRaw(id);
        auto* pad=raw?nullptr:SDL_GameControllerOpen(index);
        if (!raw && !pad) return false;
        auto* joystick=pad?SDL_GameControllerGetJoystick(pad):SDL_JoystickOpen(index);
        if (!joystick) { if (pad) SDL_GameControllerClose(pad); return false; }
        Close();
        pad_=pad; joystick_=joystick; id_=id; manual_=explicit_choice;
        if (const auto* name=SDL_JoystickName(joystick_)) name_=name;
        if (raw) name_+=" [raw buttons]";
        sensors_=pad_ && SDL_GameControllerHasSensor(pad_,SDL_SENSOR_ACCEL) &&
            SDL_GameControllerHasSensor(pad_,SDL_SENSOR_GYRO) &&
            SDL_GameControllerSetSensorEnabled(pad_,SDL_SENSOR_ACCEL,SDL_TRUE)==0 &&
            SDL_GameControllerSetSensorEnabled(pad_,SDL_SENSOR_GYRO,SDL_TRUE)==0;
        return true;
    }
    void SelectNext() {
        const auto choices=Choices();
        const auto current=std::find_if(choices.begin(),choices.end(),[&](const auto& c){return c.id==id_;});
        const auto next=current==choices.end()?0u:static_cast<std::size_t>(current-choices.begin())+1;
        for (std::size_t i=0;i<choices.size();++i)
            if (Select(choices[(next+i)%choices.size()].id)) break;
    }
    DeviceState Poll(std::uint64_t now) {
        SDL_JoystickUpdate();
#ifdef CEMUX_ALLY_XINPUT
        XINPUT_STATE native{};
        const auto before=xinput_;
        if (before<XUSER_MAX_COUNT && XInputGetState(before,&native)!=ERROR_SUCCESS) Close();
#endif
#ifdef CEMUX_ALLY_DS4
        if (now>=hid_scan_) { RefreshDirect(); hid_scan_=now+500000; }
        if (direct_ && direct_->ReadError() && !Direct(id_)) Close();
#endif
        if (joystick_ && SDL_JoystickGetAttached(joystick_)!=SDL_TRUE) Close();
        if ((!Connected() || !manual_) && now>=scan_) { Discover(); scan_=now+250000; }
        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            if (event.type==SDL_CONTROLLERSENSORUPDATE && joystick_ &&
                event.csensor.which==SDL_JoystickInstanceID(joystick_)) {
                if (event.csensor.sensor==SDL_SENSOR_ACCEL) accel_at_=now;
                if (event.csensor.sensor==SDL_SENSOR_GYRO) gyro_at_=now;
            }
        }
        DeviceState state;
#ifdef CEMUX_ALLY_XINPUT
        if (xinput_<XUSER_MAX_COUNT) {
            if (before!=xinput_ && XInputGetState(xinput_,&native)!=ERROR_SUCCESS) {
                Close(); return state;
            }
            return NativeState(native.Gamepad);
        }
#endif
#ifdef CEMUX_ALLY_DS4
        if (direct_) {
            if (!opened_) opened_=now;
            const auto sample=direct_->Poll(now);
            state.direct=true;
            state.connected=direct_->Open() && !direct_->ReadError();
            state.rumble=direct_->Writable();
            state.reports=direct_->Reports();
            state.read_error=direct_->ReadError();
            state.write_error=direct_->WriteError();
            if (sample) {
                state.buttons=sample->buttons; state.axes=sample->axes; state.motion=sample->motion;
                state.sensors=state.sensor_sample=sample->motion_present;
            } else if (!manual_ && (state.read_error || (!state.reports && now-opened_>850000))) {
                if (auto* entry=Direct(id_)) entry->unavailable=true;
                direct_error_=state.read_error?state.read_error:ERROR_NO_DATA;
                Close();
                Discover();
            }
            return state;
        }
        state.read_error=direct_error_;
#endif
        if (!joystick_) return state;
        state.connected=true;
        state.raw=IsRaw(id_);
        state.rumble=SDL_JoystickHasRumble(joystick_)==SDL_TRUE;
        if (!pad_) {
            state.buttons=RawButtons(joystick_);
            const bool sony=SDL_JoystickGetVendor(joystick_)==0x054c && SDL_JoystickNumAxes(joystick_)>=6;
            for (unsigned i=0;i<4;++i) {
                const auto axis=(i==3 && sony)?5:static_cast<int>(i);
                state.axes[i]=Stick(SDL_JoystickGetAxis(joystick_,axis),(i&1)!=0);
            }
            return state;
        }
        constexpr std::array buttons{
            SDL_CONTROLLER_BUTTON_A,SDL_CONTROLLER_BUTTON_B,SDL_CONTROLLER_BUTTON_X,SDL_CONTROLLER_BUTTON_Y,
            SDL_CONTROLLER_BUTTON_LEFTSHOULDER,SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
            SDL_CONTROLLER_BUTTON_INVALID,SDL_CONTROLLER_BUTTON_INVALID,SDL_CONTROLLER_BUTTON_START,SDL_CONTROLLER_BUTTON_BACK,
            SDL_CONTROLLER_BUTTON_DPAD_UP,SDL_CONTROLLER_BUTTON_DPAD_DOWN,SDL_CONTROLLER_BUTTON_DPAD_LEFT,SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
            SDL_CONTROLLER_BUTTON_LEFTSTICK,SDL_CONTROLLER_BUTTON_RIGHTSTICK};
        for (unsigned i=0;i<buttons.size();++i)
            if (buttons[i]!=SDL_CONTROLLER_BUTTON_INVALID && SDL_GameControllerGetButton(pad_,buttons[i])) state.buttons|=1u<<i;
        constexpr std::array extra{SDL_CONTROLLER_BUTTON_GUIDE,SDL_CONTROLLER_BUTTON_TOUCHPAD,
            SDL_CONTROLLER_BUTTON_MISC1,SDL_CONTROLLER_BUTTON_PADDLE1,SDL_CONTROLLER_BUTTON_PADDLE2,
            SDL_CONTROLLER_BUTTON_PADDLE3,SDL_CONTROLLER_BUTTON_PADDLE4};
        for (unsigned i=0;i<extra.size();++i)
            if (SDL_GameControllerGetButton(pad_,extra[i])) state.buttons|=link_buttons::Bit(link_buttons::Guide+i);
        if (SDL_GameControllerGetAxis(pad_,SDL_CONTROLLER_AXIS_TRIGGERLEFT)>3840) state.buttons|=1u<<6;
        if (SDL_GameControllerGetAxis(pad_,SDL_CONTROLLER_AXIS_TRIGGERRIGHT)>3840) state.buttons|=1u<<7;
        state.axes={Stick(SDL_GameControllerGetAxis(pad_,SDL_CONTROLLER_AXIS_LEFTX),false),
                    Stick(SDL_GameControllerGetAxis(pad_,SDL_CONTROLLER_AXIS_LEFTY),true),
                    Stick(SDL_GameControllerGetAxis(pad_,SDL_CONTROLLER_AXIS_RIGHTX),false),
                    Stick(SDL_GameControllerGetAxis(pad_,SDL_CONTROLLER_AXIS_RIGHTY),true)};
        state.sensors=sensors_;
        if (sensors_ && accel_at_ && gyro_at_ && now-accel_at_<250000 && now-gyro_at_<250000) {
            float acc[3]{},gyro[3]{};
            if (SDL_GameControllerGetSensorData(pad_,SDL_SENSOR_ACCEL,acc,3)==0 &&
                SDL_GameControllerGetSensorData(pad_,SDL_SENSOR_GYRO,gyro,3)==0) {
                state.motion.accel={-acc[0]/9.81,acc[1]/9.81,acc[2]/9.81};
                state.motion.gyro={gyro[0],-gyro[1],-gyro[2]};
                state.sensor_sample=true;
            }
        }
        return state;
    }
    bool Rumble(bool on,std::uint64_t now,unsigned strength=50) {
#ifdef CEMUX_ALLY_XINPUT
        if (xinput_<XUSER_MAX_COUNT) {
            if (on==motor_ && strength==motor_strength_) return motor_ok_;
            XINPUT_VIBRATION state{static_cast<WORD>(on?MotorStrength(22000,65535,strength):0),static_cast<WORD>(on?MotorStrength(14000,65535,strength):0)};
            motor_strength_=strength;
            motor_=on;
            motor_ok_=XInputSetState(xinput_,&state)==ERROR_SUCCESS;
            return motor_ok_;
        }
#endif
#ifdef CEMUX_ALLY_DS4
        if (direct_) return direct_->Rumble(on,strength);
#endif
        if (!joystick_) return !on;
        if (on==motor_ && strength==motor_strength_ && (!on || now<motor_refresh_)) return motor_ok_;
        motor_strength_=strength;
        motor_=on; motor_refresh_=now+45000;
        motor_ok_=SDL_JoystickRumble(joystick_,on?MotorStrength(32000,65535,strength):0,on?MotorStrength(24000,65535,strength):0,on?90:0)==0;
        return motor_ok_;
    }
#ifdef CEMUX_ALLY_XINPUT
    static DeviceState NativeState(const XINPUT_GAMEPAD& p) {
        const auto dead=[](int v,int d) {
            return v>d?(v-d)*32767/(32767-d):v< -d?(v+d)*32768/(32768-d):0;
        };
        DeviceState state;
        state.xinput=state.connected=state.rumble=true;
        state.buttons=Physical(p);
        state.axes={dead(p.sThumbLX,XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE),dead(p.sThumbLY,XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE),
                    dead(p.sThumbRX,XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE),dead(p.sThumbRY,XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE)};
        return state;
    }
#endif
private:
    bool Connected() const {
#ifdef CEMUX_ALLY_XINPUT
        if (xinput_<XUSER_MAX_COUNT) return true;
#endif
#ifdef CEMUX_ALLY_DS4
        if (direct_) return true;
#endif
        return joystick_!=nullptr;
    }
#ifdef CEMUX_ALLY_XINPUT
    static constexpr SDL_JoystickID XInputId=0x10000000;
    static bool IsXInput(SDL_JoystickID id) {
        return id>=XInputId && id<XInputId+static_cast<SDL_JoystickID>(XUSER_MAX_COUNT);
    }
#endif
#ifdef CEMUX_ALLY_DS4
    struct DirectChoice { SDL_JoystickID id; ds4::Candidate candidate; bool unavailable{}; };
    DirectChoice* Direct(SDL_JoystickID id) {
        const auto it=std::find_if(direct_choices_.begin(),direct_choices_.end(),[&](const auto& c){return c.id==id;});
        return it==direct_choices_.end()?nullptr:&*it;
    }
    const DirectChoice* Direct(SDL_JoystickID id) const {
        const auto it=std::find_if(direct_choices_.begin(),direct_choices_.end(),[&](const auto& c){return c.id==id;});
        return it==direct_choices_.end()?nullptr:&*it;
    }
    void RefreshDirect() {
        const auto found=ds4::Scan();
        std::vector<DirectChoice> next;
        for (const auto& c:found) {
            const auto it=std::find_if(direct_choices_.begin(),direct_choices_.end(),[&](const auto& old){
                return old.candidate.path==c.path;
            });
            if (it!=direct_choices_.end()) next.push_back(*it);
            else next.push_back({next_direct_++,c});
        }
        direct_choices_=std::move(next);
    }
#endif
    static constexpr SDL_JoystickID RawFlag=0x40000000;
    static bool IsRaw(SDL_JoystickID id) { return (id&RawFlag)!=0; }
    static int Index(SDL_JoystickID id) {
        if (!id) return -1;
        for (int i=0,n=SDL_NumJoysticks();i<n;++i) if (ChoiceID(i,IsRaw(id))==id) return i;
        return -1;
    }
    std::string Path(SDL_JoystickID id) const {
#ifdef CEMUX_ALLY_XINPUT
        if (IsXInput(id)) return "xinput:"+std::to_string(id-XInputId);
#endif
#ifdef CEMUX_ALLY_DS4
        if (const auto* direct=Direct(id)) {
            const auto& path=direct->candidate.path;
            const auto count=static_cast<int>(path.size());
            const auto needed=WideCharToMultiByte(CP_UTF8,0,path.data(),count,nullptr,0,nullptr,nullptr);
            if (needed<=0) return {};
            std::string utf8(static_cast<std::size_t>(needed),'\0');
            if (!WideCharToMultiByte(CP_UTF8,0,path.data(),count,utf8.data(),needed,nullptr,nullptr)) return {};
            return utf8+"|hid";
        }
#endif
        const auto i=Index(id);
        const auto* path=i>=0?SDL_JoystickPathForIndex(i):nullptr;
        return path?std::string(path)+(IsRaw(id)?"|raw":"|mapped"):"";
    }
    static int Stick(int raw,bool invert) {
        const auto v=invert?std::clamp(-raw,-32768,32767):raw;
        constexpr int dead=2800;
        return v>dead?(v-dead)*32767/(32767-dead):v< -dead?(v+dead)*32768/(32768-dead):0;
    }
    static std::uint32_t RawButtons(SDL_Joystick* joystick) {
        std::uint32_t bits=0;
        for (int b=0,n=std::min(SDL_JoystickNumButtons(joystick),24);b<n;++b)
            if (SDL_JoystickGetButton(joystick,b)) bits|=1u<<b;
        if (SDL_JoystickNumHats(joystick)>0) {
            const auto hat=SDL_JoystickGetHat(joystick,0);
            if (hat&SDL_HAT_UP) bits|=1u<<24;
            if (hat&SDL_HAT_DOWN) bits|=1u<<25;
            if (hat&SDL_HAT_LEFT) bits|=1u<<26;
            if (hat&SDL_HAT_RIGHT) bits|=1u<<27;
        }
        return bits;
    }
    void Close() {
#ifdef CEMUX_ALLY_XINPUT
        if (xinput_<XUSER_MAX_COUNT && motor_) {
            XINPUT_VIBRATION stop{};
            XInputSetState(xinput_,&stop);
        }
        xinput_=XUSER_MAX_COUNT;
#endif
#ifdef CEMUX_ALLY_DS4
        direct_.reset();
#endif
        if (joystick_ && motor_) SDL_JoystickRumble(joystick_,0,0,0);
        if (pad_) SDL_GameControllerClose(pad_);
        else if (joystick_) SDL_JoystickClose(joystick_);
        pad_=nullptr; joystick_=nullptr; id_=0;
        sensors_=false; motor_=false; motor_ok_=true; manual_=false;
        name_.clear(); accel_at_=gyro_at_=0;
    }
    void Discover() {
        auto choices=Choices();
        const auto score=[&](const Choice& c) {
#ifdef CEMUX_ALLY_XINPUT
            if (IsXInput(c.id)) return 2000+(preferred_==Path(c.id)?100:0);
#endif
#ifdef CEMUX_ALLY_DS4
            if (const auto* direct=Direct(c.id)) return direct->unavailable?-1000:
                1000+(preferred_==Path(c.id)?1200:0);
#endif
            const auto i=Index(c.id);
            if (i<0) return -1000;
            int rank=IsRaw(c.id)?0:5;
            if (windows_path_ && SDL_JoystickGetDeviceVendor(i)==0x054c) rank+=10;
            if (!preferred_.empty() && Path(c.id)==preferred_) rank+=
#ifdef CEMUX_ALLY_XINPUT
                3000;
#else
                100;
#endif
            return rank;
        };
        std::stable_sort(choices.begin(),choices.end(),[&](const auto& a,const auto& b){return score(a)>score(b);});
        for (const auto& c:choices) {
            if (score(c)<0 || (Connected() && score(c)<=score({id_,{}}))) break;
            if (Select(c.id,false)) break;
        }
    }
    SDL_GameController* pad_{};
    SDL_Joystick* joystick_{};
    SDL_JoystickID id_{};
    std::string name_,preferred_;
    bool sensors_{},motor_{},motor_ok_{true},manual_{};
    unsigned motor_strength_{50};
    const bool windows_path_;
#ifdef CEMUX_ALLY_XINPUT
    DWORD xinput_{XUSER_MAX_COUNT};
#endif
    std::uint64_t scan_{},accel_at_{},gyro_at_{},motor_refresh_{};
#ifdef CEMUX_ALLY_DS4
    std::vector<DirectChoice> direct_choices_;
    std::unique_ptr<ds4::UsbDevice> direct_;
    SDL_JoystickID next_direct_{0x20000000};
    std::uint64_t opened_{},hid_scan_{};
    unsigned direct_error_{};
#endif
};
}
