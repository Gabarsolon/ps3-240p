#include "lv1_patch.h"
#include "switch_flow.h"
#include "timing_payloads.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char ram[0x02000000];
static int stores,drop_store,video_calls,fail_video_call,unavailable,hd_avail=1;
static unsigned calls[16];
static patch_context c;
static int cache_unstable,cache_reads;
static void put64(uint64_t a,uint64_t v)
{assert(a+8<=sizeof(ram));for(int i=7;i>=0;i--){ram[a+i]=(unsigned char)v;v>>=8;}}
static void put32(uint64_t a,uint32_t v)
{for(int i=3;i>=0;i--){ram[a+i]=(unsigned char)v;v>>=8;}}
static uint64_t get(void *u,uint64_t a)
{(void)u;assert(!(a&7)&&a>=0x1000&&a+8<=sizeof(ram));uint64_t v=0;for(int i=0;i<8;i++)v=(v<<8)|ram[a+i];if(cache_unstable&&a==c.video_address[26])v^=(uint64_t)(++cache_reads&1);return v;}
static void set(void *u,uint64_t a,uint64_t v)
{(void)u;assert(!(a&7)&&a+8<=sizeof(ram));stores++;if(stores!=drop_store)put64(a,v);}
/* Deliberately unrelated physical pages. Both text target pages are
 * far from the historically observed addresses and from each other. */
static uint64_t physical(uint32_t va)
{
 if((va&0xfffff000u)==0x80005000u)return 0x1900000+(va&0xfff);
 if((va&0xfffff000u)==0x80039000u)return 0x1800000+(va&0xfff);
 if((va&0xfffff000u)==0x80038000u)return 0x1250000+(va&0xfff);
 if((va&0xfffff000u)==0xc0000000u)return 0x1a30000+(va&0xfff);
 if((va&0xfffff000u)==0xc000b000u)return 0x1b00000+(va&0xfff);
 if((va&0xfffff000u)==0xc000d000u)return 0x1e00000+(va&0xfff);
 if((va&0xfffff000u)==0xa0023000u)return 0x1300000+(va&0xfff);
 if((va&0xfffff000u)==0xa0024000u)return 0x1600000+(va&0xfff);
 if((va&0xfffff000u)==0x80002000u)return 0x1500000+(va&0xfff);
 if((va&0xfffff000u)==0x80003000u)return 0x1400000+(va&0xfff);
 if((va&0xfffff000u)==0xc000a000u)return 0x170a000+(va&0xfff);
 if((va&0xfffff000u)==0x8003f000u)return 0x1f00000+(va&0xfff);
 if((va&0xfffff000u)==0xc0003000u)return 0x1f10000+(va&0xfff);
 if((va&0xfffff000u)==0x8000d000u)return 0x1f20000+(va&0xfff);
 if((va&0xfffff000u)==0x8003d000u)return 0x1f30000+(va&0xfff);
 abort();
}
static void setup(void)
{
 memset(ram,0,sizeof(ram));memset(&c,0,sizeof(c));c.read=get;c.write=set;
 stores=drop_store=video_calls=fail_video_call=unavailable=0;hd_avail=1;
 cache_unstable=cache_reads=0;
 put64(0x36cdb0+10*16+8,0x120000);put32(0x120000,10);put64(0x120018,0x121000);
 put64(0x121000,0x35ecb8);put32(0x12103c,0x122000);
 unsigned vas[]={0x80039000,0x80038000,0xc0000000,0xc000b000,0xc000d000,0xa0023000,0xa0024000,
  0x80002000,0x80003000,0xc000a000,0x80005000};
 for(int i=0;i<11;i++){
  uint64_t node=i==10?0x122400:0x122000+i*0x20;
  put64(node,physical(vas[i]));put32(node+8,vas[i]);
  put32(node+0x14,i==10?0x121028:i==9?0x122400:(uint32_t)node+0x20);ram[node+0x18]=12;
 }
 for(unsigned i=0;i<32;i++)ram[physical(0x80005e78)+i]=(unsigned char)i;
 /* Seed both verified code words before the first resolve. */
 put64(physical(0x80002f48),STOCK_VSCALE_ENABLE_WORD);
 put64(physical(0x80003100),STOCK_VSCALE_FACTOR_WORD);
 put64(physical(0xc000af68),UINT64_C(0x80038ad8));
 put64(physical(0xc000af70),UINT64_C(0x80038b10));
 /* First resolve populates the target plan, then rejects empty bytes. */
 assert(patch_resolve(&c)==-1);
 for(int i=0;i<PATCH_WORDS;i++)put64(c.address[i],c.stock[i]);
 put64(physical(0xc000b440),0xc000d4c8);
 put64(physical(0xc000d4c8),0xa0023f40);
 for(int i=0;i<7;i++)put64(physical(0xa0023f88+i*8),g_stock_288p_raster[i]);
 put64(physical(0xa0024000),UINT64_C(3)<<32|720);
 put64(physical(0xa0024008),UINT64_C(576)<<32|2880);
 put64(physical(0xa0024168),UINT64_C(2)<<32);
 assert(!patch_resolve(&c));assert(!stores);
 /* Independent address/alias/field checks catch profile-selection bugs. */
 assert(c.address[0]==physical(0x80039160));
 assert(c.address[10]==physical(0x80039178));
 assert(c.address[20]==physical(0x80039190));
 assert(c.address[30]==physical(0x800391a8));
 assert(c.address[33]==physical(0x80038c08));
 assert(c.stock[34]==UINT64_C(0x00000b6f00000c6b));
 assert(c.stock[37]==UINT64_C(0x0000024a052d04af));
 assert(c.stock[38]==UINT64_C(0x04af03b3024a0244));
 assert((c.candidate[29]&0xffffffffu)==0); /* Preserve PAL profile 3 routing. */
 assert(c.candidate[14]==c.stock[14]); /* Preserve NTSC alias placement. */
 /* Vertical scaler: two verified code words, off by default. */
 assert(c.address[42]==physical(0x80002f48));
 assert(c.stock[42]==STOCK_VSCALE_ENABLE_WORD);
 assert(c.candidate[42]==STOCK_VSCALE_ENABLE_WORD); /* Off: no code change. */
 assert(c.family[42]==2);
 assert(c.address[43]==physical(0x80003100));
 assert(c.stock[43]==STOCK_VSCALE_FACTOR_WORD);
 assert(c.candidate[43]==STOCK_VSCALE_FACTOR_WORD); /* Off: no code change. */
 assert(c.family[43]==2);
 assert(c.address[PAL_SPECIAL_META_INDEX]==physical(0x80038b10));
 assert(c.address[PAL_SPECIAL_RASTER_INDEX]==physical(0x80038ad8));
 assert(c.stock[PAL_SPECIAL_META_INDEX+2]==UINT64_C(0x0000023e00000001));
 assert(c.candidate[PAL_SPECIAL_META_INDEX+2]==UINT64_C(0x0000024000000001));
 assert(c.stock[PAL_SPECIAL_RASTER_INDEX+2]==UINT64_C(0x0000023d00000270));
 assert(c.candidate[PAL_SPECIAL_RASTER_INDEX+2]==UINT64_C(0x0000023f0000026f));
 /* Diagnostics capture the resolved metadata, not pointer globals. */
 for(int p=0;p<METADATA_PROBE_PROFILES;p++)for(int w=0;w<3;w++)
  assert(c.metadata_probe[p][w]==c.stock[p*10+w]);
}
static void is_stock(void)
{for(int i=0;i<PATCH_WORDS;i++)assert(get(NULL,c.address[i])==c.stock[i]);}
static int avail(void *u,unsigned id){(void)u;if(id==1||id==2)return hd_avail;assert(id==4||id==5);return unavailable?unavailable:1;}
static int video(void *u,unsigned id)
{(void)u;assert(video_calls<16);calls[video_calls++]=id;return video_calls==fail_video_call?-1:0;}
static int reasserts,fail_reassert;static uint64_t reassert_flags,reassert_seen;
/* An HDMI 480p head (VID 5) and an AV MULTI head (VID 10), both active. */
static void two_heads(int hdmi,const uint64_t *analog_raster,int pal)
{
 patch_cached_video v;
 for(int h=0;h<2;h++){
  for(int i=0;i<7;i++)put64(physical(0xa0023f88+(unsigned)h*56+(unsigned)i*8),h!=hdmi?analog_raster[i]:i==2?(UINT64_C(479)<<32)|524:i==6?UINT64_C(0x10000)<<32:0);
  put64(physical(0xa0023ff8+(unsigned)h*40+8),((uint64_t)(h==hdmi?5:10)<<32)|720);
  put64(physical(0xa0023ff8+(unsigned)h*40+16),((uint64_t)(h!=hdmi&&pal?576:480)<<32)|3072);
 }
 put64(c.video_address[26],(UINT64_C(2)<<32)|2);
 assert(!patch_read_cached_video(&c,&v)&&v.head[0].state==2&&v.head[1].state==2);
}
/* Emulates the AV mode-setter re-validating the head flag when reached. */
static int reassert_mock(void *u,unsigned id){(void)u;assert(id==4||id==5);reasserts++;reassert_seen=get(NULL,c.video_address[26]);if(reassert_flags)put64(c.video_address[26],reassert_flags);return fail_reassert?-1:0;}
static switch_flow flow(void)
{switch_flow f={0};f.patch=&c;f.available=avail;f.configure=video;return f;}
int main(void)
{
 /* Horizontal-clock experiment: bounded, and only raster words 0/1 change. */
 setup();assert(!patch_set_hclock(&c,UINT64_C(0x00000b3f00000e16),UINT64_C(0x00000b9100000c8f)));
 assert(!patch_resolve(&c));
 assert(c.candidate[3]==UINT64_C(0x00000b3f00000e16)&&c.candidate[4]==UINT64_C(0x00000b9100000c8f));
 assert(c.candidate[5]==UINT64_C(0x000001df00000209)); /* untouched */

 /* A kept SNES-width preset is a known state: the next normal test rewrites
  * every preset site to stock and metadata word 1 to the normal candidate. */
 {
  static const uint32_t sites[8]={0x80002dc0u,0x224928u,0x224b80u,0x224b98u,0x2250f8u,0x225170u,0x225220u,0x225238u};
  static const uint64_t stock[8]={UINT64_C(0x3b89ffff69490001),UINT64_C(0x801d00047c0006ac),UINT64_C(0x801d00047c0006ac),
   UINT64_C(0x817d00047c0006ac),UINT64_C(0x7c0006ace9029020),UINT64_C(0x800900147c0006ac),UINT64_C(0x4bfffe4c7c0006ac),UINT64_C(0x800b00047c0006ac)};
  static const uint64_t snes[8]={UINT64_C(0x3b800b3f69490001),UINT64_C(0x801d000430000120),UINT64_C(0x801d000430000120),
   UINT64_C(0x817d0004316b0120),UINT64_C(0x314a0120e9029020),UINT64_C(0x8009001430000120),UINT64_C(0x4bfffe4c314a0120),UINT64_C(0x800b000430000120)};
  uint64_t addr[8];
  setup();
  for(int i=0;i<8;i++){addr[i]=i?sites[i]:physical(sites[0]);put64(addr[i],stock[i]);}
  assert(!patch_resolve(&c)&&c.presets_ready&&c.words==PATCH_WORDS+8);
  uint64_t meta=c.address[1];
  for(int i=0;i<8;i++)put64(addr[i],snes[i]);
  put64(meta,UINT64_C(0x0000000500000e11));
  memset(&c,0,sizeof(c));c.read=get;c.write=set;
  assert(!patch_resolve(&c)&&patch_state(&c,0)==STATE_MIXED);
  assert(!patch_apply(&c,0));
  for(int i=0;i<8;i++)assert(get(NULL,addr[i])==stock[i]);
  assert(get(NULL,meta)==UINT64_C(0x0000000400000b40));
  /* Unknown bytes at an implicit site only disable presets. */
  setup();for(int i=0;i<8;i++)put64(i?sites[i]:physical(sites[0]),stock[i]);put64(0x225238,1);
  assert(!patch_resolve(&c)&&!c.presets_ready&&c.words==PATCH_WORDS+7);
  assert(patch_set_snes_width(&c,0)==0);assert(patch_resolve(&c)==-1);
  /* Arcade 384: same sites, 480-byte (120 px) scanout offset, 6 ticks/pixel.
   * Any kept preset can be replaced by the other one or by the normal
   * candidate, for both families, without a reboot. */
  static const uint64_t arcade[8]={UINT64_C(0x3b800b3f69490001),UINT64_C(0x801d0004300001e0),UINT64_C(0x801d0004300001e0),
   UINT64_C(0x817d0004316b01e0),UINT64_C(0x314a01e0e9029020),UINT64_C(0x80090014300001e0),UINT64_C(0x4bfffe4c314a01e0),UINT64_C(0x800b0004300001e0)};
  const uint64_t *const want[3]={stock,snes,arcade};
  const uint64_t word1[3]={UINT64_C(0x0000000400000b40),UINT64_C(0x0000000500000e11),UINT64_C(0x00000006000010e1)};
  for(int from=0;from<6;from++)for(int to=0;to<6;to++){
   setup();for(int i=0;i<8;i++)put64(addr[i],stock[i]);
   for(int step=0;step<2;step++){
    int id=step?to:from,preset=id%3,pal=id/3;
    memset(&c,0,sizeof(c));c.read=get;c.write=set;
    if(preset==1)assert(!patch_set_snes_width(&c,pal));
    if(preset==2)assert(!patch_set_arcade_width(&c,pal));
    assert(!patch_resolve(&c)&&c.presets_ready&&c.words==PATCH_WORDS+8);
    assert(!patch_snapshot(&c));
    if(step){ /* Undo returns to exactly the kept preset. */
     assert(!patch_apply(&c,pal)&&!patch_undo(&c));
     for(int i=0;i<8;i++)assert(get(NULL,addr[i])==want[from%3][i]);
    }
    assert(!patch_apply(&c,pal)&&patch_state(&c,pal)==STATE_PATCHED);
    for(int i=0;i<8;i++)assert(get(NULL,addr[i])==want[preset][i]);
    for(int p=0;p<4;p++)assert(get(NULL,c.address[p*10+1])==(p/2==pal?word1[preset]:word1[0]));
    assert(get(NULL,c.address[PAL_SPECIAL_META_INDEX+1])==(pal?word1[preset]:word1[0]));
   }
   assert(!patch_restore(&c));for(int i=0;i<8;i++)assert(get(NULL,addr[i])==stock[i]);
  }
  /* Geometry behind the constants: window filled, crop centred, scaler on. */
  assert(480*6==0xb3f+1&&(720-480)/2*4==0x1e0&&(word1[2]&0xffffffffu)/6>=720&&(word1[2]&0xffffffffu)!=720*6);
 }
 /* Aux whitelist and full raster override. */
 setup();assert(patch_set_aux(&c,0x80039000u,1)==-1);
 assert(!patch_set_aux(&c,0x800394d8u,UINT64_C(0x0009010101010104)));
 assert(patch_set_aux(&c,0x800394d8u,UINT64_C(0x0009010101010104))==-1); /* duplicate */
 {const uint64_t r[7]={UINT64_C(0x00000e0f000010d5),UINT64_C(0x00000e7500000fb3),UINT64_C(0x000001df00000209),
   UINT64_C(0x000001e9000001e8),UINT64_C(0x000001ee06a9060a),UINT64_C(0x060a04cc00f500f2),UINT64_C(0x0001000011000000)};
  assert(!patch_set_raster(&c,r));
  uint64_t bad[7];memcpy(bad,r,sizeof(bad));bad[2]=UINT64_C(0x000001df0000020c);assert(patch_set_raster(&c,bad)==-1);}
 setup();assert(!patch_set_meta1(&c,UINT64_C(0x0000000500000b40)));assert(!patch_resolve(&c));
 assert(c.candidate[1]==UINT64_C(0x0000000500000b40)&&c.candidate[0]==UINT64_C(0x426fc29f00000001)&&c.candidate[2]==UINT64_C(0x000001e000000000));
 setup();assert(patch_set_meta1(&c,UINT64_C(0x0000000900000b40))==-1);
 /* PAL: profiles 3/4 and the PAL special record get word 1; NTSC untouched. */
 setup();c.meta1_pal=1;assert(!patch_set_meta1(&c,UINT64_C(0x0000000500000e11)));assert(!patch_resolve(&c));
 assert(c.candidate[21]==UINT64_C(0x0000000500000e11)&&c.candidate[31]==UINT64_C(0x0000000500000e11));
 assert(c.candidate[PAL_SPECIAL_META_INDEX+1]==UINT64_C(0x0000000500000e11)&&c.candidate[1]==UINT64_C(0x0000000400000b40));
 setup();c.aux_family=1;put64(0x224928,UINT64_C(0x801d00047c0006ac));
 assert(!patch_set_aux(&c,0x00224928u,UINT64_C(0x801d000430000120)));assert(!patch_resolve(&c));
 assert(c.words==PATCH_WORDS+1&&c.family[PATCH_WORDS]==1&&c.address[PATCH_WORDS]==0x224928);
 setup();assert(patch_set_meta1(&c,UINT64_C(0x0000000500001100))==-1);
 setup();assert(patch_set_hclock(&c,UINT64_C(0x00000b3f00001000),UINT64_C(0x00000b9100000c8f))==-1); /* total too large */
 setup();assert(patch_set_hclock(&c,UINT64_C(0x00000b3f00000e16),UINT64_C(0x00000b9100000e20))==-1);  /* sync past total */
 setup();assert(patch_set_hclock(&c,UINT64_C(0x00000a0000000e16),UINT64_C(0x00000b9100000c8f))==-1); /* active changed */

 /* Match the independently captured successful NTSC register recipe. */
 setup();
 assert((c.candidate[0]&0xffffffffu)==1); /* Source field fetching stays on. */
 assert(c.candidate[5]==UINT64_C(0x000001df00000209)); /* 480 / 522 */
 assert(c.candidate[6]==UINT64_C(0x000001e9000001e8)); /* marker / sync */
 assert((c.candidate[7]>>32)==494);
 assert((c.candidate[8]&0xffffffffu)==UINT64_C(0x00f500f2)); /* field window */
 setup();assert(patch_state(&c,0)==STATE_STOCK&&patch_state(&c,1)==STATE_STOCK);
 patch_cached_video snapshot;
 assert(c.video_ready&&!patch_read_cached_video(&c,&snapshot)&&!stores);
 assert(snapshot.head[0].state==2&&snapshot.head[1].state==0);
 assert(snapshot.head[0].vid==3&&snapshot.head[0].width==720&&snapshot.head[0].height==576&&snapshot.head[0].pitch==2880);
 assert(snapshot.head[0].active_lines==576&&snapshot.head[0].total_lines==625&&snapshot.head[0].scan_control==0x30000);
 assert(!patch_candidate_in_cache(&c,&snapshot,1));
 assert(!patch_snapshot(&c));assert(!patch_apply(&c,1));
 assert(patch_state(&c,1)==STATE_PATCHED&&patch_state(&c,0)==STATE_STOCK);
 /* Table writes alone must NOT be classified as AV activation. */
 assert(!patch_read_cached_video(&c,&snapshot)&&!patch_candidate_in_cache(&c,&snapshot,1));
 for(int i=0;i<7;i++)put64(c.video_address[2+i],c.candidate[33+i]);
 assert(!patch_read_cached_video(&c,&snapshot)&&patch_candidate_in_cache(&c,&snapshot,1));
 assert(patch_candidate_on_head(&c,&snapshot,1,0)&&!patch_candidate_on_head(&c,&snapshot,1,1));
 assert(!patch_candidate_in_cache(&c,&snapshot,0));
 assert(!patch_apply(&c,0));assert(patch_state(&c,1)==STATE_STOCK&&patch_state(&c,0)==STATE_PATCHED);
 assert(!patch_undo(&c));is_stock();
 /* Vertical scaler experiment: the flag changes exactly two verified code
  * words (candidate Y-scale enable and source-line step),
  * keeps the neighbouring instructions intact, and refuses a live word
  * that is not the verified instruction. */
 setup();c.scaler_mode=1;assert(!patch_resolve(&c));
 assert(c.candidate[42]==PATCH_VSCALE_ENABLE_WORD);
 assert(c.candidate[43]==PATCH_VSCALE_FACTOR_WORD);
 assert((c.candidate[42]>>32)==(c.stock[42]>>32)); /* lis r5,0x11b kept */
 assert((c.candidate[42]&0xffffffffu)==UINT64_C(0x60031010)); /* Enable Y scale; preserve filtering. */
 assert((c.candidate[43]>>32)==(c.stock[43]>>32)); /* ld r25,-0x38(r1) kept */
 assert((c.candidate[43]&0xffffffffu)==UINT64_C(0x3c002000)); /* Candidate source-line step 2.0. */
 assert(((c.candidate[43]&0xffffu)<<16)==VSCALE_FACTOR_STEP); /* Candidate 2.0 encoding. */
 assert(patch_state(&c,0)==STATE_STOCK&&patch_state(&c,1)==STATE_STOCK);
 assert(!patch_apply(&c,0));
 assert(get(NULL,c.address[42])==PATCH_VSCALE_ENABLE_WORD);
 assert(get(NULL,c.address[43])==PATCH_VSCALE_FACTOR_WORD);
 assert(patch_state(&c,0)==STATE_PATCHED);
 assert(!patch_restore(&c));
 assert(get(NULL,c.address[42])==STOCK_VSCALE_ENABLE_WORD);
 assert(get(NULL,c.address[43])==STOCK_VSCALE_FACTOR_WORD);
 /* A dropped store at either code word must roll back the entire plan. */
 setup();c.scaler_mode=1;assert(!patch_resolve(&c));
 assert(!patch_apply(&c,0));int scaler_stores=stores;
 assert(scaler_stores>=2);
 for(int i=1;i<=scaler_stores;i++){
  setup();c.scaler_mode=1;assert(!patch_resolve(&c));drop_store=i;
  assert(patch_apply(&c,0)==-1);is_stock();
 }
 /* Old experimental code cannot silently masquerade as this candidate. */
 setup();put64(c.address[42],STOCK_VSCALE_ENABLE_WORD&~UINT64_C(0x1000));
 c.scaler_mode=1;assert(patch_resolve(&c)==-1&&!stores);
 setup();put64(c.address[43],UINT64_C(0x1234567812345678));c.scaler_mode=1;
 assert(patch_resolve(&c)==-1&&!stores);
 setup();put64(c.address[42],UINT64_C(0x1234567812345678));c.scaler_mode=1;
 assert(patch_resolve(&c)==-1&&!stores);
 setup();put64(c.address[42],UINT64_C(0x1234567812345678));
 assert(!patch_resolve(&c)&&c.candidate[42]==UINT64_C(0x1234567812345678));
 setup();put64(c.video_address[0],0xc000cee8);assert(patch_read_cached_video(&c,&snapshot)==-1&&!stores);
 setup();put64(c.video_address[1],0xa0023f48);assert(patch_read_cached_video(&c,&snapshot)==-1&&!stores);
 setup();put64(c.video_address[1],UINT64_C(0x100000000));assert(!patch_resolve(&c)&&!c.video_ready&&!stores);
 setup();put64(c.video_address[1],0xc000cee8);assert(!patch_resolve(&c)&&!c.video_ready&&!stores);
 setup();cache_unstable=1;assert(patch_read_cached_video(&c,&snapshot)==-1&&!stores);
 setup();put64(c.video_address[26],UINT64_C(3)<<32);assert(patch_read_cached_video(&c,&snapshot)==-1&&!stores);
 setup();put64(c.video_address[4],UINT64_C(0x000002700000023f));assert(patch_read_cached_video(&c,&snapshot)==-1&&!stores);
 setup();c.video_ready=0;assert(patch_read_cached_video(&c,&snapshot)==-1&&!stores);
 setup();assert(!patch_read_cached_video(&c,&snapshot));
 for(int i=0;i<7;i++)snapshot.head[1].raster[i]=c.candidate[33+i];
 assert(!patch_candidate_in_cache(&c,&snapshot,1)); /* Inactive head cannot prove activation. */
 snapshot.head[1].state=1;assert(!patch_candidate_in_cache(&c,&snapshot,1)); /* Only state 2 is configured. */
 setup();assert(patch_apply(&c,7)==-1&&!stores);
 /* A mismatch in the LAST encoder target must prevent every earlier store. */
 setup();put64(c.address[41],1);assert(patch_apply(&c,1)==-1&&!stores);
 setup();put64(c.address[39],1);assert(patch_restore(&c)==-1&&!stores);
 setup();put64(c.address[53],1);assert(patch_apply(&c,1)==-1&&!stores);
 setup();put64(physical(0xc000af68),UINT64_C(0x80038c08));assert(patch_resolve(&c)==-1&&!stores);
 setup();put64(physical(0xc000af70),UINT64_C(0x800391a8));assert(patch_resolve(&c)==-1&&!stores);
 setup();put64(c.address[0],c.candidate[0]);assert(patch_state(&c,0)==STATE_MIXED);
 assert(!patch_restore(&c));is_stock();
 setup();assert(!patch_apply(&c,1));int changed=stores;
 assert(changed>0&&changed<PATCH_WORDS);
 for(int i=1;i<=changed;i++){
  setup();drop_store=i;assert(patch_apply(&c,1)==-1);is_stock();
 }
 setup();put32(0x120000,3);assert(patch_resolve(&c)==-1&&!stores);
 setup();put64(0x121000,0x3602b8);assert(patch_resolve(&c)==-1&&!stores);
 setup();put32(0x122054,0x122000);assert(patch_resolve(&c)==-1&&!stores);
 setup();put64(0x122000,UINT64_MAX-4095);assert(patch_resolve(&c)==-1&&!stores);
 setup();put32(0x122008,0x80037000);assert(patch_resolve(&c)==-1&&!stores);
 setup();ram[0x122018]=63;assert(patch_resolve(&c)==-1&&!stores);
 setup();put32(0x122028,0x80039000);assert(patch_resolve(&c)==-1&&!stores);
 setup();put64(0x36cdb0+10*16+8,UINT64_MAX-7);assert(patch_resolve(&c)==-1&&!stores);
 setup();switch_flow f=flow();assert(switch_begin(&f,1,5,0)==-1&&!stores&&!video_calls);
 setup();f=flow();unavailable=0;assert(switch_begin(&f,1,2,1)==-1&&!stores&&!video_calls);
 setup();f=flow();unavailable=-1;assert(switch_begin(&f,1,5,1)==-1&&!stores&&!video_calls);
 setup();f=flow();assert(!switch_begin(&f,1,5,1));
 assert(f.pending&&video_calls==2&&calls[0]==4&&calls[1]==5&&patch_state(&c,1)==STATE_PATCHED);
 assert(switch_begin(&f,0,5,1)==-1);assert(!switch_revert(&f));
 assert(!f.pending&&video_calls==4&&calls[2]==4&&calls[3]==5);is_stock();
 setup();f=flow();assert(!switch_begin(&f,0,5,1));switch_keep(&f);
 assert(!f.pending&&patch_state(&c,0)==STATE_PATCHED);assert(!switch_stock(&f,4,1));is_stock();
 /* dev8: a region-locked console cannot configure the other SD family (the
  * configure of the alternate fails). The fallback forces a real mode change by
  * bouncing through an available HD mode (720p) so the return to the SD target
  * re-runs the mode-setter and loads the patched table. */
 setup();f=flow();
 fail_video_call=1; /* configure(alternate) refused: single-SD path */
 assert(!switch_begin(&f,1,5,1));
 assert(f.pending&&patch_state(&c,1)==STATE_PATCHED);
 assert(video_calls==3&&calls[0]==4&&calls[1]==2&&calls[2]==5); /* alternate, HD bounce 720p, target */
 assert(!switch_revert(&f));is_stock();
 /* dev10: no reassert, alternate refused, no HD mode: nothing can reach the
  * mode-setter, so the flow leaves the flag alone and reports success; the
  * caller's activation check (begin_picture) then reverts. */
 setup();f=flow();hd_avail=0;
 put64(c.video_address[26],UINT64_C(0x0000000000000002));
 fail_video_call=1; /* configure(alternate) refused */
 assert(!switch_begin(&f,MODE_240P_NTSC,4,1));
 assert(f.pending&&patch_state(&c,0)==STATE_PATCHED);
 assert(video_calls==1&&calls[0]==5); /* only the refused flip */
 assert(get(NULL,c.video_address[26])==UINT64_C(0x0000000000000002));
 assert(!switch_revert(&f));is_stock();
 /* dev9: forced single-SD path (debug flag) never calls configure(alternate).
  * With a reassert callback the head flag is cleared and the target reasserted
  * (aspect toggle); the candidate is not live in this mock, so it then bounces
  * through 720p. */
 setup();f=flow();f.reassert=reassert_mock;f.force_single_sd=1;reasserts=0;fail_reassert=0;reassert_flags=0;
 for(int i=0;i<7;i++)put64(c.video_address[9+i],get(NULL,c.video_address[2+i]));
 for(int i=0;i<5;i++)put64(c.video_address[21+i],get(NULL,c.video_address[16+i]));
 put64(c.video_address[26],UINT64_C(0x0000000000000002));
 assert(!switch_begin(&f,MODE_240P_NTSC,4,1));
 assert(f.pending&&patch_state(&c,0)==STATE_PATCHED&&reasserts==1);
 assert(get(NULL,c.video_address[26])==0); /* head 1 (programmed) flag cleared */
 assert(video_calls==2&&calls[0]==2&&calls[1]==4); /* no configure(5); HD bounce then target */
 assert(!switch_revert(&f));is_stock();
 assert(reasserts==2); /* revert reasserts the original too */
 /* Reassert live (candidate in cache): no HD bounce. */
 setup();f=flow();f.reassert=reassert_mock;f.force_single_sd=1;reasserts=0;fail_reassert=0;reassert_flags=0;
 assert(!patch_snapshot(&c));assert(!patch_apply(&c,1));
 for(int i=0;i<7;i++)put64(c.video_address[2+i],c.candidate[33+i]); /* head0 shows PAL candidate */
 assert(!patch_undo(&c));
 reassert_flags=UINT64_C(0x0000000200000000); /* mode-setter ran: head0 valid again */
 assert(!switch_begin(&f,1,5,1));
 assert(f.pending&&reasserts==1&&video_calls==0); /* activated by reassert alone */
 /* dev10 all consoles: a dual-SD console also uses the format reassert first;
  * when it goes live there is no flip at all. When it does not, the old flip
  * via the other SD family is the fallback. */
 setup();f=flow();f.reassert=reassert_mock;reasserts=0;fail_reassert=0;
 reassert_flags=UINT64_C(0x0000000200000000);
 assert(!patch_snapshot(&c));assert(!patch_apply(&c,1));
 for(int i=0;i<7;i++)put64(c.video_address[2+i],c.candidate[33+i]);
 assert(!patch_undo(&c));
 assert(!switch_begin(&f,1,5,1));
 assert(f.pending&&reasserts==1&&video_calls==0);
 setup();f=flow();f.reassert=reassert_mock;reasserts=0;fail_reassert=0;reassert_flags=0;
 assert(!switch_begin(&f,1,5,1));
 assert(f.pending&&reasserts==1&&video_calls==2&&calls[0]==4&&calls[1]==5); /* fallback flip */
 assert(!switch_revert(&f));is_stock();
 /* HDMI stays marked active on head 0 while AV MULTI is live on head 1, for
  * 480i and 576i, stock or already 240p/288p (owner log, 2026-12-31). */
 for(int family=0;family<2;family++)for(int low=0;low<2;low++){
  setup();f=flow();f.reassert=reassert_mock;reasserts=0;fail_reassert=0;
  const uint64_t *live=(low?c.candidate:c.stock)+(family?33:13);
  two_heads(0,live,family);
  assert(patch_active_head(&c)==-1&&patch_analog_head(&c)==1);
  reassert_flags=(UINT64_C(2)<<32)|2;
  (void)switch_begin(&f,family,family?5:4,1);
  assert(reasserts==1&&reassert_seen==UINT64_C(2)<<32); /* only AV MULTI cleared */
  assert(patch_head_reprogrammed(&c));
  assert(!patch_invalidate_head(&c,1)&&!patch_head_reprogrammed(&c)); /* HDMI does not count */
 }
 /* The reverse assignment is still recognized by its SD timing. */
 setup();two_heads(1,c.stock+13,0);assert(patch_analog_head(&c)==0);
 /* A failed return to the target mode stays fatal and reverts to stock. */
 setup();f=flow();fail_video_call=2;assert(switch_begin(&f,1,5,1)==-1&&!f.pending);is_stock();
 setup();f=flow();assert(!switch_begin(&f,1,5,1));fail_video_call=4;
 assert(switch_revert(&f)==-1&&f.pending);is_stock();
 /* Both patched families can be enabled with an explicit PAL preference. */
 setup();f=flow();assert(!switch_begin_target(&f,MODE_ALL_SD,5,4,1));
 assert(calls[0]==4&&calls[1]==5&&f.pending);
 assert(patch_state(&c,0)==STATE_PATCHED&&patch_state(&c,1)==STATE_PATCHED);
 assert(!switch_revert(&f));is_stock();
 setup();f=flow();assert(switch_begin_target(&f,MODE_240P_NTSC,5,4,1)==-1&&!stores&&!video_calls);
 setup();f=flow();assert(switch_stock_begin(&f,99,4,1)==-1&&!stores&&!video_calls);
 /* Selecting either stock family must recover the exact pre-switch patched
  * state on cancel or either failed video request, including the old mode. */
 for(unsigned target=4;target<=5;target++)for(int failure=0;failure<=2;failure++){
  setup();f=flow();assert(!patch_apply(&c,MODE_ALL_SD));
  fail_video_call=failure;
  int rc=switch_stock_begin(&f,target,4,1);
  if(failure)assert(rc==-1&&!f.pending);
  else {assert(!rc&&f.pending&&calls[1]==target);is_stock();assert(!switch_revert(&f));}
  assert(patch_state(&c,0)==STATE_PATCHED&&patch_state(&c,1)==STATE_PATCHED);
  assert(calls[video_calls-1]==4);
 }
 puts("PASS: live page resolution, both SD aliases, full preflight, every failed PAL store rollback, checked video transitions and recovery");
 return 0;
}
