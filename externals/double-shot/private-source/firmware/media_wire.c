/* SPDX-License-Identifier: MPL-2.0 */
#include "media_wire.h"
#include "../bridge_wire.h"
#include <string.h>

_Static_assert(sizeof(struct gp_media_receiver)<=1824u,"Media receiver storage budget exceeded");

static const uint8_t magic[4] = {'G','P','M','1'};

static int size_ok(uint8_t plane, uint16_t size) {
    switch (plane) {
    case GP_MEDIA_VIDEO: return size > 16 && size <= GP_MEDIA_DATAGRAM_MAX;
    case GP_MEDIA_AUDIO: return size == 1544 || size == 1672;
    case GP_MEDIA_FORMAT: return size == 32;
    default: return 0;
    }
}
static int payload_ok(uint8_t plane, uint16_t size, const uint8_t *data) {
    if (!data || !size_ok(plane,size)) return 0;
    switch (plane) {
    case GP_MEDIA_VIDEO:
        return (data[0]&0xfcu)==0xf0u && (data[2]&8u) &&
            (16u+((unsigned)(data[2]&7u)<<8)+data[3])==size;
    case GP_MEDIA_AUDIO:
        return (data[0]&0xf4u)==0x20u && (8u+((unsigned)data[2]<<8)+data[3])==size;
    case GP_MEDIA_FORMAT:
        return data[0]==4 && !data[1] && !data[2] && !data[3];
    default: return 0;
    }
}
static uint32_t crc_bytes(uint32_t value, const uint8_t *p, size_t n) {
    for (; n; --n, ++p) {
        unsigned bit;
        value ^= *p;
        for (bit=0; bit<8; ++bit) value=(value>>1)^(0xedb88320u & (0u-(value&1u)));
    }
    return value;
}
static uint32_t frame_crc(const uint8_t *header, uint16_t size) {
    return ~crc_bytes(crc_bytes(~0u,header,24),header+GP_MEDIA_WIRE_HEADER,size);
}
size_t gp_media_wire_encode(uint8_t *out, size_t capacity, const struct gp_media_view *v) {
    if (!out || !v || !v->token || !v->epoch || capacity < GP_MEDIA_WIRE_HEADER+v->size ||
        !payload_ok(v->plane,v->size,v->bytes)) return 0;
    memcpy(out,magic,4);
    out[4]=1; out[5]=v->plane;
    gp_put16(out+6,v->size);
    gp_put32(out+8,v->token); gp_put32(out+12,v->epoch);
    gp_put32(out+16,v->deadline); gp_put32(out+20,v->serial);
    memcpy(out+GP_MEDIA_WIRE_HEADER,v->bytes,v->size);
    gp_put32(out+24,frame_crc(out,v->size));
    return GP_MEDIA_WIRE_HEADER+v->size;
}
int gp_media_receiver_start(struct gp_media_receiver *r, uint32_t token, uint32_t epoch) {
    if (!r || !token || !epoch || r->token) return 0;
    gp_clear(r,sizeof(*r));
    r->token=token; r->epoch=epoch; r->wanted=GP_MEDIA_WIRE_HEADER;
    return 1;
}
void gp_media_receiver_stop(struct gp_media_receiver *r) {
    gp_clear(r,r?sizeof(*r):0);
}
static void deliver(struct gp_media_receiver *r, uint32_t now, gp_media_admit admit, void *context) {
    const uint8_t *p=r->record;
    struct gp_media_view v;
    uint32_t delta;
    v.bytes=p+GP_MEDIA_WIRE_HEADER; v.size=gp_u16(p+6); v.plane=p[5];
    v.token=gp_u32(p+8); v.epoch=gp_u32(p+12); v.deadline=gp_u32(p+16); v.serial=gp_u32(p+20);
    if (gp_u32(p+24)!=frame_crc(p,v.size) || !payload_ok(v.plane,v.size,v.bytes)) {
        r->fault=1;
        return;
    }
    delta=v.serial-r->last_serial;
    if (v.token!=r->token || v.epoch!=r->epoch || (r->has_serial && (!delta || delta>=0x80000000u))) {
        ++r->rejected;
        return;
    }
    r->last_serial=v.serial; r->has_serial=1;
    if ((uint32_t)(v.deadline-now)>GP_MEDIA_DEADLINE_WINDOW_US) {
        ++r->stale;
        if (v.plane!=GP_MEDIA_AUDIO) ++r->video_loss;
        return;
    }
    if (admit(context,&v)) ++r->admitted;
    else {
        ++r->busy;
        if (v.plane!=GP_MEDIA_AUDIO) ++r->video_loss;
    }
}
int gp_media_receiver_feed(struct gp_media_receiver *r, const uint8_t *bytes, size_t count,
    uint32_t now, gp_media_admit admit, void *context) {
    if (!r || !r->token || r->fault || (!bytes && count) || !admit) return 0;
    while (count) {
        size_t take=r->wanted-r->used;
        if (take>count) take=count;
        memcpy(r->record+r->used,bytes,take);
        r->used+=take; bytes+=take; count-=take;
        if (r->used!=r->wanted) continue;
        if (r->wanted==GP_MEDIA_WIRE_HEADER) {
            const uint8_t *h=r->record;
            uint16_t size=gp_u16(h+6);
            if (memcmp(h,magic,4) || h[4]!=1 || !size_ok(h[5],size)) {
                r->fault=1;
                return 0;
            }
            r->wanted+=size;
        } else {
            deliver(r,now,admit,context);
            if (r->fault) return 0;
            r->used=0; r->wanted=GP_MEDIA_WIRE_HEADER;
        }
    }
    return 1;
}
