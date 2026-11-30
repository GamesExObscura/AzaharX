// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "AllyControls.h"
#include "AllyRumble.h"
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_timer.h>
#include <stdexcept>
#include <string>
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
    explicit Device(bool windows_path=false):windows_path_(windows_path) {
        const auto hint=[](const char* name,const char* value) {
            SDL_SetHintWithPriority(name,value,SDL_HINT_OVERRIDE);
        };
        hint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
        hint(SDL_HINT_JOYSTICK_HIDAPI_PS4,windows_path?"0":"1");
        hint(SDL_HINT_JOYSTICK_HIDAPI_XBOX,windows_path?"0":"1");
        hint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS,windows_path?"0":"1");
        hint(SDL_HINT_JOYSTICK_RAWINPUT,"0");
        hint(SDL_HINT_JOYSTICK_WGI,"0");
        hint(SDL_HINT_JOYSTICK_GAMEINPUT,"0");
        hint(SDL_HINT_JOYSTICK_DIRECTINPUT,"1");
        hint(SDL_HINT_XINPUT_ENABLED,"1");
        if (!SDL_Init(SDL_INIT_GAMEPAD)) throw std::runtime_error(SDL_GetError());
    }
    ~Device() { Close(); SDL_QuitSubSystem(SDL_INIT_GAMEPAD); }
    Device(const Device&)=delete;
    Device& operator=(const Device&)=delete;
    const std::string& Name() const { return name_; }
    SDL_JoystickID ID() const { return id_; }
    bool WindowsPath() const { return windows_path_; }
    void SetPreferredPath(std::string path) { preferred_path_=std::move(path); }
    std::string SelectedPath() const {
        const auto* path=id_?SDL_GetGamepadPathForID(id_):nullptr;
        return path?path:"";
    }
    struct Choice {
        SDL_JoystickID id;
        std::string name;
        bool operator==(const Choice&) const = default;
    };
    std::vector<Choice> Choices() const {
        int n=0;
        const auto ids=SDL_GetGamepads(&n);
        std::vector<Choice> choices;
        for (int i=0;ids && i<n;++i) {
            const auto name=SDL_GetGamepadNameForID(ids[i]);
            choices.push_back({ids[i],name?name:"Unknown controller"});
        }
        SDL_free(ids);
        return choices;
    }
    bool Select(SDL_JoystickID id) {
        if (pad_ && id_==id) return true;
        auto* next=SDL_OpenGamepad(id);
        if (!next) return false;
        Close();
        pad_=next; id_=id;
        if (const auto* name=SDL_GetGamepadName(pad_)) name_=name;
        sensors_=SDL_GamepadHasSensor(pad_,SDL_SENSOR_ACCEL) && SDL_GamepadHasSensor(pad_,SDL_SENSOR_GYRO) &&
            SDL_SetGamepadSensorEnabled(pad_,SDL_SENSOR_ACCEL,true) &&
            SDL_SetGamepadSensorEnabled(pad_,SDL_SENSOR_GYRO,true);
        return true;
    }
    void SelectNext() {
        const auto old=id_;
        Discover(old);
    }
    DeviceState Poll(std::uint64_t now) {
        SDL_UpdateJoysticks();
        if (pad_ && !SDL_GamepadConnected(pad_)) Close();
        if (!pad_ && now>=scan_) { Discover(); scan_=now+250000; }
        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            if (event.type==SDL_EVENT_GAMEPAD_SENSOR_UPDATE && event.gsensor.which==id_) {
                if (event.gsensor.sensor==SDL_SENSOR_ACCEL) accel_at_=now;
                if (event.gsensor.sensor==SDL_SENSOR_GYRO) gyro_at_=now;
            }
        }
        DeviceState state;
        if (!pad_) return state;
        state.connected=true;
        state.rumble=SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad_),SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN,false);
        constexpr std::array buttons{
            SDL_GAMEPAD_BUTTON_SOUTH,SDL_GAMEPAD_BUTTON_EAST,SDL_GAMEPAD_BUTTON_WEST,SDL_GAMEPAD_BUTTON_NORTH,
            SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
            SDL_GAMEPAD_BUTTON_INVALID,SDL_GAMEPAD_BUTTON_INVALID,SDL_GAMEPAD_BUTTON_START,SDL_GAMEPAD_BUTTON_BACK,
            SDL_GAMEPAD_BUTTON_DPAD_UP,SDL_GAMEPAD_BUTTON_DPAD_DOWN,SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
            SDL_GAMEPAD_BUTTON_LEFT_STICK,SDL_GAMEPAD_BUTTON_RIGHT_STICK};
        for (unsigned i=0;i<buttons.size();++i)
            if (buttons[i]!=SDL_GAMEPAD_BUTTON_INVALID && SDL_GetGamepadButton(pad_,buttons[i])) state.buttons|=1u<<i;
        constexpr std::array extra{SDL_GAMEPAD_BUTTON_GUIDE,SDL_GAMEPAD_BUTTON_TOUCHPAD,
            SDL_GAMEPAD_BUTTON_MISC1,SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,
            SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,SDL_GAMEPAD_BUTTON_LEFT_PADDLE2};
        for (unsigned i=0;i<extra.size();++i)
            if (SDL_GetGamepadButton(pad_,extra[i])) state.buttons|=link_buttons::Bit(link_buttons::Guide+i);
        if (SDL_GetGamepadAxis(pad_,SDL_GAMEPAD_AXIS_LEFT_TRIGGER)>3840) state.buttons|=1u<<6;
        if (SDL_GetGamepadAxis(pad_,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)>3840) state.buttons|=1u<<7;
        const auto axis=[&](SDL_GamepadAxis which,bool invert) {
            const auto raw=static_cast<int>(SDL_GetGamepadAxis(pad_,which));
            const auto v=invert?std::clamp(-raw,-32768,32767):raw;
            constexpr int dead=2800;
            return v>dead?(v-dead)*32767/(32767-dead):v< -dead?(v+dead)*32768/(32768-dead):0;
        };
        state.axes={axis(SDL_GAMEPAD_AXIS_LEFTX,false),axis(SDL_GAMEPAD_AXIS_LEFTY,true),
                    axis(SDL_GAMEPAD_AXIS_RIGHTX,false),axis(SDL_GAMEPAD_AXIS_RIGHTY,true)};
        state.sensors=sensors_;
        if (sensors_ && accel_at_ && gyro_at_ && now-accel_at_<250000 && now-gyro_at_<250000) {
            float acc[3]{},gyro[3]{};
            if (SDL_GetGamepadSensorData(pad_,SDL_SENSOR_ACCEL,acc,3) &&
                SDL_GetGamepadSensorData(pad_,SDL_SENSOR_GYRO,gyro,3)) {
                // Match the coordinate conversion used by Cemu's SDL provider.
                state.motion.accel={-acc[0]/9.81,acc[1]/9.81,acc[2]/9.81};
                state.motion.gyro={gyro[0],-gyro[1],-gyro[2]};
                state.sensor_sample=true;
            }
        }
        return state;
    }
    bool Rumble(bool on,std::uint64_t now,unsigned strength=50) {
        if (!pad_) return !on;
        if (on==motor_ && strength==motor_strength_ && (!on || now<motor_refresh_)) return motor_ok_;
        motor_strength_=strength;
        motor_=on; motor_refresh_=now+45000;
        motor_ok_=SDL_RumbleGamepad(pad_,on?MotorStrength(32000,65535,strength):0,on?MotorStrength(24000,65535,strength):0,on?90:0);
        return motor_ok_;
    }
private:
    void Close() {
        if (pad_) {
            if (motor_) SDL_RumbleGamepad(pad_,0,0,0);
            SDL_CloseGamepad(pad_);
        }
        pad_=nullptr; id_=0; sensors_=false; motor_=false; motor_ok_=true;
        name_.clear(); accel_at_=gyro_at_=0;
    }
    void Discover(SDL_JoystickID after=0) {
        int n=0;
        const auto ids=SDL_GetGamepads(&n);
        if (!ids || !n) { SDL_free(ids); return; }
        int preferred=0;
        if (after) {
            for (int i=0;i<n;++i) if (ids[i]==after) { preferred=(i+1)%n; break; }
        } else {
            for (int i=0;i<n;++i) {
                if (SDL_GetRealGamepadTypeForID(ids[i])==SDL_GAMEPAD_TYPE_PS4) { preferred=i; break; }
            }
            if (!preferred_path_.empty()) for (int i=0;i<n;++i) {
                const auto* path=SDL_GetGamepadPathForID(ids[i]);
                if (path && preferred_path_==path) { preferred=i; break; }
            }
        }
        for (int i=0;i<n;++i) {
            const auto id=ids[(preferred+i)%n];
            if (Select(id)) break;
        }
        SDL_free(ids);
    }
    SDL_Gamepad* pad_{};
    SDL_JoystickID id_{};
    std::string name_,preferred_path_;
    bool sensors_{},motor_{},motor_ok_{true};
    unsigned motor_strength_{50};
    const bool windows_path_;
    std::uint64_t scan_{},accel_at_{},gyro_at_{},motor_refresh_{};
};
}
