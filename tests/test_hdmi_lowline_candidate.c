/* SPDX-License-Identifier: MIT. Host test, no console. */
#include "../app/source/hdmi_low_tables.h"
#include <assert.h>
#include <stdio.h>
#define W(a,b) (((uint64_t)(uint32_t)(a)<<32)|(uint32_t)(b))
int main(void)
{
 const uint64_t stock[LL_CAND_WORDS]={W(0x59f,0x6b3),W(0x5bf,0x63b),W(0x1df,0x20c),W(0x1e9,0x1e8),W(0x1ee,0x2a30265),W(0x26501e9,0x1ee01e8),W(0x10000,0x11000000),W(2,0x5a0)};
 uint64_t out[LL_CAND_WORDS];
 assert(!ll_cand_build(0,stock,out,0));
 assert(ll_cand_build(0,stock,out,3)==-1&&ll_cand_build(0,stock,out,-41)==-1&&ll_cand_build(1,stock,out,0)==-1);
 assert((out[3]>>32)==259); /* measured default phase */
 assert(out[0]==W(0xb3f,0xd67)&&out[1]==W(0xb7f,0xc77)&&out[6]==stock[6]&&out[7]==W(4,0xb40)); /* 480i horizontal */
 assert((out[2]>>32)==239&&(uint32_t)out[2]==261&&(uint32_t)out[3]==240&&(out[4]>>32)==246);
 uint64_t bad[LL_CAND_WORDS];for(int i=0;i<LL_CAND_WORDS;i++)bad[i]=stock[i];bad[2]^=1;
 assert(ll_cand_build(0,bad,out,0)==-1&&ll_cand_build(0,0,out,0)==-1);
 puts("HDMI low-line candidate tests passed");return 0;
}
