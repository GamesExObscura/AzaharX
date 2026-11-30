/* SPDX-License-Identifier: MPL-2.0 */
#ifndef GP_MEDIA_EGRESS_H
#define GP_MEDIA_EGRESS_H
#include "media_wire.h"
#ifdef __cplusplus
extern "C" {
#endif
#define GP_MEDIA_EGRESS_SLOTS 4u
#define GP_MEDIA_VIDEO_PORT 50120u
#define GP_MEDIA_AUDIO_PORT 50121u
struct gp_media_feedback {
    uint32_t token, epoch, refresh_generation;
    uint8_t fault;
};
struct gp_media_egress_ops {
    void *context;
    int (*authorized)(void *context,uint32_t token,uint32_t epoch);
    int (*clock)(void *context,uint32_t *tsf); /* zero on a live clock sample */
    /* Nonblocking copy to the authenticated peer only. Backend must recheck
     * lease, peer and TSF atomically with final admission. No caller buffers
     * are retained and an accepted packet is not an on-air acknowledgement. */
    int (*send)(void *context,uint16_t port,const struct gp_media_view *view);
};
struct gp_media_egress_slot {
    uint8_t bytes[GP_MEDIA_DATAGRAM_MAX];
    uint32_t deadline, serial, generation;
    uint16_t size;
    uint8_t plane;
};
struct gp_media_egress {
    struct gp_media_receiver receiver;
    struct gp_media_egress_slot queue[GP_MEDIA_EGRESS_SLOTS];
    uint32_t generation, format_stamp, picture_stamp;
    uint16_t next_sequence;
    uint8_t head, count, needs_idr, picture_open, have_format, sequence_valid, chunks, fault;
};
/* Zero initialize. All calls belong to a single task, never an ISR. Stop
 * before replacing the authenticated owner or resetting the USB endpoint. */
int gp_media_egress_start(struct gp_media_egress *,uint32_t token,uint32_t epoch);
void gp_media_egress_stop(struct gp_media_egress *);
int gp_media_egress_feed(struct gp_media_egress *,const struct gp_media_egress_ops *,
                        const uint8_t *,size_t);
/* One dequeue per poll: -1 stopped/fault, 0 idle, 1 admitted, 2 dropped. */
int gp_media_egress_poll(struct gp_media_egress *,const struct gp_media_egress_ops *);
struct gp_media_feedback gp_media_egress_feedback(const struct gp_media_egress *);
#ifdef __cplusplus
}
#endif
#endif
