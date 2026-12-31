/* SPDX-License-Identifier: MIT. Read-only watcher for the PS1 GPU display mode.
 *
 * PROVEN (private 4.93 emulator ELFs, offline): each emulator registers a
 * write handler for PS1 GPU ports 0x1f801810..; GP1(08h) stores the decoded
 * mode in a GPUSTAT shadow at a fixed address. See docs/PS1_MODE_SWITCH.md.
 * Nothing is written to the emulator process. */
#ifndef PS1_SWITCH_WATCH_H
#define PS1_SWITCH_WATCH_H
#include <stdint.h>
enum {PW_UNKNOWN,PW_240,PW_480I};
enum {PW_IDLE,PW_SETTLE,PW_TRACK,PW_REFUSED};
enum {PW_EV_FOUND=1,PW_EV_VERIFIED,PW_EV_REFUSED,PW_EV_RAW,PW_EV_MODE,PW_EV_LOST};
#define PW_SCAN_US   UINT64_C(5000000)  /* process list, never faster */
#define PW_HURRY_US  UINT64_C(500000)   /* only right after a PS1/PSP launch... */
#define PW_HURRY_FOR UINT64_C(10000000) /* ...and at most this long */
#define PW_SETTLE_US UINT64_C(15000000) /* memory reads start here without pw_ready */
#define PW_VERIFY_US UINT64_C(200000)
#define PW_BOOT_US   UINT64_C(6000000)  /* longest trust in the 480i boot logo (live: after 2 s) */
#define PW_POLL_US   UINT64_C(20000)
#define PW_STABLE    3u                 /* equal samples: a GPU reset lasted one (live) */
/* vsh::GetCooperationMode (vshmain NID 0xeb757101, a plain variable read).
 * Values from webMAN MOD vsh/vshmain.h. */
enum {PW_RUN_UNKNOWN=-1,PW_RUN_XMB,PW_RUN_PS3,PW_RUN_VIDEO,PW_RUN_PS1};
#define PW_FP_BYTES  128u
typedef struct {
 const char *process;
 uint32_t code;
 uint64_t hash;
 uint32_t gpustat;
} pw_profile;
extern const pw_profile pw_profiles[3];
typedef struct {
 int (*pids)(void *,uint32_t [32]);
 int (*name)(void *,uint32_t,char [256]);
 int (*read)(void *,uint32_t,uint32_t,void *,unsigned);
 /* event, emulator index, value (pid, GPUSTAT or PW_240/PW_480I) */
 void (*event)(void *,int,int,uint32_t);
 void *user;
} pw_ops;
typedef struct {
 int state,emulator,mode,candidate;
 unsigned count;
 uint32_t pid,raw;
 int have_raw,boot;
 int running,trusted;          /* PW_RUN_*; trusted: a PS1 game was found under PW_RUN_PS1 */
 uint64_t next_us,hurry_until,deadline;
} pw_watch;
/* Mode selected by one GPUSTAT value. Never PW_UNKNOWN (no mode seen yet). */
int pw_decode(uint32_t gpustat);
void pw_tick(pw_watch *,const pw_ops *,uint64_t now_us);
/* What the console is running. Optional: without it, slow scans find games. */
void pw_running(pw_watch *,const pw_ops *,int running,uint64_t now_us);
/* The emulator owns the display, so it has started: read its memory now. */
void pw_ready(pw_watch *,uint64_t now_us);
#endif
