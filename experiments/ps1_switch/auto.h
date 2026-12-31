/* SPDX-License-Identifier: MIT. Native side of the PS1 240p/480i switch. */
#ifndef PS1_AUTO_H
#define PS1_AUTO_H
#include "control.h"
#define PS1_AUTO_OFF "/dev_hdd0/tmp/crt_ps1_auto.off" /* absent: enabled */
int ps1_auto_bind(void (*log)(const char *event,uint32_t value));
/* PW_RUN_* of the console, PW_RUN_UNKNOWN without the VSH function. */
int ps1_auto_running(void);
void ps1_auto_tick(int mode,int running,uint64_t now_us);
int ps1_auto_game_visible(void); /* 1 = the game owns the display */
int ps1_auto_stop(void);
#endif
