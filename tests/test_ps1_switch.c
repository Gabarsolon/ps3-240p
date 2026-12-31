/* SPDX-License-Identifier: MIT. Synthetic process memory, no console access. */
#include "../experiments/ps1_switch/watch.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {
 uint32_t pid,stat;int emulator,bad_code,dead,prefix;
 unsigned scans,reads,events[8];uint32_t last[8];
} fixture;
static int pids(void *u,uint32_t ids[32]){fixture *f=u;f->scans++;ids[3]=7;ids[9]=f->pid;return 0;}
static int name(void *u,uint32_t pid,char out[256])
{
 fixture *f=u;
 if(pid!=f->pid)snprintf(out,256,"%s","main_vsh.self");
 else if(f->prefix)snprintf(out,256,"%08x_%s",(unsigned)pid,pw_profiles[f->emulator].process);
 else snprintf(out,256,"%s",pw_profiles[f->emulator].process);
 return 0;
}
static void put(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(24-8*i));}
static int read_process(void *u,uint32_t pid,uint32_t at,void *out,unsigned n)
{
 fixture *f=u;f->reads++;if(f->dead||pid!=f->pid)return -3;
 const pw_profile *p=&pw_profiles[f->emulator];
 if(at==p->code){assert(n==PW_FP_BYTES);memset(out,0,n);((unsigned char *)out)[9]=(unsigned char)f->bad_code;return 0;}
 assert(at==p->gpustat&&n==4);put(out,f->stat);return 0;
}
static void event(void *u,int kind,int emulator,uint32_t value)
{fixture *f=u;(void)emulator;f->events[kind]++;f->last[kind]=value;}
/* PS1 GP1(08h) value to GPUSTAT, per the public PS1 GPU documentation. */
static uint32_t gp1_08(uint32_t v){return (v&0x3f)<<17|(v&0x40)<<10;}
int main(void)
{
 assert(pw_decode(gp1_08(0x01))==PW_240);  /* 320x240 */
 assert(pw_decode(gp1_08(0x27))==PW_480I); /* 640x480i */
 assert(pw_decode(gp1_08(0x2f))==PW_480I); /* PAL 640x480i */
 assert(pw_decode(gp1_08(0x21))==PW_240);  /* interlaced, 240-line framebuffer */
 assert(pw_decode(gp1_08(0x05))==PW_240);  /* 480 bit without interlace */
 /* Bit 23 stays set in the shadow. Live GT2 PAL menu values, 2026-12-31. */
 assert(pw_decode(gp1_08(0x01)|0x00800000)==PW_240);
 assert(pw_decode(0x1cde208a)==PW_480I&&pw_decode(0x9cd9008a)==PW_480I&&pw_decode(0x1cdc202c)==PW_480I);
 for(int e=0;e<3;e++){
  /* Without the VSH signal: slow scans, and no early memory reads. */
  fixture f={0};pw_watch w={.running=PW_RUN_UNKNOWN};pw_ops o={pids,name,read_process,event,&f};uint64_t t=0;
  f.emulator=e;f.prefix=e&1;f.stat=gp1_08(1);
  for(;t<UINT64_C(20000000);t+=20000)pw_tick(&w,&o,t);
  assert(f.scans==4&&!f.reads&&!f.events[PW_EV_FOUND]&&w.mode==PW_UNKNOWN);
  f.pid=42;uint64_t start=t;
  for(;!f.events[PW_EV_FOUND];t+=20000)pw_tick(&w,&o,t);
  uint64_t seen=t;assert(seen-start<=PW_SCAN_US+20000&&w.mode==PW_480I); /* boot logo */
  for(;t<seen+PW_SETTLE_US-40000;t+=20000)pw_tick(&w,&o,t);
  assert(!f.reads);for(unsigned i=0;i<350;i++,t+=20000)pw_tick(&w,&o,t);
  assert(f.events[PW_EV_VERIFIED]==1&&w.mode==PW_240&&w.state==PW_TRACK);
  /* Changes count after two equal samples; one odd sample does not. */
  unsigned modes=f.events[PW_EV_MODE];
  f.stat=gp1_08(0x27);pw_tick(&w,&o,t+=PW_POLL_US);f.stat=gp1_08(1);
  for(unsigned i=0;i<5;i++)pw_tick(&w,&o,t+=PW_POLL_US);
  assert(f.events[PW_EV_MODE]==modes);
  f.stat=gp1_08(0x27);for(unsigned i=0;i<PW_STABLE;i++)pw_tick(&w,&o,t+=PW_POLL_US);
  assert(f.events[PW_EV_MODE]==modes+1&&f.last[PW_EV_MODE]==PW_480I&&w.mode==PW_480I);
  f.stat=gp1_08(1);for(unsigned i=0;i<PW_STABLE;i++)pw_tick(&w,&o,t+=PW_POLL_US);
  assert(f.events[PW_EV_MODE]==modes+2&&w.mode==PW_240);
  /* Exit: reads stop at once. */
  f.dead=1;pw_tick(&w,&o,t+=PW_POLL_US);assert(f.events[PW_EV_LOST]==1&&w.state==PW_IDLE&&w.mode==PW_UNKNOWN);
  f.pid=0;unsigned reads=f.reads;for(unsigned i=0;i<100;i++)pw_tick(&w,&o,t+=PW_POLL_US);assert(f.reads==reads);
  /* Unknown emulator build: refused, no mode, never polled. */
  fixture g={0};pw_watch x={.running=PW_RUN_UNKNOWN};o.user=&g;g.emulator=e;g.pid=9;g.bad_code=1;
  for(t=0;t<UINT64_C(60000000);t+=20000)pw_tick(&x,&o,t);
  assert(g.events[PW_EV_REFUSED]==1&&g.reads==1&&!g.events[PW_EV_RAW]&&x.mode==PW_UNKNOWN);
  /* With the VSH signal: found at once, read as soon as the game is visible. */
  fixture h={0};pw_watch v={.running=PW_RUN_UNKNOWN};o.user=&h;h.emulator=e;h.bad_code=1;h.stat=0x14802000;
  for(t=0;t<UINT64_C(7000000);t+=20000){pw_running(&v,&o,PW_RUN_XMB,t);pw_tick(&v,&o,t);}
  pw_running(&v,&o,PW_RUN_PS1,t);pw_tick(&v,&o,t);assert(!h.events[PW_EV_FOUND]); /* signal before the process */
  h.pid=77;start=t;for(;!h.events[PW_EV_FOUND];t+=20000)pw_tick(&v,&o,t);
  assert(t-start<=PW_HURRY_US+20000&&v.mode==PW_480I&&v.trusted&&!h.reads);
  pw_ready(&v,t);pw_tick(&v,&o,t);assert(h.reads==1&&!h.events[PW_EV_REFUSED]); /* code not loaded yet */
  h.bad_code=0;for(unsigned i=0;i<15;i++){t+=20000;pw_ready(&v,t);pw_tick(&v,&o,t);}
  assert(h.events[PW_EV_VERIFIED]==1&&v.mode==PW_480I&&!h.events[PW_EV_MODE]); /* reset value ignored */
  /* GT2 NTSC boot, live 2026-12-31: 0, reset value with display off, logo two
   * seconds later, then a one-sample GPU reset before the game. */
  h.stat=0;for(unsigned i=0;i<16;i++)pw_tick(&v,&o,t+=20000);
  h.stat=0x1c802000;for(unsigned i=0;i<82;i++)pw_tick(&v,&o,t+=20000);
  assert(v.mode==PW_480I&&!h.events[PW_EV_MODE]);
  h.stat=0xbace020a;for(unsigned i=0;i<100;i++)pw_tick(&v,&o,t+=20000);
  h.stat=0xba800000;pw_tick(&v,&o,t+=20000);
  h.stat=0x1cce2000;for(unsigned i=0;i<100;i++)pw_tick(&v,&o,t+=20000);
  assert(v.mode==PW_480I&&h.events[PW_EV_MODE]==1);
  h.stat=gp1_08(1);for(unsigned i=0;i<PW_STABLE;i++)pw_tick(&v,&o,t+=20000);assert(v.mode==PW_240);
  /* Quit: the XMB signal is enough. Then no process scans on the XMB, for a
   * video player, or twice as fast for a PS3 game. */
  pw_running(&v,&o,PW_RUN_XMB,t);assert(h.events[PW_EV_LOST]==1&&v.mode==PW_UNKNOWN);
  h.pid=0;unsigned scans=h.scans;for(unsigned i=0;i<1000;i++)pw_tick(&v,&o,t+=20000);assert(h.scans==scans);
  pw_running(&v,&o,PW_RUN_VIDEO,t);for(unsigned i=0;i<1000;i++)pw_tick(&v,&o,t+=20000);assert(h.scans==scans);
  pw_running(&v,&o,PW_RUN_PS3,t);for(unsigned i=0;i<1000;i++)pw_tick(&v,&o,t+=20000);assert(h.scans-scans<=5);
  /* PSP or another process under the same signal: fast scans are bounded. */
  scans=h.scans;pw_running(&v,&o,PW_RUN_XMB,t);pw_running(&v,&o,PW_RUN_PS1,t);
  for(unsigned i=0;i<3000;i++)pw_tick(&v,&o,t+=20000);assert(h.scans-scans<=32&&v.mode==PW_UNKNOWN);
 }
 puts("ps1 switch watcher: ok");return 0;
}
