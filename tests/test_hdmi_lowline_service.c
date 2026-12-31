/* SPDX-License-Identifier: MIT. Recovery/ownership tests, no console access. */
#include "../experiments/hdmi_lowline/service.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned prepared,entered,restored;
static int bad_prepare,bad_enter,target,original;
static uint64_t clock_value;
static int prepare(unsigned a){(void)a;++prepared;return bad_prepare;}
static int enter(unsigned a){(void)a;++entered;return bad_enter;}
static int at_target(unsigned a){(void)a;return target;}
static int restore(void){++restored;return 0;}
static int at_original(void){return original;}
static uint64_t clock_now(void){return clock_value;}
static const ll_ops ops={prepare,enter,at_target,restore,at_original,clock_now};
static ll_service s;
static void tick(uint64_t t,unsigned seq,unsigned action,unsigned value)
{clock_value=t;ll_request q={LL_MAGIC,seq,action,value};ll_reply r;ll_tick(&s,&ops,t,&q,&r);assert(r.magic==LL_MAGIC&&r.sequence==s.sequence);}
static void reset(void){memset(&s,0,sizeof(s));prepared=entered=restored=0;bad_prepare=bad_enter=target=original=0;clock_value=0;}
int main(void)
{
 reset();tick(0,1,LL_STOCK_NTSC,0);assert(s.owned&&s.state==LL_ENTERING);
 target=1;tick(2000000,1,LL_STOCK_NTSC,0);assert(s.state==LL_ACTIVE&&s.deadline==17000000);
 tick(16999999,1,LL_STOCK_NTSC,0);assert(!restored);
 tick(17000000,1,LL_STOCK_NTSC,0);assert(restored==1&&s.state==LL_RESTORING);
 original=1;tick(17250000,1,LL_STOCK_NTSC,0);assert(!s.owned&&s.state==LL_DONE&&!s.detail);
 reset();bad_prepare=1;tick(0,2,LL_STOCK_PAL,0);assert(s.state==LL_REFUSED&&!entered&&!restored);
 reset();bad_enter=1;tick(0,3,LL_STOCK_NTSC,0);assert(s.owned&&restored==1&&s.detail==LL_ENTER_ERROR);
 reset();tick(0,4,LL_STOCK_NTSC,0);tick(8000000,4,LL_STOCK_NTSC,0);assert(restored==1&&s.detail==LL_TIMEOUT);
 tick(11000000,4,LL_STOCK_NTSC,0);tick(14000000,4,LL_STOCK_NTSC,0);assert(restored==3);
 tick(28000000,4,LL_STOCK_NTSC,0);assert(s.halted&&s.owned&&s.state==LL_RECOVERY_FAILED);
 tick(29000000,5,LL_STOCK_PAL,0);assert(entered==1&&restored==3); /* No retry after failed recovery. */
 reset();target=1;tick(0,6,LL_STOCK_NTSC,0);tick(500000,7,LL_STOCK_PAL,0);assert(entered==1&&s.sequence==6);
 tick(750000,8,LL_CANCEL,0);assert(s.detail==LL_CANCELLED&&restored==1&&s.sequence==8);
 reset();tick(0,9,LL_INSPECT,0);assert(s.state==LL_DONE&&!s.owned&&!entered&&!restored);
 reset();tick(0,10,LL_STOCK_NTSC,1);assert(s.detail==LL_BAD_REQUEST&&!prepared);
 reset();target=1;tick(0,11,LL_STOCK_PAL,0);target=0;tick(250000,11,LL_STOCK_PAL,0);assert(restored==1&&s.detail==LL_ENTER_ERROR);
 reset();tick(0,12,LL_CAND_NTSC,0);assert(s.owned&&s.state==LL_ENTERING&&entered==1&&prepared==1);
 target=1;tick(1000000,12,LL_CAND_NTSC,0);tick(16000000,12,LL_CAND_NTSC,0);assert(restored==1&&s.state==LL_RESTORING);
 reset();tick(0,13,LL_CANCEL,0);assert(s.state==LL_REFUSED&&!entered);
 reset();tick(0,14,6,0);assert(s.detail==LL_BAD_REQUEST&&!prepared);
 puts("HDMI low-line service recovery tests passed");return 0;
}
