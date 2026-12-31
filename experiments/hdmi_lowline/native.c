/* SPDX-License-Identifier: MIT. Native transitions only; LV1 transport reads only. */
#include "native.h"
#include "../../app/source/hdmi_low_tables.h"
#include "../../app/source/hd540_scale.h"
#include "../../app/source/hd540_cache.h"
#include "../../plugin/vsh_video.h"
#include "../../app/source/lv1_patch.h"
#include <sys/file.h>
#include <sys/sys_time.h>
#include <ppu-lv2.h>
#include <stdio.h>
#include <string.h>
static vsh_video_state saved,last;
static patch_context transport;
static patch_cached_video saved_video;
static patch_cached_video last_video;
static uint64_t avi_addresses[4];
static unsigned last_avi=UINT32_MAX;
static int observed;
/* Tier-0 240p candidate: only these profile 5 raster qwords are ever written,
 * and only by cand_apply()/cand_restore(), each read back and verified. */
static uint64_t cand_pa[LL_CAND_WORDS],cand_stock[LL_CAND_WORDS],cand_new[LL_CAND_WORDS];
static int cand_ready,cand_dirty;
/* Tier-3 crop fix: only the native pitch-writer instruction of the audited
 * 540p scale patch (doubles the hardware fetch pitch: rows 0,2,..,478), plus
 * the dev19 native cache wrapper that flushes that instruction line. */
static patch_context wtransport;
static hd540_scale pitch;
static hd540_cache wrap;
static int start480,start576,cand_pal,need_reprogram;
static int (*update)(unsigned,uint32_t,uint32_t,uint32_t,uint32_t,void *,int);
static int (*mapper)(uint32_t *,uint32_t *,int,int,unsigned);
static void (*logger)(const char *,uint32_t);
void ll_native_log(void (*log)(const char *,uint32_t)){logger=log;}
static void note(const char *s,uint32_t v){if(logger)logger(s,v);}
static int fail(const char *why){note(why,UINT32_MAX);return -1;}
static uint64_t clock_now(void){return sys_time_get_system_time();}
static int flag(const char *p){sysFSStat s;return !sysLv2FsStat(p,&s);}
static uint64_t read_ram(void *u,uint64_t a){(void)u;lv2syscall3(8,0x7777,0x1008,a);return_to_user_prog(uint64_t);}
/* Discovery requires a transport with a write callback. Stock controls never
 * call it: make attempted writes observable and incapable of modifying RAM. */
static void no_write(void *u,uint64_t a,uint64_t v){(void)u;(void)a;(void)v;note("UNEXPECTED_WRITE_REFUSED",1);}
static void real_write(uint64_t a,uint64_t v){lv2syscall4(8,0x7777,0x1009,a,v);}
static void real_write_cb(void *u,uint64_t a,uint64_t v){(void)u;real_write(a,v);}
static int cand_current(void)
{
 uint64_t pa[LL_CAND_WORDS];
 return patch_map_targets(&transport,ll_cand_targets(cand_pal),pa,LL_CAND_WORDS)||memcmp(pa,cand_pa,sizeof(pa));
}
static int cand_restore(void)
{
 if(!cand_ready||!cand_dirty)return 0;
 if(cand_current())return fail("cand_mapping_changed");
 int failed=0;
 for(unsigned i=0;i<LL_CAND_WORDS;i++)if(cand_new[i]!=cand_stock[i]){
  uint64_t live=read_ram(0,cand_pa[i]);
  if(live==cand_stock[i])continue;
  if(live!=cand_new[i]){failed=1;continue;}
  real_write(cand_pa[i],cand_stock[i]);
  if(read_ram(0,cand_pa[i])!=cand_stock[i])failed=1;
 }
 if(failed)return fail("cand_restore_unconfirmed");
 cand_dirty=0;note("cand_restored",0);return 0;
}
static int cand_apply(void)
{
 if(!cand_ready||cand_dirty||cand_current())return fail("cand_not_ready");
 for(unsigned i=0;i<LL_CAND_WORDS;i++)if(read_ram(0,cand_pa[i])!=cand_stock[i])return fail("cand_source_changed");
 cand_dirty=1;
 for(unsigned i=0;i<LL_CAND_WORDS;i++)if(cand_new[i]!=cand_stock[i]){
  real_write(cand_pa[i],cand_new[i]);
  if(read_ram(0,cand_pa[i])!=cand_new[i]){(void)cand_restore();return fail("cand_write_failed");}
 }
 note("cand_applied",0);return 0;
}
static int cand_clean(void)
{
 if(!cand_ready)return 1;
 if(cand_current())return 0;
 for(unsigned i=0;i<LL_CAND_WORDS;i++)if(read_ram(0,cand_pa[i])!=cand_stock[i])return 0;
 return 1;
}
static int fingerprint(uint32_t a,unsigned n,uint64_t expected)
{
 unsigned char b[64];if(n>sizeof(b)||vsh_video_copy(a,b,n))return -1;
 uint64_t h=UINT64_C(14695981039346656037);
 for(unsigned i=0;i<n;i++)h=(h^b[i])*UINT64_C(1099511628211);
 return h==expected?0:-1;
}
static int identities(void)
{
 return fingerprint(0x38ac04,32,UINT64_C(0x22178c6dedcc886d))||
  fingerprint(0xc7080,32,UINT64_C(0xfd59b86b3d1f6b61))||
  fingerprint(0xc7ecc,32,UINT64_C(0x99b4d3bff670b323));
}
static int query(vsh_video_state *s)
{
 if(vsh_video_query(s))return -1;
 if(!observed||memcmp(s,&last,sizeof(*s))){
  char line[96];snprintf(line,sizeof(line),"native mode=%x format=%x pitch=%x state=%d",s->mode,s->format,s->pitch,s->state);
  note(line,s->flags);note("native_raw",((unsigned)s->raw[8]<<24)|((unsigned)s->raw[9]<<16)|((unsigned)s->raw[10]<<8)|s->raw[11]);
  observed=1;last=*s;
 }
 return 0;
}
static int head(patch_cached_video *v)
{
 if(patch_read_cached_video(&transport,v))return fail("AV_cache_read_failed");
 if(!memcmp(&last_video,v,sizeof(*v)))return 0;
 last_video=*v;
 const patch_cached_head *h=&v->head[0];
 char line[96];snprintf(line,sizeof(line),"HDMI VID=%x source=%ux%u pitch=%u",h->vid,h->width,h->height,h->pitch);
 note(line,(h->active_lines<<16)|h->total_lines);return 0;
}
static int avi_snapshot(void)
{
 if(read_ram(0,avi_addresses[0])!=UINT64_C(0xc000cef0))return fail("AVI_cache_pointer_changed");
 uint64_t a[3],b[3];unsigned char p[24];
 for(unsigned i=0;i<3;i++)a[i]=read_ram(0,avi_addresses[i+1]);
 for(unsigned i=0;i<3;i++)b[i]=read_ram(0,avi_addresses[i+1]);
 if(memcmp(a,b,sizeof(a)))return 0;
 for(unsigned i=0;i<3;i++)for(unsigned j=0;j<8;j++)p[i*8+j]=(unsigned char)(a[i]>>(56-8*j));
 unsigned sum=0;for(unsigned i=0;i<17;i++)sum+=p[i];
 if(p[0]!=0x82||p[1]!=2||p[2]!=13||(sum&255))return 0;
 unsigned value=((unsigned)p[7]<<16)|((unsigned)(p[8]&15)<<8)|p[4];
 if(last_avi!=value){last_avi=value;note("AVI_VIC_repeat_payload1",value);}
 return 0;
}
static int prepare(unsigned action)
{
 if(flag("/dev_hdd0/tmp/240p_app.active")||flag("/dev_hdd0/tmp/240p_enforcer.on"))return fail("app_or_SD_enforcement_armed");
 if(vsh_video_bind()||identities())return fail("native_identity_mismatch");
 uint32_t fd=vsh_video_export("paf",0xd8af2727),map=vsh_video_export("vshmain",0x3aecdd23);
 uint32_t code,toc;
 if(!fd||!map||vsh_video_copy(fd,&code,4)||code!=0x38ac04||vsh_video_copy(fd+4,&toc,4)||toc!=0x6f5558||
  vsh_video_copy(map,&code,4)||code!=0xc7080||vsh_video_copy(map+4,&toc,4)||toc!=0x6f5558)return fail("native_export_mismatch");
 update=(void *)(uintptr_t)fd;mapper=(void *)(uintptr_t)map;observed=0;memset(&last_video,0,sizeof(last_video));last_avi=UINT32_MAX;
 if(query(&saved)||saved.state)return fail("native_query_failed");
 start480=saved.mode==4&&saved.raw[8]==4&&saved.raw[9]==2&&saved.format==5&&saved.pitch==3072&&
  (saved.flags&0xff)==5&&(saved.flags&0xf00)!=0xf00;
 start576=saved.mode==7&&saved.raw[8]==5&&saved.raw[9]==2&&saved.format==5&&saved.pitch==3072&&
  (saved.flags&0xff)==5&&(saved.flags&0xf00)!=0xf00;
 if(start480&&action!=LL_CAND_NTSC&&action!=LL_INSPECT)return fail("480p_start_only_for_NTSC_candidate");
 if(start576&&action!=LL_CAND_PAL&&action!=LL_INSPECT)return fail("576p_start_only_for_PAL_candidate");
 if(action==LL_CAND_PAL&&!start576)return fail("PAL_candidate_needs_stock_576p_start");
 if(!start480&&!start576&&(saved.mode!=12||saved.raw[8]!=1||saved.raw[9]!=2||saved.raw[10]!=6||
  saved.format!=5||saved.pitch!=8192||(saved.flags&0xff)!=5||(saved.flags&0xf00)==0xf00||
  (saved.flags&0x20000)))return fail("start_idle_stock_HDMI_1080p60_or_480p_XMB");
 memset(&transport,0,sizeof(transport));transport.read=read_ram;transport.write=no_write;
 if(patch_resolve(&transport))return fail(transport.error);
 if(patch_state(&transport,0)!=STATE_STOCK||patch_state(&transport,1)!=STATE_STOCK)return fail("SD_timing_not_stock");
 const uint32_t avi_va[4]={0xc000b560u,0xc000cef0u,0xc000cef8u,0xc000cf00u};
 if(patch_map_targets(&transport,avi_va,avi_addresses,4)||avi_snapshot())return fail("AVI_cache_unavailable");
 if(head(&saved_video))return -1;
 const patch_cached_head *h=&saved_video.head[0];
 if(start576?(h->state!=2||h->width!=720||h->height!=576||h->active_lines!=576||h->total_lines!=625||h->pitch!=saved.pitch):
  start480?(h->state!=2||h->width!=720||h->height!=480||h->active_lines!=480||h->total_lines!=525||h->pitch!=saved.pitch):
  (h->state!=2||h->width!=1920||h->height!=1080||h->active_lines!=1080||h->total_lines!=1125||h->pitch!=saved.pitch))
  return fail("independent_HDMI_head_not_stock_start");
 note("start480",(unsigned)start480);note("start576",(unsigned)start576);
 unsigned resolution=action==LL_STOCK_PAL?5:4;uint32_t flags=0,mode=0;
 int rc=mapper(&flags,&mode,resolution,2,0);note("stock_mapper_rc",(unsigned)rc);note("stock_mapper_flags",flags);note("stock_mapper_mode",mode);
 /* Already in stock native 480p: that is the advertisement; the mapper
  * returns -1 for a same-family query from 480p. */
 if(action!=LL_INSPECT&&!(start480&&action==LL_CAND_NTSC)&&!(start576&&action==LL_CAND_PAL)&&(rc<=0||(flags&0xff)!=5||(flags&0xf00)==0xf00||
  mode!=(action==LL_STOCK_PAL?7u:4u)||(flags&0x30000)!=(action==LL_STOCK_PAL?0x20000u:0x10000u)))
  return fail("stock_SD_mode_not_advertised_by_native_mapper");
 note("sysmgr_pid",transport.sysmgr_pid);
 cand_ready=0;
 if(action>=LL_CAND_NTSC){
  if(cand_dirty)return fail("cand_recovery_pending");
  cand_pal=action==LL_CAND_PAL;
  if(patch_map_targets(&transport,ll_cand_targets(cand_pal),cand_pa,LL_CAND_WORDS))return fail("cand_map_failed");
  for(unsigned i=0;i<LL_CAND_WORDS;i++)cand_stock[i]=read_ram(0,cand_pa[i]);
  if(ll_cand_build_ex(cand_pal,cand_stock,cand_new,(int)(int8_t)(ll_candidate_value&0xff),(int)((ll_candidate_value>>8)&1)))return fail("cand_identity_or_shift_refused");
  note("vcrtc_shift",(uint32_t)ll_candidate_value);
  if(pitch.dirty||wrap.dirty)return fail("pitch_or_wrapper_recovery_pending");
  wtransport=transport;wtransport.write=real_write_cb;
  if(hd540_scale_resolve(&pitch,&wtransport))return fail(pitch.error);
  for(unsigned i=0;i<HD540_SCALE_WORDS;i++)if(i!=6)pitch.candidate[i]=pitch.original[i];
  if(hd540_cache_resolve(&wrap,&wtransport))return fail(wrap.error);
  cand_ready=1;
 }
 return 0;
}
static int submit(uint32_t flags,unsigned mode)
{
 if(identities()||(flags&0xff)!=5||(flags&0xf00)==0xf00||(mode!=4&&mode!=7&&mode!=saved.mode))return fail("unsupported_native_submit");
 int rc=update(0,flags|0x10000000u,mode,saved.format,saved.pitch,0,1);note("submit_rc",(unsigned)rc);return rc;
}
static int enter(unsigned action)
{
 if(flag("/dev_hdd0/tmp/240p_app.active")||flag("/dev_hdd0/tmp/240p_enforcer.on"))return -1;
 if(action>=LL_CAND_NTSC){
  if(cand_apply())return -1;
  need_reprogram=1;
  if(hd540_scale_apply(&pitch))return fail(pitch.error);
  if(hd540_cache_apply(&wrap))return fail(wrap.error);
  note("pitch_and_wrapper_applied",0);
  if(start480||start576){
   if(patch_invalidate_head(&wtransport,0))return fail("head_invalidate_failed");
   return submit(saved.flags,saved.mode);
  }
 }
 /* Checked 4.93 native mode 4 = 480p, 7 = 576p. The mapper may select
  * conversion to a saved HD mode instead. Submit the audited stock native
  * mode with explicit family refresh and preserved connector/color fields. */
 uint32_t flags=(saved.flags&~0x003fc000u)|(action==LL_STOCK_PAL?0x20000u:0x10000u);
 return submit(flags,action==LL_STOCK_PAL?7:4);
}
static int at_target(unsigned action)
{
 vsh_video_state s;patch_cached_video v;if(query(&s)||head(&v)||avi_snapshot())return -1;
 if(s.state)return 0;
 if(action>=LL_CAND_NTSC){
  const patch_cached_head *c=&v.head[0];
  if(hd540_scale_check(&pitch,1)!=1)return -1;
  return (s.flags&0xff)==5&&s.format==saved.format&&s.mode==(cand_pal?7u:4u)&&c->state==2&&
   c->active_lines==(cand_pal?288u:240u)&&c->total_lines==(cand_pal?312u:262u)+(unsigned)((ll_candidate_value>>8)&1)&&c->pitch==s.pitch&&s.pitch>=720*4u&&s.pitch<32768&&!(s.pitch&7);
 }
 if((s.flags&0xff)!=5||s.format!=saved.format)return -1;
 const patch_cached_head *h=&v.head[0];unsigned height=action==LL_STOCK_PAL?576:480;
 return s.mode==(action==LL_STOCK_PAL?7u:4u)&&s.raw[8]==(action==LL_STOCK_PAL?5:4)&&s.raw[9]==2&&
  h->state==2&&h->width==720&&h->height==height&&h->active_lines==height&&h->total_lines==(height==576?625u:525u)&&
  h->pitch==s.pitch&&s.pitch>=720*4u&&s.pitch<32768&&!(s.pitch&7);
}
static int restore(void)
{
 if(cand_restore())return -1;
 if(pitch.dirty&&hd540_scale_restore(&pitch))return fail(pitch.error);
 if(wrap.dirty&&hd540_cache_restore(&wrap))return fail(wrap.error);
 vsh_video_state s;if(query(&s))return -1;
 /* Do not restart an accepted transition while PAF is still completing it. */
 if(s.state)return 1;
 /* Same native mode as the start: force the AV manager to reprogram the head
  * from the restored table; the wrapper (still attached) flushes the restored
  * pitch-writer line on that callback. */
 if(need_reprogram&&s.mode==saved.mode){
  if(patch_invalidate_head(&wtransport,0))return fail("head_invalidate_failed");
  return submit(saved.flags,saved.mode);
 }
 if(s.flags==saved.flags&&s.mode==saved.mode&&s.format==saved.format&&s.pitch==saved.pitch)return 0;
 return submit(saved.flags,saved.mode);
}
static int finish_wrap(void)
{
 if(!wrap.dirty){need_reprogram=0;return 1;}
 int rc=hd540_cache_finish(&wrap);
 if(rc==1){need_reprogram=0;note("wrapper_detached",0);}
 return rc==1;
}
static int at_original(void)
{
 vsh_video_state s;patch_cached_video v;if(query(&s)||head(&v))return -1;
 if(cand_dirty||!cand_clean())return 0;
 if(pitch.dirty||(pitch.ready&&hd540_scale_check(&pitch,0)!=1))return 0;
 return !s.state&&s.flags==saved.flags&&s.mode==saved.mode&&s.format==saved.format&&s.pitch==saved.pitch&&
  !memcmp(s.raw,saved.raw,sizeof(s.raw))&&!memcmp(&v.head[0],&saved_video.head[0],sizeof(v.head[0]))&&finish_wrap();
}
const ll_ops *ll_native_ops(void)
{static const ll_ops ops={prepare,enter,at_target,restore,at_original,clock_now};return &ops;}
