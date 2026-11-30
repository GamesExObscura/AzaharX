/* SPDX-License-Identifier: MPL-2.0 */
#include "bridge_wire.h"
#include <string.h>

static const uint8_t magic[4] = {'C','G','P','B'};
void gp_clear(void *data, size_t size) {
    volatile uint8_t *p = (volatile uint8_t *)data;
    if (p) while (size--) *p++ = 0;
}
void gp_decoder_clear(struct gp_decoder *decoder) {
    if (decoder) { gp_clear(decoder->bytes, sizeof(decoder->bytes)); decoder->used = 0; }
}
uint16_t gp_u16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
uint32_t gp_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
void gp_put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void gp_put32(uint8_t *p, uint32_t v) {
    unsigned i; for (i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (i * 8));
}
static uint32_t crc(const uint8_t *data, size_t size, uint32_t value) {
    size_t i; unsigned bit;
    for (i = 0; i < size; ++i) {
        value ^= data[i];
        for (bit = 0; bit < 8; ++bit) value = (value >> 1) ^ (0xedb88320u & (0u - (value & 1u)));
    }
    return value;
}
static uint32_t frame_crc(const uint8_t *data, size_t payload_size) {
    return ~crc(data + GP_WIRE_HEADER, payload_size, crc(data, 16, ~0u));
}
size_t gp_encode(uint8_t *out, size_t capacity, const struct gp_frame *frame) {
    if (!out || !frame || frame->size > GP_WIRE_PAYLOAD || capacity < GP_WIRE_HEADER + frame->size ||
        (!frame->payload && frame->size)) return 0;
    memcpy(out, magic, 4); out[4] = GP_WIRE_VERSION; out[5] = frame->type;
    gp_put16(out + 6, frame->size); gp_put32(out + 8, frame->token); gp_put32(out + 12, frame->request);
    if (frame->size) memcpy(out + GP_WIRE_HEADER, frame->payload, frame->size);
    gp_put32(out + 16, frame_crc(out, frame->size));
    return GP_WIRE_HEADER + frame->size;
}
static void discard(struct gp_decoder *decoder, size_t count) {
    decoder->used -= count;
    memmove(decoder->bytes, decoder->bytes + count, decoder->used);
    gp_clear(decoder->bytes + decoder->used, count);
}
void gp_decode(struct gp_decoder *decoder, const uint8_t *bytes, size_t size,
               gp_receive callback, void *context) {
    size_t i;
    if (!decoder || (!bytes && size) || !callback) return;
    for (i = 0; i < size; ++i) {
        uint16_t payload_size;
        decoder->bytes[decoder->used++] = bytes[i];
        while (decoder->used >= 4 && memcmp(decoder->bytes, magic, 4)) discard(decoder, 1);
        if (decoder->used < GP_WIRE_HEADER) continue;
        payload_size = gp_u16(decoder->bytes + 6);
        if (decoder->bytes[4] != GP_WIRE_VERSION || payload_size > GP_WIRE_PAYLOAD) {
            ++decoder->rejected; discard(decoder, 1); continue;
        }
        if (decoder->used < GP_WIRE_HEADER + payload_size) continue;
        if (gp_u32(decoder->bytes + 16) != frame_crc(decoder->bytes, payload_size)) {
            ++decoder->rejected; discard(decoder, 1); continue;
        }
        {
            const struct gp_frame frame = {decoder->bytes[5], gp_u32(decoder->bytes + 8),
                gp_u32(decoder->bytes + 12), decoder->bytes + GP_WIRE_HEADER, payload_size};
            ++decoder->accepted;
            /* Callback must consume/copy the borrowed payload before returning. */
            callback(context, &frame);
        }
        discard(decoder, GP_WIRE_HEADER + payload_size);
    }
}
