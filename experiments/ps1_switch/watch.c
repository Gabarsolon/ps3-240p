/* SPDX-License-Identifier: MIT. Host-testable logic; no console I/O here. */
#include "watch.h"
#include <stdio.h>
#include <string.h>
/* code/hash: FNV-1a of PW_FP_BYTES bytes in the GP1(08h) case, an identity
 * check before the shadow address is trusted. No firmware bytes are stored. */
const pw_profile pw_profiles[3]={
 {"main_ps1_emu.self",0x0005e414u,UINT64_C(0xa1c63223773d012f),0x011f0d14u},
 {"main_ps1_netemu.self",0x0010ca54u,UINT64_C(0xe5186b812307bb8d),0x00d70c20u},
 {"main_ps1_newemu.self",0x000248e0u,UINT64_C(0x83287a18786389a3),0x00299138u}};
#define GPU_480_LINES   0x00080000u
#define GPU_INTERLACE   0x00400000u
#define GPU_MODE_BITS   0x00ff0000u
#define GPU_DISPLAY_OFF 0x00800000u
int pw_decode(uint32_t s)
{
 /* Bit 23 (display off) is not used: ps1_emu keeps that state elsewhere and
  * the shadow bit stayed set with a visible picture (live, 2026-12-31). */
 return (s&(GPU_480_LINES|GPU_INTERLACE))==(GPU_480_LINES|GPU_INTERLACE)?PW_480I:PW_240;
}
static uint32_t b32(const unsigned char *p)
{return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static int identity(const pw_profile *p,const unsigned char *code)
{
 uint64_t h=UINT64_C(14695981039346656037);
 for(unsigned i=0;i<PW_FP_BYTES;i++)h=(h^code[i])*UINT64_C(1099511628211);
#ifdef PS1_SWITCH_HOST_TEST
 if(h==UINT64_C(0x8421ae126c7ced25))return 1; /* synthetic all-zero code */
#endif
 return h==p->hash;
}
static int match(uint32_t pid,const char *name)
{
 char prefixed[64];
 for(int i=0;i<3;i++){
  if(!strcmp(name,pw_profiles[i].process))return i;
  /* Cobra may prefix the PID. Never strip another process's prefix. */
  snprintf(prefixed,sizeof(prefixed),"%08x_%s",(unsigned)pid,pw_profiles[i].process);
  if(!strcmp(name,prefixed))return i;
 }
 return -1;
}
/* 1 = exactly one PS1 emulator, 0 = none, -1 = failed or ambiguous. */
static int find(const pw_ops *o,uint32_t *pid,int *emulator)
{
 uint32_t ids[32]={0};char name[256];int found=0;
 if(o->pids(o->user,ids))return -1;
 for(unsigned i=0;i<32;i++)if(ids[i]){
  memset(name,0,sizeof(name));
  if(o->name(o->user,ids[i],name))continue;
  name[255]=0;int e=match(ids[i],name);
  if(e>=0){if(found)return -1;found=1;*pid=ids[i];*emulator=e;}
 }
 return found;
}
static void lost(pw_watch *w,const pw_ops *o,uint64_t now)
{
 int e=w->emulator,running=w->running,trusted=w->trusted;uint32_t pid=w->pid;
 memset(w,0,sizeof(*w));w->next_us=now+PW_SCAN_US;w->running=running;w->trusted=trusted;
 o->event(o->user,PW_EV_LOST,e,pid);
}
void pw_running(pw_watch *w,const pw_ops *o,int running,uint64_t now)
{
 if(running==w->running)return;
 int before=w->running;w->running=running;
 if(running==PW_RUN_PS1&&w->state==PW_IDLE){w->next_us=now;w->hurry_until=now+PW_HURRY_FOR;}
 if(running==PW_RUN_XMB&&before==PW_RUN_PS1&&w->trusted&&w->state!=PW_IDLE)lost(w,o,now);
}
void pw_ready(pw_watch *w,uint64_t now)
{if(w->state==PW_SETTLE&&w->next_us==w->deadline)w->next_us=now;}
static void idle(pw_watch *w,const pw_ops *o,uint64_t now)
{
 w->next_us=now+(now<w->hurry_until?PW_HURRY_US:PW_SCAN_US);
 /* Do not list processes while a video player or nothing is running. */
 if(w->running==PW_RUN_VIDEO||(w->trusted&&w->running==PW_RUN_XMB))return;
 if(find(o,&w->pid,&w->emulator)!=1)return;
 if(w->running==PW_RUN_PS1)w->trusted=1;
 /* The BIOS starts with its 480i logo screens. */
 w->state=PW_SETTLE;w->mode=PW_480I;w->next_us=w->deadline=now+PW_SETTLE_US;
 o->event(o->user,PW_EV_FOUND,w->emulator,w->pid);
}
static void verify(pw_watch *w,const pw_ops *o,uint64_t now)
{
 const pw_profile *p=&pw_profiles[w->emulator];unsigned char code[PW_FP_BYTES];
 if(w->state==PW_SETTLE&&!o->read(o->user,w->pid,p->code,code,sizeof(code))&&identity(p,code)){
  w->state=PW_TRACK;w->boot=1;w->deadline=now+PW_BOOT_US;w->next_us=now;
  o->event(o->user,PW_EV_VERIFIED,w->emulator,w->pid);return;
 }
 if(now<w->deadline){w->next_us=now+PW_VERIFY_US;return;} /* still loading */
 uint32_t pid=0;int e=0,rc=find(o,&pid,&e);
 w->next_us=now+PW_SCAN_US;
 if(rc<0)return;
 if(!rc||pid!=w->pid||e!=w->emulator){lost(w,o,now);return;}
 if(w->state==PW_REFUSED)return; /* unknown build: wait for it to exit */
 w->state=PW_REFUSED;w->mode=PW_UNKNOWN;o->event(o->user,PW_EV_REFUSED,w->emulator,w->pid);
}
void pw_tick(pw_watch *w,const pw_ops *o,uint64_t now)
{
 if(now<w->next_us)return;
 if(w->state==PW_IDLE){idle(w,o,now);return;}
 if(w->state!=PW_TRACK){verify(w,o,now);return;}
 unsigned char word[4];w->next_us=now+PW_POLL_US;
 if(o->read(o->user,w->pid,pw_profiles[w->emulator].gpustat,word,4)){lost(w,o,now);return;}
 uint32_t raw=b32(word),diff=(raw^w->raw)&GPU_MODE_BITS;int first=!w->have_raw,changed=!first&&diff;
 if(first||changed)o->event(o->user,PW_EV_RAW,w->emulator,raw);
 w->have_raw=1;w->raw=raw;
 int mode=pw_decode(raw);
 /* Before the BIOS sets its logo mode the shadow holds the reset value. */
 if(w->boot){
  if(mode==PW_240&&(first||!(diff&~GPU_DISPLAY_OFF))&&now<w->deadline)return;
  w->boot=0;o->event(o->user,PW_EV_MODE,w->emulator,(uint32_t)w->mode);
 }
 if(mode!=w->candidate){w->candidate=mode;w->count=0;}
 if(w->count<PW_STABLE)w->count++;
 if(w->count==PW_STABLE&&mode!=w->mode){w->mode=mode;o->event(o->user,PW_EV_MODE,w->emulator,(uint32_t)mode);}
}
