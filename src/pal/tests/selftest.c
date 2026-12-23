/* Provenance: original. */
#include "pal.h"
#include <stdio.h>
#include <string.h>
#ifdef PAL_HAVE_SDL2
#include <SDL.h>
static int g_keys, g_keydown; static pal_key g_key;
static void on_key(pal_key k,int down){ g_keys++; g_key=k; g_keydown=down; }
#endif
int main(void){
  if (PAL_Init()!=PAL_OK){printf("PAL_Init failed (headless?)\n");}
  PAL_Srand(1);
  printf("rand=%d time=%.3f\n", PAL_Rand(), PAL_Time_Seconds());
  pal_mode m[8]; int n=PAL_Video_ListModes(m,8);
  printf("modes=%d first=%dx%d\n", n, n?m[0].width:0, n?m[0].height:0);
  { /* Screen Size letterbox present + Blit auto-detect (presentation block).
     * auto-detect (DAT_00692724) is the pinned software-mode value 1; the
     * letterbox present clears the border and places the sub-rect 1:1 (no
     * resampling); scale 1.0 (full present) leaves no letterbox. */
    int ok=1, i;
    uint8_t src[4*2], back[8*4];
    const uint8_t want[8*4]={
      0,0,0,0,0,0,0,0,
      0,0,0xA0,0xA1,0xA2,0xA3,0,0,
      0,0,0xA4,0xA5,0xA6,0xA7,0,0,
      0,0,0,0,0,0,0,0};
    if (PAL_Video_SupportsOverlayBlits()!=1){printf("auto-detect FAIL (got %d)\n",PAL_Video_SupportsOverlayBlits());ok=0;}
    if (PAL_Video_Init(8,4,0)!=PAL_OK){printf("video init FAIL\n");return 1;}
    for (i=0;i<8;i++) src[i]=(uint8_t)(0xA0+i);
    if (PAL_Video_PresentSubRect(src,4,2,2,1,0)!=PAL_OK){printf("present sub-rect FAIL\n");ok=0;}
    if (PAL_Video_ReadPixels(back,8)!=PAL_OK){printf("read pixels FAIL\n");ok=0;}
    else if (memcmp(back,want,sizeof want)!=0){printf("letterbox geometry FAIL\n");ok=0;}
    { uint8_t full[8*4]; int all=1; for(i=0;i<32;i++) full[i]=0x5C;
      PAL_Video_PresentSubRect(full,8,4,0,0,0); PAL_Video_ReadPixels(back,8);
      for(i=0;i<32;i++) if(back[i]!=0x5C) all=0;
      if(!all){printf("full present (scale 1.0) FAIL\n");ok=0;} }
    PAL_Video_Shutdown();
    printf("present letterbox + auto-detect %s\n", ok?"OK":"FAIL");
    if (!ok) return 1; }
  const pal_transport_t *t=PAL_Net_Transport();
  printf("transport=%s maxmsg=%d\n", t?t->name:"(null)", t?t->GetMaxMessageSize():0);
  PAL_Shutdown();
#if defined(__i386__) || defined(__x86_64__)
  { unsigned short base=0x037F; __asm__ __volatile__("fldcw %0" : : "m"(base));
    PAL_FpuBeginRender(); unsigned short b; __asm__ __volatile__("fnstcw %0" : "=m"(b));
    PAL_FpuEndRender();   unsigned short e; __asm__ __volatile__("fnstcw %0" : "=m"(e));
    printf("fpu begin=0x%04X end=0x%04X %s\n", (unsigned)b, (unsigned)e, (b==0x0C7F&&e==0x037F)?"OK":"FAIL");
    if (b!=0x0C7F||e!=0x037F) return 1; }
#endif
  { int ok=1;
    /* Presentation gate (retail DAT_0051b830 analogue): default = retail init 1,
     * setter normalizes any nonzero to 1 (retail reads it as `!= 0`). */
    if (PAL_Present_GetBlitGate()!=1){printf("present gate default FAIL (got %d)\n",PAL_Present_GetBlitGate());ok=0;}
    PAL_Present_SetBlitGate(0); if (PAL_Present_GetBlitGate()!=0){printf("present gate set 0 FAIL\n");ok=0;}
    PAL_Present_SetBlitGate(1); if (PAL_Present_GetBlitGate()!=1){printf("present gate set 1 FAIL\n");ok=0;}
    PAL_Present_SetBlitGate(5); if (PAL_Present_GetBlitGate()!=1){printf("present gate normalize 5 FAIL\n");ok=0;}
    PAL_Present_SetBlitGate(-3); if (PAL_Present_GetBlitGate()!=1){printf("present gate normalize -3 FAIL\n");ok=0;}
    PAL_Present_SetBlitGate(0); if (PAL_Present_GetBlitGate()!=0){printf("present gate set 0 again FAIL\n");ok=0;}
    PAL_Present_SetBlitGate(1); /* restore retail init default */
    printf("present gate default=1 normalize=0/1 %s\n", ok?"OK":"FAIL");
    if (!ok) return 1; }
  { const char *p="pal_write_test.bin"; unsigned char buf[8];
    for (int i=0;i<8;i++) buf[i]=(unsigned char)(i*37);
    pal_file f=PAL_FILE_NONE; size_t sz=0;
    if (PAL_FS_OpenMode(p,&f,&sz,PAL_FS_WRITE)!=PAL_OK){printf("fs open-write FAIL\n");return 1;}
    size_t w=PAL_FS_Write(f,buf,sizeof buf); PAL_FS_Close(f);
    void *rd=0; size_t rsz=0;
    if (PAL_FS_LoadFile(p,&rd,&rsz)!=PAL_OK){printf("fs load FAIL\n");return 1;}
    int ok=(w==sizeof buf)&&(rsz==sizeof buf)&&memcmp(rd,buf,sizeof buf)==0;
    printf("fs write wrote=%zu readback=%zu %s\n", w, rsz, ok?"OK":"FAIL");
    PAL_FS_FreeFile(rd);
    /* rename replaces an existing file, and a missing source changes nothing */
    { const char *q="pal_write_test.new"; unsigned char two[2]={7,9}; void *r2=0; size_t n2=0;
      if (PAL_FS_OpenMode(q,&f,&sz,PAL_FS_WRITE)!=PAL_OK) return 1;
      PAL_FS_Write(f,two,sizeof two); PAL_FS_Close(f);
      ok = ok && PAL_FS_Rename(q,p)==PAL_OK && !PAL_FS_Exists(q);
      ok = ok && PAL_FS_Rename(q,p)!=PAL_OK;
      ok = ok && PAL_FS_LoadFile(p,&r2,&n2)==PAL_OK && n2==2 && memcmp(r2,two,2)==0;
      printf("fs rename replaces %s\n", ok?"OK":"FAIL");
      PAL_FS_FreeFile(r2); }
    remove(p);
    if (!ok) return 1; }
  { /* UDP seam smoke (pal.h §8b): proves PAL_UDP_* links from libpal.a and a
       caller-owned socket can be opened/bound/closed with no global state.
       Skips (not fails) if the platform denies sockets. */
    pal_udp_socket s; int port=0;
    if (PAL_UDP_Open(&s)!=PAL_OK){printf("udp seam SKIP (no sockets)\n");}
    else {
      int ok = (PAL_UDP_Bind(&s,0,&port)==PAL_OK && port>0);
      pal_udp_addr a; ok = ok && PAL_UDP_SetAddr(&a,"127.0.0.1",port)==PAL_OK;
      ok = ok && PAL_UDP_AddrPort(&a)==port;
      PAL_UDP_Close(&s);
      printf("udp seam open/bind(%d)/close %s\n", port, ok?"OK":"FAIL");
      if (!ok) return 1;
    } }
#ifdef PAL_HAVE_SDL2
  { /* the focus goes while a button is down: it is let go, once, and nothing else is */
    SDL_Event e; int ok;
    PAL_Input_Init(); PAL_Input_SetKeyHandler(on_key);
    memset(&e,0,sizeof e); e.type=SDL_MOUSEBUTTONDOWN; e.button.button=SDL_BUTTON_LEFT; SDL_PushEvent(&e);
    memset(&e,0,sizeof e); e.type=SDL_WINDOWEVENT; e.window.event=SDL_WINDOWEVENT_FOCUS_LOST; SDL_PushEvent(&e); SDL_PushEvent(&e);
    PAL_Input_Pump();
    ok = g_keys==2 && g_key==PAL_KEY_MOUSE1 && g_keydown==0;
    printf("mouse button let go with the focus %s\n", ok?"OK":"FAIL");
    PAL_Input_Shutdown();
    if (!ok) return 1; }
#endif
  printf("PAL link OK\n"); return 0; }
