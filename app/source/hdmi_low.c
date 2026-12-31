/* SPDX-License-Identifier: MIT. HDMI 240p/288p: the proven 15 kHz table
 * candidate (hdmi_low_tables.c) plus a conditional fetch-pitch doubler.
 *
 * The native pitch writer masks its pitch argument with one instruction at
 * 0x800036c8 (a leaf function; cr0 is not used afterwards). That instruction
 * becomes a branch to a self-authored trampoline in checked, unused module
 * padding which repeats the mask and doubles only pitches below 4096 bytes
 * (720-wide SD framebuffers: 2880 in the app, 3072 in the XMB), so the 240/288
 * output lines fetch source rows 0,2,4,... HD pitches are untouched, so HD
 * modes keep working while the family stays active until reboot.
 * The dev19 native cache wrapper flushes the edited line on the next mode
 * change. No Sony instruction bytes are embedded; originals are checked. */
#include "hdmi_low.h"
#include <stdio.h>
#include <string.h>
#define BRANCH_VA 0x800036c8u
#define TRAMP_VA 0x8003fc00u /* after the 288-byte wrapper at 0x8003f800 */
#define MASK_INSN 0x54a50038u   /* rlwinm r5,r5,0,0,28 (stock) */
#define DOUBLE_INSN 0x54a50838u /* rlwinm r5,r5,1,0,28 */
#define CMPLWI_4096 0x28051000u /* cmplwi cr0,r5,4096 */
#define BGE_8 0x40800008u       /* bge cr0,+8 */
#define NOP 0x60000000u
static int fail(hdmi_low *h,const char *why){snprintf(h->error,sizeof(h->error),"%s",why);return -1;}
static uint32_t branch(uint32_t from,uint32_t to){return (18u<<26)|((to-from)&0x03fffffcu);}
static uint64_t rd(hdmi_low *h,uint64_t pa){return h->c->read(h->c->user,pa);}
static int wr(hdmi_low *h,uint64_t pa,uint64_t v){h->c->write(h->c->user,pa,v);return rd(h,pa)==v?0:-1;}
static int live_is(hdmi_low *h,const uint64_t *pa,const uint64_t *want,unsigned n)
{for(unsigned i=0;i<n;i++)if(rd(h,pa[i])!=want[i])return 0;return 1;}
int hdmi_low_resolve(hdmi_low *h,patch_context *c,int pal)
{
 if(!h||!c)return -1;
 memset(h,0,sizeof(*h));h->c=c;h->pal=pal?1:0;
 if(!c->ready||!c->read||!c->write)return fail(h,"LV1 transport not resolved");
 uint32_t va[1+HL_TRAMP_QWORDS];uint64_t pa[1+HL_TRAMP_QWORDS];
 va[0]=BRANCH_VA;for(unsigned i=0;i<HL_TRAMP_QWORDS;i++)va[1+i]=TRAMP_VA+8u*i;
 for(int f=0;f<2;f++)if(patch_map_targets(c,ll_cand_targets(f),h->tab_pa[f],LL_CAND_WORDS))
  return fail(h,"HDMI 240p/288p RAM targets unavailable");
 if(patch_map_targets(c,va,pa,1+HL_TRAMP_QWORDS))return fail(h,"HDMI pitch-writer RAM targets unavailable");
 h->br_pa=pa[0];for(unsigned i=0;i<HL_TRAMP_QWORDS;i++)h->tr_pa[i]=pa[1+i];
 for(int f=0;f<2;f++){ll_cand_stock(f,h->tab_stock[f]);
  if(ll_cand_build(f,h->tab_stock[f],h->tab_cand[f],0))return fail(h,"Internal table identity error");}
 uint64_t br=rd(h,h->br_pa);
 uint32_t back=BRANCH_VA+4u,t=TRAMP_VA;
 h->tr_words[0]=((uint64_t)MASK_INSN<<32)|CMPLWI_4096;
 h->tr_words[1]=((uint64_t)BGE_8<<32)|DOUBLE_INSN;
 h->tr_words[2]=((uint64_t)branch(t+16u,back)<<32)|NOP;
 h->br_stock=((uint64_t)MASK_INSN<<32)|(uint32_t)br;
 h->br_cand=((uint64_t)branch(BRANCH_VA,t)<<32)|(uint32_t)br;
 static const uint64_t zero[HL_TRAMP_QWORDS]={0};
 int tab_stock=live_is(h,h->tab_pa[0],h->tab_stock[0],LL_CAND_WORDS)&&live_is(h,h->tab_pa[1],h->tab_stock[1],LL_CAND_WORDS);
 int tab_cand=live_is(h,h->tab_pa[0],h->tab_cand[0],LL_CAND_WORDS)&&live_is(h,h->tab_pa[1],h->tab_cand[1],LL_CAND_WORDS);
 int tr_zero=live_is(h,h->tr_pa,zero,HL_TRAMP_QWORDS),tr_ours=live_is(h,h->tr_pa,h->tr_words,HL_TRAMP_QWORDS);
 if(tab_stock&&br==h->br_stock&&(tr_zero||tr_ours))h->state=HL_STOCK;
 else if(tab_cand&&br==h->br_cand&&tr_ours)h->state=HL_ACTIVE;
 else return fail(h,"HDMI timing tables or pitch writer differ from audited 4.93 / this app; reboot first");
 if(hd540_cache_resolve(&h->wrap,c))return fail(h,h->wrap.error);
 h->wrap_ready=1;h->ready=1;return 0;
}
static int restore_writes(hdmi_low *h)
{
 int bad=0;
 /* Branch first (stop doubling), then tables. */
 uint64_t b=rd(h,h->br_pa);
 if(b!=h->br_stock&&(b!=h->br_cand||wr(h,h->br_pa,h->br_stock)))bad=1;
 for(int f=0;f<2;f++)for(unsigned i=0;i<LL_CAND_WORDS;i++){uint64_t v=rd(h,h->tab_pa[f][i]);
  if(v!=h->tab_stock[f][i]&&(v!=h->tab_cand[f][i]||wr(h,h->tab_pa[f][i],h->tab_stock[f][i])))bad=1;}
 return bad?fail(h,"HDMI restore readback failed; reboot"):0;
}
int hdmi_low_apply(hdmi_low *h)
{
 if(!h||!h->ready||h->state!=HL_STOCK)return h?fail(h,"Not in stock HDMI state"):-1;
 for(int f=0;f<2;f++)if(!live_is(h,h->tab_pa[f],h->tab_stock[f],LL_CAND_WORDS))return fail(h,"Tables changed after inspection");
 uint64_t b=rd(h,h->br_pa);
 if(b!=h->br_stock&&b!=h->br_cand)return fail(h,"Pitch writer changed after inspection");
 /* Trampoline first, then tables, then the branch that reaches it. */
 for(unsigned i=0;i<HL_TRAMP_QWORDS;i++)if(rd(h,h->tr_pa[i])!=h->tr_words[i]&&wr(h,h->tr_pa[i],h->tr_words[i]))
  return fail(h,"Trampoline write failed");
 for(int f=0;f<2;f++)for(unsigned i=0;i<LL_CAND_WORDS;i++)if(wr(h,h->tab_pa[f][i],h->tab_cand[f][i])){(void)restore_writes(h);return fail(h,"Table write failed; restored");}
 if(b!=h->br_cand&&wr(h,h->br_pa,h->br_cand)){(void)restore_writes(h);return fail(h,"Pitch writer branch failed; restored");}
 if(hd540_cache_apply(&h->wrap)){(void)restore_writes(h);return fail(h,h->wrap.error);}
 h->state=HL_ACTIVE;return 0;
}
int hdmi_low_unapply(hdmi_low *h)
{
 if(!h||!h->ready)return -1;
 if(restore_writes(h))return -1;
 if(!h->wrap.dirty&&hd540_cache_apply(&h->wrap))return fail(h,h->wrap.error);
 h->state=HL_STOCK;return 0;
}
int hdmi_low_finish(hdmi_low *h)
{
 if(!h||!h->ready)return -1;
 if(h->wrap.dirty){int rc=hd540_cache_finish(&h->wrap);if(rc!=1)return fail(h,rc<0?h->wrap.error:"Cache wrapper still busy");}
 if(h->state==HL_STOCK&&rd(h,h->br_pa)==h->br_stock){
  /* Clear the trampoline only when nothing branches to it. */
  for(unsigned i=0;i<HL_TRAMP_QWORDS;i++){uint64_t v=rd(h,h->tr_pa[i]);
   if(v&&(v!=h->tr_words[i]||wr(h,h->tr_pa[i],0)))return fail(h,"Trampoline cleanup failed");}
 }
 return 0;
}
