/* SPDX-License-Identifier: MIT. Changes the SD timing tables (RAM only) and
 * asks the VSH display functions to apply them. The emulator is not touched.
 * Starts from stock or CRT Toolset 240p/288p on an interlaced AV MULTI output. */
#include "auto.h"
#include "../../app/source/lv1_patch.h"
#include "../../plugin/vsh_video.h"
#ifndef PS1_AUTO_HOST_TEST
#include <sys/file.h>
#include <sys/timer.h>
#include <ppu-lv2.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#define POLL_US 5000
#define WAIT_US 800000
static patch_context patch;
static pc_control control;
static uint32_t entry_format,entry_pitch; /* surface before our temporary change */
static vsh_video_state owner;             /* output of the last display owner */
static int have_owner;
static uint32_t (*running_mode)(void);
static int pal,head; /* pal: live region; head: analog output, fixed at game start */
static int (*update)(unsigned,uint32_t,uint32_t,uint32_t,uint32_t,void *,int);
static void (*logger)(const char *,uint32_t);
static void note(const char *s,uint32_t v){if(logger)logger(s,v);}
static int fail(const char *why){note(why,UINT32_MAX);return -1;}
#ifndef PS1_AUTO_HOST_TEST
static uint64_t read_ram(void *u,uint64_t a){(void)u;lv2syscall3(8,0x7777,0x1008,a);return_to_user_prog(uint64_t);}
static void write_ram(void *u,uint64_t a,uint64_t v){(void)u;lv2syscall4(8,0x7777,0x1009,a,v);}
static int flag(const char *p){sysFSStat s;return !sysLv2FsStat(p,&s);}
static void wait_us(unsigned us){sys_timer_usleep(us);}
#endif
static int query(vsh_video_state *s)
{
 static vsh_video_state last;
 if(vsh_video_query(s))return -1;
 if(memcmp(s,&last,sizeof(last))){
  char line[96];last=*s;
  snprintf(line,sizeof(line),"output res=%u scan=%u mode=%x format=%x pitch=%x state=%d",
   s->raw[8],s->raw[9],(unsigned)s->mode,(unsigned)s->format,(unsigned)s->pitch,s->state);
  note(line,s->flags);
 }
 return 0;
}
/* Interlaced 480i/576i on AV MULTI. HDMI (connector 5) is never touched. */
static int sd_output(const vsh_video_state *s)
{return (s->raw[8]==4||s->raw[8]==5)&&s->raw[9]==1&&(s->flags&0xff)&&(s->flags&0xff)!=5&&s->pitch&&s->pitch<=32768;}
static int stock_raster(const patch_cached_head *h)
{
 if(h->state!=2)return 0;
 for(int p=pal?2:0;p<(pal?4:2);p++)if(!memcmp(h->raster,patch.stock+p*10+3,7*sizeof(uint64_t)))return 1;
 return pal&&!memcmp(h->raster,patch.stock+PAL_SPECIAL_RASTER_INDEX,7*sizeof(uint64_t));
}
/* The HDMI head can stay marked active with an old mode on this console, so
 * select the one head that shows the expected SD timing of this family. */
static int find_head(int low)
{
 patch_cached_video v;
 if(patch_read_cached_video(&patch,&v))return -1;
 int a=low?patch_candidate_on_head(&patch,&v,pal,0):stock_raster(&v.head[0]);
 int b=low?patch_candidate_on_head(&patch,&v,pal,1):stock_raster(&v.head[1]);
 return a==b?-1:b;
}
static int head_is(int want_low)
{
 patch_cached_video v;
 if(patch_read_cached_video(&patch,&v))return 0;
 return want_low?patch_candidate_on_head(&patch,&v,pal,head):stock_raster(&v.head[head]);
}
static int wait_head(int want_low)
{for(int i=0;i<WAIT_US/POLL_US;i++){wait_us(POLL_US);if(head_is(want_low))return 0;}return -1;}
static int submit(const vsh_video_state *s,uint32_t flags,uint32_t format,uint32_t pitch)
{int rc=update(0,flags,s->mode,format,pitch,0,1);note("submit",(uint32_t)rc);return rc;}
/* Put the surface description back and confirm it. */
static int surface_back(const vsh_video_state *s,uint32_t flags)
{
 vsh_video_state now;
 for(int tries=0;tries<3;tries++){
  for(int i=0;i<WAIT_US/POLL_US;i++){if(!vsh_video_query(&now)&&!now.state)break;wait_us(POLL_US);}
  if(now.format==s->format&&now.pitch==s->pitch&&tries)return 0;
  (void)submit(s,flags,s->format,s->pitch);
  for(int i=0;i<WAIT_US/POLL_US;i++){
   if(!vsh_video_query(&now)&&!now.state&&now.format==s->format&&now.pitch==s->pitch)return 0;
   wait_us(POLL_US);
  }
 }
 return fail("surface_not_confirmed");
}
/* The same mode again is ignored by the AV manager, so change one surface
 * field and change it back. The first request reprograms the timing.
 * 0: pixel format XRGB (5) -> XBGR (3), as CRT Toolset does; no black picture.
 * 1: pitch + 1024.
 * 2: refresh flag (VSH 0x37301c: 0x10000000). It restarts the video output, so
 *    the screen goes black for a moment (live, 2026-12-31). Last resort. */
static int reprogram(const vsh_video_state *s,int want_low)
{
 static const char *const names[3]={"applied_by_format","applied_by_pitch","applied_by_refresh"};
 uint32_t flags=s->flags&~0x10000000u;
 for(int way=0;way<3;way++){
  if(way==0&&s->format!=5)continue;
  if(patch_invalidate_head(&patch,head))return fail("head_not_available");
  int rc=submit(s,way==2?flags|0x10000000u:flags,way==0?3u:s->format,way==1?s->pitch+1024u:s->pitch);
  int live=rc>=0&&!wait_head(want_low);
  if(way<2&&surface_back(s,flags))return -1;
  if(live&&head_is(want_low)){note(names[way],(uint32_t)head);return 0;}
 }
 return fail("timing_not_applied");
}
static int moved(void *u)
{
 (void)u;vsh_video_state s;
 if(!have_owner)return 1;
 return !query(&s)&&!s.state&&(s.mode!=owner.mode||s.pitch!=owner.pitch||s.flags!=owner.flags||s.raw[8]!=owner.raw[8]);
}
static int timing_base(void *u)
{
 (void)u;vsh_video_state s;
 /* 240p_app.active is not checked: a PS1 game is running, so CRT Toolset is
  * not. The app can leave a stale flag behind (live, 2026-12-31). */
 if(query(&s)||s.state)return PC_WAIT;
 if(!sd_output(&s))return fail("output_is_not_480i_576i_on_AV_MULTI");
 pal=s.raw[8]==5;entry_format=s.format;entry_pitch=s.pitch;
 if(patch_resolve(&patch)||patch_snapshot(&patch))return fail(patch.error);
 for(int family=0;family<2;family++){
  int state=patch_state(&patch,family);
  if(state!=STATE_STOCK&&state!=STATE_PATCHED)return fail("special_timing_is_active");
 }
 int low=patch_state(&patch,pal)==STATE_PATCHED;
 if((head=find_head(low))<0)return fail("no_single_SD_head");
 note("base_240p",(uint32_t)low);return low;
}
/* Make the output use the timing tables as they are now. */
static int show(vsh_video_state *s,int low)
{
 pal=s->raw[8]==5;
 /* A half-finished switch may have left our temporary surface values. */
 int ours=(entry_format==5&&s->format==3)||s->pitch==entry_pitch+1024u;
 if(entry_format==5&&s->format==3)s->format=5;
 if(s->pitch==entry_pitch+1024u)s->pitch=entry_pitch;
 entry_format=s->format;entry_pitch=s->pitch;owner=*s;have_owner=1;
 if(ours&&surface_back(s,s->flags&~0x10000000u))return -1;
 return head_is(low)?0:reprogram(s,low);
}
/* Both TV regions change together, as with "Enable 240p", because the
 * background enforcer can change the region while the game is running. */
/* The next owner of the display requests the same profile again. On a valid
 * head that changes the software cache but not the output (live, 2026-12-31:
 * the XMB stayed in 240p after a game). Clear the head, so that request
 * programs the output with the new tables. */
static int hand_over(int low)
{return !head_is(low)&&patch_invalidate_head(&patch,head)?fail(patch.error):0;}
static int timing_write(void *u,int low)
{(void)u;return (low?patch_apply(&patch,MODE_ALL_SD):patch_restore(&patch))?fail(patch.error):hand_over(low);}
static int timing_undo(void *u)
{(void)u;return patch_undo(&patch)?fail(patch.error):hand_over(patch_state(&patch,pal)==STATE_PATCHED);}
static int timing_set(void *u,int low)
{
 vsh_video_state s;
 if(query(&s)||s.state)return PC_WAIT;
 if(!sd_output(&s))return fail("output_is_not_480i_576i_on_AV_MULTI");
 pal=s.raw[8]==5;return timing_write(u,low)?-1:show(&s,low);
}
static int timing_ok(void *u,int low)
{
 (void)u;vsh_video_state s;
 if(query(&s)||s.state||!sd_output(&s))return 1;
 pal=s.raw[8]==5;return head_is(low);
}
/* Write the exact tables found at game start. The XMB may use another region
 * than the game, so show what those tables hold for the region in use now. */
static int timing_restore(void *u)
{
 vsh_video_state s;int ready=!query(&s)&&!s.state;
 if(ready&&sd_output(&s))pal=s.raw[8]==5;
 if(timing_undo(u))return -1;
 if(!ready)return fail("output_not_ready");
 return sd_output(&s)?show(&s,patch_state(&patch,s.raw[8]==5)==STATE_PATCHED):0;
}
static void event(void *u,int kind)
{
 static const char *const names[]={"?","SWITCHED_240p","SWITCHED_480i","EARLIER_TIMING_BACK","not_supported_now","switch_failed","return_retry","STUCK_reboot_needed"};
 (void)u;note(names[kind],0);
}
static const pc_ops ops={timing_base,timing_write,timing_set,timing_ok,timing_undo,timing_restore,moved,event,0};
static void patch_log(const char *format,...)
{
 char line[150];va_list a;va_start(a,format);vsnprintf(line,sizeof(line),format,a);va_end(a);
 if(!strncmp(line,"AV CACHE",8))return; /* repeated on every poll */
 note(line,0);
}
int ps1_auto_bind(void (*log)(const char *,uint32_t))
{
 logger=log;memset(&patch,0,sizeof(patch));patch.read=read_ram;patch.write=write_ram;patch.log=patch_log;
 if(vsh_video_bind())return fail("native_bind_failed");
#ifdef PS1_AUTO_HOST_TEST
 update=mock_update;running_mode=mock_running;
#else
 update=(void *)(uintptr_t)vsh_video_export("paf",0xd8af2727);
 running_mode=(void *)(uintptr_t)vsh_video_export("vshmain",0xeb757101);
 if(!running_mode)note("running_mode_missing",0);
#endif
 return update?0:fail("native_update_missing");
}
int ps1_auto_running(void)
{
 static int last=PW_RUN_UNKNOWN;int v=running_mode?(int)running_mode():PW_RUN_UNKNOWN;
 if(v!=last){last=v;note("running_mode",(uint32_t)v);}
 return v;
}
int ps1_auto_game_visible(void){return control.known&&control.phase==PC_RUN;}
void ps1_auto_tick(int mode,int running,uint64_t now)
{
 static uint64_t next,next_owner;static int enabled=-1;
 /* Remember the XMB's output, to see when a game takes the display over. */
 if(running==PW_RUN_XMB&&mode==PW_UNKNOWN&&!control.known&&now>=next_owner){
  vsh_video_state s;next_owner=now+250000;
  if(!query(&s)&&!s.state){owner=s;have_owner=1;}
 }
 if(now>=next){next=now+1000000;int e=!flag(PS1_AUTO_OFF);if(e!=enabled){enabled=e;note("enabled",(uint32_t)e);}}
 pc_tick(&control,&ops,mode,enabled,now);
}
int ps1_auto_stop(void){return pc_stop(&control,&ops);}
