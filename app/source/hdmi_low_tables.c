/* SPDX-License-Identifier: MIT. Only the 480p/576p raster record and its
 * metadata multiplier/width change: no template, AVI, clock, code or MMIO edit.
 * Vertical values follow the offline audit (240/262, 288/312); the FP words
 * halve the stock offsets and are INFERRED. Horizontal words and the metadata
 * multiplier/width come from stock 480i/576i (profiles 1/4): 3432/3456 total,
 * 2880 active units at the shared 54 MHz index = 15.73/15.63 kHz, i.e.
 * 60.05/50.08 Hz (CEA VIC 8/23 timing). Without them the raster is 31 kHz. */
#include "hdmi_low_tables.h"
#define W(a,b) (((uint64_t)(uint32_t)(a)<<32)|(uint32_t)(b))
static const uint32_t ntsc_va[LL_CAND_WORDS]={0x80038c40,0x80038c48,0x80038c50,0x80038c58,0x80038c60,0x80038c68,0x80038c70,0x800391c8};
static const uint32_t pal_va[LL_CAND_WORDS]={0x80038c78,0x80038c80,0x80038c88,0x80038c90,0x80038c98,0x80038ca0,0x80038ca8,0x800391e0};
const uint32_t *ll_cand_targets(int pal){return pal?pal_va:ntsc_va;}
void ll_cand_stock(int pal,uint64_t out[LL_CAND_WORDS])
{
 static const uint64_t ntsc[LL_CAND_WORDS]={W(0x59f,0x6b3),W(0x5bf,0x63b),W(0x1df,0x20c),W(0x1e9,0x1e8),W(0x1ee,0x2a30265),W(0x26501e9,0x1ee01e8),W(0x10000,0x11000000),W(2,0x5a0)};
 static const uint64_t pal_w[LL_CAND_WORDS]={W(0x59f,0x6bf),W(0x5b7,0x637),W(0x23f,0x270),W(0x245,0x244),W(0x249,0x2970257),W(0x25701d7,0x2490244),W(0x10000,0x11000000),W(2,0x5a0)};
 for(unsigned i=0;i<LL_CAND_WORDS;i++)out[i]=pal?pal_w[i]:ntsc[i];
}
static uint64_t fnv(const uint64_t *w)
{
 uint64_t h=UINT64_C(14695981039346656037);
 for(unsigned i=0;i<7;i++)for(int s=56;s>=0;s-=8)h=(h^(unsigned char)(w[i]>>s))*UINT64_C(1099511628211);
 return h;
}
int ll_cand_build(int pal,const uint64_t stock[LL_CAND_WORDS],uint64_t out[LL_CAND_WORDS],int vcrtc_shift)
{return ll_cand_build_ex(pal,stock,out,vcrtc_shift,0);}
int ll_cand_build_ex(int pal,const uint64_t stock[LL_CAND_WORDS],uint64_t out[LL_CAND_WORDS],int vcrtc_shift,int vtotal_extra)
{
 const uint64_t identity=pal?UINT64_C(0x108a3eb84e4ef0a8):UINT64_C(0x6627c02a8c22a1f2);
 if(vtotal_extra<0||vtotal_extra>1)return -1;
 const int base=pal?310:259,total=(pal?312:262)+vtotal_extra;
 if(!stock||!out||vcrtc_shift<-40||base+vcrtc_shift>total-1)return -1;
 if(fnv(stock)!=identity||stock[7]!=W(2,0x5a0))return -1;
 uint32_t vcrtc=(uint32_t)(base+vcrtc_shift);
 for(unsigned i=0;i<LL_CAND_WORDS;i++)out[i]=stock[i];
 out[7]=W(4,0xb40);               /* metadata: multiplier 4, width 2880 */
 if(!pal){
  out[0]=W(0xb3f,0xd67);          /* 480i HDisplay end 2879, HTotal 3431 */
  out[1]=W(0xb7f,0xc77);          /* 480i HSync start/end */
  out[2]=W(239,261+vtotal_extra); /* VDisplay end, VTotal */
  out[3]=W(vcrtc,240);            /* FP_VCRTC (phase), FP_VSYNC_START */
  /* 0x6808f0/f4 follow the horizontal total (480i holds exactly twice the
   * 480p values), so with 480i horizontal timing they take the 480i words.
   * 0x6808f8 holds vertical sync lines. (Earlier builds halved them as if
   * vertical; suspected cause of the edge-line artifacts.) */
  out[4]=W(246,0x054704cb);       /* VSync end; 480i 0x6808f0 (1351,1227) */
  out[5]=W(0x04cb03d3,0x00f600f0); /* 480i 0x6808f4 (1227,979); vsync lines 246/240 */
 }else{
  out[0]=W(0xb3f,0xd7f);          /* 576i HDisplay end 2879, HTotal 3455 */
  out[1]=W(0xb6f,0xc6b);          /* 576i (profile 4) HSync start/end */
  out[2]=W(287,311+vtotal_extra);
  out[3]=W(vcrtc,288);
  out[4]=W(292,0x052d04af);       /* 576i (profile 4) 0x6808f0 (1325,1199) */
  out[5]=W(0x04af03b3,0x01240120); /* 576i 0x6808f4 (1199,947); vsync lines 292/288 */
 }
 return 0;
}
