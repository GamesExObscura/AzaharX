/* SPDX-License-Identifier: MPL-2.0 */
#ifndef GP_MEDIA_WIRE_H
#define GP_MEDIA_WIRE_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Separate byte lane; do not feed these records to the USB control decoder. */
#define GP_MEDIA_WIRE_HEADER 28u
#define GP_MEDIA_DATAGRAM_MAX 1710u
#define GP_MEDIA_WIRE_CAPACITY (GP_MEDIA_WIRE_HEADER + GP_MEDIA_DATAGRAM_MAX)
#define GP_MEDIA_DEADLINE_WINDOW_US 20000u
enum gp_media_plane { GP_MEDIA_VIDEO = 1, GP_MEDIA_AUDIO = 2, GP_MEDIA_FORMAT = 3 };
struct gp_media_view {
    const uint8_t *bytes;
    uint16_t size;
    uint8_t plane;
    uint32_t token, epoch, deadline, serial;
};
/* Called on the owner thread. Return nonzero if copied/consumed; no reentry.
 * A queued RF sender must still check the deadline/epoch again before TX. */
typedef int (*gp_media_admit)(void *context, const struct gp_media_view *datagram);
struct gp_media_receiver {
    uint8_t record[GP_MEDIA_WIRE_CAPACITY];
    size_t used, wanted;
    uint32_t token, epoch, last_serial;
    uint32_t admitted, stale, rejected, busy, video_loss;
    uint8_t has_serial, fault;
};

size_t gp_media_wire_encode(uint8_t *out, size_t capacity, const struct gp_media_view *datagram);
/* Zero initialize before first use. Only the authenticated owner may start
 * or stop it; after reset arm only with a fresh session token/epoch. */
int gp_media_receiver_start(struct gp_media_receiver *receiver, uint32_t token, uint32_t epoch);
void gp_media_receiver_stop(struct gp_media_receiver *receiver);
/* Framing/CRC errors fault this lane until owner reset. Stale/rejected
 * datagrams never reach the callback; backpressure is counted, not retried. */
int gp_media_receiver_feed(struct gp_media_receiver *receiver, const uint8_t *bytes, size_t count,
    uint32_t tsf_now, gp_media_admit admit, void *context);

#ifdef __cplusplus
}
#endif
#endif
