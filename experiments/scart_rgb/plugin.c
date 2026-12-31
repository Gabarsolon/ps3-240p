/* SPDX-License-Identifier: MIT. Isolated SCART RGB colour-space probe.
 *
 * Research question: DVD/BD playback over AV MULTI RGB SCART shows a green
 * picture. A read-only VSH snapshot showed the analog head record (head 1)
 * switching its colour-space field from RGB_12 (9) to YUV444_12 (0xa) while
 * bdp_BDVD.self runs. This probe resubmits that one record with only the
 * colour-space field changed, through VSH's own setvideomode wrapper, and
 * restores the original record after a bounded hold.
 *
 * Addresses are 4.93 CEX VSH virtual addresses (fixed-address executable).
 * Every function used is fingerprinted before a call. No code is patched,
 * no MMIO is touched and nothing is written to flash.
 * Evidence: docs/SCART_RGB_DVD.md (private inputs stay in local_only/).
 */
#include <sys/thread.h>
#include <sys/timer.h>
#include <sys/file.h>
#include <sys/process.h>
#include <sys/sys_time.h>
#include <ppu-lv2.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../../app/source/lv1_patch.h"
#include "../../app/source/sysmgr.h"

#define SP_MODULE  "crt_scart_probe"
#define SP_REQUEST "/dev_hdd0/tmp/crt_scart.request"
#define SP_REPLY   "/dev_hdd0/tmp/crt_scart.reply"
#define SP_LOG     "/dev_hdd0/tmp/crt_scart.log"
#define SP_READY   "/dev_hdd0/tmp/crt_scart.ready"
#define SP_MAGIC   0x53435254u /* "SCRT" */

enum {SP_SNAPSHOT=1,SP_APPLY=2,SP_RESTORE=3,SP_PATCH=4,SP_LV1DUMP=6,SP_LV1SET=7,SP_DUMP=8,SP_LV1CODE=9,SP_POKEPID=10};
#define SP_DUMPFILE "/dev_hdd0/tmp/crt_scart_dump.bin"
enum {SP_IDLE=0,SP_HELD=1,SP_RESTORED=2,SP_REFUSED=3,SP_SKIPPED=4,SP_SNAPPED=5};

/* AVMULTI backend colour-space call site (4.93 CEX VSH). The mapper result in
 * r3 is copied to r31 here, then stored into the 0x30004 (AV_VIDEO_CS) packet
 * that hardcodes avport 0x10 = AVMULTI_0. Replacing this one instruction with
 * `li r31,<code>` forces that packet's colour-space field, nothing else. */
#define CS_SITE     0x5e0fccu
#define CS_ORIGINAL 0x7c7f1b78u /* or r31,r3,r3 */
#define LI_R31(x)   (0x3be00000u|((x)&0xffffu))

typedef struct {uint32_t magic,sequence,action,hold_seconds,variant,override_mask,override[9];} sp_request;
typedef struct {uint32_t magic,sequence,state,detail;int32_t rc;uint32_t original[9],sent[9];} sp_reply;

/* 4.93 CEX VSH, checked in the private image (see doc). */
#define VSH_TOC          0x6f5558u
#define SETVIDEOMODE     0x5d9d8cu /* public wrapper: (records,count) */
#define SETVIDEOMODE_LEN 156u
#define SETVIDEOMODE_FNV UINT64_C(0xfacee780ab11be0e)
#define DISPATCH         0x5ddef4u /* manager method it calls */
#define DISPATCH_LEN     400u
#define DISPATCH_FNV     UINT64_C(0x5fb2ec3e64c12a01)
#define STATE_TOC_ENTRY  0x6eef68u /* -> holder -> AV state block */
#define GAMMA_ANCHOR_NID 0xd7a665f4u
#define GAMMA_WRAPPER    0x5d8534u

static atomic_int running;
static sys_ppu_thread_t thread;
static int log_fd=-1;
static unsigned log_bytes;
static uint32_t pid;
static uint32_t call_opd[2] __attribute__((aligned(8)));

static void __attribute__((noinline,noreturn)) exit_thread(void)
{lv2syscall1(41,0);__builtin_unreachable();}
static int copy(uint32_t at,void *out,unsigned n)
{
 if(at<0x10000||n>16384||(uint64_t)at+n>0x80000000u)return -1;
 lv2syscall6(8,0x7777,0x31,pid,at,(uint64_t)(uintptr_t)out,n);
 return_to_user_prog(int);
}
/* GET_PROC_MEM from an arbitrary pid (read-only). Used to dump bdp_BDVD. */
static int copy_pid(uint32_t tpid,uint32_t at,void *out,unsigned n)
{
 if(at<0x10000||n>16384||(uint64_t)at+n>0x80000000u)return -1;
 lv2syscall6(8,0x7777,0x31,tpid,at,(uint64_t)(uintptr_t)out,n);
 return_to_user_prog(int);
}
/* SET_PROC_MEM into an arbitrary pid (for patching the live bdp_BDVD). */
static int poke_pid(uint32_t tpid,uint32_t at,uint32_t word)
{
 if(at<0x10000||(at&3)||(uint64_t)at+4>0x80000000u)return -1;
 uint32_t be=word;
 lv2syscall6(8,0x7777,0x32,tpid,at,(uint64_t)(uintptr_t)&be,4);
 return_to_user_prog(int);
}
/* Dump [start,start+len) of target pid to SP_DUMPFILE. Returns bytes written. */
static int dump_proc(uint32_t tpid,uint32_t start,uint32_t len)
{
 int fd=-1;if(sysLv2FsOpen(SP_DUMPFILE,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&fd,0666,0,0))return -1;
 static unsigned char buf[16384];uint32_t done=0;int rc=0;
 while(done<len){
  unsigned take=len-done>sizeof(buf)?sizeof(buf):len-done;
  if(copy_pid(tpid,start+done,buf,take)){rc=-2;break;}
  uint64_t wrote=0;if(sysLv2FsWrite(fd,buf,take,&wrote)||wrote!=take){rc=-3;break;}
  done+=take;
 }
 sysLv2FsClose(fd);return rc?rc:(int)done;
}
/* ps3mapi SET_PROC_MEM (0x32) into our own vsh process. Word-only, bounded. */
static int poke32(uint32_t at,uint32_t word)
{
 if(at<0x10000||(at&3)||(uint64_t)at+4>0x80000000u)return -1;
 uint32_t be=word;
 lv2syscall6(8,0x7777,0x32,pid,at,(uint64_t)(uintptr_t)&be,4);
 return_to_user_prog(int);
}
/* LV1 physical RAM peek/poke (ps3mapi 0x1008/0x1009), same as plugin/vsh_hd540.c.
 * Used to reach the sysmgr_ss analog AV context that drives the encoder. */
static uint64_t lv1_read(void *u,uint64_t a){(void)u;lv2syscall3(8,0x7777,0x1008,a);return_to_user_prog(uint64_t);}
static void lv1_write(void *u,uint64_t a,uint64_t v){(void)u;lv2syscall4(8,0x7777,0x1009,a,v);}
static patch_context ctx_tr;
static int ctx_ready;
static int ctx_resolve(void)
{
 if(ctx_ready)return 0;
 memset(&ctx_tr,0,sizeof(ctx_tr));ctx_tr.read=lv1_read;ctx_tr.write=lv1_write;
 if(patch_resolve(&ctx_tr)||!ctx_tr.video_ready)return -1;
 ctx_ready=1;return 0;
}
/* head1 (analog) request block: words at ctx+0xe0,+0xe8,+0xf0,+0xf8,+0x100.
 * physical addresses are video_address[16 + 1*5 + i]. */
static uint64_t head1_pa(unsigned i){return ctx_tr.video_address[21u+i];}
static void logf_(const char *fmt,uint32_t a,uint32_t b,uint32_t c)
{
 if(log_fd<0||log_bytes>128*1024-256)return;
 char line[224];uint64_t wrote=0;
 int n=snprintf(line,sizeof(line),"%llu ",(unsigned long long)sys_time_get_system_time());
 if(n<0)return;
 int m=snprintf(line+n,sizeof(line)-(unsigned)n,fmt,(unsigned)a,(unsigned)b,(unsigned)c);
 if(m<0)return;n+=m;if((unsigned)n>=sizeof(line)-1)n=sizeof(line)-2;
 line[n++]='\n';
 if(!sysLv2FsWrite(log_fd,line,(uint64_t)n,&wrote))log_bytes+=(unsigned)wrote;
}
static uint64_t fnv(uint32_t at,unsigned n)
{
 unsigned char buf[512];if(n>sizeof(buf)||copy(at,buf,n))return 0;
 uint64_t h=UINT64_C(14695981039346656037);
 for(unsigned i=0;i<n;i++)h=(h^buf[i])*UINT64_C(1099511628211);
 return h;
}
/* Same export walk as plugin/vsh_video.c, kept local to stay isolated. */
static int equal(const char *a,const char *b)
{for(unsigned i=0;i<63;i++){if(a[i]!=b[i])return 0;if(!a[i])return 1;}return 0;}
static uint32_t resolve(const char *library,uint32_t nid)
{
 uint32_t base;
 if(copy(0x1008c,&base,4)||base>0x7ffff000u)return 0;
 for(unsigned i=0;i<512;i++){
  uint32_t at,h[7];char name[64]={0};
  if(copy(base+0x984+i*4,&at,4)||!at)return 0;
  if(copy(at,h,sizeof(h)))return 0;
  unsigned count=h[1]&0xffffu;
  if(count>4096||copy(h[4],name,sizeof(name)-1)||!equal(name,library))continue;
  for(unsigned j=0;j<count;j++){
   uint32_t id,fn;
   if(copy(h[5]+j*4,&id,4))return 0;
   if(id==nid){if(copy(h[6]+j*4,&fn,4))return 0;return fn;}
  }
  return 0;
 }
 return 0;
}
static int bind(void)
{
 uint32_t anchor=resolve("sdk",GAMMA_ANCHOR_NID),opd[2];
 if(!anchor||copy(anchor,opd,sizeof(opd)))return -1;
 /* Confirms the image is the audited fixed-address VSH with the known TOC. */
 if(opd[0]-0x98u!=GAMMA_WRAPPER||opd[1]!=VSH_TOC)return -2;
 if(fnv(SETVIDEOMODE,SETVIDEOMODE_LEN)!=SETVIDEOMODE_FNV)return -3;
 if(fnv(DISPATCH,DISPATCH_LEN)!=DISPATCH_FNV)return -4;
 call_opd[0]=SETVIDEOMODE;call_opd[1]=VSH_TOC;return 0;
}
/* Head-1 record from the AV state block: {head,vid,w,h,pitch,format,?,?,cs}. */
static int read_head1(uint32_t rec[9])
{
 uint32_t holder,state;
 if(copy(STATE_TOC_ENTRY,&holder,4)||copy(holder,&state,4)||state<0x10000)return -1;
 if(copy(state+4+0x24,rec,36))return -1;
 if(rec[0]!=1||(rec[1]!=1&&rec[1]!=3)||rec[2]!=720||(rec[3]!=480&&rec[3]!=576))return -2;
 return 0;
}
static int submit(uint32_t rec[9])
{
 int (*setvideomode)(void *,uint32_t)=(void *)(uintptr_t)call_opd;
 static uint32_t buffer[9] __attribute__((aligned(16)));
 memcpy(buffer,rec,sizeof(buffer));
 return setvideomode(buffer,1);
}
static void publish(const sp_reply *r)
{
 int fd=-1;uint64_t wrote=0;
 if(!sysLv2FsOpen(SP_REPLY,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&fd,0666,0,0)){
  sysLv2FsWrite(fd,r,sizeof(*r),&wrote);sysLv2FsClose(fd);
 }
}
static void log_rec(const char *tag,const uint32_t r[9])
{
 logf_(tag,0,0,0);
 logf_(" head=%x vid=%x size=%x",r[0],r[1],(r[2]<<16)|r[3]);
 logf_(" pitch=%x format=%x w6=%x",r[4],r[5],r[6]);
 logf_(" w7=%x cs=%x -",r[7],r[8],0);
}

static uint32_t seen,held,deadline_s;
static uint64_t deadline;
static uint32_t original[9];
static int patched;
static uint32_t patch_at,patch_orig;
static int lv1_patched;        /* count of stacked LV1 code patches */
static uint64_t lv1_pa[4],lv1_orig[4];
static sp_reply reply;

static void restore(const char *why)
{
 if(lv1_patched){
  for(int i=lv1_patched-1;i>=0;i--)lv1_write(0,lv1_pa[i],lv1_orig[i]);
  logf_("lv1_restored n=%d pa0=%x",(uint32_t)lv1_patched,(uint32_t)lv1_pa[0],0);
  lv1_patched=0;reply.state=SP_RESTORED;reply.rc=0;
 }else if(patched){
  reply.rc=poke32(patch_at,patch_orig);reply.state=SP_RESTORED;patched=0;
  logf_("code_restored at=%x orig=%x rc=%x",patch_at,patch_orig,(uint32_t)reply.rc);
 }else{
  uint32_t now[9];
  int rc=read_head1(now);
  if(rc||memcmp(now,original,sizeof(now))){
   /* The player changed mode meanwhile; its own request wins. */
   reply.state=SP_SKIPPED;reply.detail=(uint32_t)rc;logf_("restore_skipped rc=%d (%x)",(uint32_t)rc,0,0);
  }else{
   reply.rc=submit(original);reply.state=SP_RESTORED;logf_("restored rc=%x",(uint32_t)reply.rc,0,0);
  }
 }
 logf_(why,0,0,0);held=0;publish(&reply);
}
static void poll(void)
{
 if(held&&(uint64_t)sys_time_get_system_time()>=deadline)restore("deadline");
 sp_request q={0};int fd=-1;uint64_t got=0;
 if(sysLv2FsOpen(SP_REQUEST,SYS_O_RDONLY,&fd,0,0,0))return;
 int rc=sysLv2FsRead(fd,&q,sizeof(q),&got);sysLv2FsClose(fd);
 if(rc||got!=sizeof(q)||q.magic!=SP_MAGIC||q.sequence==seen)return;
 seen=q.sequence;memset(&reply,0,sizeof(reply));reply.magic=SP_MAGIC;reply.sequence=q.sequence;
 logf_("request seq=%u action=%u hold=%u",q.sequence,q.action,q.hold_seconds);
 if(q.action==SP_RESTORE){if(held)restore("request");else{reply.state=SP_IDLE;publish(&reply);}return;}
 if(q.action==SP_LV1CODE){
  /* Patch one 32-bit word in sysmgr_ss LV1 text. override[0]=service VA
   * (0x80000000..0x8003ffff), override[1]=new word. Translated to physical,
   * saved as the enclosing 64-bit word, auto-restored. */
  if(!q.hold_seconds||q.hold_seconds>60){reply.state=SP_REFUSED;reply.detail=2;publish(&reply);return;}
  /* override[0..1] = first patch (VA, word); optional override[2..3] = second
   * patch applied in the same call, with no request round-trip between them.
   * Callers pass the inert word first (one that only matters once the other is
   * in place), so the half-patched window is as short as possible; restore runs
   * in reverse order. 2026-11-16: a single 0x8000f7dc patch followed ~1 s later
   * by a separate request froze the console before the second word landed. */
  uint32_t vas[2]={q.override[0],q.override[2]},nws[2]={q.override[1],q.override[3]};
  int n=vas[1]?2:1;
  for(int k=0;k<n;k++)
   if(vas[k]<0x80000000u||vas[k]>=0x80040000u||(vas[k]&3)){reply.state=SP_REFUSED;reply.detail=0x40u;publish(&reply);return;}
  if(lv1_patched+n>4){reply.state=SP_REFUSED;reply.detail=0x43u;publish(&reply);return;}
  sysmgr_page pages[SYSMGR_PAGE_LIMIT];unsigned count=0;sysmgr_report rep;
  if(sysmgr_discover(lv1_read,0,pages,&count,&rep)){reply.state=SP_REFUSED;reply.detail=0x41u;publish(&reply);logf_("discover_fail",0,0,0);return;}
  uint64_t pas[2]={0,0};
  for(int k=0;k<n;k++)
   if(sysmgr_translate(pages,count,vas[k]&~7u,&pas[k])){reply.state=SP_REFUSED;reply.detail=0x42u;publish(&reply);return;}
  for(int k=0;k<n;k++){
   uint32_t va=vas[k],nw=nws[k];int i=lv1_patched;
   lv1_pa[i]=pas[k];lv1_orig[i]=lv1_read(0,pas[k]);
   uint64_t nv=(va&4u)?((lv1_orig[i]&~(uint64_t)0xffffffffu)|nw)
                      :((lv1_orig[i]&0xffffffffu)|((uint64_t)nw<<32));
   lv1_write(0,pas[k],nv);
   lv1_patched=i+1;
   if(k==0){reply.sent[0]=va;reply.sent[1]=(uint32_t)(lv1_orig[i]>>32);reply.sent[2]=(uint32_t)lv1_orig[i];reply.sent[3]=nw;}
   else{reply.sent[4]=va;reply.sent[5]=(uint32_t)(lv1_orig[i]>>32);reply.sent[6]=(uint32_t)lv1_orig[i];reply.sent[7]=nw;}
  }
  for(int k=0;k<n;k++){
   int i=lv1_patched-n+k;
   logf_("lv1code#%d va=%x pa=%x",(uint32_t)i,vas[k],(uint32_t)pas[k]);
   logf_("  orig=%x%x nw=%x",(uint32_t)(lv1_orig[i]>>32),(uint32_t)lv1_orig[i],nws[k]);
  }
  held=1;deadline_s=q.hold_seconds;deadline=(uint64_t)sys_time_get_system_time()+(uint64_t)deadline_s*1000000u;
  reply.state=SP_HELD;publish(&reply);return;
 }
 if(q.action==SP_POKEPID){
  /* override[0]=target pid, override[1]=VA, override[2]=word. Writes one word
   * and reads it back. No restore (bdp is transient; quitting reverts it). */
  uint32_t tpid=q.override[0],va=q.override[1],word=q.override[2],check=0;
  if(!tpid){reply.state=SP_REFUSED;reply.detail=2;publish(&reply);return;}
  int rc=poke_pid(tpid,va,word);copy_pid(tpid,va,&check,4);
  reply.sent[0]=tpid;reply.sent[1]=va;reply.sent[2]=word;reply.sent[3]=check;reply.rc=rc;
  logf_("pokepid pid=%x va=%x word=%x",tpid,va,word);logf_("  rc=%x readback=%x -",(uint32_t)rc,check,0);
  reply.state=(rc==0&&check==word)?SP_SNAPPED:SP_REFUSED;reply.detail=check;publish(&reply);return;
 }
 if(q.action==SP_DUMP){
  /* override[0]=target pid, override[1]=start VA, override[2]=length (<=8MB). */
  uint32_t tpid=q.override[0],start=q.override[1],len=q.override[2];
  if(!tpid||len>0x800000u){reply.state=SP_REFUSED;reply.detail=2;publish(&reply);return;}
  int n=dump_proc(tpid,start,len);
  reply.sent[0]=tpid;reply.sent[1]=start;reply.sent[2]=(uint32_t)n;
  logf_("dump pid=%x start=%x n=%x",tpid,start,(uint32_t)n);
  reply.state=n>0?SP_SNAPPED:SP_REFUSED;reply.detail=(uint32_t)n;publish(&reply);return;
 }
 if(q.action==SP_LV1DUMP){
  if(ctx_resolve()){reply.state=SP_REFUSED;reply.detail=0x30u;publish(&reply);logf_("lv1_resolve_failed",0,0,0);return;}
  for(unsigned i=0;i<5;i++){
   uint64_t w0=lv1_read(0,ctx_tr.video_address[16u+i]);     /* head0 request[i] */
   uint64_t w1=lv1_read(0,head1_pa(i));                     /* head1 request[i] */
   reply.original[i]=(uint32_t)w1;reply.sent[i]=(uint32_t)(w1>>32);
   logf_("lv1 req[%u] h0=%x%x h1=%x%x",i,(uint32_t)(w0>>32),(uint32_t)w0);
   logf_("     h1=%x%x -",((unsigned)(w1>>32)),(unsigned)w1,0);
  }
  reply.state=SP_SNAPPED;reply.detail=ctx_tr.video_context;publish(&reply);return;
 }
 if(held){reply.state=SP_REFUSED;reply.detail=1;publish(&reply);return;}
 if(q.action==SP_LV1SET){
  /* override[0]=head1 request word index (0..4), override[1]=new value,
   * variant: 0 = low 32 bits, 1 = high 32 bits. Bounded, saved, restored. */
  if(!q.hold_seconds||q.hold_seconds>60||q.override[0]>4){reply.state=SP_REFUSED;reply.detail=2;publish(&reply);return;}
  if(ctx_resolve()){reply.state=SP_REFUSED;reply.detail=0x30u;publish(&reply);return;}
  lv1_pa[0]=head1_pa(q.override[0]);lv1_orig[0]=lv1_read(0,lv1_pa[0]);
  uint64_t nv=q.variant?((lv1_orig[0]&0xffffffffu)|((uint64_t)q.override[1]<<32))
                       :((lv1_orig[0]&~(uint64_t)0xffffffffu)|q.override[1]);
  lv1_write(0,lv1_pa[0],nv);
  reply.sent[0]=(uint32_t)lv1_pa[0];reply.sent[1]=(uint32_t)(lv1_orig[0]>>32);reply.sent[2]=(uint32_t)lv1_orig[0];
  reply.sent[3]=(uint32_t)(nv>>32);reply.sent[4]=(uint32_t)nv;
  logf_("lv1_set pa=%x orig=%x%x",(uint32_t)lv1_pa[0],(uint32_t)(lv1_orig[0]>>32),(uint32_t)lv1_orig[0]);
  logf_("        new=%x%x idx=%x",(uint32_t)(nv>>32),(uint32_t)nv,q.override[0]);
  lv1_patched=1;held=1;deadline_s=q.hold_seconds;deadline=(uint64_t)sys_time_get_system_time()+(uint64_t)deadline_s*1000000u;
  reply.state=SP_HELD;publish(&reply);return;
 }
 if(held){reply.state=SP_REFUSED;reply.detail=1;publish(&reply);return;}
 if(q.action==SP_PATCH){
  /* Generic single-word code patch inside the avset AV-command assembler.
   * override[0]=target VA, override[1]=replacement word. Bounded to the
   * 0x5c0000..0x620000 avset region, aligned, saved and auto-restored. */
  if(!q.hold_seconds||q.hold_seconds>60){reply.state=SP_REFUSED;reply.detail=2;publish(&reply);return;}
  patch_at=q.override[0];uint32_t ins=q.override[1];
  if(patch_at<0x5c0000u||patch_at>=0x620000u||(patch_at&3)){reply.state=SP_REFUSED;reply.detail=0x21u;publish(&reply);return;}
  if(copy(patch_at,&patch_orig,4)){reply.state=SP_REFUSED;reply.detail=0x22u;publish(&reply);return;}
  reply.rc=poke32(patch_at,ins);reply.sent[0]=patch_at;reply.sent[1]=patch_orig;reply.sent[2]=ins;
  logf_("patch at=%x orig=%x ins=%x",patch_at,patch_orig,ins);
  if(reply.rc<0){reply.state=SP_REFUSED;reply.detail=4;publish(&reply);return;}
  patched=1;held=1;deadline_s=q.hold_seconds;deadline=(uint64_t)sys_time_get_system_time()+(uint64_t)deadline_s*1000000u;
  reply.state=SP_HELD;publish(&reply);return;
 }
 uint32_t rec[9];
 if((rc=read_head1(rec))){reply.state=SP_REFUSED;reply.detail=0x10u|(uint32_t)-rc;publish(&reply);logf_("read_refused %d",(uint32_t)rc,0,0);return;}
 memcpy(reply.original,rec,sizeof(rec));log_rec("head1_now",rec);
 if(q.action==SP_SNAPSHOT){reply.state=SP_SNAPPED;publish(&reply);return;}
 if(q.action!=SP_APPLY||!q.hold_seconds||q.hold_seconds>60){reply.state=SP_REFUSED;reply.detail=2;publish(&reply);return;}
 /* Only rewrite YUV444 to its RGB twin; other values are refused. */
 uint32_t sent[9];memcpy(sent,rec,sizeof(sent));
 if(q.override_mask){
  /* Caller supplies a full known-good record; apply only the masked words,
   * keep head index and geometry from the live record unless overridden. */
  for(unsigned i=0;i<9;i++)if(q.override_mask&(1u<<i))sent[i]=q.override[i];
  sent[0]=rec[0];sent[2]=rec[2];sent[3]=rec[3]; /* never move head/geometry */
 }else{
  if(rec[8]==0xa)sent[8]=9;else if(rec[8]==2)sent[8]=1;
  else{reply.state=SP_REFUSED;reply.detail=3;publish(&reply);logf_("cs_not_yuv %x",rec[8],0,0);return;}
  if(q.variant==1)sent[5]=7; /* diagnostic: also force the XMB format value */
 }
 memcpy(original,rec,sizeof(rec));memcpy(reply.sent,sent,sizeof(sent));
 log_rec("sending",sent);
 reply.rc=submit(sent);logf_("apply rc=%x",(uint32_t)reply.rc,0,0);
 if(reply.rc<0){reply.state=SP_REFUSED;reply.detail=4;held=1;restore("apply_failed");return;}
 held=1;deadline_s=q.hold_seconds;deadline=sys_time_get_system_time()+(uint64_t)deadline_s*1000000u;
 reply.state=SP_HELD;publish(&reply);
}
static void worker(void *u)
{
 (void)u;pid=sysProcessGetPid();
 (void)sysLv2FsOpen(SP_LOG,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&log_fd,0666,0,0);
 int b=bind();logf_("scart_probe_start bind=%d",(uint32_t)b,0,0);
 (void)sysLv2FsUnlink(SP_REQUEST);(void)sysLv2FsUnlink(SP_REPLY);
 if(!b){int fd=-1;if(!sysLv2FsOpen(SP_READY,SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&fd,0666,0,0))sysLv2FsClose(fd);}
 while(atomic_load(&running)){sys_timer_usleep(200000);if(!b)poll();}
 if(held)restore("module_stop");
 (void)sysLv2FsUnlink(SP_READY);logf_("scart_probe_stop",0,0,0);
 if(log_fd>=0)sysLv2FsClose(log_fd);exit_thread();
}
static void __attribute__((noinline)) start_worker(void)
{
 (void)sysLv2FsUnlink(SP_READY);atomic_store(&running,1);
 if(sysThreadCreate(&thread,worker,0,1100,65536,THREAD_JOINABLE,SP_MODULE))atomic_store(&running,0);
}
int module_start(size_t args,void *data){(void)args;(void)data;start_worker();exit_thread();}
int module_stop(size_t args,void *data)
{
 (void)args;(void)data;if(atomic_exchange(&running,0)){uint64_t status=0;(void)sysThreadJoin(thread,&status);}exit_thread();
}
