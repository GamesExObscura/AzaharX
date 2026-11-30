// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "DrhEncoder.h"
#include "MediaWorker.h"

namespace gamepad {
struct NativeVideoResult {
    VideoEncodeTicket ticket;
    DrhEncoder::Result coded;
};

// Encoder owner. Return the original ticket with the owned encoded bytes.
inline NativeVideoResult EncodeNativeVideo(DrhEncoder& encoder,VideoEncodeTicket ticket,
                                          std::span<const std::uint8_t> pixels,bool clean_frame=false) {
    return {ticket,encoder.Encode(pixels,ticket.picture,clean_frame?0:ticket.reference)};
}

// Media owner. Packetization copies the chunks before returning.
inline bool CompleteNativeVideo(MediaWorker& worker,const NativeVideoResult& result) {
    return worker.CompleteVideo(result.ticket,result.coded.reference,result.coded.record.View());
}
}
