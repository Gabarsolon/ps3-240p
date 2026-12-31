/* SPDX-License-Identifier: MIT. When to change the output timing for a PS1
 * game. Pure logic: no console access. The timing that was active when the
 * game started (stock, or 240p/288p from CRT Toolset) returns after it. */
#ifndef PS1_CONTROL_H
#define PS1_CONTROL_H
#include <stdint.h>
#include "watch.h"
/* Every mode change is followed at once, without a minimum time or a limit
 * (owner decision, 2026-12-31). While the display changes hands (XMB to game or
 * back) only the tables are written, so the new owner's own mode change uses
 * them and never meets a request from this plugin. */
#define PC_LAUNCH_US   UINT64_C(8000000)  /* no visible handover to the game: act anyway */
#define PC_TAKEOVER_US UINT64_C(3000000)  /* no visible handover to the XMB: act anyway */
#define PC_START_US    UINT64_C(15000000) /* longest wait for a ready output */
#define PC_CHECK_US    UINT64_C(500000)
#define PC_RETRY_US    UINT64_C(1000000)
#define PC_RETRIES     5u
#define PC_WAIT        2                  /* output busy, nothing was written */
enum {PC_EV_LOW=1,PC_EV_STOCK,PC_EV_BASE,PC_EV_REFUSED,PC_EV_FAILED,PC_EV_RETRY,PC_EV_STUCK};
enum {PC_RUN,PC_BOOT,PC_HOME};
typedef struct {
 int (*base)(void *);          /* remember the timing: 0 stock, 1 low-line, PC_WAIT, -1 unsupported */
 int (*write)(void *,int low); /* tables only; 0 = done */
 int (*set)(void *,int low);   /* 0 = that timing is live, PC_WAIT, -1 failed */
 int (*ok)(void *,int low);    /* 0 = a ready SD output shows another timing */
 int (*undo)(void *);          /* remembered tables only; 0 = done */
 int (*restore)(void *);       /* 0 = the remembered timing is live */
 int (*moved)(void *);         /* 1 = the display has its new owner */
 void (*event)(void *,int kind);
 void *user;
} pc_ops;
typedef struct {
 int known,live;               /* known: a timing is remembered; live -1: check it */
 int touched;                  /* timing memory may differ from the remembered one */
 int halted;                   /* no new switch until the next game */
 int restoring,wanted,phase;
 unsigned tries,bad,fixes;
 uint64_t since,begin,next_us;
} pc_control;
/* mode: PW_* of the running game, PW_UNKNOWN when no game is running. */
void pc_tick(pc_control *,const pc_ops *,int mode,int enabled,uint64_t now_us);
/* Put the earlier timing back at once (plugin stop). 0 = done. */
int pc_stop(pc_control *,const pc_ops *);
#endif
