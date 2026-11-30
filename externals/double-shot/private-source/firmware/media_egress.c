/* SPDX-License-Identifier: MPL-2.0 */
#include "media_egress.h"
#include "../bridge_wire.h"
#include <string.h>

_Static_assert(sizeof(struct gp_media_egress)<=8900u,"Media egress RAM budget exceeded");

int gp_media_egress_start(struct gp_media_egress *e,uint32_t token,uint32_t epoch) {
    if (!e || !gp_media_receiver_start(&e->receiver,token,epoch)) return 0;
    e->needs_idr=1;
    return 1;
}
void gp_media_egress_stop(struct gp_media_egress *e) { gp_clear(e,e?sizeof(*e):0); }
struct gp_media_feedback gp_media_egress_feedback(const struct gp_media_egress *e) {
    struct gp_media_feedback result={0};
    if (e) {
        result.token=e->receiver.token; result.epoch=e->receiver.epoch;
        result.refresh_generation=e->generation; result.fault=e->fault;
    }
    return result;
}
static void lost_video(struct gp_media_egress *e) {
    ++e->generation;
    e->needs_idr=1; e->picture_open=0; e->sequence_valid=0; e->have_format=0; e->chunks=0;
}
static int checked_clock(struct gp_media_egress *e,const struct gp_media_egress_ops *o,uint32_t *now) {
    if (!e || !e->receiver.token) return 0;
    if (!o || !o->authorized || !o->clock || !o->send ||
        !o->authorized(o->context,e->receiver.token,e->receiver.epoch) || o->clock(o->context,now)) {
        gp_media_egress_stop(e);
        return 0;
    }
    return !e->fault;
}
static int enqueue(void *p,const struct gp_media_view *v) {
    struct gp_media_egress *e=p;
    struct gp_media_egress_slot *slot;
    if (e->count==GP_MEDIA_EGRESS_SLOTS) return 0;
    slot=&e->queue[(e->head+e->count)%GP_MEDIA_EGRESS_SLOTS];
    memcpy(slot->bytes,v->bytes,v->size);
    slot->deadline=v->deadline; slot->serial=v->serial; slot->generation=e->generation;
    slot->plane=v->plane; slot->size=v->size;
    ++e->count;
    return 1;
}
int gp_media_egress_feed(struct gp_media_egress *e,const struct gp_media_egress_ops *o,
                         const uint8_t *data,size_t count) {
    uint32_t now, loss;
    if (!checked_clock(e,o,&now)) return 0;
    loss=e->receiver.video_loss;
    if (!gp_media_receiver_feed(&e->receiver,data,count,now,enqueue,e)) {
        e->fault=1;
        lost_video(e);
        gp_clear(e->queue,sizeof(e->queue));
        e->head=e->count=0;
        return 0;
    }
    if (loss!=e->receiver.video_loss) lost_video(e);
    return 1;
}
static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}
static int video_ready(struct gp_media_egress *e,const uint8_t *p) {
    const unsigned begin=p[2]&0x40u, init=p[2]&0x80u, idr=p[8]==0x80u;
    const unsigned chunk_end=(p[2]&0x20u)!=0, end=(p[2]&0x10u)!=0;
    const unsigned chunks=(begin?0u:e->chunks)+chunk_end;
    const uint16_t seq=(uint16_t)(((uint16_t)(p[0]&3u)<<8)|p[1]);
    const uint32_t stamp=be32(p+4);
    if (!e->picture_open && e->needs_idr && !(begin && init && idr)) return 0;
    if (begin && init && idr && e->have_format && stamp==e->format_stamp) {
        /* The host can abandon an incomplete picture before receiving loss
         * feedback. The new format + initialization IDR resets that chain. */
        e->picture_open=0; e->sequence_valid=0; e->needs_idr=1;
    }
    if ((e->sequence_valid && seq!=e->next_sequence) ||
        (end!=0)!=(chunks==5u) || (end && !chunk_end) ||
        (begin ? (e->picture_open || !e->have_format || stamp!=e->format_stamp)
               : (!e->picture_open || stamp!=e->picture_stamp || (e->needs_idr && !idr)))) {
        lost_video(e);
        return 0;
    }
    return 1;
}
int gp_media_egress_poll(struct gp_media_egress *e,const struct gp_media_egress_ops *o) {
    uint32_t now;
    int submitted=0;
    struct gp_media_egress_slot *s;
    struct gp_media_view v;
    if (!checked_clock(e,o,&now)) return -1;
    if (!e->count) return 0;
    s=&e->queue[e->head];
    v=(struct gp_media_view){s->bytes,s->size,s->plane,e->receiver.token,e->receiver.epoch,s->deadline,s->serial};
    if (s->plane==GP_MEDIA_AUDIO || s->generation==e->generation) {
        if ((uint32_t)(s->deadline-now)>GP_MEDIA_DEADLINE_WINDOW_US) {
            if (s->plane!=GP_MEDIA_AUDIO) lost_video(e);
        } else if (s->plane!=GP_MEDIA_VIDEO || video_ready(e,s->bytes)) {
            submitted=o->send(o->context,s->plane==GP_MEDIA_VIDEO?GP_MEDIA_VIDEO_PORT:GP_MEDIA_AUDIO_PORT,&v)>0;
            if (s->plane!=GP_MEDIA_AUDIO && !submitted) lost_video(e);
            if (submitted && s->plane==GP_MEDIA_FORMAT) {
                e->format_stamp=gp_u32(s->bytes+8); e->have_format=1;
            } else if (submitted && s->plane==GP_MEDIA_VIDEO) {
                e->next_sequence=(uint16_t)(((((unsigned)(s->bytes[0]&3u)<<8)|s->bytes[1])+1u)&1023u);
                e->sequence_valid=1;
                e->picture_stamp=be32(s->bytes+4);
                e->picture_open=(s->bytes[2]&0x10u)==0;
                if (s->bytes[2]&0x40u) e->chunks=0;
                if (s->bytes[2]&0x20u) ++e->chunks;
                if (!e->picture_open) e->needs_idr=0;
            }
        }
    }
    gp_clear(s,sizeof(*s));
    e->head=(uint8_t)((e->head+1u)%GP_MEDIA_EGRESS_SLOTS); --e->count;
    return submitted?1:2;
}
