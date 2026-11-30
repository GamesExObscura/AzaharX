/* SPDX-License-Identifier: MPL-2.0 */
#ifndef CEMUX_GAMEPAD_BRIDGE_WIRE_H
#define CEMUX_GAMEPAD_BRIDGE_WIRE_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* This is our USB control framing, NOT a replacement GamePad radio protocol. */
#define GP_WIRE_HEADER 20u
#define GP_WIRE_PAYLOAD 1024u
#define GP_WIRE_CAPACITY (GP_WIRE_HEADER + GP_WIRE_PAYLOAD)
#define GP_WIRE_VERSION 1u
#define GP_USB_SEED_BYTES 48u
#define GP_CAP_SEEDED_PAIR 0x80000000u

enum gp_message {
    GP_HELLO = 1, GP_HELLO_REPLY = 2, GP_PAIR = 3, GP_PAIR_REPLY = 4,
    GP_DISCONNECT = 5, GP_RELEASED = 6, GP_PING = 7, GP_PONG = 8,
    GP_CLOCK_QUERY = 9, GP_CLOCK_REPLY = 10,
    GP_INPUT_REPORT = 16, GP_ERROR = 127
};
struct gp_frame {
    uint8_t type;
    uint32_t token, request;
    const uint8_t *payload;
    uint16_t size;
};
typedef void (*gp_receive)(void *context, const struct gp_frame *frame);
struct gp_decoder {
    uint8_t bytes[GP_WIRE_CAPACITY];
    size_t used;
    uint32_t accepted, rejected;
};
uint16_t gp_u16(const uint8_t *p);
uint32_t gp_u32(const uint8_t *p);
void gp_put16(uint8_t *p, uint16_t value);
void gp_put32(uint8_t *p, uint32_t value);
void gp_clear(void *data, size_t size);
void gp_decoder_clear(struct gp_decoder *decoder);
size_t gp_encode(uint8_t *out, size_t capacity, const struct gp_frame *frame);
void gp_decode(struct gp_decoder *decoder, const uint8_t *bytes, size_t size,
               gp_receive callback, void *context);
#ifdef __cplusplus
}
#endif
#endif
