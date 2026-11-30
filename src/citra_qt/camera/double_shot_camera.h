// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <QImage>
#include "AllyLan.h"
#include "LinkCamera.h"
#include "citra_qt/camera/camera_util.h"
#include "common/double_shot.h"
#include "core/frontend/camera/factory.h"
#include "core/hle/service/cam/cam.h"

namespace DoubleShot {
namespace remote_camera = gamepad::link_camera;

class CameraDevice final : public Camera::CameraInterface {
public:
    explicit CameraDevice(Service::CAM::Flip flip) : base_flip(flip) { SetFlip({}); }
    ~CameraDevice() override { StopCapture(); }
    void StartCapture() override {
        if (!started) {
            started = true;
            ++remote_camera::GuestReaders;
        }
    }
    void StopCapture() override {
        if (started) {
            started = false;
            --remote_camera::GuestReaders;
        }
    }
    void SetResolution(const Service::CAM::Resolution& resolution) override {
        width = resolution.width;
        height = resolution.height;
    }
    void SetFlip(Service::CAM::Flip flip) override {
        using enum Service::CAM::Flip;
        flip_x = (flip == Horizontal || flip == Reverse) != (base_flip == Horizontal || base_flip == Reverse);
        flip_y = (flip == Vertical || flip == Reverse) != (base_flip == Vertical || base_flip == Reverse);
    }
    void SetEffect(Service::CAM::Effect) override {}
    void SetFormat(Service::CAM::OutputFormat format) override {
        rgb = format == Service::CAM::OutputFormat::RGB565;
    }
    void SetFrameRate(Service::CAM::FrameRate) override {}
    bool IsPreviewAvailable() override { return Connected; }

    std::vector<u16> ReceiveFrame() override {
        using remote_camera::Width, remote_camera::Height;
        if (!started || !Connected || !remote_camera::HostInbox.ReadFrame(frame, gamepad::ally::Now())) {
            return std::vector<u16>(static_cast<size_t>(width) * height, rgb ? 0 : 0x8000);
        }
        if(!reported) {
            reported=true;
            LOG_INFO(Service_CAM,"Double Shot camera: 3DS guest source received live frame ({}x{})",width,height);
        }
        // Decode the link's NV12 before applying the 3DS camera's format, size and flip.
        QImage image(Width, Height, QImage::Format_RGB32);
        for (unsigned y = 0; y < Height; ++y) {
            auto* out = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (unsigned x = 0; x < Width; ++x) {
                const int luma = std::max(0, int(frame[y * Width + x]) - 16) * 298;
                const auto chroma = Width * Height + (y / 2) * Width + (x & ~1u);
                const int u = int(frame[chroma]) - 128, v = int(frame[chroma + 1]) - 128;
                out[x] = qRgb(std::clamp((luma + 409*v + 128) >> 8, 0, 255),
                              std::clamp((luma - 100*u - 208*v + 128) >> 8, 0, 255),
                              std::clamp((luma + 516*u + 128) >> 8, 0, 255));
            }
        }
        return CameraUtil::ProcessImage(image, width, height, rgb, flip_x, flip_y);
    }

private:
    Service::CAM::Flip base_flip;
    bool started{}, flip_x{}, flip_y{}, rgb{},reported{};
    int width{320}, height{240};
    remote_camera::Frame frame{};
};

class CameraFactory final : public Camera::CameraFactory {
public:
    std::unique_ptr<Camera::CameraInterface> Create(const std::string&,
                                                    const Service::CAM::Flip& flip) override {
        return std::make_unique<CameraDevice>(flip);
    }
};

class RoutedCameraDevice final : public Camera::CameraInterface {
public:
    RoutedCameraDevice(Camera::LazyCamera create,Service::CAM::Flip flip)
        : remote(flip),create_native(std::move(create)) {resolution.width=320;resolution.height=240;}
    ~RoutedCameraDevice() override {StopCapture();}
    void StartCapture() override {started=true;remote.StartCapture();}
    void StopCapture() override {
        started=false;remote.StopCapture();
        if(native_started) {native->StopCapture();native_started=false;}
    }
    void SetResolution(const Service::CAM::Resolution& value) override {
        resolution=value;remote.SetResolution(value);if(native) native->SetResolution(value);
    }
    void SetFlip(Service::CAM::Flip value) override {
        flip=value;remote.SetFlip(value);if(native) native->SetFlip(value);
    }
    void SetEffect(Service::CAM::Effect value) override {
        effect=value;remote.SetEffect(value);if(native) native->SetEffect(value);
    }
    void SetFormat(Service::CAM::OutputFormat value) override {
        format=value;remote.SetFormat(value);if(native) native->SetFormat(value);
    }
    void SetFrameRate(Service::CAM::FrameRate value) override {
        rate=value;remote.SetFrameRate(value);if(native) native->SetFrameRate(value);
    }
    bool IsPreviewAvailable() override {return Connected || (native && native->IsPreviewAvailable());}
    std::vector<u16> ReceiveFrame() override {
        if(!started || Connected) {
            if(native_started) {native->StopCapture();native_started=false;}
            return remote.ReceiveFrame();
        }
        // Preserve the configured PC source when Double Shot is not connected.
        if(!native) {
            native=create_native();
            native->SetResolution(resolution);native->SetFlip(flip);native->SetEffect(effect);
            native->SetFormat(format);native->SetFrameRate(rate);
        }
        if(!native_started) {native->StartCapture();native_started=true;}
        return native->ReceiveFrame();
    }
private:
    CameraDevice remote;
    Camera::LazyCamera create_native;
    std::unique_ptr<Camera::CameraInterface> native;
    Service::CAM::Resolution resolution{};
    Service::CAM::Flip flip{};
    Service::CAM::Effect effect{};
    Service::CAM::OutputFormat format{};
    Service::CAM::FrameRate rate{};
    bool started{},native_started{};
};

inline void InstallCameraRouting() {
    Camera::RegisterFactory("double_shot",std::make_unique<CameraFactory>());
    Camera::RegisterWrapper([](Camera::LazyCamera create,Service::CAM::Flip flip){
        return std::make_unique<RoutedCameraDevice>(std::move(create),flip);
    });
}

inline bool CheckCameraRouting() {
    struct Counts {unsigned creates{},starts{},stops{};};
    struct Native final : Camera::CameraInterface {
        explicit Native(std::shared_ptr<Counts> c):counts(std::move(c)){++counts->creates;}
        void StartCapture() override {++counts->starts;}
        void StopCapture() override {++counts->stops;}
        void SetResolution(const Service::CAM::Resolution& r) override {width=r.width;height=r.height;}
        void SetFlip(Service::CAM::Flip) override {}
        void SetEffect(Service::CAM::Effect) override {}
        void SetFormat(Service::CAM::OutputFormat) override {}
        void SetFrameRate(Service::CAM::FrameRate) override {}
        bool IsPreviewAvailable() override {return true;}
        std::vector<u16> ReceiveFrame() override {return std::vector<u16>(width*height,0x1234);}
        std::shared_ptr<Counts> counts;unsigned width=4,height=2;
    };
    struct Factory final : Camera::CameraFactory {
        explicit Factory(std::shared_ptr<Counts> c):counts(std::move(c)){}
        std::unique_ptr<Camera::CameraInterface> Create(const std::string&,const Service::CAM::Flip&) override {
            return std::make_unique<Native>(counts);
        }
        std::shared_ptr<Counts> counts;
    };
    InstallCameraRouting();
    const auto counts=std::make_shared<Counts>();
    Camera::RegisterFactory("double_shot_fixture",std::make_unique<Factory>(counts));
    const auto readers=remote_camera::GuestReaders.load();
    Connected=false;
    auto source=Camera::CreateCamera("double_shot_fixture",{},Service::CAM::Flip::NoFlip);
    Service::CAM::Resolution size{};size.width=4;size.height=2;
    source->SetResolution(size);source->SetFormat(Service::CAM::OutputFormat::RGB565);
    source->StartCapture();
    bool passed=source->ReceiveFrame()==std::vector<u16>(8,0x1234) && counts->creates==1 && counts->starts==1;
    Connected=true;remote_camera::HostInbox.Clear();
    passed &= source->ReceiveFrame()==std::vector<u16>(8,0) && counts->stops==1;
    remote_camera::Frame frame{};
    const std::array<std::uint8_t,8> pixels{0,0,255,0,255,0,0,0};
    remote_camera::PackRgb(frame,pixels.data(),8,2,1);
    const auto push=[&] {
        const auto now=gamepad::ally::Now();
        for(unsigned i=0;i<remote_camera::Chunks;i++) {
            gamepad::ally::Bytes packet{static_cast<std::uint8_t>(i)};
            const auto first=frame.begin()+i*remote_camera::Chunk;
            packet.insert(packet.end(),first,first+remote_camera::Payload(i));
            if(!remote_camera::HostInbox.Push(packet,now)) return false;
        }
        return true;
    };
    passed &= push();
    const auto rgb=source->ReceiveFrame();
    passed &= rgb.size()==8 && (rgb[0]&0xf800)>0xe000 && (rgb[3]&0x001f)>25;
    source->SetFlip(Service::CAM::Flip::Horizontal);
    const auto flipped=source->ReceiveFrame();
    passed &= flipped.size()==8 && flipped[0]==rgb[3] && flipped[3]==rgb[0];
    source->SetFormat(Service::CAM::OutputFormat::YUV422);
    passed &= source->ReceiveFrame().size()==8;
    remote_camera::HostInbox.Clear();
    passed &= source->ReceiveFrame()==std::vector<u16>(8,0x8000);
    Connected=false;
    passed &= source->ReceiveFrame()==std::vector<u16>(8,0x1234) && counts->starts==2;
    source->StopCapture();source.reset();
    passed &= counts->stops==2 && remote_camera::GuestReaders==readers;
    qInfo("Double Shot camera factory routing, RGB/YUV, flip, no-frame privacy, disconnect fallback and reader lifecycle: %s",passed?"PASS":"FAIL");
    return passed;
}
}
