// SPDX-License-Identifier: GPL-2.0-or-later
#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>
#include <stdlib.h>

static Result status(Handle service,u32* count,u32* active) {
    u32* cmd=getThreadCommandBuffer();cmd[0]=IPC_MakeHeader(1,0,0);
    Result res=svcSendSyncRequest(service);
    if(R_FAILED(res)) return res;
    *count=cmd[2];*active=cmd[3];return cmd[1];
}
static u32 games(Handle service,u32 index) {
    u32* cmd=getThreadCommandBuffer();cmd[0]=IPC_MakeHeader(2,1,0);cmd[1]=index;
    if(R_FAILED(svcSendSyncRequest(service)) || R_FAILED((Result)cmd[1])) return 0;
    return cmd[2];
}
static Result selectBank(Handle service,u32 index) {
    u32* cmd=getThreadCommandBuffer();cmd[0]=IPC_MakeHeader(3,1,0);cmd[1]=index;
    Result res=svcSendSyncRequest(service);return R_FAILED(res)?res:(Result)cmd[1];
}
static void text(C2D_TextBuf buffer,float x,float y,float scale,u32 color,const char* label) {
    C2D_Text value;C2D_TextParse(&value,buffer,label);C2D_TextOptimize(&value);
    C2D_DrawText(&value,C2D_WithColor,x,y,0,scale,scale,color);
}
int main(void) {
    gfxInitDefault();
    if(!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE)) {gfxExit();return 1;}
    if(!C2D_Init(C2D_DEFAULT_MAX_OBJECTS)) {C3D_Fini();gfxExit();return 1;}
    C2D_Prepare();
    C3D_RenderTarget* top=C2D_CreateScreenTarget(GFX_TOP,GFX_LEFT);
    C3D_RenderTarget* bottom=C2D_CreateScreenTarget(GFX_BOTTOM,GFX_LEFT);
    C2D_TextBuf buffer=C2D_TextBufNew(4096);
    if(!top || !bottom || !buffer) {C2D_Fini();C3D_Fini();gfxExit();return 1;}
    const u32 white=C2D_Color32(255,255,255,255),ink=C2D_Color32(45,65,78,255);
    const u32 aqua=C2D_Color32(0,153,201,255),paper=C2D_Color32(241,246,248,255);
    Handle service=0;u32 count=0,active=0;
    Result res=srvGetServiceHandle(&service,"ds:bank");
    if(R_SUCCEEDED(res)) res=status(service,&count,&active);
    if(count>1024) res=-1;
    u32* entries=R_SUCCEEDED(res)?calloc(count,sizeof(u32)):NULL;
    if(R_SUCCEEDED(res) && !entries) res=-1;
    if(R_SUCCEEDED(res)) for(u32 i=0;i<count;i++) entries[i]=games(service,i);
    u32 selected=active;bool opening=false;
    while(aptMainLoop()) {
        hidScanInput();u32 keys=hidKeysDown();
        if(keys&KEY_B) break;
        if(R_SUCCEEDED(res) && count) {
            if(keys&KEY_DOWN) selected=(selected+1)%count;
            if(keys&KEY_UP) selected=(selected+count-1)%count;
            if(keys&KEY_TOUCH){
                touchPosition touch;hidTouchRead(&touch);
                if(touch.py>=40 && touch.py<200){
                    u32 index=(selected/8)*8+(touch.py-40)/20;
                    if(index<count){selected=index;keys|=KEY_A;}
                }
            }
            if(keys&KEY_A) opening=R_SUCCEEDED(selectBank(service,selected));
        }
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);C2D_TextBufClear(buffer);
        C2D_TargetClear(top,paper);C2D_SceneBegin(top);
        C2D_DrawRectSolid(0,0,0,400,58,aqua);
        text(buffer,26,12,0.9f,white,"HOME CATALOGS");
        text(buffer,26,86,0.55f,ink,"All your games. Separate HOME layouts.");
        text(buffer,26,116,0.5f,ink,"Games and saves stay in their original folders.");
        text(buffer,26,146,0.5f,ink,"Choose a catalog on the Touch Screen.");
        text(buffer,26,192,0.45f,ink,"Up to 240 games per catalog. No SD folder swaps.");
        C2D_TargetClear(bottom,paper);C2D_SceneBegin(bottom);
        C2D_DrawRectSolid(0,0,0,320,33,aqua);
        text(buffer,12,6,0.6f,white,"Choose your HOME catalog");
        if(opening) text(buffer,12,65,0.55f,ink,"Opening selected catalog...");
        else if(R_FAILED(res) || !count) {
            text(buffer,12,65,0.5f,ink,"Open this utility from private");
            text(buffer,12,90,0.5f,ink,"AzaharX's native HOME Menu.");
        } else for(u32 i=(selected/8)*8;i<count && i<(selected/8+1)*8;i++) {
            char label[100];float y=40+(i%8)*20;
            C2D_DrawRectSolid(8,y,0,304,19,i==selected?aqua:white);
            snprintf(label,sizeof(label),"Catalog %lu: %lu games%s",(unsigned long)i+1,
                (unsigned long)entries[i],active==i?"  (current)":"");
            text(buffer,15,y+1,0.47f,i==selected?white:ink,label);
        }
        text(buffer,12,215,0.45f,ink,"D-pad: choose    A: open    B: cancel");
        C3D_FrameEnd(0);
    }
    if(service)svcCloseHandle(service);
    free(entries);C2D_TextBufDelete(buffer);C2D_Fini();C3D_Fini();gfxExit();return 0;
}
