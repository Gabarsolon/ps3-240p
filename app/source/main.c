/* SPDX-License-Identifier: MIT. Buzz Bridge software UI / GCM presentation.
 * Native low-line output is an experiment; table readback is not a waveform.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#ifdef APP_HOST_TEST
#include "app_mock.h"
#else
#include <malloc.h>
#include <unistd.h>
#include <stdatomic.h>
#include <ppu-lv2.h>
#include <sys/process.h>
#include <sys/file.h>
#include <sys/sys_time.h>
#include <sysutil/video.h>
#include <cell/cell_video_out.h>
#include <cell/gcm.h>
#include <cell/sysutil.h>
#include <rsx/rsx.h>
#include <io/pad.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <net/net.h>
#endif
#include "ui_layout.h"
#include "boot_plugins.h"
#include "switch_flow.h"
#include "sd_default.h"
#include "hdmi_low.h"
#include "plugin_lifecycle.h"
#include "gamma.h"
#include "gamma_protocol.h"
#include "gamma_ipc.h"
#ifdef CRT_ENABLE_HD540
#include "hd540_protocol.h"
#endif
#ifdef CRT_ENABLE_PRESETS
#include "../../experiments/display_probe/service.h"
#endif
#ifdef CRT_ENABLE_CUSTOM_HDMI
#include "hdmi_custom_protocol.h"
#include "../../experiments/hdmi_custom/confirm.h"
#endif
#ifndef CRT_BUILD_VERSION
#ifdef CRT_ENABLE_HD540
#define CRT_BUILD_VERSION "1.5.0-dev19"
#else
#define CRT_BUILD_VERSION "1.4.3"
#endif
#endif

SYS_PROCESS_PARAM(1001,0x100000);
#define HOST_SIZE (32u*1024*1024)
#define MAX_PIXELS (1920u*1080u)
#ifdef CRT_ENABLE_CUSTOM_HDMI
/* Cover the full registered extent even for the 540p doubled-pitch source. */
#define DISPLAY_BYTES (16384u*1080u)
#else
#define DISPLAY_BYTES (MAX_PIXELS*4u)
#endif
#define LOG_PATH "/dev_hdd0/tmp/ps3_240p.log"
#define APP_ACTIVE_FLAG "/dev_hdd0/tmp/240p_app.active"
#define ENFORCER_FLAG "/dev_hdd0/tmp/240p_enforcer.on"
#define TARGET_PATH "/dev_hdd0/tmp/240p_target.mode"
#define ENFORCER_READY "/dev_hdd0/tmp/240p_enforcer.ready"
#define META240_FLAG "/dev_hdd0/tmp/240p_meta240.on"
#define SCALER_FLAG "/dev_hdd0/tmp/240p_scaler.on"
#define FORCE_SINGLE_SD_FLAG "/dev_hdd0/tmp/240p_force_single_sd.on"
#define GAMMA_PATH "/dev_hdd0/game/PS240P001/USRDIR/gamma.txt"
#define GAMMA_DIR "/dev_hdd0/game/PS240P001/USRDIR/shaders"
static int gamma_value=CRT_GAMMA_NEUTRAL,gamma_preview,gamma_digit;
static unsigned gamma_system_value;
static uint8_t gamma_ramp[256];
static uint32_t *buffers[2],*software,offsets[2],pitch,label_value;
static videoState state;
static videoDeviceInfo device;
static videoResolution resolution;
static ui_layout layout;
static ui_result drawn;
static int pattern_mode;
static patch_context patch;
static patch_cached_video cached_video;
static switch_flow flow;
static int exiting,system_menu,system_drawing,refresh,pending,front,log_fd=-1,log_ok=1,gpu_ok=1;
static int backend;
static int uart_probed,uart_permission;
static uint64_t log_bytes;
static unsigned held[7];
static int input_armed=1;
static uint64_t presented_hash;
static uint64_t redraw_until;
static unsigned hash_frames;
static unsigned submitted_frames,completed_frames;
static uint64_t next_heartbeat;
#ifdef CRT_ENABLE_CUSTOM_HDMI
static unsigned custom_app_owner,custom_bound_start,custom_bind_operation;
static int custom_paused;
static uint64_t custom_beat_due;
static hc_video custom_surface;
static int custom_video_step(void);
static int custom_video_acknowledge(unsigned,unsigned);
static int custom_scanout_check(void);
static int custom_heartbeat(void);
#endif
static struct {uint64_t status,param;} events[16];
static unsigned event_count,event_dropped;
static int os_active(void){return system_menu||system_drawing;}
static uint64_t now(void){return (uint64_t)sys_time_get_system_time();}
static void app_log(const char *fmt,...)
{
 if(log_fd<0||!log_ok||log_bytes>1024u*1024u)return;
 char line[768];int at=snprintf(line,sizeof(line),"%llu ",(unsigned long long)(now()/1000));
 va_list ap;va_start(ap,fmt);int n=vsnprintf(line+at,sizeof(line)-(size_t)at-2,fmt,ap);va_end(ap);
 if(n<0){log_ok=0;return;}
 size_t length=(size_t)n+(size_t)at;if(length>sizeof(line)-2)length=sizeof(line)-2;
 line[length++]='\n';uint64_t wrote=0;
 if(sysLv2FsWrite(log_fd,line,length,&wrote)||wrote!=length||sysLv2FsFsync(log_fd))log_ok=0;
 else log_bytes+=length;
}
static void event(uint64_t status,uint64_t param,void *arg)
{
 (void)arg;
 /* Do not perform file I/O from inside a firmware callback. */
 if(event_count<16){events[event_count].status=status;events[event_count++].param=param;}else event_dropped++;
 if(status==CELL_SYSUTIL_REQUEST_EXITGAME)exiting=1;
 if(status==CELL_SYSUTIL_DRAWING_BEGIN){system_drawing=1;input_armed=0;}
 if(status==CELL_SYSUTIL_DRAWING_END){system_drawing=0;refresh=1;}
 if(status==CELL_SYSUTIL_SYSTEM_MENU_OPEN){system_menu=1;input_armed=0;}
 if(status==CELL_SYSUTIL_SYSTEM_MENU_CLOSE){system_menu=0;refresh=1;}
}
static int pump(void)
{
 int rc=cellSysutilCheckCallback();
 for(unsigned i=0;i<event_count;i++){
  uint64_t s=events[i].status;
  const char *name=s==CELL_SYSUTIL_REQUEST_EXITGAME?"EXIT_GAME":s==CELL_SYSUTIL_DRAWING_BEGIN?"DRAWING_BEGIN":
   s==CELL_SYSUTIL_DRAWING_END?"DRAWING_END":s==CELL_SYSUTIL_SYSTEM_MENU_OPEN?"MENU_OPEN":
   s==CELL_SYSUTIL_SYSTEM_MENU_CLOSE?"MENU_CLOSE":"OTHER";
  app_log("Sysutil %s status=%04llx param=%llx menu=%d drawing=%d exit=%d",name,
   (unsigned long long)s,(unsigned long long)events[i].param,system_menu,system_drawing,exiting);
 }
 event_count=0;if(event_dropped){app_log("Sysutil dropped events=%u",event_dropped);event_dropped=0;}
#ifdef CRT_ENABLE_CUSTOM_HDMI
 /* GPU waits keep pumping OS events, including a prolonged PS menu.
  * Keep the owner lease fresh while that app is still servicing callbacks. */
 if(custom_app_owner&&now()>=custom_beat_due&&custom_heartbeat())exiting=1;
#endif
 if(rc){app_log("Callback error=%08x",(unsigned)rc);exiting=1;}
 return !exiting;
}
#ifndef APP_HOST_TEST
static uint64_t read_mapi(void *u,uint64_t address)
{(void)u;lv2syscall3(8,0x7777,0x1008,address);return_to_user_prog(uint64_t);}
static void write_mapi(void *u,uint64_t address,uint64_t value)
{(void)u;lv2syscall4(8,0x7777,0x1009,address,value);}
static uint64_t read_cfw(void *u,uint64_t address)
{(void)u;lv2syscall1(8,address);return_to_user_prog(uint64_t);}
static void write_cfw(void *u,uint64_t address,uint64_t value)
{(void)u;lv2syscall2(9,address,value);}
/* 4.93 syscall 369 checks access, then returns on zero length before buffer
 * allocation/copy or UART lookup/send (docs/288P_ACTIVATION.md). */
static int probe_uart_permission(void)
{lv2syscall3(369,0,0,2);return_to_user_prog(int);}
#else
static uint64_t read_mapi(void *u,uint64_t address){(void)u;(void)address;return 0;}
static uint64_t read_cfw(void *u,uint64_t address){return read_mapi(u,address);}
static void write_mapi(void *u,uint64_t address,uint64_t value){(void)u;(void)address;(void)value;}
static void write_cfw(void *u,uint64_t address,uint64_t value){write_mapi(u,address,value);}
static int probe_uart_permission(void){return mock_uart_permission(0,0,2);}
#endif
static int flag_present(const char *path);
static int read_text(const char *path,char *buf,size_t capacity,size_t *len);
/* ---- 15 kHz resolution presets ---------------------------------------------
 * SNES width (PROVEN on the owner's CRT, experiment F, 2026-11-21): 54 MHz
 * stays fixed (the analog encoder supplies it); the horizontal scaler is
 * switched on with factor 1/5, so each framebuffer pixel lasts 5 ticks
 * instead of 4 (1.25x). A 2x SNES image (512 px) then gives 10 ticks per SNES
 * pixel, the real console's width. Only ~576 of the 720 framebuffer pixels fit
 * a line, so the scanout start moves 72 px (288 bytes) right to centre it.
 *  - metadata word 1: 5 ticks/pixel, 3601 active ticks (validator needs
 *    ticks/5 >= 720; ticks != 720*5 enables the scaler)
 *  - sysmgr placement 0x80002dc0: window end fixed at 2879 (stock SD value)
 *  - LV1 flip paths: addic +0x120 before each display-start store */
enum {CLOCK_PRESET_NONE,CLOCK_PRESET_SNES,CLOCK_PRESET_SNES_PAL,CLOCK_PRESET_ARCADE};
static int clock_preset;
static int apply_clock_preset(void)
{
 /* Arcade 384 at 1x: 6 ticks/pixel, scanout +120 px. EXPERIMENTAL, untested
  * on a console; docs/WIDTHS_15KHZ.md. */
 if(clock_preset==CLOCK_PRESET_ARCADE){
  if(patch_set_arcade_width(&patch,0)){app_log("Arcade width preset refused");return -1;}
  app_log("Arcade width preset ACTIVE (NTSC 240p): 6 ticks/pixel, window end 2879, scanout +480 bytes");
  return 0;
 }
 if(clock_preset!=CLOCK_PRESET_SNES&&clock_preset!=CLOCK_PRESET_SNES_PAL)return 0;
 int pal=clock_preset==CLOCK_PRESET_SNES_PAL;
 if(patch_set_snes_width(&patch,pal)){app_log("SNES width preset refused");return -1;}
 app_log("SNES width preset ACTIVE (%s): 5 ticks/pixel, window end 2879, scanout +288 bytes",pal?"PAL 288p":"NTSC 240p");
 return 0;
}
/* Experiment: /dev_hdd0/tmp/240p_hclock_exp.txt holds two hex words (raster
 * words 0 and 1 of the NTSC candidate). Bounded by patch_set_hclock(). */
#define HCLOCK_EXP_PATH "/dev_hdd0/tmp/240p_hclock_exp.txt"
/* Experiment file, keyword lines (all values hex):
 *   raster w0 w1 w2 w3 w4 w5 w6   full NTSC 240p candidate raster
 *   meta1 word                    metadata word 1 (ticks/pixel, active ticks)
 *   aux va value                  whitelisted clock-record/index word
 * The older "w0 w1 [meta1]" form is still accepted. Every value is bounded by
 * patch_set_*(); anything refused leaves the normal candidate in place. */
static void load_hclock_override(void)
{
 char text[1024];size_t len=0;
 if(read_text(HCLOCK_EXP_PATH,text,sizeof(text),&len)!=0)return;
 char *p=text;
 while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')p++;
 if((*p>='0'&&*p<='9')||(*p>='a'&&*p<='f')||(*p>='A'&&*p<='F')){
  char *end=NULL;unsigned long long w0=strtoull(p,&end,16);
  char *next=end;unsigned long long w1=strtoull(next,&end,16);
  if(end==next||patch_set_hclock(&patch,w0,w1)){app_log("Horizontal clock experiment REFUSED (out of bounds or malformed)");return;}
  app_log("Horizontal clock experiment ACTIVE: raster w0=%016llx w1=%016llx (NTSC 240p candidate only)",w0,w1);
  next=end;unsigned long long m1=strtoull(next,&end,16);
  if(end!=next){
   if(patch_set_meta1(&patch,m1))app_log("Sample multiplier experiment REFUSED (out of bounds)");
   else app_log("Sample multiplier experiment ACTIVE: metadata word1=%016llx (NTSC 240p candidate only)",m1);
  }
  return;
 }
 int bad=0;
 for(char *line=strtok(text,"\n");line;line=strtok(NULL,"\n")){
  char *end=NULL;
  while(*line==' '||*line=='\t')line++;
  if(!strncmp(line,"raster",6)){
   uint64_t w[7];char *q=line+6;
   for(int i=0;i<7;i++){w[i]=strtoull(q,&end,16);if(end==q){bad=1;break;}q=end;}
   if(bad||patch_set_raster(&patch,w)){app_log("Clock experiment raster REFUSED");bad=1;break;}
   app_log("Clock experiment raster ACTIVE: %016llx %016llx ... w4=%016llx w5=%016llx",
    (unsigned long long)w[0],(unsigned long long)w[1],(unsigned long long)w[4],(unsigned long long)w[5]);
  }else if(!strncmp(line,"meta1",5)){
   unsigned long long m=strtoull(line+5,&end,16);
   if(end==line+5||patch_set_meta1(&patch,m)){app_log("Clock experiment meta1 REFUSED");bad=1;break;}
   app_log("Clock experiment meta1 ACTIVE: %016llx",m);
  }else if(!strncmp(line,"aux",3)){
   char *q=line+3;unsigned long long va=strtoull(q,&end,16);
   if(end==q){bad=1;break;}
   q=end;unsigned long long v=strtoull(q,&end,16);
   if(end==q||patch_set_aux(&patch,(uint32_t)va,v)){app_log("Clock experiment aux %llx REFUSED",va);bad=1;break;}
   app_log("Clock experiment aux ACTIVE: va=%08llx value=%016llx",va,v);
  }
 }
 if(bad){
  /* All or nothing: drop every override so the proven candidate is used. */
  patch.raster_override=patch.meta1_override=patch.hclock_override=0;patch.aux_count=0;
  app_log("Clock experiment file refused; using the normal 240p candidate");
 }
}
static int inspect(void)
{
 if(flow.pending)return -1;
 uart_permission=probe_uart_permission();uart_probed=1;
 app_log("AV UART permission probe rc=%08x bytes=0; no command sent",(unsigned)uart_permission);
 memset(&patch,0,sizeof(patch));patch.log=app_log;
 /* The experiment flags are read here, after the context is cleared and
  * before the targets are resolved: the scaler mode changes what the
  * resolver accepts as the candidate bytes. */
 patch.meta_height_mode=flag_present(META240_FLAG)?1:0;
 patch.scaler_mode=0; /* Retired after live register tests; use field fetching. */
 app_log("Metadata height mode=%d (1 = patched active height); scaler mode=%d",
  patch.meta_height_mode,patch.scaler_mode);
 if(patch.scaler_mode)app_log("Scaler candidate=Y-enable mask=0x10, source-step 2.0; execution and hardware effect UNVERIFIED");
 if(clock_preset){if(apply_clock_preset())return -1;}
 else load_hclock_override();
 memset(&cached_video,0,sizeof(cached_video));
 patch.read=read_mapi;patch.write=write_mapi;backend=1;
 if(patch_resolve(&patch)){
  patch.read=read_cfw;patch.write=write_cfw;backend=2;
  if(patch_resolve(&patch)){backend=0;return -1;}
 }
 /* Log only after resolution populated the metadata snapshot. */
 for(int p=0;p<METADATA_PROBE_PROFILES;p++){
  const uint64_t *m=patch.metadata_probe[p];
  app_log("AV metadata profile=%d interlace=%u sample_multiplier=%u width_samples=%u height=%u family=%u (table RAM only)",
   p+1,(unsigned)m[0],(unsigned)(m[1]>>32),(unsigned)m[1],
   (unsigned)(m[2]>>32),(unsigned)m[2]);
 }
 app_log("LV1 backend=%s NTSC=%d PAL=%d",backend==1?"PS3MAPI":"CFW 8/9",patch_state(&patch,0),patch_state(&patch,1));
 if(patch_read_cached_video(&patch,&cached_video))app_log("AV cache snapshot unavailable: %s",cached_video.error);
 return 0;
}
static int wait_flip(void)
{
 if(!pending)return 0;
 uint64_t deadline=now()+2000000;
 while(cellGcmGetFlipStatus()!=0){
  if(!pump())return -1;
  /* Firmware can suspend application GPU work while its UI is active. */
  if(os_active())deadline=now()+2000000;
  else if(now()>=deadline){app_log("GPU flip timeout");gpu_ok=0;return -1;}
  usleep(1000);
 }
 pending=0;completed_frames++;
 if(completed_frames<=2)app_log("Frame %u flip completed",completed_frames);
 return 0;
}
static int drain(void)
{
 CellGcmContextData *ctx=CELL_GCM_CURRENT;uint32_t expected=++label_value;
 volatile uint32_t *label=(volatile uint32_t *)cellGcmGetLabelAddress(255);
 if(!label){gpu_ok=0;return -1;}
 cellGcmSetWriteBackEndLabel(ctx,255,expected);cellGcmFlush(ctx);
 uint64_t deadline=now()+2000000;
 while(*label!=expected){
  if(!pump())return -1;
  if(os_active())deadline=now()+2000000;
  else if(now()>=deadline){app_log("GPU fence timeout");gpu_ok=0;return -1;}
  usleep(1000);
 }
 return 0;
}
static int active_raster_height(void)
{
 /* Both field-fetch recipes consume the full 480/576-line framebuffer. */
 return resolution.height;
}
static int read_video(void)
{
 videoState next={0};videoResolution res={0};videoDeviceInfo info={0};
 int rc=videoGetState(0,0,&next);
 /* videoGetState is a thin adapter to native cellVideoOutGetState. Its
  * enabled state is 0; legacy VIDEO_STATE_ENABLED incorrectly denotes 1. */
 if(rc||next.state!=CELL_VIDEO_OUT_OUTPUT_STATE_ENABLED){app_log("Video state rc=%08x state=%u id=%u scan=%u",(unsigned)rc,next.state,next.displayMode.resolution,next.displayMode.scanMode);return -1;}
 rc=videoGetResolution(next.displayMode.resolution,&res);
 if(rc||res.width<640||res.height<480||res.width>1920||res.height>1080){app_log("Invalid resolution rc=%08x id=%u size=%ux%u",(unsigned)rc,next.displayMode.resolution,res.width,res.height);return -1;}
 int info_rc=videoGetDeviceInfo(0,0,&info);
 app_log("Video readback id=%u scan=%u aspect=%u refresh=%u surface=%ux%u port=%02x device_rc=%08x",
  next.displayMode.resolution,next.displayMode.scanMode,next.displayMode.aspect,next.displayMode.refreshRates,
  res.width,res.height,info.portType,(unsigned)info_rc);
 state=next;device=info;
#ifdef CRT_ENABLE_CUSTOM_HDMI
 if(custom_surface.magic==HC_MAGIC&&custom_surface.width){res.width=(uint16_t)custom_surface.width;res.height=(uint16_t)custom_surface.height;}
 pitch=custom_surface.magic==HC_MAGIC&&custom_surface.width?custom_surface.pitch:((res.width*4u+1023u)&~1023u);
 unsigned factor=custom_surface.magic==HC_MAGIC&&custom_surface.width?custom_surface.factor:1u;
 if(!factor||factor>2||pitch<res.width*4u||pitch>8192||(uint64_t)pitch*factor*res.height>DISPLAY_BYTES)return -1;
 resolution=res;
 for(int i=0;i<2;i++)if(cellGcmSetDisplayBuffer((uint8_t)i,offsets[i],pitch*factor,res.width,res.height))return -1;
#else
 resolution=res;pitch=res.width*4u;
 for(int i=0;i<2;i++)if(cellGcmSetDisplayBuffer((uint8_t)i,offsets[i],pitch,res.width,res.height))return -1;
#endif
 int eff_h=active_raster_height();
 int is_interlaced=(next.displayMode.scanMode==VIDEO_SCANMODE_INTERLACE);
 if(patch.ready&&(patch_state(&patch,0)==STATE_PATCHED||patch_state(&patch,1)==STATE_PATCHED))is_interlaced=0;
 ui_layout_init(&layout,res.width,eff_h,next.displayMode.aspect==VIDEO_ASPECT_16_9,is_interlaced);
 return 0;
}
static int available(void *u,unsigned id)
{
 (void)u;int rc=videoGetResolutionAvailability(0,id,VIDEO_ASPECT_4_3,0);
 app_log("Resolution availability id=%u result=%08x",id,(unsigned)rc);return rc;
}
static int analog(void)
{
 return device.portType==VIDEO_PORT_COMPOSITE||device.portType==VIDEO_PORT_COMPONENT||
  device.portType==VIDEO_PORT_RGB||device.portType==VIDEO_PORT_SCART||device.portType==VIDEO_PORT_D;
}
static int load_vsh_plugin(unsigned slot, const char *path) {
#ifndef APP_HOST_TEST
 int rc;
 app_log("Cobra load begin slot=%u", slot);
 lv2syscall5(8, COBRA_LOAD_VSH_PLUGIN, slot, (uint64_t)(uintptr_t)path, 0, 0);
 rc=(int)p1; /* r3 holds the syscall result; register_passing_1 reads r4 */
 app_log("Cobra load slot=%u rc=%08x", slot, (unsigned)rc);
 return rc;
#else
 (void)slot; (void)path; return 0;
#endif
}
static int unload_vsh_plugin(unsigned slot) {
#ifndef APP_HOST_TEST
 int rc;
 lv2syscall2(8, COBRA_UNLOAD_VSH_PLUGIN, slot);
 rc=(int)p1;
 app_log("Cobra unload slot=%u rc=%08x", slot, (unsigned)rc);
 return rc;
#else
 (void)slot; return 0;
#endif
}
static int flag_present(const char *path) {
#ifndef APP_HOST_TEST
 sysFSStat st;return sysLv2FsStat(path,&st)==0;
#else
 (void)path;return 0;
#endif
}
static void write_flag(const char *path) {
#ifndef APP_HOST_TEST
 int fd=-1;if(sysLv2FsOpen(path,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&fd,0666,NULL,0)==0)sysLv2FsClose(fd);
#else
 (void)path;
#endif
}
static void clear_flag(const char *path) {
#ifndef APP_HOST_TEST
 (void)sysLv2FsUnlink(path);
#else
 (void)path;
#endif
}
static int write_target(unsigned target) {
#ifndef APP_HOST_TEST
 int fd=-1;uint64_t wr=0;char data[2]={(char)('0'+target),'\n'};
 if(sysLv2FsOpen(TARGET_PATH,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&fd,0666,NULL,0))return -1;
 int rc=sysLv2FsWrite(fd,data,sizeof(data),&wr);
 if(!rc)rc=sysLv2FsFsync(fd);
 sysLv2FsClose(fd);return rc||wr!=sizeof(data)?-1:0;
#else
 (void)target;return 0;
#endif
}
/* Named setting through the owner's existing webMAN service, loopback only.
 * Bound socket waits; accept a real HTTP 200 plus the setting's readback. */
static int registry_request(void *u,const char *path,char *reply,size_t capacity) {
 (void)u;
#ifndef APP_HOST_TEST
 int owned=netInitialize()==0,rc=-1,fd=socket(AF_INET,SOCK_STREAM,0);
 if(fd<0){if(owned)netDeinitialize();return -1;}
 struct timeval timeout={3,0};
 if(setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout))||
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout)))goto done;
 struct sockaddr_in addr;memset(&addr,0,sizeof(addr));addr.sin_family=AF_INET;
 addr.sin_port=htons(80);addr.sin_addr.s_addr=htonl(0x7f000001u);
 if(connect(fd,(struct sockaddr *)&addr,sizeof(addr)))goto done;
 char request[256];int n=snprintf(request,sizeof(request),"GET %s HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n",path);
 if(n<0||(size_t)n>=sizeof(request))goto done;
 for(int sent=0;sent<n;){int count=(int)send(fd,request+sent,(size_t)(n-sent),0);if(count<=0)goto done;sent+=count;}
 size_t used=0;reply[0]=0;
 while(used+1<capacity){
  int count=(int)recv(fd,reply+used,capacity-used-1,0);
  if(count<0)goto done;
  if(!count)break;
  used+=(size_t)count;reply[used]=0;
 }
 if(used+1==capacity)goto done;
 if(!strncmp(reply,"HTTP/1.0 200",12)||!strncmp(reply,"HTTP/1.1 200",12))rc=0;
done:
 socketclose(fd);if(owned)netDeinitialize();return rc;
#else
 (void)path;(void)reply;(void)capacity;return -1;
#endif
}
static int cobra_mapi(unsigned op, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
#ifndef APP_HOST_TEST
 lv2syscall6(8, 0x7777, op, a, b, c, d);
 return_to_user_prog(int);
#else
 (void)op;(void)a;(void)b;(void)c;(void)d;
 return (int)0x80010006u;
#endif
}
static int helper_info(void *u,unsigned slot,char *name,char *path)
{
 (void)u;
 int rc=cobra_mapi(0x47,slot,(uint64_t)(uintptr_t)name,(uint64_t)(uintptr_t)path,0);
 name[95]=path[255]=0;
 app_log("VSH slot %u rc=%08x name=%s path=%s",slot,(unsigned)rc,name,path);return rc;
}
static int helper_load(void *u,unsigned slot)
{(void)u;return load_vsh_plugin(slot,"/dev_hdd0/plugins/vsh_240p.sprx");}
static int helper_unload(void *u,unsigned slot)
{(void)u;return unload_vsh_plugin(slot);}
static plugin_lifecycle helper_ops(void)
{
 plugin_lifecycle ops={0};ops.info=helper_info;ops.load=helper_load;ops.unload=helper_unload;return ops;
}
/* Deploy is needed unless the installed file is byte-identical to the staged
 * build. A size-only comparison silently skipped the deploy whenever a
 * rebuild produced the same byte count: the console kept running the OLD
 * plugin while the app reported "already current", so a new plugin build
 * never reached the unit (observed 2026-11-13: the v3 plugin stayed on the
 * console because the v2 plugin had the same 8112-byte length). */
static int deploy_needed(int src_size,uint64_t src_hash,int dst_size,uint64_t dst_hash)
{
 return src_size<=0||dst_size!=src_size||dst_hash!=src_hash;
}
/* FNV-1a 64 over the file contents; also returns the byte count. */
static uint64_t file_digest(const char *path,int *size_out)
{
#ifndef APP_HOST_TEST
 int fd=-1;uint64_t hash=UINT64_C(14695981039346656037),total=0;
 if(sysLv2FsOpen(path,SYS_O_RDONLY,&fd,0,NULL,0)!=0)return 0;
 unsigned char buf[2048];uint64_t rd=0;
 while(sysLv2FsRead(fd,buf,sizeof(buf),&rd)==0&&rd>0){
  total+=rd;
  for(uint64_t i=0;i<rd;i++)hash=(hash^buf[i])*UINT64_C(1099511628211);
 }
 sysLv2FsClose(fd);
 if(size_out)*size_out=(int)total;
 return total?hash:0;
#else
 (void)path;if(size_out)*size_out=0;return 0;
#endif
}
static void deploy_enforcer(void) {
#ifndef APP_HOST_TEST
 const char *src_path="/dev_hdd0/game/PS240P001/USRDIR/vsh_240p.sprx";
 const char *dst_path="/dev_hdd0/plugins/vsh_240p.sprx";
 int src_size=0,dst_size=0;
 uint64_t src_hash=file_digest(src_path,&src_size);
 uint64_t dst_hash=file_digest(dst_path,&dst_size);
 app_log("Enforcer staged=%u bytes hash=%08x%08x installed=%u bytes hash=%08x%08x",
  (unsigned)src_size,(unsigned)(src_hash>>32),(unsigned)(src_hash&0xffffffffu),
  (unsigned)dst_size,(unsigned)(dst_hash>>32),(unsigned)(dst_hash&0xffffffffu));
 if(!deploy_needed(src_size,src_hash,dst_size,dst_hash)){
  app_log("Enforcer plugin already current (%u bytes)",(unsigned)dst_size);
  return;
 }
 if(src_size<=0){app_log("Enforcer deploy: USRDIR source missing or empty");return;}
 int in_fd=-1,out_fd=-1;
 if(sysLv2FsOpen(src_path,SYS_O_RDONLY,&in_fd,0,NULL,0)==0){
  if(sysLv2FsOpen(dst_path,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&out_fd,0777,NULL,0)==0){
   char buf[2048];uint64_t rd=0,wr=0;int bad=0;
   while(sysLv2FsRead(in_fd,buf,sizeof(buf),&rd)==0&&rd>0){
    if(sysLv2FsWrite(out_fd,buf,rd,&wr)!=0||wr!=rd){bad=1;break;}
   }
   sysLv2FsClose(out_fd);
   if(bad)app_log("Enforcer deploy: write error");
  }
  sysLv2FsClose(in_fd);
 }
 int done_size=0;uint64_t done_hash=file_digest(dst_path,&done_size);
 if(!deploy_needed(src_size,src_hash,done_size,done_hash))
  app_log("Enforcer deployed to %s (%u bytes hash=%08x%08x)",dst_path,(unsigned)done_size,
   (unsigned)(done_hash>>32),(unsigned)(done_hash&0xffffffffu));
 else
  app_log("Enforcer deploy FAILED (now %u bytes hash=%08x%08x, expected %u bytes hash=%08x%08x)",
   (unsigned)done_size,(unsigned)(done_hash>>32),(unsigned)(done_hash&0xffffffffu),
   (unsigned)src_size,(unsigned)(src_hash>>32),(unsigned)(src_hash&0xffffffffu));
#endif
}
static int configure_full(unsigned id,unsigned aspect,unsigned format,unsigned pitch_extra)
{
 if(wait_flip()||drain())return -1;
 videoResolution res={0};videoConfiguration cfg={0};
 int rc=videoGetResolution((int)id,&res);if(rc)return -1;
 cfg.resolution=(uint8_t)id;cfg.format=(uint8_t)format;
 cfg.aspect=(uint8_t)aspect;
 cfg.pitch=res.width*4u;
#ifdef CRT_ENABLE_CUSTOM_HDMI
 cfg.pitch=(cfg.pitch+1023u)&~1023u;
#endif
 cfg.pitch+=pitch_extra;
 /* Nonblocking firmware request; wait for an enabled, matching readback. */
 rc=videoConfigure(0,&cfg,NULL,0);
 app_log("videoConfigure id=%u aspect=%u format=%u pitch=%u result=%08x",id,(unsigned)cfg.aspect,(unsigned)cfg.format,cfg.pitch,(unsigned)rc);
 if(rc)return -1;
 uint64_t deadline=now()+5000000;
 for(;;){
  videoState next={0};rc=videoGetState(0,0,&next);
  if(rc){app_log("Video transition query=%08x",(unsigned)rc);return -1;}
  if(next.state==CELL_VIDEO_OUT_OUTPUT_STATE_ENABLED&&next.displayMode.resolution==id)break;
  (void)pump();if(now()>=deadline){app_log("Video transition timeout id=%u state=%u reported_id=%u",id,next.state,next.displayMode.resolution);return -1;}
  usleep(1000);
 }
 /* Registering display buffers does not initialize the scanout format.
  * Check the real app configuration before drawing packed 32-bit pixels. */
 videoConfiguration actual={0};rc=videoGetConfiguration(0,&actual,NULL);
 app_log("Framebuffer configuration readback rc=%08x id=%u format=%u pitch=%u expected_pitch=%u",
  (unsigned)rc,actual.resolution,actual.format,actual.pitch,cfg.pitch);
 if(rc||actual.resolution!=id||actual.format!=cfg.format||actual.pitch!=cfg.pitch)return -1;
 return read_video();
}
static unsigned current_aspect(void)
{return state.displayMode.aspect==VIDEO_ASPECT_16_9?VIDEO_ASPECT_16_9:VIDEO_ASPECT_4_3;}
static int configure(void *u,unsigned id)
{(void)u;return configure_full(id,current_aspect(),VIDEO_BUFFER_FORMAT_XRGB,0);}
/* Same SD mode, re-requested with one non-timing field changed and then
 * restored, so the firmware does not drop it as a same-mode no-op. Variants in
 * order: buffer format (XBGR), pitch (+1024). Aspect was dropped in dev10: 16:9
 * is refused at 576i on the owner's console (8002b226). After each, the AV head
 * profile-index flag (cleared by the caller) is checked: back to valid means the
 * AV mode-setter ran. Stops at the first variant that reaches it. */
static int reassert(void *u,unsigned id)
{
 (void)u;unsigned a=current_aspect();
 static const char *names[2]={"format","pitch"};
 for(int v=0;v<2;v++){
  int rc=configure_full(id,a,v==0?VIDEO_BUFFER_FORMAT_XBGR:VIDEO_BUFFER_FORMAT_XRGB,v==1?1024u:0u);
  int back=configure_full(id,a,VIDEO_BUFFER_FORMAT_XRGB,0);
  int ran=patch_head_reprogrammed(&patch);
  app_log("Reassert variant=%s id=%u rc=%d back=%d head=%d reprogrammed=%d",names[v],id,rc,back,patch.cleared_head,ran);
  if(back)return -1;
  if(!rc&&ran)return 0;
 }
 return -1;
}
static int frame(const ui_view *view)
{
 if(!gpu_ok||!pump())return -1;
#ifdef CRT_ENABLE_CUSTOM_HDMI
 if(custom_video_step())return -1;
 if(custom_paused){usleep(16000);return 0;}
#endif
 if(wait_flip())return -1;
#ifdef CRT_ENABLE_CUSTOM_HDMI
 if(custom_bind_operation&&submitted_frames-custom_bound_start>=2){
  if(custom_scanout_check()){(void)custom_video_acknowledge(HC_VIDEO_BIND,2);return -1;}
  if(custom_video_acknowledge(HC_VIDEO_BIND,0))return -1;
  app_log("Custom source bound operation=%u size=%ux%u pitch=%u factor=%u",custom_bind_operation,resolution.width,resolution.height,pitch,custom_surface.factor);
  custom_bind_operation=0;
 }
#endif
 /* Follow the SDK sysmenu sample: freeze the scene but KEEP flipping while
  * the OS draws. Stop application input/edits, not the presentation loop. */
 if(refresh&&!os_active()){
  if(drain())return -1;
  if(!os_active()){
   refresh=0;presented_hash=0;hash_frames=0;
   /* VSH can finish writing dimming/spinner pixels after its close events.
    * Repaint through the handoff instead of caching the first two frames. */
   redraw_until=now()+1000000;
   if(read_video())return -1;
  }
 }
 /* Prime BOTH registered buffers on content change before idle reuse. */
 uint64_t hash=UINT64_C(14695981039346656037);
 const char *strings[258];int string_count=0;
 strings[string_count++]=view->title;strings[string_count++]=view->text;
 for(int i=0;view->items&&i<view->count&&i<256;i++)strings[string_count++]=view->items[i];
 for(int i=0;i<string_count;i++){
  const unsigned char *s=(const unsigned char *)(strings[i]?strings[i]:"");
  do{hash=(hash^*s)*UINT64_C(1099511628211);}while(*s++);
 }
 hash=(hash^(unsigned)view->selected)*UINT64_C(1099511628211);
 hash=(hash^(unsigned)view->page)*UINT64_C(1099511628211);
 hash=(hash^resolution.width)*UINT64_C(1099511628211);
 hash=(hash^resolution.height)*UINT64_C(1099511628211);
 int eff_h=active_raster_height();
 hash=(hash^(unsigned)eff_h)*UINT64_C(1099511628211);
 hash=(hash^(unsigned)pattern_mode)*UINT64_C(1099511628211);
 hash=(hash^(unsigned)gamma_preview)*UINT64_C(1099511628211);
 hash=(hash^(unsigned)gamma_value)*UINT64_C(1099511628211);
 hash=(hash^(unsigned)gamma_digit)*UINT64_C(1099511628211);
 hash=(hash^gamma_system_value)*UINT64_C(1099511628211);
 if(hash!=presented_hash){hash_frames=0;presented_hash=hash;}
 if(hash_frames>=2&&!os_active()&&now()>=redraw_until){usleep(16000);return 0;}
 if(drain())return -1;
 int is_interlaced=(state.displayMode.scanMode==VIDEO_SCANMODE_INTERLACE);
 if(patch.ready&&(patch_state(&patch,0)==STATE_PATCHED||patch_state(&patch,1)==STATE_PATCHED))is_interlaced=0;
 ui_layout_init(&layout,resolution.width,eff_h,state.displayMode.aspect==VIDEO_ASPECT_16_9,is_interlaced);
 for(unsigned i=0;i<(unsigned)resolution.width*resolution.height;i++)software[i]=UI_BACKGROUND;
 ui_canvas canvas={software,resolution.width,NULL,NULL};
 if(gamma_preview){
  if(ui_render_gamma(&layout,&canvas,&drawn,gamma_value,gamma_digit,gamma_ramp,(int)gamma_system_value))return -1;
 }else if(pattern_mode){
  /* Pattern fills the public buffer: the low-line content sits on top, the
   * magenta band marks the area a cropped 240-line raster would hide. */
  if(ui_render_pattern(&canvas,resolution.width,resolution.height,eff_h<64?64:eff_h))return -1;
 } else if((!os_active()||!submitted_frames)&&ui_render(&layout,view,&canvas,&drawn))return -1;
#ifdef CRT_ENABLE_CUSTOM_HDMI
 for(unsigned y=0;y<resolution.height;y++)memcpy((unsigned char *)buffers[front]+(size_t)y*pitch,
  software+(size_t)y*resolution.width,(size_t)resolution.width*4u);
#else
 memcpy(buffers[front],software,(size_t)pitch*resolution.height);
#endif
 if(submitted_frames<2){
  unsigned ink=0,first=0;
  for(unsigned i=0;i<(unsigned)resolution.width*resolution.height;i++)if(software[i]!=UI_BACKGROUND){if(!ink)first=i;ink++;}
  app_log("Frame %u rendered: buffer=%d offset=%08x size=%ux%u ink=%u sample=%08x/%08x",
   submitted_frames+1,front,offsets[front],resolution.width,resolution.height,ink,software[first],buffers[front][first]);
 }
 atomic_thread_fence(memory_order_seq_cst);cellGcmResetFlipStatus();
 int rc=cellGcmSetFlip(CELL_GCM_CURRENT,(uint8_t)front);
 if(rc){app_log("Flip submission=%08x",(unsigned)rc);gpu_ok=0;return -1;}
 cellGcmSetWaitFlip(CELL_GCM_CURRENT);cellGcmFlush(CELL_GCM_CURRENT);
 submitted_frames++;hash_frames++;
 if(submitted_frames<=2)app_log("Frame %u flip submitted: buffer=%d",submitted_frames,front);
 pending=1;front^=1;usleep(10000);return 0;
}
enum {UP=1,DOWN=2,CROSS=4,CIRCLE=8,LEFT=16,RIGHT=32};
static unsigned input(void)
{
 if(os_active())return 0;
 unsigned pressed=0;int any_held=0,saw_data=0;padInfo info={0};
 if(ioPadGetInfo(&info))return 0;
 for(int i=0;i<7;i++){
  if(!info.status[i]){held[i]=0;continue;}
  padData pd={0};if(ioPadGetData(i,&pd)||pd.len<=0){any_held|=held[i]!=0;continue;}
  saw_data=1;
  unsigned b=(pd.BTN_UP?UP:0)|(pd.BTN_DOWN?DOWN:0)|(pd.BTN_CROSS?CROSS:0)|(pd.BTN_CIRCLE?CIRCLE:0)|
   (pd.BTN_LEFT?LEFT:0)|(pd.BTN_RIGHT?RIGHT:0);
  pressed|=b&~held[i];held[i]=b;any_held|=b!=0;
 }
 /* Circle used to dismiss the OS menu must not become an app quit. */
 if(!input_armed){if(saw_data&&!any_held)input_armed=1;return 0;}
 return pressed;
}
static void status(const char *title,const char *text)
{
 int page=0;ui_view view={0};view.title=title;view.text=text;view.page=page;
 while(!exiting){
  view.page=page;if(frame(&view))break;unsigned key=input();
  page=drawn.page;
  if(key&CIRCLE)break;
  if((key&UP)&&page>0)page--;
  if((key&DOWN)&&page+1<drawn.pages)page++;
  if(key&CROSS){if(page+1<drawn.pages)page++;else break;}
 }
}
static const char *memory_state(int s)
{return s==STATE_STOCK?"stock":s==STATE_PATCHED?"candidate":s==STATE_MIXED?"partial":"unavailable";}

static void gamma_edit(void)
{
 int original=gamma_value;gamma_preview=1;gamma_digit=1;
 (void)crt_gamma_ramp(gamma_value,gamma_ramp);
 ui_view view={0};view.title="Gamma preview";
 while(!exiting){
  if(frame(&view))break;unsigned key=input();
  if(key&CIRCLE){gamma_value=original;break;}
  if(key&CROSS)break;
  if(key&LEFT)gamma_digit=(gamma_digit+2)%3;
  if(key&RIGHT)gamma_digit=(gamma_digit+1)%3;
  const int steps[]={100,10,1};
  if(key&UP)gamma_value+=steps[gamma_digit];
  if(key&DOWN)gamma_value-=steps[gamma_digit];
  if(gamma_value<CRT_GAMMA_MIN)gamma_value=CRT_GAMMA_MIN;
  if(gamma_value>CRT_GAMMA_MAX)gamma_value=CRT_GAMMA_MAX;
  if(key&(UP|DOWN))(void)crt_gamma_ramp(gamma_value,gamma_ramp);
 }
 gamma_preview=0;
 app_log("Gamma preview value=%d hundredths; app framebuffer only",gamma_value);
}
static int gamma_write(const char *path,const char *text)
{
 FILE *f=fopen(path,"wb");if(!f)return -1;
 size_t n=strlen(text);int failed=fwrite(text,1,n,f)!=n;
 if(fflush(f))failed=1;if(fclose(f))failed=1;
 if(failed)return -1;
 f=fopen(path,"rb");if(!f)return -1;
 for(size_t i=0;i<n;i++)if(fgetc(f)!=(unsigned char)text[i]){fclose(f);return -1;}
 failed=fgetc(f)!=EOF||ferror(f);if(fclose(f))failed=1;return failed?-1:0;
}
static void gamma_export(void)
{
 char shader[2048],path[256],preset[256],number[5],message[640];
 crt_gamma_format(gamma_value,number);
 if(crt_gamma_shader(gamma_value,shader,sizeof(shader))<0){status("Gamma export failed","Could not generate shader.");return;}
 (void)sysLv2FsMkdir(GAMMA_DIR,0777);
 snprintf(path,sizeof(path),GAMMA_DIR "/crt-gamma-%s.cg",number);
 int rc=gamma_write(path,shader);
 snprintf(preset,sizeof(preset),"shaders = \"1\"\nshader0 = \"crt-gamma-%s.cg\"\nfilter_linear0 = \"false\"\n",number);
 snprintf(path,sizeof(path),GAMMA_DIR "/crt-gamma-%s.cgp",number);
 if(!rc)rc=gamma_write(path,preset);
 app_log("Gamma shader export value=%d rc=%d path=%s",gamma_value,rc,path);
 if(rc){status("Gamma export failed","Could not write and verify both shader files. Existing RetroArch settings were not changed.");return;}
 snprintf(message,sizeof(message),"Gamma %s shader written and read back.\n\nIn RetroArch: Quick Menu > Shaders. Enable shaders and load:\n%s\n\nSave a game/core preset if desired. This affects RetroArch content only. XMB, PS1_emu and other games are unchanged. RetroArch hardware validation pending.",number,path);
 status("RetroArch gamma shader exported",message);
}
static int gamma_load_helper(void *u,unsigned slot)
{
 /* Called only for a fresh load. An old flag can survive reboot even though
  * its timing patches cannot; loading gamma must not switch the SD family. */
 clear_flag(ENFORCER_FLAG);return helper_load(u,slot);
}
static int gamma_helper(void)
{
 int source_size=0,runtime_size=0;
 uint64_t source=file_digest("/dev_hdd0/game/PS240P001/USRDIR/vsh_240p.sprx",&source_size);
 deploy_enforcer();
 uint64_t runtime=file_digest("/dev_hdd0/plugins/vsh_240p.sprx",&runtime_size);
 if(deploy_needed(source_size,source,runtime_size,runtime))return -1;
 plugin_lifecycle ops=helper_ops();ops.load=gamma_load_helper;unsigned slot=0;int reused=0;
 /* Capability is checked below. An old resident helper needs a reboot;
  * gamma must not stop a working timing enforcer to replace it. */
 if(helper_start(&ops,0,&slot,&reused)){app_log("Gamma helper: %s",ops.error);return -1;}
 uint64_t deadline=now()+5000000;
 ui_view view={0};view.title="Preparing native gamma";view.text="Waiting for the resident display helper...";
 while(!flag_present(GAMMA_READY)&&now()<deadline&&!exiting){if(frame(&view))break;usleep(50000);}
 return flag_present(GAMMA_READY)?0:-1;
}
static int gamma_exchange(unsigned action,unsigned value)
{
#ifndef APP_HOST_TEST
 static uint32_t sequence;
 if(!sequence)sequence=(uint32_t)now();if(!++sequence)sequence++;
 gamma_request request={GAMMA_MAGIC,sequence,action,value};
 int error=0,published=gamma_publish(GAMMA_REQUEST,&request,&error);
 app_log("Gamma publish action=%u sequence=%u stage=%d errno=%d",action,sequence,published,error);
 if(published)return -2;
 uint64_t deadline=now()+3000000;
 ui_view view={0};view.title="Native gamma";view.text="Waiting for the AV service...";
 while(!exiting&&now()<deadline){
  FILE *f=fopen(GAMMA_REPLY,"rb");
  if(f){gamma_reply reply={0};size_t n=fread(&reply,1,sizeof(reply),f);fclose(f);
   if(n==sizeof(reply)&&reply.magic==GAMMA_MAGIC&&reply.sequence==sequence){
    gamma_system_value=reply.value>=50&&reply.value<=400?reply.value:0;
    app_log("Gamma reply action=%u status=%u value=%u",action,reply.status,reply.value);
    return reply.status==GAMMA_OK?0:reply.status==GAMMA_UNSUPPORTED?-3:
     reply.status==GAMMA_EXPIRED?-5:-4;
   }
  }
  if(frame(&view))break;usleep(50000);
 }
 app_log("Gamma acknowledgement timeout action=%u sequence=%u",action,sequence);return -6;
#else
 (void)action;(void)value;return -1;
#endif
}
static void gamma_native_test(void)
{
 if(gamma_helper()){
  status("Gamma helper unavailable","Reboot once after updating from an older build, then reopen CRT Toolset and try again. Native gamma currently requires the audited 4.93 CEX VSH layout. Existing timing enforcement has not been stopped.");return;
 }
 int result=gamma_exchange(GAMMA_TEST,(unsigned)gamma_value);
 if(result){
  (void)gamma_exchange(GAMMA_CANCEL,0);
  const char *message=result==-2?"Could not publish the command to the helper. No new gamma test was started. See the app log for the filesystem error.":
   result==-3?"The helper could not inspect a supported active output. Native gamma currently requires 720x480/576 analog RGB8. See the helper log.":
   result==-5?"The recovery timer expired before the app received confirmation. The helper restored the previous curve. Start a new test and press Cross to keep it before the countdown ends. The timer continues while the PS menu is open.":
   result==-6?"The helper did not acknowledge the command in time. Any test it received still has automatic recovery. See the app and helper logs.":
   "The helper reported that the native AV call or readback failed. Automatic restoration remains armed if needed. See the helper log.";
  status("Native gamma test stopped",message);return;
 }
 uint64_t deadline=now()+12000000;
 while(!exiting&&now()<deadline){
  char text[512],number[5];crt_gamma_format(gamma_value,number);
  uint64_t t=now();unsigned remaining=t<deadline?(unsigned)((deadline-t+999999)/1000000):0;
  snprintf(text,sizeof(text),"Native analog gamma %s\n\nCross: keep for this session\nCircle: restore previous curve\nAutomatic restore in %u seconds.\n\nCheck shadows and color. Global picture quality and game transitions need CRT validation. Do not combine with a gamma shader.",number,remaining);
  ui_view v={0};v.title="Keep native gamma?";v.text=text;v.page=-1;
  if(frame(&v))break;unsigned key=input();
  if(key&CIRCLE)break;
  if(key&CROSS){
   if(!gamma_exchange(GAMMA_KEEP,(unsigned)gamma_value)){
    status("Native gamma kept","The AV service accepted the curve. It remains active after exiting this app until restored, changed by another app, or rebooted. This experimental build does not force it back after game video changes. Choose Restore system gamma to undo it.");return;
   }
   break;
  }
 }
 int rc=gamma_exchange(GAMMA_CANCEL,0);
 if(!exiting)status(rc?"Gamma restore not confirmed":"Previous gamma restored",rc?"The helper's recovery timer will retry. See the helper log.":"The saved three-channel curve was restored through the native AV service.");
}
static void gamma_menu(void)
{
 int selected=0;
#ifndef APP_HOST_TEST
 gamma_system_value=0;
 if(flag_present(GAMMA_READY)){
  FILE *f=fopen(GAMMA_REPLY,"rb");if(f){gamma_reply reply={0};size_t n=fread(&reply,1,sizeof(reply),f);fclose(f);
   if(n==sizeof(reply)&&reply.magic==GAMMA_MAGIC&&reply.value>=50&&reply.value<=400)gamma_system_value=reply.value;
  }
 }
#endif
 while(!exiting){
  char label[80],number[5];crt_gamma_format(gamma_value,number);
  snprintf(label,sizeof(label),"Enter gamma value: %s",number);
  const char *options[]={label,"Test system gamma (15-second recovery)","Restore system gamma","Reset value to 1.00 (neutral)","Save gamma preference","Export RetroArch Cg shader","About gamma / calibration","Back"};
  const int count=(int)(sizeof(options)/sizeof(options[0]));
  ui_view v={0};v.title="Gamma / analog RGB experiment";v.items=options;v.count=count;v.selected=selected;v.page=-1;
  if(frame(&v))break;unsigned key=input();if(key&CIRCLE)break;
  if(key&UP)selected=(selected+count-1)%count;if(key&DOWN)selected=(selected+1)%count;
  if(key&CROSS){
   if(selected==0)gamma_edit();
   else if(selected==1)gamma_native_test();
   else if(selected==2){int rc=gamma_helper()||gamma_exchange(GAMMA_RESTORE,0);status(rc?"Gamma restore not confirmed":"System gamma restored",rc?"Reboot to load the new helper if an old one remains resident. See the helper log.":"The curve saved before the native test has been restored.");}
   else if(selected==3){gamma_value=100;}
   else if(selected==4){int rc=crt_gamma_save(GAMMA_PATH,gamma_value);app_log("Save gamma preference value=%d rc=%d",gamma_value,rc);status(rc?"Gamma save failed":"Gamma preference saved",rc?"The setting could not be saved and verified.":"Saved for CRT Toolset's next start. Saving does not apply a curve or enable gamma at boot. Choose Test system gamma to apply it.");}
   else if(selected==5)gamma_export();
   else if(selected==6)status("Gamma / CRT calibration","1.00 is neutral. Higher values brighten shadows and midtones.\n\nCalibrate the TV first:\n1. Set normal Contrast/Picture.\n2. Adjust Brightness so black is dark, keeping near-black detail visible. A black screen alone is not enough.\n3. Adjust gamma using the ramps and normal pictures, then test and keep it.\n\nAfter changing TV contrast or brightness, recheck black level, then gamma. The controls can interact.\n\nCRT Brightness sets black level. Contrast sets picture gain/white output; a CRT has no backlight.\n\nThe editor preview does not apply native gamma. Test system gamma applies it with timed recovery. Saving remembers only the value.\n\nUse supported CFW and analog RGB8 SD output. Games may reset the curve. RetroArch export is a separate alternative; avoid applying both.\n\nGamma cannot recover source values clipped to zero or repair TV hardware.");
   else break;
  }
 }
}
#ifdef CRT_ENABLE_HD540
static unsigned hd_sequence;
static unsigned hd_pending_sequence;
static int hd_publish(unsigned action,unsigned *sequence)
{
 if(!hd_sequence)hd_sequence=(unsigned)now();if(!++hd_sequence)++hd_sequence;
 /* Reuse the tested atomic 16-byte inbox publisher, with the HD magic. */
 gamma_request envelope={HD540_MAGIC,hd_sequence,action,(action==HD540_TEST||action==HD540_ROUNDTRIP||action==HD540_HDMI_CONTROL||action==HD540_HDMI_720_CONTROL)?HD540_EXPERIMENTAL_VALUE:0};
 int error=0,rc=gamma_publish(HD540_REQUEST,&envelope,&error);
 app_log("HD publish action=%u seq=%u rc=%d errno=%d",action,hd_sequence,rc,error);
 *sequence=hd_sequence;return rc;
}
static int hd_reply(unsigned sequence,hd540_reply *reply)
{
 FILE *f=fopen(HD540_REPLY,"rb");if(!f)return -1;
 unsigned char data[sizeof(*reply)+1];size_t n=fread(data,1,sizeof(data),f);int bad=ferror(f);fclose(f);
 if(bad||n!=sizeof(*reply))return -1;
 memcpy(reply,data,sizeof(*reply));
 return reply->magic==HD540_MAGIC&&reply->sequence==sequence&&reply->status<=HD540_WAIT_APP_EXIT?0:-1;
}
static void hd_run(unsigned action)
{
 if(read_video()||device.portType!=1||state.displayMode.resolution!=1||
    state.displayMode.scanMode!=0||!(state.displayMode.refreshRates&5u)||
    (state.displayMode.refreshRates&2u)||flag_present(ENFORCER_FLAG)){
  app_log("HD app preflight refused port=%u res=%u scan=%u refresh=%u",device.portType,state.displayMode.resolution,state.displayMode.scanMode,state.displayMode.refreshRates);
  status("HD experiment unavailable","Start with HDMI 1080i at 59.94/60Hz. Use Pause SD enforcement in this submenu if needed; reboot to clear old SD timing edits. This first build does not test component or RGB SCART.");return;
 }
 if(gamma_helper()||!flag_present(HD540_READY)){
  status("HD helper unavailable","Install the matching experimental build and reboot once, then reopen CRT Toolset. An older resident helper cannot perform this test. No HD patch was requested.");return;
 }
 unsigned sequence=0;if(hd_publish(action,&sequence)){
  status("HD command not sent","Could not publish the helper command. See the app log.");return;
 }
 if(action!=HD540_INSPECT)hd_pending_sequence=sequence;
 const char *names[]={"Inspection passed","Leaving 1080i","Entering candidate timing","Candidate active: 15-second test",
  "Restoring timing RAM","Recovery: selecting 720p","Recovery: returning to 1080i","Stock 1080i restored",
  "Experiment refused","Recovery stopped: reboot required","Waiting for app exit"};
 uint64_t deadline=now()+40000000;unsigned last=UINT32_MAX;int cancelled=0;
 while(!exiting&&now()<deadline){
  hd540_reply reply={0};int valid=!hd_reply(sequence,&reply);
  if(valid&&reply.status!=last){last=reply.status;app_log("HD state=%u error=%u",reply.status,reply.detail);}
  if(valid&&reply.status==HD540_WAIT_APP_EXIT&&action!=HD540_INSPECT){
   app_log("HD test queued; normal app exit before any display change");
   hd_pending_sequence=0;exiting=1;return;
  }
  if(valid&&(reply.status==HD540_DONE||reply.status==HD540_REFUSED||
      (action==HD540_INSPECT&&reply.status==HD540_IDLE))){
   if(action!=HD540_INSPECT)hd_pending_sequence=0;
   status(reply.status==HD540_REFUSED?"HD inspection refused":reply.status==HD540_DONE?"Stock 1080i restored":"HD preflight passed",
    reply.status==HD540_REFUSED?"The output/firmware guards or prerequisites did not pass. First run the stock round trip, then the stock 720p AVI-only control before the 540p candidate. Check its picture before proceeding. See /dev_hdd0/tmp/vsh_240p.log.":
    reply.status==HD540_DONE?(reply.detail?"A test/transition error occurred. The helper restored timing RAM and confirmed stock 1080i in the AV cache. This is not proof of a 540p waveform.":
    "The helper restored timing RAM and confirmed stock 1080i in the AV cache. Save the capture and logs for analysis; picture stability alone does not prove 540p."):
    "HDMI 1080i, native transition mapping and stock 4.93 timing records passed inspection. No display or timing changes were made.");return;
  }
  char text[512];const char *phase=valid?names[reply.status]:"Waiting for helper acknowledgement";
  const char *experiment=action==HD540_HDMI_720_CONTROL?
   "Control: stock progressive 720p timing and transmitter template. Only the generated AVI video code is cleared for 15 seconds.":action==HD540_HDMI_CONTROL?
   "Control: stock 1080i timing and transmitter template. Only the generated AVI video code is cleared for 15 seconds.":
   "Candidate: unverified progressive 540-active / 562-total raster with full source dimensions and AVI code 0, held for 15 seconds.";
  snprintf(text,sizeof(text),"%s\n\n%s\n\nAutomatic recovery restores RAM, selects stock 720p, then returns to 1080i.\n\nCircle: request early recovery. Leave the controller untouched to observe the test.",phase,experiment);
  ui_view view={0};view.title="Experimental HDMI 540p";view.text=text;view.page=-1;
  if(frame(&view))break;
  if((input()&CIRCLE)&&!cancelled){unsigned ignored=0;(void)hd_publish(HD540_CANCEL,&ignored);cancelled=1;}
  usleep(50000);
 }
 unsigned ignored=0;(void)hd_publish(HD540_CANCEL,&ignored);
 if(!exiting)status("HD recovery not confirmed","The app stopped waiting and requested cancellation. The resident helper retains recovery and retries. If the picture does not return, reboot. Do not start another timing experiment.");
}
static void hd_menu(void)
{
 const char *items[]={"Inspect HDMI 1080i (read only)","Test stock 720p / 1080i round trip (exit to XMB)","Test AVI packet only (stock 720p; 15 seconds)","Test AVI packet only (stock 1080i; 15 seconds)","Test 540p with custom AVI packet (15 seconds)","Pause SD enforcement (no video switch)","Back"};int selected=0;
 while(!exiting){
  if(hd_pending_sequence){
   status("HD recovery pending","The previous HD test has not confirmed restoration. Wait for recovery or reboot before another timing/gamma change.");return;
  }
  ui_view view={0};view.title="HD CRT experiments / dev19";view.items=items;view.count=7;view.selected=selected;view.page=-1;
  if(frame(&view))break;unsigned key=input();if(key&CIRCLE)break;
  if(key&UP)selected=(selected+6)%7;if(key&DOWN)selected=(selected+1)%7;
  if(key&CROSS){
   if(selected==6)break;
   if(selected==5){
    clear_flag(ENFORCER_FLAG);int armed=flag_present(ENFORCER_FLAG);
    app_log("HD pause SD enforcement: armed=%d",armed);
    status(armed?"Could not pause SD enforcement":"SD enforcement paused",
     armed?"Could not remove the helper enable flag; see the app log.":"The background SD corrector is disarmed. The video mode was not changed. Reboot if old timing edits are still active; HD inspection will check the stock records.");
   }else hd_run(selected==0?HD540_INSPECT:selected==1?HD540_ROUNDTRIP:selected==2?HD540_HDMI_720_CONTROL:selected==3?HD540_HDMI_CONTROL:HD540_TEST);
  }
 }
}
#endif
#ifdef CRT_ENABLE_PRESETS
static int pc_pending;
#define PC_HELPER "/dev_hdd0/game/PS240P001/USRDIR/" DPROBE_MODULE ".sprx"
static int pc_reply(dp_reply *reply)
{
 FILE *f=fopen(DPROBE_REPLY,"rb");if(!f)return -1;
 unsigned char bytes[sizeof(*reply)+1];size_t n=fread(bytes,1,sizeof(bytes),f);int bad=ferror(f);fclose(f);
 if(bad||n!=sizeof(*reply))return -1;memcpy(reply,bytes,sizeof(*reply));
 return reply->magic==DPROBE_MAGIC&&reply->state<=DP_WAIT_APP?0:-1;
}
static int pc_helper(void)
{
 int source_size=0;uint64_t source=file_digest(PC_HELPER,&source_size);
 if(source_size<=0)return -1;
 unsigned resident=0,empty=0;char resident_path[256]={0};
 for(unsigned slot=1;slot<=6;slot++){
  char name[96]={0},path[256]={0};int rc=helper_info(0,slot,name,path);
  if((uint32_t)rc==0x80010006u){if(!empty)empty=slot;continue;}
  if(rc)return -1;
  if(!strcmp(name,"vsh_240p"))return -1;
  if(!strcmp(name,DPROBE_MODULE)){
   if(resident)return -1;resident=slot;snprintf(resident_path,sizeof(resident_path),"%s",path);
  }else if(!strcmp(name,"crt_display_probe")||!strcmp(name,"crt_xga_probe"))return -1;
  else if(!name[0]&&!path[0]&&!empty)empty=slot;
 }
 if(resident){
  int size=0;uint64_t hash=file_digest(resident_path,&size);
  if(deploy_needed(source_size,source,size,hash))return -1;
 }else{
  if(!empty)return -1;
  clear_flag(DPROBE_READY);
  if(load_vsh_plugin(empty,PC_HELPER))return -1;
  char name[96]={0},path[256]={0};
  if(helper_info(0,empty,name,path)||strcmp(name,DPROBE_MODULE)||strcmp(path,PC_HELPER))return -1;
 }
 uint64_t deadline=now()+5000000;
 while(!flag_present(DPROBE_READY)&&now()<deadline&&!exiting){pump();usleep(50000);}
 return flag_present(DPROBE_READY)?0:-1;
}
static void pc_run(unsigned profile)
{
 if(pc_pending){status("Preset recovery pending","Exit to XMB and wait for recovery before another display change.");return;}
 if(read_video()||device.portType!=1||state.displayMode.resolution!=1||
   state.displayMode.scanMode==VIDEO_SCANMODE_INTERLACE||!(state.displayMode.refreshRates&5u)||
   (state.displayMode.refreshRates&2u)||flag_present(ENFORCER_FLAG)){
  status("HDMI preset unavailable","Start at HDMI 1080p / 60-family output. Pause SD enforcement and reboot to clear old timing edits before testing PC presets.");return;
 }
 if(pc_helper()){status("Preset helper unavailable","A free plugin slot and the matching helper are required. Reboot to clear an older display helper before trying again.");return;}
 dp_reply reply;int have=!pc_reply(&reply);
 if(have&&reply.state!=DP_DONE&&reply.state!=DP_REFUSED){status("Preset test pending","Wait for automatic recovery. Do not start another display experiment.");return;}
 FILE *f=fopen(DPROBE_REQUEST,"rb");
 if(f){dp_request old;size_t n=fread(&old,1,sizeof(old),f);int extra=fgetc(f);int bad=ferror(f);fclose(f);
  if(bad||n!=sizeof(old)||extra!=EOF||!have||old.magic!=DPROBE_MAGIC||old.sequence!=reply.sequence){status("Preset inbox busy","The previous request has not been acknowledged. No command was replaced.");return;}
 }
 static unsigned sequence;if(!sequence)sequence=(unsigned)now();if(!++sequence)++sequence;
 gamma_request request={DPROBE_MAGIC,sequence,DP_AUTO,profile};int error=0;
 if(gamma_publish(DPROBE_REQUEST,&request,&error)){status("Preset command failed","Could not publish the complete request. See the app log.");return;}
 pc_pending=1;
 app_log("PC preset queued profile=%u sequence=%u",profile,sequence);
 uint64_t deadline=now()+3000000;
 while(now()<deadline&&!exiting){
  if(!pc_reply(&reply)&&reply.sequence==sequence){
   if(reply.state==DP_WAIT_APP){app_log("PC helper acknowledged; exiting to XMB before switching");exiting=1;return;}
   if(reply.state==DP_REFUSED||reply.state==DP_RECOVERY_FAILED)break;
  }
  pump();usleep(50000);
 }
 gamma_request cancel={DPROBE_MAGIC,sequence+1u?sequence+1u:1u,DP_CANCEL,1};
 (void)gamma_publish(DPROBE_REQUEST,&cancel,&error);
 status("Preset acknowledgement missing","Cancellation requested. No further test will start from this menu; check the helper log before retrying.");
}
static void pc_menu(void)
{
#ifdef CRT_XGA_PROBE
 const char *items[]={"Test 1024x768 / 4:3 (CFW)","Test 1280x768 / 5:3","Test 1280x1024 / 5:4","Test 1920x1200 / 16:10","Pause SD enforcement","Back"};
 const unsigned profiles[]={9,1,2,3};
#else
 const char *items[]={"Test 1280x768 / 5:3","Test 1280x1024 / 5:4","Test 1920x1200 / 16:10","Pause SD enforcement","Back"};
#endif
 const unsigned count=sizeof(items)/sizeof(items[0]);
 int selected=0;
 while(!exiting){
  ui_view view={0};view.title="HDMI PC presets / 15-second tests\nRuns checks at XMB, then restores 1080p";
  view.items=items;view.count=(int)count;view.selected=selected;view.page=-1;
  if(frame(&view))break;unsigned key=input();if(key&CIRCLE)break;
  if(key&UP)selected=(selected+(int)count-1)%(int)count;if(key&DOWN)selected=(selected+1)%(int)count;
  if(key&CROSS){if(selected==(int)count-1)break;if(selected==(int)count-2){clear_flag(ENFORCER_FLAG);status("SD enforcement paused","Reboot to clear existing timing edits. Select HDMI 1080p before testing a PC preset.");}
#ifdef CRT_XGA_PROBE
   else pc_run(profiles[selected]);
#else
   else pc_run((unsigned)selected+1);
#endif
  }
 }
}
#endif
#ifdef CRT_ENABLE_CUSTOM_HDMI
#define CUSTOM_HELPER "/dev_hdd0/game/PS240P001/USRDIR/" HC_MODULE ".sprx"
static int custom_write(const char *path,const void *data,size_t size)
{
 char stage[320];if(snprintf(stage,sizeof(stage),"%s.appstage",path)<0)return -1;
 FILE *f=fopen(stage,"wb");if(!f)return -1;
 int bad=fwrite(data,1,size,f)!=size;if(fflush(f))bad=1;if(fclose(f))bad=1;if(bad)return -1;
 if(remove(path)&&errno!=ENOENT)return -1;return rename(stage,path);
}
static int custom_read(const char *path,void *data,size_t size)
{
 FILE *f=fopen(path,"rb");if(!f)return -1;size_t n=fread(data,1,size,f);int extra=fgetc(f),bad=ferror(f);fclose(f);
 return bad||n!=size||extra!=EOF?-1:0;
}
static int custom_heartbeat(void)
{
 if(!custom_app_owner)return 0;
 hc_app context={HC_MAGIC,custom_app_owner,(unsigned)sysProcessGetPid(),0,now()};
 if(custom_write(HC_APP,&context,sizeof(context)))return -1;
 custom_beat_due=now()+250000;return 0;
}
static int custom_video_acknowledge(unsigned phase,unsigned error)
{
 hc_video_ack ack={HC_MAGIC,custom_app_owner,custom_surface.operation,phase,error};
 return custom_write(HC_VIDEO_ACK,&ack,sizeof(ack));
}
static int custom_scanout_check(void)
{
 const gcmDisplayInfo *info=gcmGetDisplayInfo();if(!info)return -1;
 unsigned factor=custom_surface.factor;if(!factor)return -1;
 for(unsigned i=0;i<2;i++){
  app_log("Custom GCM buffer=%u offset=%08x pitch=%u size=%ux%u",i,info[i].offset,info[i].pitch,info[i].width,info[i].height);
  if(info[i].offset!=offsets[i]||info[i].pitch!=pitch*factor||info[i].width!=resolution.width||info[i].height!=resolution.height)return -1;
 }
 return 0;
}
static int custom_video_step(void)
{
 if(!custom_app_owner)return 0;
 if(now()>=custom_beat_due&&custom_heartbeat())return -1;
 hc_video q;if(custom_read(HC_VIDEO,&q,sizeof(q))||q.magic!=HC_MAGIC||q.owner!=custom_app_owner)return 0;
 if(q.phase==HC_VIDEO_QUIESCE){
  if(custom_surface.operation==q.operation&&custom_paused)return 0;
  if(wait_flip()||drain())return -1;
  custom_surface=q;custom_paused=1;custom_bind_operation=0;
  app_log("Custom source quiesced operation=%u native_mode=%u",q.operation,q.mode);
  return custom_video_acknowledge(HC_VIDEO_QUIESCE,0);
 }
 if(q.phase==HC_VIDEO_BIND){
  if(custom_surface.operation==q.operation&&!custom_paused)return 0;
  if(q.width<640||q.width>1920||q.height<480||q.height>1080||q.pitch<q.width*4u||q.pitch>8192||
     !q.factor||q.factor>2||(uint64_t)q.pitch*q.factor*q.height>DISPLAY_BYTES||
     (q.factor==2&&(q.width!=1920||q.height!=1080||q.pitch!=8192)))return -1;
  custom_surface=q;
  if(read_video()){(void)custom_video_acknowledge(HC_VIDEO_BIND,1);return -1;}
  custom_paused=0;pending=0;front=0;presented_hash=0;hash_frames=0;redraw_until=now()+1000000;
  cellGcmResetFlipStatus();custom_bind_operation=q.operation;custom_bound_start=submitted_frames;
  app_log("Custom source rebinding operation=%u width=%u height=%u pitch=%u factor=%u",q.operation,q.width,q.height,q.pitch,q.factor);
 }
 return 0;
}
static int custom_reply(hc_reply *r)
{
 FILE *f=fopen(HC_REPLY,"rb");if(!f)return -1;
 unsigned char bytes[sizeof(*r)+1];size_t n=fread(bytes,1,sizeof(bytes),f);int bad=ferror(f);fclose(f);
 if(bad||n!=sizeof(*r))return -1;memcpy(r,bytes,sizeof(*r));
 return r->magic==HC_MAGIC&&r->state<=HC_FAILED&&r->mode<=HC_MODE_COUNT?0:-1;
}
static int custom_resident(void)
{
 for(unsigned slot=1;slot<=6;slot++){
  char name[96]={0},path[256]={0};int rc=helper_info(0,slot,name,path);
  if((uint32_t)rc==0x80010006u)continue;if(rc)return -1;
  if(!strcmp(name,HC_MODULE))return 1;
 }
 return 0;
}
/* Called before GCM/display setup: let the resident owner restore its hooks
 * and XMB surface before this app allocates or reconfigures a framebuffer. */
static int custom_startup_wait(void)
{
 int resident=custom_resident();if(resident<=0)return resident;
 uint64_t deadline=now()+25000000;
 while(now()<deadline){
  hc_reply r;if(!custom_reply(&r)){
   if(r.state==HC_FAILED)return -1;
   if(r.state==HC_IDLE||r.state==HC_DONE||r.state==HC_REFUSED||r.state==HC_SUSPENDED||r.state==HC_WAIT_APP)return 0;
  }
  usleep(50000);
 }
 return -1;
}
static int custom_helper(void)
{
 int source_size=0;uint64_t source=file_digest(CUSTOM_HELPER,&source_size);if(source_size<=0)return -1;
 unsigned resident=0,empty=0;char resident_path[256]={0};
 for(unsigned slot=1;slot<=6;slot++){
  char name[96]={0},path[256]={0};int rc=helper_info(0,slot,name,path);
  if((uint32_t)rc==0x80010006u){if(!empty)empty=slot;continue;}if(rc)return -1;
  if(!strcmp(name,HC_MODULE)){if(resident)return -1;resident=slot;snprintf(resident_path,sizeof(resident_path),"%s",path);}
  else if(!strcmp(name,"vsh_240p")||!strcmp(name,"crt_xga_probe")||!strcmp(name,"crt_display_probe"))return -1;
  else if(!name[0]&&!path[0]&&!empty)empty=slot;
 }
 if(resident){int size=0;uint64_t hash=file_digest(resident_path,&size);if(deploy_needed(source_size,source,size,hash))return -1;}
 else{
  if(!empty)return -1;clear_flag(HC_READY);if(load_vsh_plugin(empty,CUSTOM_HELPER))return -1;
  char name[96]={0},path[256]={0};
  if(helper_info(0,empty,name,path)||strcmp(name,HC_MODULE)||strcmp(path,CUSTOM_HELPER))return -1;
 }
 uint64_t deadline=now()+5000000;while(!flag_present(HC_READY)&&now()<deadline&&!exiting){pump();usleep(50000);}
 return flag_present(HC_READY)?0:-1;
}
static int custom_publish(unsigned action,unsigned mode,unsigned *sent)
{
 hc_reply reply;int have=!custom_reply(&reply);FILE *f=fopen(HC_REQUEST,"rb");
 if(f){hc_request old;size_t n=fread(&old,1,sizeof(old),f);int extra=fgetc(f);int bad=ferror(f);fclose(f);
  if(bad||n!=sizeof(old)||extra!=EOF||!have||old.magic!=HC_MAGIC||old.sequence!=reply.sequence)return -1;
 }
 static unsigned sequence;if(!sequence)sequence=(unsigned)now();if(!++sequence)++sequence;
 if(action==HC_APP_SELECT){custom_app_owner=sequence;custom_beat_due=0;if(custom_heartbeat())return -1;}
 gamma_request request={HC_MAGIC,sequence,action,mode};int error=0;
 if(gamma_publish(HC_REQUEST,&request,&error))return -1;*sent=sequence;return 0;
}
static void custom_run(unsigned mode)
{
 if(custom_helper()){status("HDMI helper unavailable","The matching helper needs a free slot. Exit and reboot to clear an older display helper; no plugin was replaced.");return;}
 hc_reply reply;int have=!custom_reply(&reply);
 if(mode&&have&&reply.state==HC_KEPT){custom_run(0);if(!custom_reply(&reply)&&reply.state!=HC_DONE)return;have=!custom_reply(&reply);}
 if(mode&&(read_video()||device.portType!=1||state.displayMode.resolution!=1||
   (state.displayMode.scanMode==VIDEO_SCANMODE_INTERLACE&&mode!=HC_540)||flag_present(ENFORCER_FLAG))){
  status("HDMI mode unavailable",mode==HC_540?"Start at stock HDMI 1080i (recommended for HD CRTs) or 1080p. Pause SD enforcement and clear old timing edits first.":"Start at stock HDMI 1080p. Pause SD enforcement and clear old timing edits before selecting a custom mode.");return;
 }
 if(have&&reply.state!=HC_IDLE&&reply.state!=HC_DONE&&reply.state!=HC_REFUSED&&reply.state!=HC_SUSPENDED&&reply.state!=HC_WAIT_APP&&!(mode==0&&reply.state==HC_KEPT)){
  status("HDMI recovery pending","Wait for the previous mode to restore before selecting another.");return;
 }
 unsigned sequence;if(custom_publish(mode?HC_APP_SELECT:HC_STOP,mode,&sequence)){
  status("HDMI inbox busy","The previous command is not acknowledged. No command was replaced.");return;
 }
 app_log("Custom HDMI queued in-app mode=%u action=%u sequence=%u",mode,mode?HC_APP_SELECT:HC_STOP,sequence);
 uint64_t deadline=now()+180000000;hc_confirm confirm={0};int pending_choice=0;
 unsigned previous_state=UINT32_MAX;
 while(now()<deadline&&!exiting){
  char text[300];const char *title="Switching HDMI resolution";
  snprintf(text,sizeof(text),"Checking the display and preparing the selected mode.\n\nStay in the app. The confirmation timer starts after the new picture is drawn.\n\nCircle: cancel and restore.");
  if(!custom_reply(&reply)&&reply.sequence==sequence){
   if(previous_state!=reply.state){app_log("Custom HDMI app state=%u detail=%u mode=%u",reply.state,reply.detail,reply.mode);previous_state=reply.state;}
   if(reply.state==HC_KEPT){app_log("Custom HDMI kept inside app");return;}
   if(reply.state==HC_DONE||reply.state==HC_REFUSED){
    custom_app_owner=0;clear_flag(HC_APP);
    memset(&custom_surface,0,sizeof(custom_surface));custom_paused=0;custom_bind_operation=0;
    if(reply.state==HC_REFUSED)status("HDMI mode refused","The helper restored or refused the mode. See the HDMI log for details.");return;
   }
   if(reply.state==HC_FAILED){status("HDMI recovery unconfirmed","No further mode changes will be attempted. Leave the console for diagnosis.");return;}
   if(reply.state==HC_PREVIEW){title="Keep this resolution?";
    snprintf(text,sizeof(text),"Check the full picture and menu.\n\nX: keep this resolution\nCircle: restore the previous output\n\nAutomatic restoration in %u seconds.\n\nAfter confirming, exit to XMB whenever you want.",reply.remaining);
   }else if(reply.state==HC_RESTORING){title="Restoring previous output";snprintf(text,sizeof(text),"Restoring the previous picture. Please wait.");}
   if(pending_choice){unsigned next;
    if(!custom_publish(pending_choice==1?HC_KEEP:HC_STOP,pending_choice==1?reply.sequence:0,&next)){
     sequence=next;pending_choice=0;memset(&confirm,0,sizeof(confirm));
    }
   }
  }
  ui_view view={0};view.title=title;view.text=text;view.page=-1;
  if(frame(&view))break;
  unsigned key=input(),buttons=0;for(unsigned i=0;i<7;i++)buttons|=held[i];
  if(!os_active()&&!custom_reply(&reply)&&reply.sequence==sequence){
   if(reply.state==HC_PREVIEW&&!pending_choice){
    int choice=hc_confirm_sample(&confirm,(buttons&CROSS?0x4000u:0)|(buttons&CIRCLE?0x2000u:0));
    if(choice)pending_choice=choice;
   }else if((key&CIRCLE)&&reply.state!=HC_RESTORING)pending_choice=2;
  }
 }
 status("HDMI transition stopped","The app did not receive a complete mode transition. The helper owns automatic restoration; see its log.");
}
static void custom_menu(void)
{
 const char *items[]={"540p / 16:9","1024x768 / 16:9","1280x768 / 16:9","1280x1024 / 16:9","1920x1200 / 16:9","Restore stock output / stop","Pause SD enforcement","Back"};
 const unsigned modes[]={HC_540,HC_XGA,HC_WXGA,HC_SXGA,HC_WUXGA};int selected=0;
 while(!exiting){
  ui_view view={0};view.title="HDMI custom resolutions\n15-second preview / X: keep / O: restore";
  view.items=items;view.count=8;view.selected=selected;view.page=-1;
  if(frame(&view))break;unsigned key=input();if(key&CIRCLE)break;
  if(key&UP)selected=(selected+7)%8;if(key&DOWN)selected=(selected+1)%8;
  if(key&CROSS){if(selected==7)break;
   if(selected==6){clear_flag(ENFORCER_FLAG);status("SD enforcement paused","Existing timing edits need a reboot to clear. Select HDMI 1080p before a custom resolution.");}
   else if(selected==5)custom_run(0);else custom_run(modes[selected]);
  }
 }
}
#endif
static void diagnostics(void)
{
 char text[1000];
 char cache[240];
 if(!patch.ready)snprintf(cache,sizeof(cache),"AV cache: select Recheck timing memory first.");
 else if(cached_video.error[0])snprintf(cache,sizeof(cache),"AV cache: %s",cached_video.error);
 else snprintf(cache,sizeof(cache),"AV cached raster (not a measurement):\nHead 0: %u active / %u total, state=%u\nHead 1: %u active / %u total, state=%u",
  cached_video.head[0].active_lines,cached_video.head[0].total_lines,cached_video.head[0].state,
  cached_video.head[1].active_lines,cached_video.head[1].total_lines,cached_video.head[1].state);
 snprintf(text,sizeof(text),"CRT Toolset " CRT_BUILD_VERSION " / diagnostics\nReported output: %ux%u %s\nPort: 0x%02x (RGB/SCART supported)\nNTSC tables: %s\nPAL tables: %s\nLV1 access: %s\nAV UART permission: %s (no command sent)\nLog: %s\n\n%s\n\n%s\n\nTiming tests enabled with 15-second automatic recovery safeguard.",
  resolution.width,resolution.height,state.displayMode.scanMode==VIDEO_SCANMODE_INTERLACE?"interlaced":"progressive",
  device.portType,memory_state(patch_state(&patch,0)),memory_state(patch_state(&patch,1)),
  backend==1?"PS3MAPI":backend==2?"CFW 8/9":"not verified",
  !uart_probed?"not checked":!uart_permission?"accepted":(uint32_t)uart_permission==UINT32_C(0x80010003)?"denied":"see log",LOG_PATH,
  cache,patch.error[0]?patch.error:patch.ready?"Timing records match the supported 4.93 layout.":"Choose Recheck timing memory to inspect the tables.");
 status("Output / diagnostics",text);
}
/* Called only after a checked transition; no persistent setting changes until
 * the owner accepts the picture. Losing sync therefore leaves a timer running. */
static int confirm_picture(const char *label)
{
 uint64_t deadline=now()+15000000;
 while(!exiting&&now()<deadline){
  uint64_t t=now();unsigned remaining=t<deadline?(unsigned)((deadline-t+999999)/1000000):0;
  char text[384];snprintf(text,sizeof(text),"%s\n\nCross: keep / Circle: restore\nAutomatic restore in %u seconds.\n\nCheck the full picture and display sync.",label,remaining);
  ui_view view={0};view.title="Keep this picture?";view.text=text;view.page=-1;
  if(frame(&view))break;unsigned key=input();
  if(!os_active()&&(key&CROSS))return 1;
  if(key&CIRCLE)break;
 }
 return 0;
}
static void recover_picture(void)
{
 int rc=switch_revert(&flow);app_log("Automatic/cancel recovery=%d %s",rc,flow.error);
 if(!exiting)status(rc?"Recovery needs reboot":"Previous settings restored",rc?flow.error:"Previous RAM values and display mode restored. The saved boot default was not changed.");
}
static int begin_picture(int family,unsigned target)
{
 if(!switch_tests_available()){
  app_log("Blocked timing action family=%d; no timing/output changes",family);
  status("Timing test unavailable","This build disables display transitions.");return -1;
 }
 if(!log_ok||log_fd<0){status("Test stopped","Cannot save diagnostic log. No timing test started.");return -1;}
 if(read_video()||inspect()){status("Test stopped",patch.error[0]?patch.error:"Could not query output state");return -1;}
 ui_view view={0};view.title="Changing SD timing";view.text="Picture confirmation follows; automatic recovery in 15 seconds.";view.page=-1;
 if(frame(&view))return -1;
 flow.force_single_sd=flag_present(FORCE_SINGLE_SD_FLAG)?1:0;
 app_log("BEGIN experiment family=%d target=%u original_id=%u force_single_sd=%d",family,target,state.displayMode.resolution,flow.force_single_sd);
 if(switch_begin_target(&flow,family,target,state.displayMode.resolution,analog())){
  app_log("Experiment failed: %s",flow.error);status("Test stopped",flow.error);return -1;
 }
 int cache_rc=patch_read_cached_video(&patch,&cached_video);
 int active=!cache_rc&&patch_candidate_on_head(&patch,&cached_video,target==5?1:0,1);
 app_log("Post-switch analog AV cache match=%d Head0=%u/%u Head1=%u/%u (software cache only)",
  active,cached_video.head[0].active_lines,cached_video.head[0].total_lines,
  cached_video.head[1].active_lines,cached_video.head[1].total_lines);
 if(!active){
  int rc=switch_revert(&flow);
  status("Timing was not activated",rc?flow.error:"The active analog timing did not match the candidate. Previous timing and mode were restored. See the diagnostic log.");return -1;
 }
 return 0;
}
/* ---- HDMI 240p/288p (15 kHz) -------------------------------------------
 * Same menu entries as AV Multi Out; branch on the detected port. Proven on
 * the owner's console with a capture card (2026-11-24/25): 1440x240 / 1440x288
 * progressive, rows aligned with 480p/576p. Known issue: the first line is
 * partly dark. AVI still describes 480p/576p. */
static hdmi_low hl;
static int hdmi_bounce(unsigned id)
{
 /* The native pitch writer only runs when the pitch changes, and the app's
  * SD pitch (2880) is the same for 480p and 576p. Request the target with
  * pitch +1024 and then the normal pitch: the second request always
  * reprograms the fetch pitch (doubled by the trampoline while active,
  * stock after revert). No other resolution is needed, so this works with
  * any Display Settings resolution list (720p may be unticked: 8002b226).
  * Same SD id: clear the HDMI head's cached profile flag first so the AV
  * manager reprograms the raster from the (patched or stock) table. */
 unsigned aspect=current_aspect();
 if(state.displayMode.resolution==id&&patch_invalidate_head(&patch,0)){app_log("HDMI head invalidate failed: %s",patch.error);return -1;}
 int first=configure_full(id,aspect,VIDEO_BUFFER_FORMAT_XRGB,1024u);
 int second=configure_full(id,aspect,VIDEO_BUFFER_FORMAT_XRGB,0);
 app_log("HDMI pitch reassert id=%u first=%d second=%d",id,first,second);
 return second;
}
static int hdmi_low_on_head(int pal)
{
 patch_cached_video v;if(patch_read_cached_video(&patch,&v))return 0;
 const patch_cached_head *h=&v.head[0];
 app_log("HDMI head state=%u %ux%u lines=%u/%u",h->state,h->width,h->height,h->active_lines,h->total_lines);
 return h->state==2&&h->active_lines==(pal?288u:240u)&&h->total_lines==(pal?312u:262u);
}
/* Restore an active family; leaves the output in SD mode `id`. 0 ok. */
static int hdmi_low_revert(unsigned id)
{
 int rc=hdmi_low_unapply(&hl);
 int vc=hdmi_bounce(id);
 int fin=hdmi_low_finish(&hl);
 app_log("HDMI low revert unapply=%d configure=%d finish=%d %s",rc,vc,fin,hl.error);
 /* RAM restored and wrapper detached: safe even if the mode request failed
  * (the next mode change reprograms stock). Only RAM failures need a reboot. */
 if(!rc&&!fin&&vc)snprintf(hl.error,sizeof(hl.error),"Mode change refused; RAM restored to stock.");
 return rc||fin?-1:vc?1:0;
}
static void hdmi_low_mode(unsigned target)
{
 int pal=target==5;
 if(!switch_tests_available()){status("Timing test unavailable","This build disables display transitions.");return;}
 if(read_video()||inspect()){status("HDMI stopped",patch.error[0]?patch.error:"Output query failed");return;}
 unsigned original=state.displayMode.resolution,orig_aspect=current_aspect();
 if(available(NULL,target)!=1){status("HDMI stopped",pal?"This display does not offer 576p over HDMI.":"This display does not offer 480p over HDMI.");return;}
 if(hdmi_low_resolve(&hl,&patch,pal)){status("HDMI stopped",hl.error);return;}
 if(hl.state==HL_ACTIVE){
  /* Both families are already low-line: just switch into the wanted mode. */
  if(hdmi_bounce(target)||!hdmi_low_on_head(pal)){status("HDMI stopped","Could not switch into the low-line mode.");return;}
  status(pal?"HDMI 288p active":"HDMI 240p active","Already active (480p shows 240p, 576p shows 288p). Select Stock 480i or 576i to turn it off.");return;
 }
 ui_view view={0};view.title=pal?"Changing to HDMI 288p":"Changing to HDMI 240p";view.text="Picture confirmation follows; automatic restore in 15 seconds.";view.page=-1;
 if(frame(&view))return;
 app_log("BEGIN HDMI low family=%d original_id=%u",pal,original);
 if(hdmi_low_apply(&hl)){app_log("HDMI apply failed: %s",hl.error);status("HDMI stopped",hl.error);return;}
 int rc=hdmi_bounce(target),on=!rc&&hdmi_low_on_head(pal);
 if(!on){
  int bad=hdmi_low_revert(target);
  if(bad>=0&&state.displayMode.resolution!=original)(void)configure_full(original,orig_aspect,VIDEO_BUFFER_FORMAT_XRGB,0);
  status(bad<0?"Recovery needs reboot":"HDMI 240p/288p was not activated",bad<0?hl.error:bad?hl.error:"The display head did not report the low-line timing. Previous settings restored.");return;
 }
 if(!confirm_picture(pal?"HDMI 288p / 50 Hz (1440x288)":"HDMI 240p / 60 Hz (1440x240)")){
  int bad=hdmi_low_revert(target);
  if(bad>=0&&state.displayMode.resolution!=original)(void)configure_full(original,orig_aspect,VIDEO_BUFFER_FORMAT_XRGB,0);
  if(!exiting)status(bad<0?"Recovery needs reboot":"Previous settings restored",bad<0?hl.error:"Normal HDMI output restored.");return;
 }
 if(hdmi_low_finish(&hl)){status("HDMI picture kept; cleanup failed",hl.error);return;}
 app_log("HDMI low kept family=%d",pal);
 status(pal?"HDMI 288p kept":"HDMI 240p kept",
  "Active until reboot or a Stock entry. Anything that outputs 480p now shows 240p, and 576p shows 288p (XMB included: set it to 480p or 576p in Display Settings). HD modes are unaffected.");
}
/* Stock entries on HDMI: undo any active family, then save the default. */
static int hdmi_low_stock(void)
{
 if(hdmi_low_resolve(&hl,&patch,0)){status("Stock restore stopped",hl.error);return -1;}
 if(hl.state!=HL_ACTIVE)return 0;
 unsigned cur=state.displayMode.resolution;
 if(hdmi_low_revert(cur==4||cur==5?cur:4)<0){status("Recovery needs reboot",hl.error);return -1;}
 app_log("HDMI low restored to stock (both families)");
 return 0;
}
static void test_mode(int family)
{
 unsigned target=family==MODE_288P_PAL?5:4;
 if(!read_video()&&!analog()){hdmi_low_mode(target);return;}
 if(begin_picture(family,target))return;
 if(!confirm_picture(target==5?"PAL 288p / nominal 50 Hz":"NTSC 240p / nominal 60 Hz")){recover_picture();return;}
 switch_keep(&flow);app_log("Owner kept candidate; electrical field parity UNMEASURED");
 status("Candidate kept","RAM timing changes remain until reboot. The saved boot default and background enforcer preference were not changed.");
}
static int ps1_start(void);
#define PS1_OFF "/dev_hdd0/tmp/crt_ps1_auto.off"
/* PS1 games follow 240p/480i together with the enforcer, unless switched off. */
static const char *ps1_with_enforcer(void)
{
 if(flag_present(PS1_OFF))return "\n\nPS1 games: automatic switching is off. You can turn it on under PS1 games.";
 int rc=ps1_start();app_log("PS1 auto start with enforcer rc=%d",rc);
 if(rc==2)return "\n\nPS1 games: automatic switching did not start because all plugin slots are in use.";
 if(rc<0)return "\n\nPS1 games: automatic switching did not start. See /dev_hdd0/tmp/ps3_240p.log.";
 return "\n\nPS1 games: 480i scenes switch to 480i automatically, then back to 240p.";
}
static void enable_mode(unsigned target)
{
 if(!read_video()&&!analog()){hdmi_low_mode(target);return;}
 if(begin_picture(MODE_ALL_SD,target))return;
 if(!confirm_picture(target==5?"Enable PAL 288p / nominal 50 Hz":"Enable NTSC 240p / nominal 60 Hz")){recover_picture();return;}
 switch_keep(&flow);
 clear_flag(ENFORCER_FLAG);
 if(write_target(target)){status("Picture enabled; helper stopped","Could not save the background mode preference. RAM timings are active until reboot.");return;}
 int src_size=0,dst_size=0;
 uint64_t src_hash=file_digest("/dev_hdd0/game/PS240P001/USRDIR/vsh_240p.sprx",&src_size);
 uint64_t dst_hash=file_digest("/dev_hdd0/plugins/vsh_240p.sprx",&dst_size);
 int replace=deploy_needed(src_size,src_hash,dst_size,dst_hash);
 deploy_enforcer();
 dst_hash=file_digest("/dev_hdd0/plugins/vsh_240p.sprx",&dst_size);
 if(deploy_needed(src_size,src_hash,dst_size,dst_hash)){
  status("Picture enabled; helper stopped","Background plugin deployment could not be verified. RAM timings are active until reboot.");return;
 }
 plugin_lifecycle ops=helper_ops();unsigned slot=0;int reused=0;
 if(helper_start(&ops,replace,&slot,&reused)){
  app_log("Enforcer start failed: %s",ops.error);
  status("Picture enabled; helper stopped",ops.error);return;
 }
 app_log("Enforcer %s slot=%u target=%u",reused?"reused":"started",slot,target);
 uint64_t ready_deadline=now()+5000000;
 while(!flag_present(ENFORCER_READY)&&now()<ready_deadline&&!exiting){(void)pump();usleep(50000);}
 if(!flag_present(ENFORCER_READY)){
  app_log("Enforcer native worker not ready");
  status("Picture enabled; helper stopped","The native display worker is not ready. Reboot if an older helper remains loaded, then enable again. See the helper log.");return;
 }
 write_flag(ENFORCER_FLAG);
 if(!flag_present(ENFORCER_FLAG)){
  status("Picture enabled; helper stopped","Could not create the background enforcement flag.");return;
 }
 char text[640];snprintf(text,sizeof(text),"%s%s",
  target==5?"PAL 288p selected. SD fallbacks are corrected to Mode 5 after about two seconds. HD output is untouched. Exit to XMB. Reboot clears the RAM timings.":
            "NTSC 240p selected. SD fallbacks are corrected to Mode 4 after about two seconds. HD output is untouched. Exit to XMB. Reboot clears the RAM timings.",ps1_with_enforcer());
 status(target==5?"288p background mode enabled":"240p background mode enabled",text);
}
static void stock_mode(unsigned target)
{
 if(!switch_tests_available()){status("Stock timing","This build disables display transitions.");return;}
 if(read_video()){status("Switch stopped","Output query failed");return;}
 if(!analog()){
  if(inspect()){status("Switch stopped",patch.error[0]?patch.error:"Output query failed");return;}
  if(hdmi_low_stock())return;
  /* HDMI has no 480i/576i mode to switch to (the live request is refused),
   * so only save the SD family default. Observed 2026-11-25: with
   * tvSystem=1 the console came up in HDMI 576p after a reboot. */
  int rc=sd_default_save(registry_request,NULL,target);app_log("HDMI: saved SD default target=%u rc=%d",target,rc);
  if(rc){status("Default could not be saved",rc==-2?"webMAN did not verify recovery of the old registry setting. Check /setting/display/tvSystem before rebooting.":
   "webMAN must be running with xRegistry access to save the boot default.");return;}
  status(target==5?"576i / PAL default saved":"480i / NTSC default saved",
   target==5?"HDMI 240p/288p (if it was active) is off. After a reboot the console uses the PAL family (HDMI 576p, AV Multi Out 576i).":
             "HDMI 240p/288p (if it was active) is off. After a reboot the console uses the NTSC family (HDMI 480p, AV Multi Out 480i).");
  return;
 }
 if(inspect()){status("Switch stopped",patch.error[0]?patch.error:"Output query failed");return;}
 if(switch_stock_begin(&flow,target,state.displayMode.resolution,analog())){status("Switch stopped",flow.error);return;}
 if(!confirm_picture(target==5?"Stock 576i / 50 Hz. Cross also saves this boot default.":"Stock 480i / 60 Hz. Cross also saves this boot default.")){recover_picture();return;}
 int rc=sd_default_save(registry_request,NULL,target);app_log("Saved SD default target=%u rc=%d",target,rc);
 if(rc==-1){
  /* Nothing was saved, or the old value was put back and verified. The user
   * confirmed this picture, so keep it instead of returning to 240p (#8). */
  switch_keep(&flow);clear_flag(ENFORCER_FLAG);
  app_log("Stock selected; boot default not saved; background correction disarmed");
  status(target==5?"576i active; boot default not saved":"480i active; boot default not saved",
   "Stock timing is active now and background correction is stopped. webMAN must be running with xRegistry access to save the boot default.");
  return;
 }
 if(rc){
  int recovered=switch_revert(&flow);
  status("Default could not be saved",rc==-2?"webMAN did not verify recovery of the old registry setting. Check /setting/display/tvSystem before rebooting.":
   recovered?flow.error:"Previous picture restored. webMAN must be running with xRegistry access to save the boot default.");return;
 }
 switch_keep(&flow);clear_flag(ENFORCER_FLAG);
 app_log("Stock selected; background correction disarmed (resident helper retained for reuse)");
 status(target==5?"576i selected and saved":"480i selected and saved",
  "Stock timing is active now. The selected XMB/boot default was saved and read back through webMAN. Background correction is stopped. No reboot was requested.");
}
/* ---- SCART RGB DVD fix: bundled third-party plugin ------------------------
 * disc_rgb_fix.sprx v2.1.3 by WeebLabs (MIT), shipped unmodified. It keeps AV
 * MULTI RGB when the system player starts a DVD/Blu-ray. See
 * app/assets/third_party/weeblabs/ and docs/SCART_RGB_DVD.md. */
#define RGBDVD_SRC "/dev_hdd0/game/PS240P001/USRDIR/disc_rgb_fix.sprx"
#define RGBDVD_DST "/dev_hdd0/plugins/disc_rgb_fix.sprx"
#define BOOT_LIST "/dev_hdd0/boot_plugins.txt"
#define BOOT_LIST_BACKUP "/dev_hdd0/boot_plugins.txt.crt-backup"
#define BOOT_LIST_CAPACITY 4096
/* 0 = copied/already identical and verified, -1 = failed. */
static int copy_verified(const char *src_path,const char *dst_path)
{
#ifndef APP_HOST_TEST
 int src_size=0,dst_size=0;
 uint64_t src_hash=file_digest(src_path,&src_size),dst_hash=file_digest(dst_path,&dst_size);
 if(src_size<=0){app_log("Copy %s: source missing or empty",src_path);return -1;}
 if(!deploy_needed(src_size,src_hash,dst_size,dst_hash))return 0;
 int in_fd=-1,out_fd=-1,bad=0;
 if(sysLv2FsOpen(src_path,SYS_O_RDONLY,&in_fd,0,NULL,0))return -1;
 if(sysLv2FsOpen(dst_path,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&out_fd,0777,NULL,0)){sysLv2FsClose(in_fd);return -1;}
 char buf[2048];uint64_t rd=0,wr=0;
 while(sysLv2FsRead(in_fd,buf,sizeof(buf),&rd)==0&&rd>0)if(sysLv2FsWrite(out_fd,buf,rd,&wr)||wr!=rd){bad=1;break;}
 sysLv2FsClose(out_fd);sysLv2FsClose(in_fd);
 int done_size=0;uint64_t done_hash=file_digest(dst_path,&done_size);
 int rc=bad||deploy_needed(src_size,src_hash,done_size,done_hash)?-1:0;
 app_log("Copy %s -> %s rc=%d (%u bytes)",src_path,dst_path,rc,(unsigned)done_size);return rc;
#else
 (void)src_path;(void)dst_path;return -1;
#endif
}
/* 0 ok (len set), 1 file absent, -1 error or larger than the buffer. */
static int read_text(const char *path,char *buf,size_t capacity,size_t *len)
{
#ifndef APP_HOST_TEST
 int fd=-1;*len=0;
 if(sysLv2FsOpen(path,SYS_O_RDONLY,&fd,0,NULL,0))return 1;
 uint64_t rd=0;int rc=0;
 while(*len+1<capacity&&sysLv2FsRead(fd,buf+*len,capacity-1-*len,&rd)==0&&rd>0)*len+=(size_t)rd;
 if(*len+1>=capacity){uint64_t extra=0;char probe;if(sysLv2FsRead(fd,&probe,1,&extra)==0&&extra)rc=-1;}
 sysLv2FsClose(fd);buf[*len]=0;return rc;
#else
 (void)path;(void)buf;(void)capacity;*len=0;return 1;
#endif
}
static int write_text(const char *path,const char *buf,size_t len)
{
#ifndef APP_HOST_TEST
 int fd=-1;uint64_t wr=0;
 if(sysLv2FsOpen(path,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&fd,0666,NULL,0))return -1;
 int rc=len?sysLv2FsWrite(fd,buf,len,&wr):0;
 if(!rc)rc=sysLv2FsFsync(fd);
 sysLv2FsClose(fd);return rc||(len&&wr!=len)?-1:0;
#else
 (void)path;(void)buf;(void)len;return -1;
#endif
}
/* *loaded = slot of the named plugin (1..6) or 0; *empty = first free slot or 0. */
static int vsh_slots(const char *module,unsigned *loaded,unsigned *empty)
{
 *loaded=*empty=0;
 for(unsigned slot=1;slot<=6;slot++){
  char name[96]={0},path[256]={0};
  int rc=cobra_mapi(0x47,slot,(uint64_t)(uintptr_t)name,(uint64_t)(uintptr_t)path,0);
  name[95]=path[255]=0;
  if(rc&&(uint32_t)rc!=UINT32_C(0x80010006))return -1;
  if((uint32_t)rc==UINT32_C(0x80010006)||(!name[0]&&!path[0])){if(!*empty)*empty=slot;continue;}
  if(!strcmp(name,module))*loaded=slot;
 }
 return 0;
}
/* 1 = listed in boot_plugins.txt, 0 = not listed or file absent, -1 = unreadable. */
static int boot_state(const char *path)
{
 static char text[BOOT_LIST_CAPACITY];size_t len=0;
 int rc=read_text(BOOT_LIST,text,sizeof(text),&len);
 if(rc==1)return 0;
 if(rc)return -1;
 return bp_find(text,len,path);
}
static void rgbdvd_load_now(void)
{
 if(copy_verified(RGBDVD_SRC,RGBDVD_DST)){status("RGB DVD fix not installed","Could not copy disc_rgb_fix.sprx to /dev_hdd0/plugins. Reinstall CRT Toolset (the file ships in the package) and check free space.");return;}
 unsigned loaded,empty;
 if(vsh_slots("disc_rgb_fix",&loaded,&empty)){status("Plugin slots unreadable","Could not inspect the VSH plugin slots. webMAN/Cobra must be running.");return;}
 if(loaded){status("Already loaded","The RGB DVD fix is already running. Start a DVD or Blu-ray; it stays RGB until reboot (or turn on Load at every boot).");return;}
 if(!empty){status("No free plugin slot","All VSH plugin slots are in use. Nothing was unloaded. Reboot, then try again.");return;}
 int rc=load_vsh_plugin(empty,RGBDVD_DST);
 unsigned now_loaded=0,ignored=0;int scan=vsh_slots("disc_rgb_fix",&now_loaded,&ignored);
 app_log("RGB DVD fix load slot=%u rc=%08x verified_slot=%u scan=%d",empty,(unsigned)rc,now_loaded,scan);
 if(rc||scan||!now_loaded){status("RGB DVD fix did not load","The plugin load failed or could not be verified. Nothing else changed. See /dev_hdd0/tmp/ps3_240p.log.");return;}
 status("RGB DVD fix loaded","Set Video Output to AV MULTI / SCART with RGB. Start a DVD or Blu-ray from the XMB: the picture should stay RGB (no green/purple) until the console reboots.\n\nIt writes a log to /dev_hdd0/tmp/disc_rgb_fix.log. Turn on Load at every boot to keep it after a reboot.");
}
/* Checked edit of boot_plugins.txt: the original is saved once as
 * boot_plugins.txt.crt-backup, the list is rewritten and read back, and the
 * original text is written back if the readback differs. (LV2 cannot rename
 * over an existing file, so there is no write-then-rename step.) */
static int boot_set(const char *path,int enable)
{
 static char text[BOOT_LIST_CAPACITY],orig[BOOT_LIST_CAPACITY],check[BOOT_LIST_CAPACITY];
 size_t len=0,check_len=0;
 int existed=read_text(BOOT_LIST,text,sizeof(text),&len);
 if(existed<0)return -1;
 size_t orig_len=len;memcpy(orig,text,len);
 if(!existed){int bsize=0;if(!file_digest(BOOT_LIST_BACKUP,&bsize)&&write_text(BOOT_LIST_BACKUP,text,len))return -2;}
 if(enable){len=bp_add(text,len,sizeof(text),path);if(!len)return -3;}
 else len=bp_remove(text,len,path);
 if(write_text(BOOT_LIST,text,len)||read_text(BOOT_LIST,check,sizeof(check),&check_len)!=0||
    check_len!=len||memcmp(check,text,len)){
  (void)write_text(BOOT_LIST,orig,orig_len);
  return -4;
 }
 return boot_state(path)==(enable?1:0)?0:-5;
}
static void resolutions_menu(void)
{
 int selected=0;
 while(!exiting){
  const char *options[]={
   "Test SNES 256 width NTSC 240p (15-second recovery)",
   "Test SNES 256 width PAL 288p (15-second recovery)",
   "Test arcade 384 width NTSC 240p (EXPERIMENTAL)",
   "Test standard 240p / Mega Drive 320",
   "Test standard 288p / Mega Drive 320 PAL",
   "About these resolutions",
   "Back"};
  const int count=(int)(sizeof(options)/sizeof(options[0]));
  ui_view v={0};v.title="15 kHz resolutions (SNES / Mega Drive)";v.items=options;v.count=count;v.selected=selected;v.page=-1;
  if(frame(&v))break;
  unsigned key=input();
  if(key&CIRCLE)break;
  if(key&UP)selected=(selected+count-1)%count;
  if(key&DOWN)selected=(selected+1)%count;
  if(key&CROSS){
   if(selected==0){
    status("SNES 256 width","Pixels become 1.25x wider (5 ticks each), the real SNES pixel width when an emulator draws at 2x (512 px). The left and right 72 px of the 720 framebuffer are cut, so this menu and the XMB lose their edges; a 2x SNES picture fits completely.\n\nNext: the picture changes. Press Cross within 15 seconds to keep it (it stays until reboot), or wait to restore.\n\nIn the emulator use integer scaling at 2x (512x448), centred. Reboot to return to normal. A PAL 288p version is the next item.");
    clock_preset=CLOCK_PRESET_SNES;test_mode(MODE_240P_NTSC);clock_preset=CLOCK_PRESET_NONE;
   }
   else if(selected==1){
    status("SNES 256 width PAL","Same as the NTSC preset (1.25x wider pixels, 10 ticks per SNES pixel at 2x, 72 px cut each side) on PAL 288p / 50 Hz. Press Cross within 15 seconds to keep it until reboot. For PAL SNES games at 2x (512 px), centred.");
    clock_preset=CLOCK_PRESET_SNES_PAL;test_mode(MODE_288P_PAL);clock_preset=CLOCK_PRESET_NONE;
   }
   else if(selected==2){
    status("Arcade 384 width (EXPERIMENTAL)","NOT YET TESTED on any console. Pixels last 6 ticks (1.5x wider), so a 384-wide arcade game (CPS1/CPS2) drawn at 1x width has even columns. The picture is about 11% narrower than on the real board. Only the middle 480 of the 720 framebuffer pixels are shown, so this menu and the XMB lose 120 px on each side.\n\nNext: the picture changes. Press Cross within 15 seconds to keep it until reboot, or wait to restore.\n\nRetroArch: aspect ratio Custom, integer scale off, viewport 384x448 at X 168, Y 16.");
    clock_preset=CLOCK_PRESET_ARCADE;test_mode(MODE_240P_NTSC);clock_preset=CLOCK_PRESET_NONE;
   }
   else if(selected==3)test_mode(MODE_240P_NTSC);
   else if(selected==4)test_mode(MODE_288P_PAL);
   else if(selected==5)status("15 kHz resolutions","The PS3's analog encoder runs from a fixed 54 MHz clock, so these modes change how long each framebuffer pixel lasts, not the clock or the 15 kHz line rate.\n\nStandard 240p: 4 ticks per pixel (13.5 MHz). A Mega Drive 320-wide game at 2x (640 px) is already pixel-exact.\n\nSNES 256 width: 5 ticks per pixel. A SNES game at 2x (512 px) gets 10 ticks per SNES pixel, matching the real console; no uneven columns in text.\n\nBoth presets exist for NTSC 240p and PAL 288p; SNES pixel width is the same on both (about 1% apart). Mega Drive H32 (256-wide) games also use the SNES preset.\n\nThe framebuffer stays 720 wide for every app, so the emulator must draw at an exact 2x, centred.\n\nExperimental: tested on the owner's console only.");
   else break;
  }
 }
}
static void rgbdvd_menu(void)
{
 int selected=0;
 while(!exiting){
  unsigned loaded=0,empty=0;(void)vsh_slots("disc_rgb_fix",&loaded,&empty);
  int boot=boot_state(RGBDVD_DST);
  char l0[80],l1[80];
  snprintf(l0,sizeof(l0),"Load now until reboot: %s",loaded?"loaded":"not loaded");
  snprintf(l1,sizeof(l1),"Load at every boot: %s",boot==1?"ON (select to turn off)":boot==0?"OFF (select to turn on)":"unknown");
  const char *options[]={l0,l1,"About / credits","Back"};
  const int count=(int)(sizeof(options)/sizeof(options[0]));
  ui_view v={0};v.title="SCART RGB DVD fix";v.items=options;v.count=count;v.selected=selected;v.page=-1;
  if(frame(&v))break;
  unsigned key=input();
  if(key&CIRCLE)break;
  if(key&UP)selected=(selected+count-1)%count;
  if(key&DOWN)selected=(selected+1)%count;
  if(key&CROSS){
   if(selected==0)rgbdvd_load_now();
   else if(selected==1){
    if(boot<0){status("boot_plugins.txt unreadable","The plugin list could not be read, so it was not changed.");continue;}
    int enable=boot!=1;
    if(enable&&copy_verified(RGBDVD_SRC,RGBDVD_DST)){status("RGB DVD fix not installed","Could not copy disc_rgb_fix.sprx to /dev_hdd0/plugins, so boot loading was not enabled.");continue;}
    int rc=boot_set(RGBDVD_DST,enable);
    app_log("RGB DVD boot %s rc=%d",enable?"enable":"disable",rc);
    if(rc)status("Boot setting not changed",rc==-3?"boot_plugins.txt has no room for another line. Nothing was changed.":"The plugin list could not be updated and verified. The original file is kept (a first-time backup is boot_plugins.txt.crt-backup).");
    else status(enable?"Load at boot: ON":"Load at boot: OFF",enable?"Added /dev_hdd0/plugins/disc_rgb_fix.sprx to /dev_hdd0/boot_plugins.txt. It takes effect on the next reboot. The plugin starts 5 seconds after boot and only acts when a DVD/Blu-ray starts.\n\nTo undo: select this option again, or delete that line. If the console ever fails to boot after adding any plugin, start Recovery Mode and choose Restart System; on Evilnat this boots without plugins.":"Removed the plugin line from /dev_hdd0/boot_plugins.txt. It stays loaded until the next reboot.");
   }
   else if(selected==2)status("RGB DVD fix / credits","Bundled plugin: RGB DVD Patch for PS3 (disc_rgb_fix 2.1.3) by WeebLabs, MIT licence.\nhttps://github.com/WeebLabs/RGB-DVD-Patch-for-PS3\n\nWhat it does: when the system player starts a DVD or Blu-ray, the PS3 switches AV MULTI from RGB to component video, which looks green and purple on SCART RGB. The plugin sets that one start command back to RGB. HDMI is never affected.\n\nThe file is included unmodified. Written for Evilnat 4.92 + Cobra by its author; it checks the exact VSH code and does nothing if it does not match. Confirmed working on Evilnat 4.93 in this project. Requires Video Output set to AV MULTI / SCART with RGB.\n\nLicence text: USRDIR/WeebLabs-LICENSE.txt");
   else break;
  }
 }
}
/* ---- PS1 games: automatic 240p/288p ---------------------------------------
 * crt_ps1_auto.sprx reads the running PS1 emulator's video mode and changes the
 * SD timing to match (docs/PS1_MODE_SWITCH.md). On unless PS1_OFF exists. */
#define PS1_SRC "/dev_hdd0/game/PS240P001/USRDIR/crt_ps1_auto.sprx"
#define PS1_DST "/dev_hdd0/plugins/crt_ps1_auto.sprx"
/* 0 running, 1 started now, 2 no free slot, -1 failed. */
static int ps1_start(void)
{
 unsigned loaded=0,empty=0,check=0,ignored=0;
 if(copy_verified(PS1_SRC,PS1_DST)||vsh_slots("crt_ps1_auto",&loaded,&empty))return -1;
 if(loaded)return 0;
 if(!empty)return 2;
 int rc=load_vsh_plugin(empty,PS1_DST),scan=vsh_slots("crt_ps1_auto",&check,&ignored);
 app_log("PS1 auto load slot=%u rc=%08x verified_slot=%u scan=%d",empty,(unsigned)rc,check,scan);
 return rc||scan||!check?-1:1;
}
static void ps1_boot(int enable)
{
 int rc=boot_set(PS1_DST,enable);app_log("PS1 auto boot %s rc=%d",enable?"enable":"disable",rc);
 if(rc)status("Startup setting not changed",rc==-3?"boot_plugins.txt has no room for another line. Nothing was changed.":"The plugin list could not be updated and verified. The original file is kept (a first-time backup is boot_plugins.txt.crt-backup).");
 else status(enable?"Start with the PS3: ON":"Start with the PS3: OFF",enable?"Automatic 240p for PS1 games now starts with the PS3. You do not need to open CRT Toolset first.\n\nThis added one line to /dev_hdd0/boot_plugins.txt. If the console ever fails to boot after adding any plugin, start Recovery Mode and choose Restart System; on Evilnat this boots without plugins.":"Automatic 240p for PS1 games now starts only after you open CRT Toolset.");
}
static void ps1_menu(void)
{
 int selected=0;
 while(!exiting){
  unsigned loaded=0,empty=0;(void)vsh_slots("crt_ps1_auto",&loaded,&empty);
  int on=!flag_present(PS1_OFF),boot=boot_state(PS1_DST);
  char l1[80],title[160];
  snprintf(l1,sizeof(l1),"%s Start with the PS3",boot==1?"[X]":boot==0?"[ ]":"[?]");
  snprintf(title,sizeof(title),"PS1 games\n%s",!on?"Automatic switching is off":loaded?"Ready. Start a PS1 game":"Not running");
  const char *options[]={on?"[X] Automatic 240p / 288p in games":"[ ] Automatic 240p / 288p in games",l1,"About","Back"};
  const int count=(int)(sizeof(options)/sizeof(options[0]));
  ui_view v={0};v.title=title;v.items=options;v.count=count;v.selected=selected;v.page=-1;
  if(frame(&v))break;
  unsigned key=input();
  if(key&CIRCLE)break;
  if(key&UP)selected=(selected+count-1)%count;
  if(key&DOWN)selected=(selected+1)%count;
  if(key&CROSS){
   if(selected==0){
    if(on){write_flag(PS1_OFF);if(!flag_present(PS1_OFF))status("Setting not saved","Could not write to /dev_hdd0/tmp. Automatic switching is still on.");}
    else{
     clear_flag(PS1_OFF);int rc=ps1_start();
     if(rc==2)status("No free plugin slot","All VSH plugin slots are in use. Nothing was unloaded. Reboot, then open CRT Toolset again.");
     else if(rc<0)status("PS1 switching did not start","The plugin could not be copied, loaded or verified. Nothing else changed. See /dev_hdd0/tmp/ps3_240p.log.");
    }
    app_log("PS1 auto switching %s",on?"off":"on");
   }
   else if(selected==1){
    if(boot<0)status("boot_plugins.txt unreadable","The plugin list could not be read, so it was not changed.");
    else if(boot==0&&copy_verified(PS1_SRC,PS1_DST))status("Plugin not installed","Could not copy crt_ps1_auto.sprx to /dev_hdd0/plugins, so nothing was changed. Reinstall CRT Toolset and check free space.");
    else ps1_boot(boot!=1);
   }
   else if(selected==2)status("PS1 games / about","Many PS1 games use 240p (288p on PAL) while playing and 480i (576i) in menus. With this on, the PS3 output follows the game: real 240p with scanlines in 240p scenes, normal 480i in 480i scenes. When the game closes, the mode you had before returns.\n\nNeeds AV MULTI at 480i or 576i. HDMI is not changed. The game and its emulator are not modified. A kept SNES or arcade width preset turns it off until you select another mode.\n\nLog: /dev_hdd0/tmp/crt_ps1_auto.log");
   else break;
  }
 }
}
/* Runs once per app start, without a question (owner decision, 2026-12-31).
 * The boot list is only changed from the PS1 games menu. */
static void ps1_startup(void)
{
 if(flag_present(PS1_OFF)){app_log("PS1 auto switching is off");return;}
 app_log("PS1 auto start rc=%d",ps1_start());
}
int main(void)
{
 (void)sysLv2FsMkdir("/dev_hdd0/tmp",0777);
 if(sysLv2FsOpen(LOG_PATH,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&log_fd,0666,NULL,0))log_fd=-1;
 write_flag(APP_ACTIVE_FLAG);
 app_log("CRT Toolset build " CRT_BUILD_VERSION "; native enabled=%u preparing=%u; timing tests ENABLED",CELL_VIDEO_OUT_OUTPUT_STATE_ENABLED,CELL_VIDEO_OUT_OUTPUT_STATE_PREPARING);
#ifdef CRT_ENABLE_CUSTOM_HDMI
 if(custom_startup_wait()){
  app_log("Custom HDMI recovery unconfirmed; refusing GCM/display startup");clear_flag(APP_ACTIVE_FLAG);sysProcessExit(1);return 1;
 }
#endif
 void *host=memalign(1024*1024,HOST_SIZE);
 if(!host){app_log("Startup failed: host allocation");return 1;}
 int rc=cellSysutilRegisterCallback(0,event,NULL);if(rc){app_log("Startup callback rc=%08x",(unsigned)rc);return 1;}
 rc=cellGcmInit(0x100000,HOST_SIZE,host);if(rc){app_log("Startup GCM rc=%08x",(unsigned)rc);return 1;}
 for(int i=0;i<2;i++){
  buffers[i]=rsxMemalign(64,DISPLAY_BYTES);
  if(!buffers[i]||cellGcmAddressToOffset(buffers[i],&offsets[i])){app_log("Startup display allocation failed index=%d",i);return 1;}
  app_log("Display allocation %d address=%p offset=%08x",i,(void *)buffers[i],offsets[i]);
 }
 software=malloc(MAX_PIXELS*4u);if(!software){app_log("Startup software allocation failed");return 1;}
 cellGcmSetFlipMode(GCM_FLIP_VSYNC);cellGcmResetFlipStatus();
 if(read_video()){app_log("Startup stopped at video query");return 1;}
 unsigned initial=state.displayMode.resolution;
 unsigned initial_scan=state.displayMode.scanMode;
 videoConfiguration inherited={0};int inherited_rc=videoGetConfiguration(0,&inherited,NULL);
 app_log("Inherited framebuffer rc=%08x id=%u format=%u pitch=%u scan=%u",
  (unsigned)inherited_rc,inherited.resolution,inherited.format,inherited.pitch,initial_scan);
 /* Even when the resolution is unchanged, explicitly initialize XRGB32
  * and the app's pitch. Dev1's HD shortcut inherited the XMB surface setup. */
 if(configure(NULL,initial)){app_log("Startup stopped at video configure");return 1;}
 app_log("Startup scan readback before=%u after=%u",initial_scan,state.displayMode.scanMode);
 rc=ioPadInit(7);if(rc){app_log("Startup controller init rc=%08x",(unsigned)rc);return 1;}
 flow.patch=&patch;flow.available=available;flow.configure=configure;flow.reassert=reassert;
 if(crt_gamma_load(GAMMA_PATH,&gamma_value))gamma_value=CRT_GAMMA_NEUTRAL;
 app_log("Gamma preference=%d hundredths; not automatically applied",gamma_value);
 /* Present the menu before any LV1 operation. Inspection is explicit via
  * Recheck timing memory, or occurs when starting a timing test. */
 app_log("UI ready; LV1 inspection deferred until selected");
 const char *items[]={
  "Enable 240p 60Hz + background enforcer",
  "Enable 288p 50Hz + background enforcer",
  "Stock 480i 60Hz + save boot default",
  "Stock 576i 50Hz + save boot default",
  "15 kHz resolutions (SNES / Mega Drive)",
  "Output / diagnostics",
  "Geometry pattern (measure crop)",
  "Gamma / shadow correction",
  "Recheck timing memory",
#ifdef CRT_ENABLE_HD540
  "HD CRT / experimental 540p",
#endif
#ifdef CRT_ENABLE_PRESETS
  "HDMI PC resolution presets",
#endif
#ifdef CRT_ENABLE_CUSTOM_HDMI
  "HDMI custom resolutions",
#endif
  "PS1 games (automatic 240p / 288p)",
  "SCART RGB DVD fix",
  "Exit to XMB"
 };
 const int item_count=(int)(sizeof(items)/sizeof(items[0]));
 int selected=0,cached_ntsc=STATE_UNKNOWN,cached_pal=STATE_UNKNOWN,outcome=0,ps1_checked=0;
 uint64_t next_memory_poll=0;
 while(!exiting){
#ifdef CRT_ENABLE_HD540
  if(hd_pending_sequence){
   hd540_reply reply;
   if(!hd_reply(hd_pending_sequence,&reply)&&(reply.status==HD540_DONE||reply.status==HD540_REFUSED))hd_pending_sequence=0;
  }
#endif
  if(!os_active()&&now()>=next_memory_poll){cached_ntsc=patch_state(&patch,0);cached_pal=patch_state(&patch,1);next_memory_poll=now()+1000000;}
  char title[200];snprintf(title,sizeof(title),"CRT Toolset / v" CRT_BUILD_VERSION "\nPAL: %s  NTSC: %s",memory_state(cached_pal),memory_state(cached_ntsc));
  ui_view view={0};view.title=title;view.items=items;view.count=item_count;view.selected=selected;view.page=-1;
  if(frame(&view)){app_log("Frame loop stopped: exit_request=%d gpu_ok=%d",exiting,gpu_ok);if(!exiting)outcome=1;break;}
  /* Complete the first pair before accepting a choice, including quit. */
  if(submitted_frames<2||completed_frames<2)continue;
  if(!ps1_checked){ps1_checked=1;ps1_startup();}
  if(now()>=next_heartbeat){app_log("Menu alive: frames=%u completed=%u system_menu=%d",submitted_frames,completed_frames,system_menu);next_heartbeat=now()+15000000;}
  unsigned key=input();
  if(pattern_mode){
   if(key&(CIRCLE|CROSS)){pattern_mode=0;app_log("Geometry pattern closed");}
   continue;
  }
  if(key&CIRCLE)break;
  if(key&UP)selected=(selected+item_count-1)%item_count;if(key&DOWN)selected=(selected+1)%item_count;
  if(key&CROSS){
#ifdef CRT_ENABLE_PRESETS
   if(pc_pending&&selected!=item_count-1){status("Preset recovery pending","Exit to XMB and wait for automatic restoration before another display change.");continue;}
#endif
#ifdef CRT_ENABLE_HD540
   if(hd_pending_sequence&&(selected<=4||selected==7)){
    status("HD recovery pending","Wait for confirmed stock recovery or reboot before another timing/gamma change.");continue;
   }
#endif
#ifdef CRT_ENABLE_CUSTOM_HDMI
   if(selected<=4&&custom_resident()>0){
    hc_reply hdmi;
    if(custom_reply(&hdmi)||(hdmi.state!=HC_IDLE&&hdmi.state!=HC_DONE&&hdmi.state!=HC_REFUSED)){
     status("HDMI mode still active","Use HDMI custom resolutions > Restore stock output before selecting an SD mode.");continue;
    }
   }
#endif
   if(selected==0)enable_mode(4);
   else if(selected==1)enable_mode(5);
   else if(selected==2)stock_mode(4);
   else if(selected==3)stock_mode(5);
   else if(selected==4)resolutions_menu();
   else if(selected==5)diagnostics();
   else if(selected==6){pattern_mode=1;app_log("Geometry pattern shown; content=%u lines",(unsigned)active_raster_height());}
   else if(selected==7)gamma_menu();
   else if(selected==8){int rc=inspect();status(rc?"Memory unavailable":"Memory checked",rc?patch.error:"All target records are recognized. No memory writes performed.");}
#ifdef CRT_ENABLE_HD540
   else if(selected==9)hd_menu();
#endif
#ifdef CRT_ENABLE_PRESETS
   else if(selected==9)pc_menu();
#endif
#ifdef CRT_ENABLE_CUSTOM_HDMI
   else if(selected==9)custom_menu();
#endif
   else if(selected==item_count-3)ps1_menu();
   else if(selected==item_count-2)rgbdvd_menu();
   else break;
   next_memory_poll=0;
  }
 }
 if(flow.pending)(void)switch_revert(&flow);
#ifdef CRT_ENABLE_HD540
 if(hd_pending_sequence){unsigned ignored=0;(void)hd_publish(HD540_CANCEL,&ignored);}
#endif
 app_log("Exit; pending_recovery=%d",flow.pending);
 clear_flag(APP_ACTIVE_FLAG);
#ifdef CRT_ENABLE_CUSTOM_HDMI
 clear_flag(HC_APP);
#endif
 app_log("Exit: active flag cleared");
 (void)ioPadEnd();app_log("Exit: pad closed");
 (void)cellSysutilUnregisterCallback(0);app_log("Exit: callbacks removed; process termination next");
 if(log_fd>=0)(void)sysLv2FsClose(log_fd);
 /* Keep GPU-visible allocations alive through process teardown. */
 sysProcessExit(outcome);return outcome;
}
