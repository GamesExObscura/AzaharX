// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "common/double_shot.h"
#include "core/frontend/input.h"
#include "common/settings.h"
#include "input_common/main.h"
#include <string_view>

namespace DoubleShot {
constexpr std::string_view AllyProfileName = "Double Shot (Ally)";
constexpr std::array<unsigned, Settings::NativeButton::NumButtons> Binding{
    0x8000,0x4000,0x2000,0x1000,0x0200,0x0100,0x0800,0x0400,0x20,0x10,8,4,0,0,0x80,0x40,0x10000,0};

class Poller final : public InputCommon::Polling::DevicePoller {
public:
    explicit Poller(InputCommon::Polling::DeviceType type_) : type(type_) {}
    ~Poller() override { Stop(); }
    void Start() override {
        capture = StartRemap(type == InputCommon::Polling::DeviceType::Analog);
    }
    void Stop() override { if (capture) StopRemap(std::exchange(capture, 0)); }
    Common::ParamPackage GetNextInput() override {
        if (const auto result = TakeRemap(capture)) {
            return {{"engine", "double_shot"},
                    {type == InputCommon::Polling::DeviceType::Button ? "mask" : "stick",
                     std::to_string(*result)}};
        }
        return {};
    }

private:
    InputCommon::Polling::DeviceType type;
    std::uint64_t capture{};
};

template<typename Base,typename Value> class Device final : public Base {
public:
    explicit Device(Value value_): value(std::move(value_)) {}
    auto GetStatus() const -> decltype(std::declval<Base>().GetStatus()) override {
        InputState state{};
        return value(ReadInput(state), state);
    }
private:
    Value value;
};
template<typename Base,typename Value> auto Make(Value value) -> std::unique_ptr<Base> {
    return std::make_unique<Device<Base,Value>>(std::move(value));
}
template<typename Base,typename CreateFn> class Factory final : public Input::Factory<Base> {
public:
    explicit Factory(CreateFn create_): create(std::move(create_)) {}
    std::unique_ptr<Base> Create(const Common::ParamPackage& p) override { return create(p); }
private:
    CreateFn create;
};
template<typename Base,typename CreateFn> void Register(CreateFn fn) {
    Input::RegisterFactory<Base>("double_shot",std::make_shared<Factory<Base,CreateFn>>(std::move(fn)));
}
inline void RegisterInput() {
    Register<Input::ButtonDevice>([](const Common::ParamPackage& p) {
        return Make<Input::ButtonDevice>([mask=p.Get("mask",0)](bool ready, const InputState& s){return ready && (s.buttons&static_cast<unsigned>(mask));});
    });
    Register<Input::AnalogDevice>([](const Common::ParamPackage& p) {
        return Make<Input::AnalogDevice>([axis=p.Get("stick",0)==1?2:0](bool, const InputState& s){return std::tuple{s.axes[axis],s.axes[axis+1]};});
    });
    Register<Input::TouchDevice>([](const Common::ParamPackage&) {
        return Make<Input::TouchDevice>([](bool ready, const InputState& s){return std::tuple{s.x,s.y,ready && s.touch};});
    });
    Register<Input::MotionDevice>([](const Common::ParamPackage&) {
        return Make<Input::MotionDevice>([](bool ready, const InputState& s) {
            // Undo Double Shot's DRC axes to match Azahar's SDL motion contract.
            // PutInput already converts the wire gyro from rad/s to degrees/s.
            if (!ready || !s.has_motion)
                return std::tuple{Common::Vec3<float>{0,-1,0},Common::Vec3<float>{}};
            return std::tuple{Common::Vec3<float>{-s.accel[0],-s.accel[1],s.accel[2]},
                              Common::Vec3<float>{-s.gyro[0],-s.gyro[1],s.gyro[2]}};
        });
    });
}
inline void UnregisterInput() {
    Input::UnregisterFactory<Input::ButtonDevice>("double_shot");
    Input::UnregisterFactory<Input::AnalogDevice>("double_shot");
    Input::UnregisterFactory<Input::TouchDevice>("double_shot");
    Input::UnregisterFactory<Input::MotionDevice>("double_shot");
}
inline void InstallProfile() {
    auto& profiles=Settings::values.input_profiles;
    if (std::ranges::any_of(profiles, [](const auto& p){ return p.name==AllyProfileName; })) return;
    const bool had_double_shot=Settings::values.current_input_profile.name=="Double Shot";
    auto profile=Settings::values.current_input_profile;
    profile.name=AllyProfileName;
    for (unsigned i=0;i<Binding.size();++i) {
        Common::ParamPackage p{{"engine","double_shot"},{"mask",std::to_string(Binding[i])}};
        profile.buttons[i]=p.Serialize();
    }
    for (unsigned i=0;i<profile.analogs.size();++i) {
        Common::ParamPackage p{{"engine","double_shot"},{"stick",std::to_string(i)}};
        profile.analogs[i]=p.Serialize();
    }
    profile.motion_device="engine:double_shot";
    profile.touch_device="engine:double_shot";
    profile.controller_touch_device="engine:null";
    profile.use_touch_from_button=false;
    profiles.push_back(std::move(profile));
    // Keep the old PC-side profile intact. The new profile consumes already-mapped reports.
    if (had_double_shot) Settings::LoadProfile(static_cast<int>(profiles.size()-1));
}
}
