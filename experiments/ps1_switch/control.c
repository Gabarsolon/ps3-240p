/* SPDX-License-Identifier: MIT */
#include "control.h"
static void restore(pc_control *c,const pc_ops *o,uint64_t now)
{
 c->next_us=now+PC_RETRY_US;
 if(!o->restore(o->user)){c->touched=c->restoring=0;c->tries=0;o->event(o->user,PC_EV_BASE);return;}
 c->restoring=1;o->event(o->user,++c->tries==PC_RETRIES?PC_EV_STUCK:PC_EV_RETRY);
}
static void failed(pc_control *c,const pc_ops *o,uint64_t now)
{c->halted=c->touched=1;c->phase=PC_RUN;o->event(o->user,PC_EV_FAILED);restore(c,o,now);}
static int start(pc_control *c,const pc_ops *o,uint64_t now)
{
 int base=o->base(o->user);
 if(base==PC_WAIT&&now-c->since<PC_START_US)return 0;
 if(base!=0&&base!=1){c->halted=1;o->event(o->user,PC_EV_REFUSED);return 0;}
 c->live=base;c->known=1;c->begin=now;c->next_us=now+PC_CHECK_US;
 c->phase=o->moved(o->user)?PC_RUN:PC_BOOT;return 1;
}
/* The game is gone. Tables first: the XMB's own mode change then uses them. */
static void leave(pc_control *c,const pc_ops *o,int enabled,uint64_t now)
{
 if(c->known&&c->touched){
  if(!enabled)restore(c,o,now);
  else if(c->phase!=PC_HOME){c->phase=PC_HOME;c->begin=now;(void)o->undo(o->user);return;}
  else if(o->moved(o->user)||now-c->begin>=PC_TAKEOVER_US)restore(c,o,now);
  else return;
 }
 if(!c->restoring){c->known=c->halted=0;c->phase=PC_RUN;}
}
/* The background enforcer or the emulator can change the TV region during a
 * game. Two bad checks in a row mean the picture needs a new switch. */
static int drifted(pc_control *c,const pc_ops *o,uint64_t now)
{
 if(now<c->next_us||c->fixes>=PC_RETRIES)return 0;
 c->next_us=now+PC_CHECK_US;
 if(o->ok(o->user,c->live)){c->bad=0;return 0;}
 if(!c->bad++)return 0;
 c->bad=0;c->fixes++;return 1;
}
void pc_tick(pc_control *c,const pc_ops *o,int mode,int enabled,uint64_t now)
{
 if(mode!=c->wanted){c->wanted=mode;c->since=now;c->bad=c->fixes=0;}
 if(c->restoring){if(c->tries<PC_RETRIES&&now>=c->next_us)restore(c,o,now);return;}
 if(!enabled||mode==PW_UNKNOWN){leave(c,o,enabled,now);return;}
 if(c->halted||(!c->known&&!start(c,o,now)))return;
 int low=mode==PW_240;
 if(c->phase==PC_HOME){c->phase=PC_RUN;c->live=-1;} /* a game again, tables were undone */
 if(c->phase==PC_BOOT){
  if(low!=c->live){if(o->write(o->user,low)){failed(c,o,now);return;}c->live=low;c->touched=1;}
  if(!o->moved(o->user)&&now-c->begin<PC_LAUNCH_US)return;
  c->phase=PC_RUN;if(!c->touched)return;
  c->live=-1;
 }
 if(low==c->live&&!drifted(c,o,now))return;
 int rc=o->set(o->user,low);
 if(rc==PC_WAIT)return;
 if(rc){failed(c,o,now);return;}
 c->touched=1;c->live=low;o->event(o->user,low?PC_EV_LOW:PC_EV_STOCK);
}
int pc_stop(pc_control *c,const pc_ops *o)
{
 int back=c->known&&c->touched;
 for(unsigned i=0;back&&i<PC_RETRIES;i++)if(!o->restore(o->user)){c->touched=c->restoring=back=0;}
 return back?-1:0;
}
