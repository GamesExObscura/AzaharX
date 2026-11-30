/* SPDX-License-Identifier: MPL-2.0 */
#ifndef CEMUX_GAMEPAD_FIRMWARE_CONTROL_H
#define CEMUX_GAMEPAD_FIRMWARE_CONTROL_H
#include "bridge_wire.h"
#define GP_HOST_LEASE_MS 2000u
#ifdef __cplusplus
extern "C" {
#endif
enum gp_radio_state { GP_RADIO_OFF = 0, GP_RADIO_PAIRING = 1, GP_RADIO_PAIRED = 2, GP_RADIO_RELEASE_FAILED = 3, GP_RADIO_STOPPING = 4 };
#define GP_RADIO_PENDING 1
enum gp_error { GP_BAD_SESSION = 1, GP_NOT_IMPLEMENTED = 2, GP_POWER_NOT_READY = 3, GP_RELEASE_FAILED = 4, GP_BAD_MESSAGE = 5, GP_CLOCK_NOT_READY = 6 };
struct gp_radio_ops {
    /* Return zero only after the operation really succeeds. Never write pad firmware. */
    int (*pair)(void *context);
    int (*stop)(void *context);
    void *context;
    uint32_t capabilities;
    int (*read_tsf)(void *context, uint32_t *low_microseconds);
    /* Copy to the radio owner's secure mailbox; never run WPS on the USB worker. */
    int (*pair_seeded)(void *context, uint32_t token, uint32_t epoch,
                       const uint8_t seed[GP_USB_SEED_BYTES]);
    /* Nonblocking owner mailbox access only. Stop may return PENDING; OFF from
     * poll confirms teardown. Heartbeat cannot revive an expired owner lease. */
    int (*heartbeat)(void *context, uint32_t token, uint32_t epoch);
    int (*poll)(void *context, uint32_t *epoch, enum gp_radio_state *state);
};
typedef void (*gp_transmit)(void *context, const struct gp_frame *frame);
struct gp_control {
    uint32_t token;
    uint32_t now_ms, last_host_ms, radio_epoch;
    uint8_t usb_configured;
    uint8_t release_pending;
    uint32_t release_token, release_request;
    enum gp_radio_state state;
    struct gp_radio_ops radio;
    gp_transmit transmit;
    void *transmit_context;
};
void gp_control_init(struct gp_control *control, gp_transmit transmit, void *context);
void gp_control_message(struct gp_control *control, const struct gp_frame *frame);
int gp_control_radio_paired(struct gp_control *control, uint32_t token);
int gp_control_radio_paired_epoch(struct gp_control *control, uint32_t token, uint32_t epoch);
int gp_control_usb_lost(struct gp_control *control);
/* Serialized worker must tick before dispatch, and at least every 100 ms while idle. */
int gp_control_tick(struct gp_control *control, uint32_t now_ms);
#ifdef __cplusplus
}
#endif
#endif
