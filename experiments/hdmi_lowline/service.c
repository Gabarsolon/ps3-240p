/* SPDX-License-Identifier: MIT. A lost host connection cannot extend a hold. */
#include "service.h"
#define SECOND UINT64_C(1000000)
int32_t ll_candidate_value;
int ll_busy(const ll_service *s){return s->owned!=0;}
static uint64_t now_at(const ll_ops *o,uint64_t now){return o->clock?o->clock():now;}
static void recover(ll_service *s,const ll_ops *o,uint64_t now,unsigned reason)
{
 if(reason)s->detail=reason;
 s->state=LL_RESTORING;s->retries=0;
 (void)o->restore();
 now=now_at(o,now);s->deadline=now+20*SECOND;s->retry=now+3*SECOND;
}
int ll_tick(ll_service *s,const ll_ops *o,uint64_t now,const ll_request *q,ll_reply *r)
{
 uint32_t previous=s->state,detail=s->detail,sequence=s->sequence;
 if(q&&q->magic==LL_MAGIC&&q->sequence&&q->sequence!=s->seen){
  s->seen=q->sequence;
  if(!s->halted&&q->action==LL_CANCEL&&ll_busy(s)){
   s->sequence=q->sequence;recover(s,o,now,LL_CANCELLED);
  }else if(!s->halted&&!ll_busy(s)){
   s->sequence=q->sequence;s->action=q->action;s->detail=0;
   ll_candidate_value=(int32_t)q->value;
   if((q->value&&q->action<LL_CAND_NTSC)||q->action<LL_INSPECT||q->action==LL_CANCEL||q->action>LL_CAND_PAL){s->state=LL_REFUSED;s->detail=LL_BAD_REQUEST;}
   else if(o->prepare(q->action)){s->state=LL_REFUSED;s->detail=LL_PREPARE_ERROR;}
   else if(q->action==LL_INSPECT)s->state=LL_DONE;
   else{
    s->owned=1; /* Acquire before any submission, including failed calls. */
    if(o->enter(q->action))recover(s,o,now,LL_ENTER_ERROR);
    else{s->state=LL_ENTERING;s->deadline=now_at(o,now)+8*SECOND;}
   }
  }
 }
 now=now_at(o,now);
 if(s->state==LL_ENTERING){
  int ready=o->at_target(s->action);
  if(ready<0)recover(s,o,now,LL_ENTER_ERROR);
  else if(ready){s->state=LL_ACTIVE;s->deadline=now_at(o,now)+15*SECOND;}
  else if(now>=s->deadline)recover(s,o,now,LL_TIMEOUT);
 }else if(s->state==LL_ACTIVE){
  int ready=o->at_target(s->action);
  if(ready<0)recover(s,o,now,LL_ENTER_ERROR);
  else if(!ready||now>=s->deadline)recover(s,o,now,ready?0:LL_ENTER_ERROR);
 }else if(s->state==LL_RESTORING){
  int ready=o->at_original();
  if(ready==1){s->owned=0;s->state=LL_DONE;}
  else if(now>=s->deadline){s->halted=1;s->state=LL_RECOVERY_FAILED;s->detail=LL_RESTORE_ERROR;}
  else if(now>=s->retry&&s->retries<2){++s->retries;(void)o->restore();s->retry=now_at(o,now)+2*SECOND;}
 }
 if(r)*r=(ll_reply){LL_MAGIC,s->sequence,s->state,s->detail};
 return previous!=s->state||detail!=s->detail||sequence!=s->sequence;
}
