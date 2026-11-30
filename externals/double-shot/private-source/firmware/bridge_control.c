/* SPDX-License-Identifier: MPL-2.0 */
#include "bridge_control.h"
#include <string.h>

static void reply(struct gp_control *control, const struct gp_frame *request,
                  uint8_t type, const uint8_t *payload, uint16_t size) {
    const struct gp_frame frame = {type, request->token, request->request, payload, size};
    if (control->transmit) control->transmit(control->transmit_context, &frame);
}
static void error(struct gp_control *control, const struct gp_frame *request, uint8_t code) {
    reply(control, request, GP_ERROR, &code, 1);
}
static int release_radio(struct gp_control *control) {
    int status;
    if (control->state == GP_RADIO_OFF) return 0;
    if (control->state == GP_RADIO_STOPPING) return GP_RADIO_PENDING;
    status = control->radio.stop ? control->radio.stop(control->radio.context) : -1;
    if (status == GP_RADIO_PENDING && control->radio.poll) {
        control->state = GP_RADIO_STOPPING; return GP_RADIO_PENDING;
    }
    if (status) {
        control->state = GP_RADIO_RELEASE_FAILED; return -1;
    }
    control->state = GP_RADIO_OFF; return 0;
}
void gp_control_init(struct gp_control *control, gp_transmit transmit, void *context) {
    memset(control, 0, sizeof(*control)); control->transmit = transmit; control->transmit_context = context;
}
void gp_control_message(struct gp_control *control, const struct gp_frame *frame) {
    if (!control || !frame) return;
    if (!frame->token || (frame->size && (frame->type != GP_PAIR ||
        frame->size != GP_USB_SEED_BYTES || !frame->payload))) {
        error(control, frame, GP_BAD_MESSAGE); return;
    }
    if (frame->type == GP_HELLO) {
        uint8_t info[12] = {GP_WIRE_VERSION, 0, 0, 0};
        if (control->token != frame->token && release_radio(control)) { error(control, frame, GP_RELEASE_FAILED); return; }
        if (control->state == GP_RADIO_STOPPING || control->release_pending) {error(control, frame, GP_RELEASE_FAILED); return;}
        if (control->state != GP_RADIO_OFF && control->radio.heartbeat &&
            control->radio.heartbeat(control->radio.context,frame->token,control->radio_epoch)) {
            (void)release_radio(control); error(control,frame,GP_BAD_SESSION); return;
        }
        control->token = frame->token; control->last_host_ms = control->now_ms;
        info[1] = (uint8_t)control->state;
        info[2] = control->usb_configured;
        info[3] = control->radio.stop && ((control->radio.capabilities & GP_CAP_SEEDED_PAIR)
            ? control->radio.pair_seeded != 0 : control->radio.pair != 0) ? 1 : 0;
        gp_put32(info + 4, info[3] ? control->radio.capabilities : 0);
        gp_put32(info + 8, 0x8720df22u);
        reply(control, frame, GP_HELLO_REPLY, info, sizeof(info)); return;
    }
    if (control->token != frame->token) { error(control, frame, GP_BAD_SESSION); return; }
    if (frame->type == GP_PING) {
        if ((control->state == GP_RADIO_PAIRING || control->state == GP_RADIO_PAIRED) && control->radio.heartbeat &&
            control->radio.heartbeat(control->radio.context,frame->token,control->radio_epoch)) {
            (void)release_radio(control); error(control,frame,GP_BAD_SESSION); return;
        }
        control->last_host_ms = control->now_ms;
        reply(control, frame, GP_PONG, 0, 0); return;
    }
    if (frame->type == GP_DISCONNECT) {
        int status = release_radio(control);
        if (status < 0) { error(control, frame, GP_RELEASE_FAILED); return; }
        if (status == GP_RADIO_PENDING) {
            if (control->release_pending && (control->release_request != frame->request || control->release_token != frame->token)) {
                error(control,frame,GP_BAD_MESSAGE); return;
            }
            control->release_pending=1; control->release_token=frame->token; control->release_request=frame->request; return;
        }
        reply(control, frame, GP_RELEASED, 0, 0); control->token = 0; return;
    }
    if (frame->type == GP_PAIR) {
        const int seeded = (control->radio.capabilities & GP_CAP_SEEDED_PAIR) != 0;
        uint8_t epoch[4]; int started;
        if (frame->size != (seeded ? GP_USB_SEED_BYTES : 0)) { error(control, frame, GP_BAD_MESSAGE); return; }
        if (!control->usb_configured) { error(control, frame, GP_POWER_NOT_READY); return; }
        if (control->state != GP_RADIO_OFF) { error(control, frame, GP_BAD_MESSAGE); return; }
        if (!(seeded ? control->radio.pair_seeded != 0 : control->radio.pair != 0) ||
            !control->radio.stop) { error(control, frame, GP_NOT_IMPLEMENTED); return; }
        control->last_host_ms = control->now_ms;
        if (++control->radio_epoch == 0) ++control->radio_epoch;
        control->state = GP_RADIO_PAIRING;
        started = seeded ? control->radio.pair_seeded(control->radio.context, frame->token,
            control->radio_epoch, frame->payload) : control->radio.pair(control->radio.context);
        if (started) {
            /* A failed start may still have powered the radio. Require real teardown. */
            error(control, frame, release_radio(control) ? GP_RELEASE_FAILED : GP_NOT_IMPLEMENTED); return;
        }
        gp_put32(epoch, control->radio_epoch);
        reply(control, frame, GP_PAIR_REPLY, seeded ? epoch : 0, seeded ? 4 : 0); return;
    }
    if (frame->type == GP_CLOCK_QUERY) {
        uint8_t data[8]; uint32_t clock = 0;
        if (control->state != GP_RADIO_PAIRED || !control->radio_epoch) { error(control, frame, GP_CLOCK_NOT_READY); return; }
        if (control->radio.heartbeat && control->radio.heartbeat(control->radio.context,frame->token,control->radio_epoch)) {
            (void)release_radio(control); error(control,frame,GP_BAD_SESSION); return;
        }
        if (!control->radio.read_tsf || control->radio.read_tsf(control->radio.context, &clock)) {
            error(control, frame, GP_NOT_IMPLEMENTED); return;
        }
        control->last_host_ms = control->now_ms;
        gp_put32(data, clock); gp_put32(data + 4, control->radio_epoch);
        reply(control, frame, GP_CLOCK_REPLY, data, sizeof(data)); return;
    }
    /* No firmware update, raw EEPROM/NFC write or arbitrary RPC pass-through. */
    error(control, frame, GP_BAD_MESSAGE);
}
int gp_control_radio_paired(struct gp_control *control, uint32_t token) {
    /* Legacy synchronous backend only; asynchronous owners must supply the epoch. */
    if (!control || (control->radio.capabilities & GP_CAP_SEEDED_PAIR)) return -1;
    return gp_control_radio_paired_epoch(control, token, control->radio_epoch);
}
int gp_control_radio_paired_epoch(struct gp_control *control, uint32_t token, uint32_t epoch) {
    if (!control || !token || token != control->token || !epoch || epoch != control->radio_epoch ||
        control->state != GP_RADIO_PAIRING) return -1;
    control->state = GP_RADIO_PAIRED; return 0;
}
int gp_control_usb_lost(struct gp_control *control) {
    int result;
    if (!control) return -1;
    control->usb_configured = 0; result = release_radio(control);
    control->release_pending=0;
    if (result >= 0) control->token = 0;
    return result;
}
int gp_control_tick(struct gp_control *control, uint32_t now_ms) {
    int result;
    if (!control) return -1;
    control->now_ms = now_ms;
    if (control->radio.poll && control->state != GP_RADIO_OFF) {
        uint32_t epoch=0; enum gp_radio_state state=GP_RADIO_RELEASE_FAILED;
        if (control->radio.poll(control->radio.context,&epoch,&state)) {
            (void)release_radio(control);control->token=0;control->release_pending=0;return -1;
        }
        if (epoch == control->radio_epoch) {
            if (state==GP_RADIO_PAIRED && control->state==GP_RADIO_PAIRING)
                (void)gp_control_radio_paired_epoch(control,control->token,epoch);
            if (state==GP_RADIO_RELEASE_FAILED) control->state=GP_RADIO_RELEASE_FAILED;
            if (state==GP_RADIO_OFF) {
                const struct gp_frame request={GP_DISCONNECT,control->release_token,control->release_request,0,0};
                control->state=GP_RADIO_OFF;
                if (control->release_pending) {
                    if (control->usb_configured && control->token==request.token)
                        reply(control,&request,GP_RELEASED,0,0);
                    control->token=0; control->release_pending=0;
                }
            } else if (state==GP_RADIO_RELEASE_FAILED && control->release_pending) {
                const struct gp_frame request={GP_DISCONNECT,control->release_token,control->release_request,0,0};
                if (control->usb_configured) error(control,&request,GP_RELEASE_FAILED);
                control->release_pending=0;
            }
        }
    }
    if (!control->token || (uint32_t)(now_ms - control->last_host_ms) < GP_HOST_LEASE_MS) return 0;
    result = release_radio(control);
    /* Even a failed physical stop revokes the expired host, without claiming release. */
    control->token = 0;
    control->release_pending=0;
    return result < 0 ? -1 : 0;
}
