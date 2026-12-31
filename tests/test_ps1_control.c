/* SPDX-License-Identifier: MIT. Switching decisions for PS1 games. */
#include "../experiments/ps1_switch/control.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
/* low: on screen; table: next mode change; saved: at game start. */
typedef struct {int low,table,saved,base_rc,busy,moved,fail_set,fail_restore;unsigned bases,writes,sets,undos,restores,ev[9];} fixture;
static fixture f;static pc_control c;static uint64_t t=1000000;
static int base(void *u)
{(void)u;f.bases++;if(f.busy)return PC_WAIT;if(f.base_rc)return f.base_rc;f.saved=f.table;return f.low;}
static int write_tables(void *u,int low){(void)u;f.writes++;f.table=low;return 0;}
static int set(void *u,int low)
{(void)u;if(f.busy)return PC_WAIT;f.sets++;if(f.fail_set)return -1;f.low=f.table=low;return 0;}
static int ok(void *u,int low){(void)u;return f.busy||f.low==low;}
static int undo(void *u){(void)u;f.undos++;f.table=f.saved;return 0;}
static int restore(void *u){(void)u;f.restores++;f.table=f.saved;if(f.fail_restore)return -1;f.low=f.saved;return 0;}
static int moved(void *u){(void)u;return f.moved;}
static void event(void *u,int k){(void)u;f.ev[k]++;}
static const pc_ops o={base,write_tables,set,ok,undo,restore,moved,event,0};
static void run(int mode,int enabled,double seconds)
{for(uint64_t end=t+(uint64_t)(seconds*1e6);t<end;t+=20000)pc_tick(&c,&o,mode,enabled,t);}
static void one(int mode){pc_tick(&c,&o,mode,1,t);t+=20000;}
static void reset(int low){memset(&f,0,sizeof(f));memset(&c,0,sizeof(c));f.low=f.table=low;f.moved=1;}
int main(void)
{
 /* The recorded GT2 PAL session, from stock and from kept 288p. Every change
  * is live after one tick, however short the scene is. */
 for(int start=0;start<2;start++){
  reset(start);run(PW_UNKNOWN,1,10);assert(!f.bases);
  one(PW_480I);assert(!f.low);run(PW_480I,1,96);assert(f.sets==(unsigned)start);
  one(PW_240);assert(f.low);run(PW_240,1,1.66);one(PW_480I);assert(!f.low);run(PW_480I,1,1.88);
  one(PW_240);assert(f.low);run(PW_240,1,60);one(PW_480I);assert(!f.low&&f.sets==4u+(unsigned)start);
  one(PW_240);one(PW_UNKNOWN);assert(f.table==start); /* tables first */
  run(PW_UNKNOWN,1,1);assert(f.low==start&&f.bases==1&&f.undos==1&&f.restores==1&&!f.ev[PC_EV_FAILED]&&!c.known);
 }
 /* No limit for games that change all the time. */
 reset(0);for(int i=0;i<200;i++){one(PW_240);assert(f.low);one(PW_480I);assert(!f.low);}
 /* Launch from kept 240p: only the tables change until the game owns the
  * display. Then the timing is confirmed. */
 reset(1);f.moved=0;run(PW_480I,1,2);assert(f.writes==1&&!f.sets&&f.low&&!f.table);
 f.low=f.table;f.moved=1;one(PW_480I);assert(!f.low&&f.sets==1);
 /* Quit: wait for the XMB, but not forever. */
 f.moved=0;run(PW_UNKNOWN,1,2);assert(f.table&&!f.restores);run(PW_UNKNOWN,1,2);assert(f.restores==1&&f.low&&!c.known);
 /* No visible handover at launch: act after PC_LAUNCH_US. */
 reset(1);f.moved=0;run(PW_480I,1,7.9);assert(!f.sets);run(PW_480I,1,0.2);assert(f.sets==1&&!f.low);
 /* The emulator restarts before the XMB returned: follow again. */
 run(PW_UNKNOWN,1,0.1);assert(f.table);run(PW_480I,1,1);assert(!f.low&&!f.table&&f.bases==1);
 /* A 240p game with kept 240p and no logo: nothing is written at all. */
 reset(1);run(PW_240,1,60);run(PW_UNKNOWN,1,10);assert(!f.sets&&!f.writes&&!f.undos&&!f.restores&&f.low);
 /* Off: nothing happens. Turned off during a game: earlier timing at once. */
 reset(0);run(PW_240,0,30);assert(!f.bases&&!f.sets);
 one(PW_240);assert(f.low);run(PW_240,0,0.02);assert(!f.low);one(PW_240);assert(f.low);
 /* Unsupported output: asked once per game, never written. */
 reset(0);f.base_rc=-1;run(PW_240,1,60);assert(f.bases==1&&!f.sets&&!f.writes&&f.ev[PC_EV_REFUSED]==1);
 run(PW_UNKNOWN,1,1);f.base_rc=0;one(PW_240);assert(f.low);
 /* Output busy: act on the first ready tick. Busy forever: give up. */
 reset(0);f.busy=1;run(PW_240,1,5);assert(!f.sets&&!c.halted);f.busy=0;one(PW_240);assert(f.low);
 f.busy=1;run(PW_480I,1,5);assert(f.low&&!c.halted);f.busy=0;one(PW_480I);assert(!f.low);
 reset(0);f.busy=1;run(PW_240,1,60);assert(!f.sets&&!f.writes&&c.halted);
 /* The enforcer or the emulator changed the output: corrected within 1.5 s,
  * but not again and again. */
 reset(0);run(PW_240,1,5);f.low=0;run(PW_240,1,1.5);assert(f.low&&f.sets==2);
 for(int i=0;i<30;i++){f.low=0;run(PW_240,1,3);}assert(f.sets==1+PC_RETRIES);
 /* Failed switch: earlier timing, no second attempt in this game. */
 reset(0);f.fail_set=1;run(PW_240,1,60);assert(f.sets==1&&f.restores==1&&!f.low&&c.halted&&!c.restoring);
 run(PW_UNKNOWN,1,4);f.fail_set=0;one(PW_240);assert(f.low);
 /* Failed return: bounded retries, no new switch while unconfirmed. */
 f.fail_restore=1;f.sets=f.restores=0;run(PW_UNKNOWN,1,60);
 assert(f.restores==PC_RETRIES&&f.ev[PC_EV_STUCK]==1&&c.restoring);
 run(PW_240,1,30);assert(!f.sets&&f.restores==PC_RETRIES&&pc_stop(&c,&o)==-1);
 f.fail_restore=0;assert(!pc_stop(&c,&o)&&!f.low);
 /* A temporary failure recovers by itself. */
 reset(1);run(PW_480I,1,5);assert(!f.low);f.fail_restore=1;run(PW_UNKNOWN,1,3);assert(c.restoring);
 f.fail_restore=0;run(PW_UNKNOWN,1,3);assert(f.low&&!c.restoring&&!c.known);
 puts("ps1 switch control: ok");return 0;
}
