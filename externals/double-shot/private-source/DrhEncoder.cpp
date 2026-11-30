// SPDX-License-Identifier: GPL-2.0-only
// Private encoder adapter; the pinned Barista codec is built unmodified.
#include "DrhEncoder.h"
#include "drh/encoder/x264/slice.h"
#include "drh/encoder/x264/reconstruction.h"
#include <algorithm>
#include <limits>
#include <malloc.h>

namespace gamepad {
namespace {
using namespace drh_record;
using namespace barista::drh;
struct FreeAligned {
    void operator()(void* data) const { _aligned_free(data); }
};
template<typename T> using Aligned=std::unique_ptr<T,FreeAligned>;
template<typename T> Aligned<T> Allocate(int size) {
    if (size<=0) throw std::runtime_error("Invalid encoder allocation size");
    Aligned<T> memory(static_cast<T*>(_aligned_malloc(static_cast<std::size_t>(size),64)));
    if (!memory) throw std::bad_alloc();
    return memory;
}
}

struct DrhEncoder::Impl {
    Aligned<H264E_persist_t> encoder;
    Aligned<H264E_scratch_t> scratch;
    Aligned<unsigned char> pixels;
    std::uint64_t last{};
    bool poisoned{};
    const unsigned quantizer;

    explicit Impl(unsigned qp):quantizer(qp) {
        if (qp<20 || qp>40) throw std::runtime_error("Unsupported private encoder quantizer");
        H264E_create_param_t cfg{};
        cfg.width=Width; cfg.height=Height; cfg.num_layers=1;
        cfg.const_input_flag=1; cfg.b_drh_mode=1;
        cfg.disable_planar_prediction_flag=1; cfg.disable_subpixel_motion_flag=1;
        cfg.disable_pskip_flag=1; cfg.zero_motion_flag=1;
        int persistent_size=0,scratch_size=0;
        if (H264E_sizeof(&cfg,&persistent_size,&scratch_size)) throw std::runtime_error("Encoder sizing failed");
        encoder=Allocate<H264E_persist_t>(persistent_size);
        scratch=Allocate<H264E_scratch_t>(scratch_size);
        pixels=Allocate<unsigned char>(static_cast<int>(PictureBytes));
        if (H264E_init(encoder.get(),&cfg)) throw std::runtime_error("Encoder initialization failed");
    }
};

DrhEncoder::DrhEncoder(unsigned qp):impl_(std::make_unique<Impl>(qp)) {}
DrhEncoder::~DrhEncoder()=default;

DrhEncoder::Result DrhEncoder::Encode(std::span<const std::uint8_t> i420,std::uint64_t picture_id,
                                     std::uint64_t preferred_reference) {
    auto& p=*impl_;
    if (p.poisoned || i420.size()!=PictureBytes || picture_id<=p.last ||
        picture_id>std::numeric_limits<unsigned>::max() || preferred_reference>=picture_id)
        throw std::runtime_error("Invalid or stale native encoder request");
    const bool idr=!preferred_reference || preferred_reference!=p.last;
    std::copy(i420.begin(),i420.end(),p.pixels.get());
    H264E_io_yuv_t picture{{p.pixels.get(),p.pixels.get()+Width*Height,p.pixels.get()+Width*Height*5/4},
        {Width,Width/2,Width/2}};
    x264::CabacSlice slice(idr);
    H264E_run_param_t run{};
    run.frame_type=idr?H264E_FRAME_TYPE_KEY:H264E_FRAME_TYPE_P;
    run.encode_speed=5; run.qp_min=run.qp_max=static_cast<int>(p.quantizer);
    run.drh_cabac_context=&slice; run.skip_unused_cavlc_residual_flag=1;
    unsigned char* diagnostic_output=nullptr;
    int diagnostic_size=0;
    p.poisoned=true;
    if (H264E_encode(p.encoder.get(),p.scratch.get(),&run,&picture,&diagnostic_output,&diagnostic_size))
        throw std::runtime_error("Native GamePad encoding failed");
    auto frame=slice.Finish(static_cast<unsigned>(picture_id-1));
    Result result{{idr,{}},idr?0:preferred_reference};
    std::size_t total=0;
    for (std::size_t i=0; i<result.record.chunks.size(); ++i) {
        auto& c=frame.chunks[i];
        if (c.firstMacroblock!=static_cast<int>(i*324) || c.lastMacroblock!=static_cast<int>((i+1)*324-1) ||
            c.bytes.empty() || c.bytes.size()>MaxEncodedBytes-total)
            throw std::runtime_error("Invalid native macroblock boundary or chunk size");
        total+=c.bytes.size();
        result.record.chunks[i]=std::move(c.bytes);
    }
    p.last=picture_id; p.poisoned=false;
    return result;
}

void DrhEncoder::WriteReconstruction(std::ostream& out) const {
    if (!impl_->last || impl_->poisoned) throw std::runtime_error("No valid encoder reconstruction");
    const auto ref=x264::Reconstruction(impl_->encoder.get());
    for (unsigned plane=0; plane<3; ++plane) {
        for (unsigned row=0; row<(plane?Height/2:Height); ++row)
            out.write(reinterpret_cast<const char*>(ref.yuv[plane]+row*ref.stride[plane]),plane?Width/2:Width);
    }
    if (!out) throw std::runtime_error("Reconstruction write failed");
}
}
