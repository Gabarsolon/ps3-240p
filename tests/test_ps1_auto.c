/* SPDX-License-Identifier: MIT. The real switching code and LV1 patch against
 * simulated service RAM and a simulated AV mode-setter. HDMI (head 0) stays
 * marked active with an old mode, as in the owner's logs. */
#include "hd540_fixture.h"
#include "../plugin/vsh_video.h"
#include "../app/source/enforcer_mode.h"
static vsh_video_state native;
static int format_works,refresh_works,pitch_works,app_open,update_rc;
static unsigned refreshes,swapped,refuse_back;
static unsigned submits,slept;static uint32_t running_now;
static uint32_t mock_running(void){return running_now;}
static uint64_t head0[7];
/* What the TV shows. Live, 2026-12-31: a request for the same profile on a head
 * that was not invalidated changes the software cache but not the output. */
static uint64_t shown[7];static unsigned shown_profile;
static void program(unsigned profile)
{
 uint64_t state=get(NULL,physical(0xa0024168));int full=!(uint32_t)state||profile!=shown_profile;
 for(unsigned i=0;i<7;i++){
  uint64_t v=get(NULL,physical(0x80038b28+profile*56+i*8));
  put64(physical(0xa0023f88+56+i*8),v);if(full)shown[i]=v;
 }
 shown_profile=profile;put64(physical(0xa0024168),(state&~UINT64_C(0xffffffff))|2);
}
static uint64_t read_ram(void *u,uint64_t a){return get(u,a);}
static void write_ram(void *u,uint64_t a,uint64_t v){set(u,a,v);}
static int flag(const char *p){return strstr(p,"240p_app.active")?app_open:0;}
static void wait_us(unsigned us){slept+=us;}
int vsh_video_query(vsh_video_state *s){*s=native;return 0;}
int vsh_video_bind(void){return 0;}
static int mock_update(unsigned a,uint32_t flags,uint32_t mode,uint32_t format,uint32_t pitch,void *x,int nowait)
{
 (void)a;(void)x;assert(nowait==1&&mode==native.mode&&(format==5||format==3));submits++;
 refreshes+=!!(flags&0x10000000);swapped+=format==3;
 assert((flags&0xfffffff)==native.flags);if(update_rc)return update_rc;
 if(refuse_back&&native.format==3&&format==5){refuse_back--;return -1;}
 int changed=pitch!=native.pitch,recolored=format!=native.format;native.pitch=pitch;native.format=format;
 uint64_t state=get(NULL,physical(0xa0024168));
 assert(state>>32==2); /* The HDMI head is never invalidated. */
 int run=(changed&&pitch_works)||(recolored&&format_works)||((flags&0x10000000)&&refresh_works);
 if(run)program(native.raw[8]==5?4:1);
 put64(physical(0xa0023ff8+40+16),((uint64_t)(native.raw[8]==5?576:480)<<32)|native.pitch);
 return 0;
}
#include "../experiments/ps1_switch/auto.c"
static unsigned failures;
static void log_note(const char *s,uint32_t v)
{
 (void)v;
#ifdef TRACE
 fprintf(stderr,"%s %x\n",s,v);
#endif
 if(strstr(s,"failed")||strstr(s,"STUCK"))failures++;
}
static void reset(int pal_output)
{
 hd_setup();unsigned profile=pal_output?4:1;
 for(unsigned i=0;i<7;i++)head0[i]=i==2?(UINT64_C(1079)<<32)|1124:0;
 for(unsigned i=0;i<7;i++){
  put64(physical(0xa0023f88+i*8),head0[i]);
  put64(physical(0xa0023f88+56+i*8),get(NULL,physical(0x80038b28+profile*56+i*8)));
 }
 put64(physical(0xa0023ff8+8),(UINT64_C(0xb)<<32)|1920);put64(physical(0xa0023ff8+16),(UINT64_C(1080)<<32)|8192);
 put64(physical(0xa0023ff8+40+8),(UINT64_C(3)<<32)|720);
 put64(physical(0xa0023ff8+40+16),((uint64_t)(pal_output?576:480)<<32)|2880);
 put64(physical(0xa0024168),(UINT64_C(2)<<32)|2);
 for(unsigned i=0;i<7;i++)shown[i]=get(NULL,physical(0xa0023f88+56+i*8));
 shown_profile=profile;
 memset(&native,0,sizeof(native));native.raw[8]=pal_output?5:4;native.raw[9]=1;native.flags=0x20104;
 native.mode=pal_output?6:3;native.format=5;native.pitch=2880;
 memset(&control,0,sizeof(control));have_owner=0;stores=0;submits=slept=failures=0;app_open=update_rc=0;format_works=refresh_works=pitch_works=1;refreshes=swapped=refuse_back=0;
 assert(!ps1_auto_bind(log_note));
}
/* Total lines per frame: odd = interlaced stock, even = same field twice. */
static unsigned lines(void)
{return (unsigned)(shown[2]&0xffff)+1;}
static uint64_t t;
static void run(int mode,int seconds)
{for(int i=0;i<seconds*50;i++,t+=20000)pc_tick(&control,&ops,mode,1,t);}
/* A normal mode change by the XMB, the emulator or the enforcer. */
static void output(int pal_output)
{
 native.raw[8]=pal_output?5:4;native.mode=pal_output?6:3;
 put64(physical(0xa0023ff8+40+16),((uint64_t)(pal_output?576:480)<<32)|native.pitch);program(pal_output?4:1);
}
/* CRT Toolset clears the analog head before its request. */
static void app_applies(int pal_output){put64(physical(0xa0024168),UINT64_C(2)<<32);output(pal_output);}
/* Same rule and delay as plugin/vsh_240p.c: two seconds in the wrong region. */
static unsigned corrections;
static void run_enforced(int mode,int seconds,unsigned target)
{
 unsigned wrong=0;
 for(int i=0;i<seconds*50;i++,t+=20000){
  if(i%25==0){
   if(!enforcer_should_correct(target,native.raw[8],native.raw[9]==1?0u:1u))wrong=0;
   else if(++wrong==4){output(target==5);corrections++;wrong=0;}
  }
  pc_tick(&control,&ops,mode,1,t);
 }
}
static void untouched(void)
{
 for(unsigned i=0;i<7;i++)assert(get(NULL,physical(0xa0023f88+i*8))==head0[i]);
 assert(get(NULL,physical(0xa0024168))>>32==2&&native.pitch==2880&&native.format==5);
}
int main(void)
{
 for(int region=0;region<2;region++)for(int way=0;way<3;way++){
  reset(region);format_works=way==0;pitch_works=way==1;unsigned stock=lines();assert(stock==(region?625u:525u));
  run(PW_480I,20);assert(!submits&&!stores);
  run(PW_240,20);printf("region %d: %u -> %u lines\n",region,stock,lines());
  assert(lines()<stock&&!(lines()&1)&&control.live==1);untouched();
  run(PW_480I,20);assert(lines()==stock);hd_stock();untouched();
  run(PW_240,10);assert(!(lines()&1));run(PW_UNKNOWN,10);assert(lines()==stock);hd_stock();untouched();
  assert(!failures&&(way==2)==(refreshes>0)&&swapped==4); /* four switches */
 }
 /* Refused without any write: HDMI, progressive output, busy output. */
 reset(1);native.flags=0x20105;run(PW_240,20);assert(!stores&&!submits);
 reset(1);native.raw[9]=2;run(PW_240,20);assert(!stores&&!submits);
 /* A stale app flag does not stop the switching. */
 reset(1);app_open=1;run(PW_240,20);assert(lines()==624&&!failures);
 reset(1);native.state=1;run(PW_240,20);assert(!stores&&!submits);
 /* 240p/288p already kept through CRT Toolset: 480i scenes switch to stock and
  * the exact earlier tables return after the game. */
 for(int region=0;region<2;region++){
  reset(region);patch_context app;memset(&app,0,sizeof(app));app.read=get;app.write=set;
  assert(!patch_resolve(&app)&&!patch_apply(&app,region?MODE_288P_PAL:MODE_240P_NTSC));
  unsigned stock=region?625:525;
  app_applies(region);
  uint64_t kept[PATCH_WORDS];for(int i=0;i<PATCH_WORDS;i++)kept[i]=get(NULL,app.address[i]);
  assert(lines()<stock);stores=0;run(PW_240,20);assert(!stores&&!submits);
  run(PW_480I,20);assert(lines()==stock);is_stock();run(PW_240,20);assert(lines()<stock);
  run(PW_480I,20);run(PW_UNKNOWN,10);assert(lines()<stock);untouched();
  for(int i=0;i<PATCH_WORDS;i++)assert(get(NULL,app.address[i])==kept[i]);
 }
 /* Background enforcer, every combination of enforced and game region. The
  * enforcer moves the game to its region; switching goes on, and afterwards
  * the enforced 240p/288p is back with the exact earlier tables. */
 for(int target=4;target<=5;target++)for(int game=0;game<2;game++){
  int xmb=target==5;unsigned stock=xmb?625:525;
  reset(xmb);patch_context app;memset(&app,0,sizeof(app));app.read=get;app.write=set;
  assert(!patch_resolve(&app)&&!patch_apply(&app,MODE_ALL_SD));app_applies(xmb);corrections=0;
  uint64_t kept[PATCH_WORDS];for(int i=0;i<PATCH_WORDS;i++)kept[i]=get(NULL,app.address[i]);
  run_enforced(PW_UNKNOWN,5,target);assert(!corrections&&lines()<stock);
  output(game);run_enforced(PW_480I,1,target);assert(lines()==(game?625u:525u));
  run_enforced(PW_480I,9,target);assert(native.raw[8]==(unsigned)target&&lines()==stock);
  assert(corrections==(unsigned)(game!=xmb));
  run_enforced(PW_240,20,target);assert(lines()<stock);run_enforced(PW_480I,20,target);assert(lines()==stock);
  assert(corrections==(unsigned)(game!=xmb)&&!failures);
  output(xmb);run_enforced(PW_UNKNOWN,10,target);assert(lines()<stock&&!control.known);untouched();
  for(int i=0;i<PATCH_WORDS;i++)assert(get(NULL,app.address[i])==kept[i]);
 }
 /* Only NTSC 240p is kept (no enforcer) and a PAL game runs: PAL follows the
  * game and the NTSC XMB is 240p again afterwards. */
 {
  reset(0);patch_context app;memset(&app,0,sizeof(app));app.read=get;app.write=set;
  assert(!patch_resolve(&app)&&!patch_apply(&app,MODE_240P_NTSC));app_applies(0);assert(lines()==522);
  uint64_t kept[PATCH_WORDS];for(int i=0;i<PATCH_WORDS;i++)kept[i]=get(NULL,app.address[i]);
  run(PW_240,1);output(1);assert(lines()==625);run(PW_240,10);assert(lines()==624);
  run(PW_480I,10);assert(lines()==625);output(0);assert(lines()==525);run(PW_UNKNOWN,10);
  assert(lines()==522&&!failures);untouched();
  for(int i=0;i<PATCH_WORDS;i++)assert(get(NULL,app.address[i])==kept[i]);
 }
 /* A whole session with handovers. The boot logo and the XMB after the game
  * get the right timing from their own mode change: no request, no resync. */
 for(int region=0;region<2;region++)for(int kept=0;kept<2;kept++){
  reset(region);native.pitch=3072;patch_context app;memset(&app,0,sizeof(app));app.read=get;app.write=set;
  unsigned stock=region?625:525;assert(!patch_resolve(&app)&&(!kept||!patch_apply(&app,MODE_ALL_SD)));app_applies(region);
  uint64_t before[PATCH_WORDS];for(int i=0;i<PATCH_WORDS;i++)before[i]=get(NULL,app.address[i]);
  unsigned xmb=lines();assert((xmb<stock)==kept);
  for(int i=0;i<100;i++,t+=20000)ps1_auto_tick(PW_UNKNOWN,PW_RUN_XMB,t);
  for(int i=0;i<50;i++,t+=20000)ps1_auto_tick(PW_480I,PW_RUN_PS1,t); /* launched, XMB still visible */
  assert(lines()==xmb&&!ps1_auto_game_visible()&&!submits);
  native.pitch=2880;output(region);assert(lines()==stock); /* boot logo, first frame */
  for(int i=0;i<200;i++,t+=20000)ps1_auto_tick(PW_480I,PW_RUN_PS1,t);
  assert(lines()==stock&&ps1_auto_game_visible()&&!submits);
  ps1_auto_tick(PW_240,PW_RUN_PS1,t+=20000);assert(lines()<stock&&submits==2); /* one tick */
  ps1_auto_tick(PW_480I,PW_RUN_PS1,t+=20000);assert(lines()==stock);
  ps1_auto_tick(PW_240,PW_RUN_PS1,t+=20000);assert(lines()<stock&&submits==6);
  unsigned sent=submits;ps1_auto_tick(PW_UNKNOWN,PW_RUN_XMB,t+=20000);
  for(int i=0;i<PATCH_WORDS;i++)assert(get(NULL,app.address[i])==before[i]);
  for(int i=0;i<50;i++,t+=20000)ps1_auto_tick(PW_UNKNOWN,PW_RUN_XMB,t);
  native.pitch=3072;output(region);assert(lines()==xmb);
  for(int i=0;i<50;i++,t+=20000)ps1_auto_tick(PW_UNKNOWN,PW_RUN_XMB,t);
  assert(lines()==xmb&&submits==sent&&!control.known&&!failures&&native.pitch==3072&&native.format==5);
 }
 /* The request is refused: tables go back to stock, one attempt per game. */
 reset(1);update_rc=-1;run(PW_240,20);is_stock();assert(lines()==625);
 /* The request is ignored: same, and stock timing is confirmed afterwards. */
 reset(1);format_works=refresh_works=pitch_works=0;run(PW_240,2);is_stock();assert(lines()==625);
 format_works=refresh_works=pitch_works=1;run(PW_240,20);assert(lines()==625);is_stock();untouched();
 /* Normal colours are refused for a while: stock and normal colours follow. */
 reset(1);refuse_back=5;run(PW_240,20);assert(!refuse_back&&lines()==625);is_stock();untouched();
 /* Unload during a race. */
 reset(1);run(PW_240,10);assert(!(lines()&1));assert(!ps1_auto_stop());assert(lines()==625);is_stock();untouched();
 puts("PASS: PS1 switch on simulated AV hardware: 480i/576i to 240p/288p and back, exit, unload, refusals, enforcer, region changes, HDMI head untouched");
 return 0;
}
