// SPDX-License-Identifier: MIT
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
// Protocol 5: bounded video pieces allow complete audio records between pieces.
// Each USB record has its own CRC; the picture CRC also validates reassembly.
#define VF_RECORD_TYPE 10u
#define VF_HEADER_BYTES 12u
#define VF_DATA_BYTES 768u
#define VF_MAX_BYTES (VF_HEADER_BYTES + VF_DATA_BYTES)
#define VF_MAX_PICTURE 65536u
static inline uint32_t vf_u32(const uint8_t* p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static inline void vf_put32(uint8_t* p,uint32_t n){for(unsigned i=0;i<4;++i)p[i]=(uint8_t)(n>>(8*i));}
typedef struct {
    void* context;
    uint8_t* (*reserve)(void*,uint32_t,uint32_t,void**);
    void (*commit)(void*,void*,uint32_t);
    void (*cancel)(void*,void*);
    uint8_t* data;void* lease;uint32_t sequence,total,used,crc;
} video_fragments_t;
static inline void vf_cancel(video_fragments_t* a){
    if(a->lease)a->cancel(a->context,a->lease);
    a->data=NULL;a->lease=NULL;a->total=a->used=0;
}
// -1 rejects and cancels, 0 waits, 1 commits one complete picture.
static inline int vf_feed(video_fragments_t* a,uint32_t sequence,const uint8_t* p,size_t size){
    if(size<=VF_HEADER_BYTES||size>VF_MAX_BYTES){vf_cancel(a);return -1;}
    const uint32_t total=vf_u32(p),offset=vf_u32(p+4),crc=vf_u32(p+8);
    const size_t count=size-VF_HEADER_BYTES;
    if(total<25||total>VF_MAX_PICTURE||offset>=total||count>total-offset){vf_cancel(a);return -1;}
    if(!offset){
        vf_cancel(a);a->sequence=sequence;a->total=total;a->crc=crc;
        a->data=a->reserve(a->context,sequence,total,&a->lease);
        if(!a->data||!a->lease){vf_cancel(a);return -1;}
    }
    if(!a->data||sequence!=a->sequence||total!=a->total||offset!=a->used||crc!=a->crc){vf_cancel(a);return -1;}
    memcpy(a->data+offset,p+VF_HEADER_BYTES,count);a->used+=(uint32_t)count;
    if(a->used==a->total){void* lease=a->lease;a->lease=NULL;a->data=NULL;a->commit(a->context,lease,a->crc);a->used=a->total=0;return 1;}
    return 0;
}
