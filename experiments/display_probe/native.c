/* SPDX-License-Identifier: MIT. Native VSH interfaces; optional checked CFW RAM
 * experiments. No direct MMIO, flash, boot or encoder programming. */
#include "native.h"
#ifdef CRT_CUSTOM_HDMI
#include "../hdmi_custom/video.h"
#endif
#include "../../plugin/vsh_video.h"
#ifdef CRT_XGA_PROBE
#include "xga_patch.h"
#include "xga_source.h"
#include "../../app/source/hd540_cache.h"
#include <ppu-lv2.h>
#include <sys/process.h>
static patch_context xga_transport;
static xga_patch xga;
static hd540_cache xga_cache;
static xga_source xga_source_patch;
static uint64_t xga_read(void *u,uint64_t a){(void)u;lv2syscall3(8,0x7777,0x1008,a);return_to_user_prog(uint64_t);}
static void xga_write(void *u,uint64_t a,uint64_t v){(void)u;lv2syscall4(8,0x7777,0x1009,a,v);}
static int source_read(void *u,uint32_t at,uint64_t *value)
{(void)u;return vsh_video_copy(at,value,8);}
static int process_store(uint32_t at,uint64_t *value)
{uint32_t pid=(uint32_t)sysProcessGetPid();lv2syscall6(8,0x7777,0x0032,pid,at,(uint64_t)(uintptr_t)value,8);return_to_user_prog(int);}
static int source_write(void *u,uint32_t at,uint64_t value)
{
 (void)u;int rc=process_store(at,&value);
 /* VSH helper and the edited function use the same effective mapping.
  * PS3MAPI copies the word; refresh its executable cache line locally. */
 __asm__ volatile("dcbst 0,%0; sync; icbi 0,%0; sync; isync"::"r"((uint64_t)at):"memory");
 return rc;
}
#endif
#ifndef DP_NATIVE_HOST_TEST
#include <sys/file.h>
#include <sys/sys_time.h>
#else
extern int dp_mock_flag(const char *);
extern uint64_t dp_mock_clock(void);
extern int dp_mock_identity(uint32_t,unsigned,uint64_t);
extern uint32_t dp_mock_table(void);
extern int dp_mock_info(unsigned,unsigned,void *);
extern int dp_mock_update(unsigned,uint32_t,uint32_t,uint32_t,uint32_t,void *,int);
extern int dp_mock_hdmi(uint32_t,uint32_t,unsigned);
extern int dp_mock_analog(uint32_t,uint32_t);
extern int dp_mock_global(uint32_t);
extern int dp_mock_map(uint32_t *,uint32_t *,int,int,unsigned);
#endif
#include <stdio.h>
#include <string.h>
static void (*logger)(const char *,uint32_t);
void dp_native_log(void (*log)(const char *,uint32_t)){logger=log;}
static void note(const char *event,uint32_t value){if(logger)logger(event,value);}
static int fail(const char *why){note(why,UINT32_MAX);return -1;}
static int read32(uint32_t at,uint32_t *value){return vsh_video_copy(at,value,4);}
static uint64_t clock_now(void *u){(void)u;
#ifndef DP_NATIVE_HOST_TEST
 return sys_time_get_system_time();
#else
 return dp_mock_clock();
#endif
}
static vsh_video_state saved,source,last;
static uint32_t manager,objects[2],masks[2],debug_saved;
static unsigned dirty[2],debug_dirty;static int observed;
static unsigned profile=1;
/* Profiles 9 and 10 share the 1024x768 source path; only the timing differs. */
static int native_xga(void){return profile==9||profile==10;}
static uint32_t profile_mask(void){return profile>=4?0x40000000u:0x80000000u>>profile;}
static unsigned monitor(void){return profile>=4?11:10+profile;}
static unsigned conversion(void){return profile>=4?1:profile;}
static unsigned source_mode(void){return native_xga()?11:profile>=7?4:profile==3?12:11;}
static unsigned source_resolution(void){return native_xga()?2:profile>=7?4:profile==3?1:2;}
static unsigned source_width(void){return native_xga()?1024:profile>=7?720:profile==3?1920:1280;}
static int (*device_info)(unsigned,unsigned,void *);
static int (*update_display)(unsigned,uint32_t,uint32_t,uint32_t,uint32_t,void *,int);
static int (*map_display)(uint32_t *,uint32_t *,int,int,unsigned);
#ifndef DP_NATIVE_HOST_TEST
static uint32_t hdmi_fd[2] __attribute__((aligned(8)))={0x47c534,0x6f5558};
static uint32_t analog_fd[2] __attribute__((aligned(8)))={0x474128,0x6f5558};
static uint32_t global_fd[2] __attribute__((aligned(8)))={0xc56d8,0x6f5558};
static int (*hdmi_caps)(uint32_t,uint32_t,unsigned)=(void *)hdmi_fd;
static int (*analog_caps)(uint32_t,uint32_t)=(void *)analog_fd;
static int (*global_monitor)(uint32_t)=(void *)global_fd;
static int flag(const char *path){sysFSStat s;return sysLv2FsStat(path,&s)==0;}
#else
static int (*hdmi_caps)(uint32_t,uint32_t,unsigned)=dp_mock_hdmi;
static int (*analog_caps)(uint32_t,uint32_t)=dp_mock_analog;
static int (*global_monitor)(uint32_t)=dp_mock_global;
static int flag(const char *path){return dp_mock_flag(path);}
#endif
static int fingerprint(uint32_t at,unsigned n,uint64_t expected)
{
#ifdef DP_NATIVE_HOST_TEST
 return dp_mock_identity(at,n,expected);
#else
 unsigned char bytes[64];if(n>sizeof(bytes)||vsh_video_copy(at,bytes,n))return -1;
 uint64_t h=UINT64_C(14695981039346656037);
 for(unsigned i=0;i<n;i++)h=(h^bytes[i])*UINT64_C(1099511628211);
 return h==expected?0:-1;
#endif
}
static int identities(void)
{
 return fingerprint(0x47c534,64,UINT64_C(0xc281861996bb86db))||
  fingerprint(0x474128,64,UINT64_C(0x459007062f7056f2))||
  fingerprint(0xc56d8,16,UINT64_C(0xc531d7732e8ed8d3))||
  fingerprint(0x455558,32,UINT64_C(0xdd7a4e8ea214e07a));
}
static int pointers(void)
{
 uint32_t p,a,b,extra;
 return read32(0x738bf4,&p)||p!=manager||read32(p+0x24,&a)||a!=objects[0]||
  read32(p+0x28,&extra)||extra||read32(p+0x34,&b)||b!=objects[1];
}
static int mask_read(unsigned i,uint32_t *m){return read32(objects[i]+(i?0x9c:0x6c),m);}
static int masks_at(int candidate)
{
 if(pointers()){note("device_pointer_mismatch",candidate);return -1;}
 for(unsigned i=0;i<2;i++){
  uint32_t m;if(mask_read(i,&m))return -1;
  if(m!=(candidate?profile_mask():masks[i])){note(i?"analog_mask_mismatch":"hdmi_mask_mismatch",m);return 0;}
 }
 uint32_t d;if(read32(0x70f13c,&d))return -1;
 /* VSH configuration bridge 0xc825c consumes this one-shot flag. Only the
  * verified converted target may accept the acknowledged original value. */
 if(candidate==2&&d==debug_saved)return 1;
 if(d!=(candidate?monitor():debug_saved)){note("debug_monitor_mismatch",d);return 0;}return 1;
}
static void device_dump(void)
{
 unsigned char info[0x1cc]={0};int rc=device_info(0,0,info);note("device_info_rc",(unsigned)rc);
 if(rc)return;
 note("device_port",info[0]);unsigned count=info[5];
 if(count>53){note("device_modes_out_of_bounds",count);return;}
 for(unsigned i=0;i<count;i++){
  const unsigned char *m=info+0x20+8*i;char text[80];
  snprintf(text,sizeof(text),"device_mode %u res=%x scan=%x cvt=%x asp=%x",i,m[0],m[1],m[2],m[3]);
  note(text,((unsigned)m[6]<<8)|m[7]);
 }
}
static int query(vsh_video_state *s)
{
 if(vsh_video_query(s))return -1;
 if(!observed||memcmp(s,&last,sizeof(*s))){
  char text[80];snprintf(text,sizeof(text),"display state=%d mode=%x fmt=%x pitch=%x",s->state,s->mode,s->format,s->pitch);
  note(text,s->flags);note("display_raw",((unsigned)s->raw[8]<<24)|((unsigned)s->raw[9]<<16)|((unsigned)s->raw[10]<<8)|s->raw[11]);
  last=*s;observed=1;
 }
 return 0;
}
static int app_active(void *u);
static int prepare(void *u,unsigned selected)
{
 (void)u;
 if(selected<1||selected>DPROBE_PROFILES)return fail("unsupported_preset");
 if(dirty[0]||dirty[1]||debug_dirty)return fail("previous_caps_recovery_pending");
 if(app_active(u)||flag("/dev_hdd0/tmp/240p_enforcer.on"))return fail("app_or_sd_enforcement_active");
 profile=selected;note("preset",profile);
 if(vsh_video_bind()||identities())return fail("unsupported_native_display_identity");
 uint32_t export=vsh_video_export("xsetting",0x4712f276),table,descriptor,code;
 if(!export)return fail("display_interface_missing");
#ifndef DP_NATIVE_HOST_TEST
 uint32_t (*get_table)(void)=(void *)(uintptr_t)export;table=get_table();
#else
 table=dp_mock_table();
#endif
 if(read32(table+0x10,&descriptor)||read32(descriptor,&code)||code!=0x455558)return fail("device_query_identity_changed");
#ifndef DP_NATIVE_HOST_TEST
 device_info=(void *)(uintptr_t)descriptor;
#else
 device_info=dp_mock_info;
#endif
 uint32_t update=vsh_video_export("paf",0xd8af2727);
 uint32_t mapper=vsh_video_export("vshmain",0x3aecdd23);
 if(!update||!mapper)return fail("native_submit_missing");
#ifndef DP_NATIVE_HOST_TEST
 update_display=(void *)(uintptr_t)update;
 map_display=(void *)(uintptr_t)mapper;
#else
 update_display=dp_mock_update;
 map_display=dp_mock_map;
#endif
 /* The native conversion byte is an internal enum (observed stock value 6),
  * not the public API's conversion NONE=0. Preserve it exactly on return. */
 if(query(&saved))return fail("display_query_failed");
 /* The enabled flag can precede XMB reacquiring its own display buffers.
  * This fingerprinted 4.93 backend uses format 5 / pitch 8192 at XMB 1080p;
  * our app's pitch 7680 is not a restorable VSH baseline after app teardown. */
 if(saved.state||saved.format!=5||saved.pitch!=8192)return 1;
 if(saved.mode!=12||saved.raw[8]!=1||saved.raw[9]!=2||saved.raw[10]!=6||
   (saved.flags&0xff)!=5||(saved.flags&0xf00)==0xf00||(saved.flags&0x20000)||
   saved.pitch<1920*4||saved.pitch>=32768||(saved.pitch&7))return fail("start_single_stock_hdmi_1080p_60");
 if(read32(0x738bf4,&manager)||manager<0x10000||manager>0x7fffff00||
   read32(manager+0x24,&objects[0])||read32(manager+0x34,&objects[1])||!objects[0]||!objects[1]||pointers())
  return fail("display_device_layout_changed");
 for(unsigned i=0;i<2;i++){
  uint32_t vt,fd,entry;
  if(read32(objects[i],&vt)||vt!=(i?0x6ca268:0x6ca380)||read32(vt+0x40,&fd)||
     read32(fd,&entry)||entry!=(i?0x4740c4:0x47cb8c)||mask_read(i,&masks[i]))return fail("device_backend_identity_changed");
  note(i?"saved_analog_mask":"saved_hdmi_mask",masks[i]);
 }
 if(read32(0x70f13c,&debug_saved)||debug_saved)return fail("existing_debug_monitor_override");
 note("saved_debug_monitor",debug_saved);device_dump();
#ifdef CRT_DIAG_HD_WRAPPER
 if(profile>=5)return fail("diag_hd_wrapper_build_xga_disabled");
#endif
#ifdef CRT_XGA_PROBE
 if(profile>=4){
  if(xga.dirty||xga_cache.dirty||xga_source_patch.dirty)return fail("xga_recovery_pending");
  memset(&xga_transport,0,sizeof(xga_transport));xga_transport.read=xga_read;xga_transport.write=xga_write;
  if(patch_resolve(&xga_transport)||xga_patch_resolve(&xga,&xga_transport,profile-4))return fail(xga.ready?"xga_source_mismatch":"xga_snapshot_unavailable");
  if(profile>=5&&hd540_cache_resolve(&xga_cache,&xga_transport))return fail("xga_cache_identity_mismatch");
  if(native_xga())xga_cache.normalize_source=1;
  if(profile>=7){
   int rc=native_xga()?xga_source_resolve_native(&xga_source_patch,source_read,source_write,0):xga_source_resolve(&xga_source_patch,source_read,source_write,0);
   if(rc)return fail("xga_vsh_source_identity_mismatch");
  }
 }
#endif
 return 0;
}
static int submit_flags(const vsh_video_state *s,uint32_t flags,unsigned mode)
{
 if(pointers()||identities())return fail("display_ownership_changed");
 int pc=(flags&0xff)==0x10;
 /* VSH mapper 0xc7080 deliberately selects category 0x10 for its PC
  * conversion path, even when its device-info port is HDMI. Accept only
  * the exact native PC/60 mapping from our owned 720/1080-line source. */
 if(pc&&(s!=&source||mode!=source_mode()||(flags&0x003fc000u)!=0x40000||masks_at(1)!=1))return fail("unsupported_pc_mapping");
 if((mode!=source_mode()&&mode!=saved.mode)||(!pc&&(flags&0xff)!=5)||(flags&0xf00)==0xf00||
    s->format!=saved.format||s->pitch<source_width()*4||s->pitch>=32768||(s->pitch&7))return fail("unsupported_source_contract");
 int rc;
#ifdef CRT_CUSTOM_HDMI
 rc=hc_video_submit(update_display,flags|0x10000000u,mode,s->format,s->pitch);
#else
 rc=update_display(0,flags|0x10000000u,mode,s->format,s->pitch,0,1);
#endif
 note("submit_rc",(unsigned)rc);return rc;
}
static int submit(const vsh_video_state *s,unsigned mode){return submit_flags(s,s->flags,mode);}
static int stock(void *u){(void)u;return profile==3||native_xga()?0:submit(&saved,source_mode());}
static int at_stock(void *u)
{
#ifdef CRT_CUSTOM_HDMI
 int video_ready=hc_video_ready();if(video_ready!=1)return video_ready;
#endif
 (void)u;vsh_video_state s;if(query(&s))return -1;
 if(native_xga()){
  int match=!s.state&&s.mode==saved.mode&&s.format==saved.format&&s.pitch==saved.pitch&&
   !((s.flags^saved.flags)&~0x10000000u)&&!memcmp(s.raw+8,saved.raw+8,8);
  if(match)source=s;return match;
 }
 int ok=!s.state&&s.raw[8]==source_resolution()&&s.raw[9]==2&&s.mode==source_mode()&&(s.flags&0xff)==5&&s.pitch>=source_width()*4&&s.pitch<32768&&!(s.pitch&7);
 if(ok)source=s;return ok;
}
static int caps(void *u)
{
 (void)u;if(pointers()||identities()||masks_at(0)!=1)return fail("caps_changed_before_apply");
 for(unsigned i=0;i<2;i++){
  dirty[i]=1;int rc=i?analog_caps(objects[i],profile_mask()):hdmi_caps(objects[i],profile_mask(),0);
  note(i?"analog_caps_rc":"hdmi_caps_rc",(unsigned)rc);if(rc)return -1;
 }
 debug_dirty=1;int rc=global_monitor(monitor());note("global_monitor_rc",(unsigned)rc);
 device_dump();return rc||masks_at(1)!=1?-1:0;
}
static int candidate(void *u)
{
 if(caps(u))return -1;
 /* The audited PC mapper supplies the existing WXGA output flags. The
  * 480p-source experiment retains its independently observed mode4 source;
  * it does not invent another output clock or alter the source allocation. */
 uint32_t flags=0,mode=0;int rc=map_display(&flags,&mode,profile>=7?2:(int)source_resolution(),2,0);
 note("pc_mapper_rc",(unsigned)rc);note("pc_mapper_flags",flags);note("pc_mapper_mode",mode);
 if(rc<=0||(flags&0xff)!=0x10||mode!=(profile>=7?11:source_mode())||(flags&0x003fc000u)!=0x40000)return fail("unexpected_native_pc_mapping");
 if(profile>=7){mode=source_mode();note(native_xga()?"xga_native_source_experiment":"xga_480_source_experiment",mode);}
 /* Preserve the current RGB/color-depth selection, as normal VSH does. */
 flags=(flags&~0x0fc00000u)|(source.flags&0x0fc00000u);
#ifdef CRT_XGA_PROBE
 if(profile>=7){
  if(xga_source_apply(&xga_source_patch))return fail("xga_vsh_source_apply_failed");
  note("xga_vsh_source_patched",native_xga()?0x430944:0x430864);
 }
 if(profile>=5&&hd540_cache_apply(&xga_cache))return fail("xga_cache_attachment_failed");
 if(profile>=4&&xga_patch_apply(&xga))return fail("xga_apply_failed");
#endif
#ifdef CRT_CUSTOM_HDMI
 /* An active app keeps its own GCM allocation: VSH does not allocate the
  * XMB's patched 1024-wide buffer. Supply the checked XGA source pitch
  * explicitly so the existing exact packet normalizer can recognize it. */
 if(native_xga()&&hc_video_app_alive())source.pitch=1024u*4u;
#endif
 return submit_flags(&source,flags,mode);
}
static int at_target(void *u,unsigned kind)
{
#ifdef CRT_CUSTOM_HDMI
 int video_ready=hc_video_ready();if(video_ready!=1)return video_ready;
#endif
 if(kind==DP_STOCK720)return at_stock(u);
 vsh_video_state s;if(query(&s))return -1;
 if(s.state!=0)return 0;
 if(kind==DP_CAPS){int match=masks_at(1);return match<0?-1:match&&s.mode==saved.mode;}
 if(s.mode!=source_mode()||(s.raw[8]!=source_resolution()&&!(profile>=7&&s.raw[8]==2))||s.raw[9]!=2||s.raw[10]!=conversion()||(s.flags&0xff)!=0x10||
    s.pitch<source_width()*4||s.pitch>=32768||(s.pitch&7))return 0;
#ifdef CRT_XGA_PROBE
 if(profile>=4){
  patch_cached_video v;if(patch_read_cached_video(&xga_transport,&v))return -1;
  note("xga_cache_vid",v.head[0].vid);note("xga_cache_horizontal",(unsigned)(v.head[0].raster[0]>>32)+1);
  if(profile>=5){
#ifdef CRT_DIAG_HD_WRAPPER
   uint32_t trace[24]={0}; /* unreachable: profile>=5 refused */
#else
   uint32_t trace[HD540_CACHE_SAMPLES];
#endif
   int rc=hd540_cache_snapshot(&xga_cache,trace);if(rc<=0)return rc;
   static const char *const names[]={"xga_callbacks","xga_callback_busy","xga_fp_control","xga_fp_scale","xga_hstart","xga_hend","xga_callback_rc","xga_ystep","xga_vstart","xga_vend","xga_xstep","xga_input_width","xga_packet_count","xga_packet_length","xga_packet_head","xga_packet_vid","xga_packet_width","xga_packet_height","xga_packet_pitch","xga_packet_format","xga_packet_normalized","xga_packet_restored"
#ifdef CRT_CUSTOM_HDMI
    ,"source_pitch","source_height"
#endif
   };
   for(unsigned i=0;i<HD540_CACHE_SAMPLES;i++)note(names[i],trace[i]);
   if(xga_patch_cache(&xga,1)!=1)return 0;
   if(native_xga()){
    if(!trace[0]||trace[6]||(trace[2]&0x300)!=0x100||
       (trace[4]&0xffff)||(trace[5]&0xffff)!=1023||
       (trace[8]&0xffff)||(trace[9]&0xffff)!=767||
       (trace[11]&0x1fff)!=1023||trace[20]!=1||trace[21]!=1)return fail("xga_native_geometry_readback_mismatch");
    return masks_at(2);
   }
   int aspect=profile==6||profile==8;
   uint32_t xs=profile>=7?0x0b400000u:0x14000000u;
   uint32_t ys=profile>=7?(aspect?0x0d550000u:0x0a000000u):(aspect?0x14000000u:0x0f000000u);
   if(!trace[0]||trace[6]|| (trace[2]&0x300) || (trace[3]&0x55)!=0x15 ||
      (trace[4]&0xffff)!=0 || (trace[5]&0xffff)!=1023 ||
      (trace[8]&0xffff)!=(aspect?96u:0u) || (trace[9]&0xffff)!=(aspect?671u:767u) ||
      trace[7]!=ys||trace[10]!=xs||
      (trace[11]&0x1fff)!=source_width()-1)return fail("xga_geometry_readback_mismatch");
  }else if(xga_patch_cache(&xga,1)!=1)return 0;
 }
#endif
 return masks_at(2);
}
static int restore(void *u)
{
 (void)u;int error=0;
#ifdef CRT_XGA_PROBE
 if(xga.dirty&&xga_patch_restore(&xga))return fail("xga_ram_recovery_pending");
 if(xga_source_patch.dirty){
  if(xga_source_restore(&xga_source_patch))return fail("xga_vsh_source_recovery_pending");
  note("xga_vsh_source_restored",xga_source_patch.native?0x430944:0x430864);
 }
 if(xga_cache.dirty&&hd540_cache_restore(&xga_cache))return fail("xga_cache_recovery_pending");
#endif
 if(pointers()||identities())return fail("restore_identity_changed");
 for(unsigned i=0;i<2;i++)if(dirty[i]){
  uint32_t m;if(mask_read(i,&m)|| (m!=masks[i]&&m!=profile_mask())){error=1;continue;}
  if(m!=masks[i]){
   int rc=i?analog_caps(objects[i],masks[i]):hdmi_caps(objects[i],masks[i],0);
   note(i?"restore_analog_rc":"restore_hdmi_rc",(unsigned)rc);
  }
  if(mask_read(i,&m)||m!=masks[i])error=1;else dirty[i]=0;
 }
 if(debug_dirty){
  uint32_t d;if(read32(0x70f13c,&d)||(d!=monitor()&&d!=debug_saved))error=1;
  else{if(d!=debug_saved)(void)global_monitor(debug_saved);if(read32(0x70f13c,&d)||d!=debug_saved)error=1;else debug_dirty=0;}
 }
 int rc=submit(&saved,saved.mode);return rc||error?-1:0;
}
static int at_original(void *u)
{
#ifdef CRT_CUSTOM_HDMI
 int video_ready=hc_video_ready();if(video_ready!=1)return video_ready;
#endif
 (void)u;vsh_video_state s;if(query(&s)||masks_at(0)!=1)return 0;
 unsigned mismatch=(!!s.state)|((s.mode!=saved.mode)<<1)|((s.format!=saved.format)<<2)|
  ((s.pitch!=saved.pitch)<<3)|((((s.flags^saved.flags)&~0x10000000u)!=0)<<4)|
  ((memcmp(s.raw+8,saved.raw+8,8)!=0)<<5);
 note("original_check",mismatch);
#ifdef CRT_XGA_PROBE
 if(!mismatch&&xga_cache.dirty){
  int rc=hd540_cache_finish(&xga_cache);note("xga_cache_cleanup",(unsigned)rc);return rc;
 }
#endif
 return !mismatch;
}
static int app_active(void *u){(void)u;
#ifdef CRT_CUSTOM_HDMI
 if(hc_video_app_alive())return 0;
#endif
 return flag("/dev_hdd0/tmp/240p_app.active");}
const dp_ops *dp_native_ops(void)
{
 static const dp_ops ops={prepare,stock,caps,candidate,at_stock,at_target,restore,at_original,clock_now,app_active,0};return &ops;
}
