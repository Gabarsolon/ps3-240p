/* SPDX-License-Identifier: MIT. Stage 1: log PS1 240p/480i changes only.
 * No LV1 access, video requests, process writes or hooks.
 * With PS1_SWITCH_AUTO (stage 2, crt_ps1_auto): also change the output timing. */
#include "watch.h"
#ifdef PS1_SWITCH_AUTO
#include "auto.h"
#endif
#include <sys/prx_module.h>
#include <sys/thread.h>
#include <sys/timer.h>
#include <sys/file.h>
#include <sys/sys_time.h>
#include <ppu-lv2.h>
#include <stdatomic.h>
#include <stdio.h>
#ifdef PS1_SWITCH_AUTO
#define BASE "/dev_hdd0/tmp/crt_ps1_auto"
#else
#define BASE "/dev_hdd0/tmp/crt_ps1_switch"
#endif
#define LOG_LIMIT 65536u
static atomic_int running;
static sys_ppu_thread_t worker_id;
static int log_fd=-1;
static unsigned log_bytes;
static void __attribute__((noinline,noreturn)) exit_thread(void)
{lv2syscall1(41,0);__builtin_unreachable();}
static void note(const char *event,const char *who,uint32_t value)
{
 char line[224];uint64_t wrote=0;
 int n=snprintf(line,sizeof(line),"%llu %s %s %08x\n",(unsigned long long)sys_time_get_system_time(),event,who,(unsigned)value);
 if(log_fd<0||n<=0||(unsigned)n>=sizeof(line)||log_bytes+(unsigned)n>LOG_LIMIT)return;
 if(!sysLv2FsWrite(log_fd,line,(unsigned)n,&wrote))log_bytes+=(unsigned)wrote;
}
#ifdef PS1_SWITCH_AUTO
static void auto_note(const char *event,uint32_t value){note(event,"auto",value);}
#endif
static int pids(void *u,uint32_t ids[32])
{(void)u;lv2syscall3(8,0x7777,0x21,(uint64_t)(uintptr_t)ids);return_to_user_prog(int);}
static int name(void *u,uint32_t pid,char out[256])
{(void)u;lv2syscall4(8,0x7777,0x22,pid,(uint64_t)(uintptr_t)out);return_to_user_prog(int);}
static int read_process(void *u,uint32_t pid,uint32_t at,void *out,unsigned n)
{
 (void)u;if(!pid||at<0x10000||!n||n>PW_FP_BYTES)return -1;
 lv2syscall6(8,0x7777,0x31,pid,at,(uint64_t)(uintptr_t)out,n);return_to_user_prog(int);
}
static void event(void *u,int kind,int emulator,uint32_t value)
{
 static const char *const names[]={"?","found","verified","refused","gpustat","mode","lost"};
 (void)u;const char *what=names[kind];
 if(kind==PW_EV_MODE)what=value==PW_480I?"mode_480i":"mode_240p";
 note(what,pw_profiles[emulator].process,value);
}
static void worker(void *unused)
{
 (void)unused;static pw_watch watch={.running=PW_RUN_UNKNOWN};static const pw_ops ops={pids,name,read_process,event,0};int fd=-1;
 (void)sysLv2FsOpen(BASE ".log",SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&log_fd,0666,0,0);
 note("ps1_switch_logger_v1","start",0);
 if(!sysLv2FsOpen(BASE ".v1.ready",SYS_O_WRONLY|SYS_O_CREAT|SYS_O_TRUNC,&fd,0666,0,0))sysLv2FsClose(fd);
#ifdef PS1_SWITCH_AUTO
 /* Loaded at boot, the VSH interfaces may not exist yet. */
 int bound=-1;
 for(unsigned i=0;i<30&&atomic_load(&running)&&(bound=ps1_auto_bind(auto_note));i++)sys_timer_usleep(2000000);
 note("bind","auto",(uint32_t)bound);
#endif
 while(atomic_load(&running)){
  sys_timer_usleep(20000);
#ifdef PS1_SWITCH_AUTO
  int console=bound?PW_RUN_UNKNOWN:ps1_auto_running();
  pw_running(&watch,&ops,console,sys_time_get_system_time());
#endif
  pw_tick(&watch,&ops,sys_time_get_system_time());
#ifdef PS1_SWITCH_AUTO
  if(!bound)ps1_auto_tick(watch.mode,console,sys_time_get_system_time());
  if(!bound&&ps1_auto_game_visible())pw_ready(&watch,sys_time_get_system_time());
#endif
 }
#ifdef PS1_SWITCH_AUTO
 if(ps1_auto_stop())note("STOCK_NOT_CONFIRMED","auto",0);
#endif
 note("ps1_switch_logger_v1","stop",0);
 (void)sysLv2FsUnlink(BASE ".v1.ready");if(log_fd>=0)sysLv2FsClose(log_fd);exit_thread();
}
static void __attribute__((noinline)) start_worker(void)
{
 atomic_store(&running,1);
 if(sysThreadCreate(&worker_id,worker,0,1100,65536,THREAD_JOINABLE,"crt_ps1_switch"))atomic_store(&running,0);
}
/* The loader thread must exit through syscall 41 (see plugin/vsh_240p.c). */
int module_start(size_t argc,void *argv){(void)argc;(void)argv;start_worker();exit_thread();}
int module_stop(size_t argc,void *argv)
{
 (void)argc;(void)argv;
 if(atomic_exchange(&running,0)){uint64_t status=0;(void)sysThreadJoin(worker_id,&status);}exit_thread();
}
