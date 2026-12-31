#include "lv1_patch.h"
#include "timing_payloads.h"
#include "sysmgr.h"
#include <stdio.h>
#include <string.h>

/* 4.93 layout evidence: docs/LV1_SYSMGR_SS_LOADADDR.md. Physical pages can
 * move every boot. Never assume the text/data segments are contiguous. */
#define VIDEO_CONTEXT_POINTER 0xc000b440u
#define VIDEO_CONTEXT_HOLDER 0xc000d4c8u
typedef sysmgr_page mapping;
static int bounded(uint64_t a,size_t n)
{return a>=0x1000 && n<=LV1_HEAP_LIMIT && a<=LV1_HEAP_LIMIT-n;}
static int fail(patch_context *c,const char *why)
{snprintf(c->error,sizeof(c->error),"%s",why);if(c->log)c->log("PATCH ERROR: %s",why);return -1;}
static uint64_t read64(patch_context *c,uint64_t a)
{return bounded(a,8)&&!(a&7)?c->read(c->user,a):0;}
static int translate(const mapping *m,int count,uint32_t va,uint64_t *pa)
{return sysmgr_translate(m,(unsigned)count,va,pa);}
/* NTSC profile 2 has a different horizontal placement. PAL profile 3 also
 * has different sync edges/output control. Preserve each profile's fields. */
static const uint64_t ntsc2[7]={
 UINT64_C(0x00000b3f00000d67),UINT64_C(0x00000b8b00000c83),
 UINT64_C(0x000001df0000020c),UINT64_C(0x000001e9000001e8),
 UINT64_C(0x000001ee055304d7),UINT64_C(0x04d703df01f401e2),
 UINT64_C(0x0003000011000000)};
static const uint64_t pal3[7]={
 UINT64_C(0x00000b3f00000d7f),UINT64_C(0x00000b6f00000c6d),
 UINT64_C(0x0000023f00000270),UINT64_C(0x0000024500000244),
 UINT64_C(0x00000249052e04af),UINT64_C(0x04af03b1024e023f),
 UINT64_C(0x0003000000000000)};

static int service_pages(patch_context *c,mapping pages[512],int *out_count)
{
 sysmgr_report report;unsigned count=0;
 int rc=sysmgr_discover(c->read,c->user,pages,&count,&report);
 if(c->log&&(rc||!c->ready||c->sysmgr_pid!=report.pid))
  c->log("sysmgr scan: occupied=%u domains=%u matches=%u slot10=%llx headerPID=%u selectedPID=%u pages=%u",
   report.occupied,report.domains,report.matches,(unsigned long long)report.slot10_pointer,
   report.slot10_pid,report.pid,count);
 if(rc)return fail(c,report.error);
 c->sysmgr_pid=report.pid;*out_count=(int)count;return 0;
}
int patch_map_targets(patch_context *c,const uint32_t *va,uint64_t *pa,unsigned n)
{
 mapping pages[512];int count=0;
 if(!c||!va||!pa||!n||n>512)return -1;
 if(service_pages(c,pages,&count))return -1;
 for(unsigned i=0;i<n;i++){
  if(translate(pages,count,va[i],&pa[i]))return fail(c,"Service RAM page unavailable/ambiguous");
  for(unsigned j=0;j<i;j++)if(pa[j]==pa[i])return fail(c,"Aliased service RAM targets");
 }
 return 0;
}
static int patch_words(const patch_context *c){return c->words>PATCH_WORDS?c->words:PATCH_WORDS;}
static int known(const patch_context *c,int i,uint64_t v)
{return v==c->stock[i]||v==c->candidate[i]||(c->has_alt[i]&&(v==c->alt[0][i]||v==c->alt[1][i]));}
int patch_set_hclock(patch_context *c,uint64_t w0,uint64_t w1)
{
 /* Only the horizontal words may change; stay near the proven 15 kHz line:
  * total 3392..3648 quarter-pixels (848..912 px), active width unchanged,
  * hsync start/end strictly between active end and the line total. */
 uint32_t active=(uint32_t)(w0>>32)&0xffffu,total=(uint32_t)w0&0xffffu;
 uint32_t start=(uint32_t)(w1>>32)&0xffffu,end=(uint32_t)w1&0xffffu;
 if((w0>>48)||(w1>>48)||active!=0x0b3fu||total<0x0d40u||total>0x0e40u||
    start<=active||end<=start||end>=total)return -1;
 c->hclock_override=1;c->hclock_w0=w0;c->hclock_w1=w1;return 0;
}
int patch_set_meta1(patch_context *c,uint64_t w)
{
 uint32_t mult=(uint32_t)(w>>32),ticks=(uint32_t)w;
 if(mult<3||mult>6||ticks<0x800u||ticks>0x10e1u)return -1; /* 0x10e1 = 720*6+1, see g_arcade_preset */
 c->meta1_override=1;c->meta1_word=w;return 0;
}
/* Stock bytes of the only aux targets accepted (private 4.93 sysmgr_ss,
 * SHA-256 07c0bd2a...): clock record 9 in both PLL tables (0x800393e8 and
 * 0x80039460, 12-byte records: float MHz, bypass flag, N1 M1 N2 M2 P) and the
 * per-profile clock index bytes at 0x800394d8. */
static const struct {uint32_t va;uint64_t stock;int phys;} g_aux_whitelist[PATCH_AUX_MAX]={
 {0x80039450u,UINT64_C(0x0302000042ab0000),0},
 {0x80039458u,UINT64_C(0x0008021306030000),0},
 {0x800394c8u,UINT64_C(0x0902000042ab0000),0},
 {0x800394d0u,UINT64_C(0x001803130c030000),0},
 {0x800394d8u,UINT64_C(0x0001010101010104),0},
 /* Placement routine 0x80002ca4: "subi r28,r9,1" (window end) + next insn. */
 {0x80002dc0u,UINT64_C(0x3b89ffff69490001),0},
 /* LV1 core (private 4.93 lv1.elf, real address = vaddr): the seven eieio
  * slots just before each display-start (0x600800/0x602800) store in the flip
  * routines 0x2248a8 and 0x224f80. An experiment may replace one with addic
  * on the stored register to offset the scanout start. */
 {0x00224928u,UINT64_C(0x801d00047c0006ac),1},
 {0x00224b80u,UINT64_C(0x801d00047c0006ac),1},
 {0x00224b98u,UINT64_C(0x817d00047c0006ac),1},
 {0x002250f8u,UINT64_C(0x7c0006ace9029020),1},
 {0x00225170u,UINT64_C(0x800900147c0006ac),1},
 {0x00225220u,UINT64_C(0x4bfffe4c7c0006ac),1},
 {0x00225238u,UINT64_C(0x800b00047c0006ac),1}};
/* SNES width preset values (owner-confirmed on CRT, experiment F). The
 * metadata word applies to the family's profiles; the code words are shared. */
#define SNES_META1 UINT64_C(0x0000000500000e11)
static const struct {uint32_t va;uint64_t value;} g_snes_preset[]={
 {0x80002dc0u,UINT64_C(0x3b800b3f69490001)},
 {0x00224928u,UINT64_C(0x801d000430000120)},
 {0x00224b80u,UINT64_C(0x801d000430000120)},
 {0x00224b98u,UINT64_C(0x817d0004316b0120)},
 {0x002250f8u,UINT64_C(0x314a0120e9029020)},
 {0x00225170u,UINT64_C(0x8009001430000120)},
 {0x00225220u,UINT64_C(0x4bfffe4c314a0120)},
 {0x00225238u,UINT64_C(0x800b000430000120)}};
#define SNES_PRESET_WORDS ((int)(sizeof(g_snes_preset)/sizeof(g_snes_preset[0])))
/* Arcade 384 width, EXPERIMENTAL (not yet run on a console). Same sites and
 * order as the SNES preset. 6 ticks/pixel: 480 of the 720 framebuffer pixels
 * fill the 2880-tick window, so the scanout starts 120 px (480 = 0x1e0 bytes)
 * right. 4321 active ticks: one more than 720*6, because the placement
 * routine leaves the scaler off when the two are equal. */
#define ARCADE_META1 UINT64_C(0x00000006000010e1)
static const uint64_t g_arcade_preset[SNES_PRESET_WORDS]={
 UINT64_C(0x3b800b3f69490001),
 UINT64_C(0x801d0004300001e0),
 UINT64_C(0x801d0004300001e0),
 UINT64_C(0x817d0004316b01e0),
 UINT64_C(0x314a01e0e9029020),
 UINT64_C(0x80090014300001e0),
 UINT64_C(0x4bfffe4c314a01e0),
 UINT64_C(0x800b0004300001e0)};
static const uint64_t g_preset_meta1[PATCH_PRESETS]={SNES_META1,ARCADE_META1};
static uint64_t preset_word(int preset,int i){return preset?g_arcade_preset[i]:g_snes_preset[i].value;}
static int preset_values(uint32_t va,uint64_t v[PATCH_PRESETS])
{
 for(int i=0;i<SNES_PRESET_WORDS;i++)if(g_snes_preset[i].va==va){
  for(int p=0;p<PATCH_PRESETS;p++)v[p]=preset_word(p,i);
  return 1;
 }
 return 0;
}
int patch_set_aux(patch_context *c,uint32_t va,uint64_t value);
static int set_width(patch_context *c,int preset,int pal)
{
 c->meta1_pal=c->aux_family=pal?1:0;
 if(patch_set_meta1(c,g_preset_meta1[preset]))return -1;
 for(int i=0;i<SNES_PRESET_WORDS;i++)if(patch_set_aux(c,g_snes_preset[i].va,preset_word(preset,i))){
  c->meta1_override=0;c->aux_count=0;return -1;
 }
 return 0;
}
int patch_set_snes_width(patch_context *c,int pal){return set_width(c,0,pal);}
int patch_set_arcade_width(patch_context *c,int pal){return set_width(c,1,pal);}
int patch_set_aux(patch_context *c,uint32_t va,uint64_t value)
{
 if(c->aux_count>=PATCH_AUX_MAX)return -1;
 for(int i=0;i<c->aux_count;i++)if(c->aux_va[i]==va)return -1;
 for(int i=0;i<PATCH_AUX_MAX;i++)if(g_aux_whitelist[i].va==va){
  c->aux_va[c->aux_count]=va;c->aux_value[c->aux_count]=value;c->aux_count++;return 0;
 }
 return -1;
}
int patch_set_raster(patch_context *c,const uint64_t w[7])
{
 uint32_t active=(uint32_t)(w[0]>>32),total=(uint32_t)w[0];
 uint32_t start=(uint32_t)(w[1]>>32),end=(uint32_t)w[1];
 if(w[2]!=g_patch_240p_raster[2]||w[3]!=g_patch_240p_raster[3]||
    (w[4]>>32)!=(g_patch_240p_raster[4]>>32)||w[6]!=g_patch_240p_raster[6]||
    (uint32_t)w[5]!=(uint32_t)g_patch_240p_raster[5])return -1;
 if(active<0x800u||total>0x2000u||start<=active||end<=start||end>=total)return -1;
 c->raster_override=1;
 for(int i=0;i<7;i++)c->raster_words[i]=w[i];
 return 0;
}
int patch_resolve(patch_context *c)
{
 mapping pages[512];int count=0,index=0;
 c->ready=c->have_saved=c->video_ready=0;c->video_context=0;c->error[0]=0;
 if(!c->write)return fail(c,"Missing LV1 transport");
 if(service_pages(c,pages,&count))return -1;
 for(int profile=1;profile<=4;profile++){
  int pal=profile>=3;
  const uint64_t *meta=pal?g_stock_288p_metadata:g_stock_240p_metadata;
  const uint64_t *raster=profile==1?g_stock_240p_raster:profile==2?ntsc2:profile==3?pal3:g_stock_288p_raster;
  const uint64_t *candidate_meta=pal?g_patch_288p_metadata:g_patch_240p_metadata;
  const uint64_t *candidate_raster=pal?g_patch_288p_raster:g_patch_240p_raster;
  uint64_t experiment_raster[7];
  if(!pal&&c->raster_override){
   memcpy(experiment_raster,c->raster_words,sizeof(experiment_raster));
   candidate_raster=experiment_raster;
  }else if(!pal&&c->hclock_override){
   memcpy(experiment_raster,g_patch_240p_raster,sizeof(experiment_raster));
   experiment_raster[0]=c->hclock_w0;experiment_raster[1]=c->hclock_w1;
   candidate_raster=experiment_raster;
  }
  for(int j=0;j<10;j++,index++){
   uint32_t va=j<3?0x80039148u+profile*24u+j*8u:0x80038b28u+profile*56u+(j-3)*8u;
   if(translate(pages,count,va,&c->address[index]))return fail(c,"Timing page unavailable/ambiguous");
   c->stock[index]=j<3?meta[j]:raster[j-3];
   uint64_t value=j<3?candidate_meta[j]:raster[j-3];
   if(j==1&&c->meta1_override&&pal==c->meta1_pal)value=c->meta1_word;
   if(j>=3&&j<=9){
    int w=j-3;uint64_t repl=candidate_raster[w];
    if(!pal&&c->raster_override)value=repl;
    else if(w==1&&(profile==2||profile==3))value=raster[1];
    else if(w==4)value=(value&UINT64_C(0xffffffff))|(repl&UINT64_C(0xffffffff00000000));
    else if(w==5)value=(value&UINT64_C(0xffffffff00000000))|(repl&UINT64_C(0xffffffff));
    else if(w==6)value=(value&UINT64_C(0xffffffff))|(repl&UINT64_C(0xffffffff00000000));
    else value=repl;
   }
   c->candidate[index]=value;c->family[index]=(unsigned)pal;
  }
 }
 for(int family=0;family<2;family++,index++){
  if(translate(pages,count,family?0xc0000050u:0xc0000010u,&c->address[index]))
   return fail(c,"Encoder page unavailable/ambiguous");
  c->stock[index]=family?g_stock_288p_encoder[0]:g_stock_240p_encoder[0];
  c->candidate[index]=family?g_patch_288p_encoder[0]:g_patch_240p_encoder[0];
  c->family[index]=(unsigned)family;
 }
 /* Flag-gated scaler experiment. Verified instruction locations do not
  * prove register semantics or execution; see timing_payloads.h and
  * docs/GEOMETRY_STATUS_2026-11-13.md. Unknown live code is refused. */
 struct {uint32_t va;uint64_t stock;uint64_t patch;const char *name;} code[2]={
  {VSCALE_ENABLE_VA,STOCK_VSCALE_ENABLE_WORD,PATCH_VSCALE_ENABLE_WORD,"vertical scaler enable"},
  {VSCALE_FACTOR_VA,STOCK_VSCALE_FACTOR_WORD,PATCH_VSCALE_FACTOR_WORD,"vertical scale factor"}};
 for(int k=0;k<2;k++){
  if(translate(pages,count,code[k].va,&c->address[index]))
   return fail(c,"Vertical scaler code page unavailable/ambiguous");
  uint64_t live=read64(c,c->address[index]);
  if(live==code[k].stock){
   c->stock[index]=live;
   c->candidate[index]=c->scaler_mode?code[k].patch:live;
  }else if(live==code[k].patch){
   c->stock[index]=code[k].stock;c->candidate[index]=code[k].patch;
  }else{
   if(c->scaler_mode)return fail(c,"Vertical scaler instruction not recognised");
   c->stock[index]=live;c->candidate[index]=live;
  }
  c->family[index]=2;
  index++;
  if(c->log)c->log("%s word %016llx -> %016llx",code[k].name,
   (unsigned long long)live,(unsigned long long)c->candidate[index-1]);
 }
 /* Analog head 1 / PAL profile 4 uses a distinct 574-line special record,
  * not the ordinary profile table. Verify both pointer identities before
  * including its ten data words in the same transaction/rollback. */
 uint64_t ptr_raster,ptr_meta;
 if(translate(pages,count,0xc000af68u,&ptr_raster)||
    translate(pages,count,0xc000af70u,&ptr_meta)||
    read64(c,ptr_raster)!=UINT64_C(0x80038ad8)||
    read64(c,ptr_meta)!=UINT64_C(0x80038b10))
  return fail(c,"PAL special timing pointer identity mismatch");
 for(int j=0;j<10;j++,index++){
  uint32_t va=j<3?0x80038b10u+j*8u:0x80038ad8u+(j-3)*8u;
  if(translate(pages,count,va,&c->address[index]))return fail(c,"PAL special timing page unavailable");
  c->stock[index]=j<3?g_stock_pal_special_metadata[j]:g_stock_pal_special_raster[j-3];
  c->candidate[index]=j<3?g_patch_288p_metadata[j]:g_patch_288p_raster[j-3];
  if(j==1&&c->meta1_override&&c->meta1_pal)c->candidate[index]=c->meta1_word;
  c->family[index]=MODE_288P_PAL;
 }
 /* A kept SNES-width preset leaves metadata word 1 at the preset value:
  * accept it as a known state so another test can rewrite it. */
 for(int k=0;k<PATCH_PRESETS;k++){
  for(int p=0;p<4;p++){c->alt[k][p*10+1]=g_preset_meta1[k];c->has_alt[p*10+1]=1;}
  c->alt[k][PAL_SPECIAL_META_INDEX+1]=g_preset_meta1[k];c->has_alt[PAL_SPECIAL_META_INDEX+1]=1;
 }
 /* Aux targets: requested ones, then every preset site not requested with
  * stock as the target, so a test always restores a kept preset. A requested
  * site with unknown bytes refuses; an implicit one is dropped (presets
  * become unavailable, normal 240p/288p is unaffected). */
 uint32_t vas[PATCH_AUX_MAX];uint64_t want[PATCH_AUX_MAX];int requested[PATCH_AUX_MAX],n=0;
 for(int a=0;a<c->aux_count;a++){vas[n]=c->aux_va[a];want[n]=c->aux_value[a];requested[n++]=1;}
 for(int i=0;i<SNES_PRESET_WORDS&&n<PATCH_AUX_MAX;i++){
  int seen=0;for(int a=0;a<c->aux_count;a++)if(c->aux_va[a]==g_snes_preset[i].va)seen=1;
  if(seen)continue;
  vas[n]=g_snes_preset[i].va;want[n]=0;requested[n++]=0;
 }
 c->presets_ready=1;
 for(int a=0;a<n;a++){
  int phys=0,listed=0;uint64_t stock=0,alt[PATCH_PRESETS]={0};
  for(int k=0;k<PATCH_AUX_MAX;k++)if(g_aux_whitelist[k].va==vas[a]){stock=g_aux_whitelist[k].stock;phys=g_aux_whitelist[k].phys;listed=1;}
  if(!listed)return fail(c,"Experiment target not whitelisted");
  uint64_t address=vas[a];
  if(!phys&&translate(pages,count,vas[a],&address)){
   if(requested[a])return fail(c,"Clock table page unavailable");
   c->presets_ready=0;continue;
  }
  int has_alt=preset_values(vas[a],alt);
  uint64_t live=c->read(c->user,address);
  if(live!=stock&&!(has_alt&&(live==alt[0]||live==alt[1]))&&!(requested[a]&&live==want[a])){
   if(requested[a])return fail(c,"Experiment target bytes differ from verified 4.93 data; reboot first");
   if(c->log)c->log("Preset site %08x unknown bytes %016llx; 15 kHz presets unavailable",vas[a],(unsigned long long)live);
   c->presets_ready=0;continue;
  }
  c->address[index]=address;c->stock[index]=stock;
  c->candidate[index]=requested[a]?want[a]:stock;
  for(int k=0;k<PATCH_PRESETS;k++)c->alt[k][index]=alt[k];
  c->has_alt[index]=(unsigned char)has_alt;
  c->family[index]=requested[a]&&c->aux_family?1u:0u;
  index++;
 }
 c->words=index;
 for(int i=0;i<c->words;i++)for(int j=0;j<i;j++)if(c->address[i]==c->address[j])
  return fail(c,"Aliased timing targets");
 c->ready=1;
 if(patch_state(c,0)==STATE_UNKNOWN||patch_state(c,1)==STATE_UNKNOWN){
  c->ready=0;return fail(c,"Timing bytes differ from verified 4.93 data; reboot first");
 }
 /* Ordinary metadata profiles; PAL head 1 can instead use the special
  * record verified above. These globals hold pointers, not descriptors. */
 for(int p=0;p<METADATA_PROBE_PROFILES;p++)for(int w=0;w<3;w++)
  c->metadata_probe[p][w]=read64(c,c->address[p*10+w]);
 /* Read-only AV-service cache, independently mapped at each word. These
  * offsets are verified in the same 4.93 sysmgr image as the timing data.
  * No mapped MMIO is read, and no physical base is assumed contiguous. */
 if(!translate(pages,count,VIDEO_CONTEXT_POINTER,&c->video_address[0])&&
    read64(c,c->video_address[0])==VIDEO_CONTEXT_HOLDER&&
    !translate(pages,count,VIDEO_CONTEXT_HOLDER,&c->video_address[1])){
  uint64_t context=read64(c,c->video_address[1]);
  if(context<=UINT32_MAX-0x230u && context>=0x1000 && !(context&7)){
   c->video_context=(uint32_t)context;c->video_ready=1;
  }
 }
 if(c->video_ready){
  for(int head=0;head<2;head++){
   for(int i=0;i<7;i++)if(translate(pages,count,c->video_context+0x48u+head*56u+i*8u,
       &c->video_address[2+head*7+i]))c->video_ready=0;
   for(int i=0;i<5;i++)if(translate(pages,count,c->video_context+0xb8u+head*40u+i*8u,
       &c->video_address[16+head*5+i]))c->video_ready=0;
  }
  if(translate(pages,count,c->video_context+0x228u,&c->video_address[26]))c->video_ready=0;
 }
 if(c->log)c->log("Resolved %d targets across %d pages; meta1=%llx raster1=%llx meta4=%llx raster4=%llx encoder=%llx/%llx",
  index,count,(unsigned long long)c->address[0],(unsigned long long)c->address[3],
  (unsigned long long)c->address[30],(unsigned long long)c->address[33],
  (unsigned long long)c->address[40],(unsigned long long)c->address[41]);
 return 0;
}
int patch_read_cached_video(patch_context *c,patch_cached_video *out)
{
 uint64_t first[VIDEO_PROBE_WORDS],second[VIDEO_PROBE_WORDS];
 if(!out)return -1;
 memset(out,0,sizeof(*out));
 if(!c->ready||!c->video_ready){snprintf(out->error,sizeof(out->error),"AV cache pages unavailable");return -1;}
 for(int attempt=0;attempt<3;attempt++){
  for(int i=0;i<VIDEO_PROBE_WORDS;i++)first[i]=read64(c,c->video_address[i]);
  for(int i=0;i<VIDEO_PROBE_WORDS;i++)second[i]=read64(c,c->video_address[i]);
  if(memcmp(first,second,sizeof(first)))continue;
  if(first[0]!=VIDEO_CONTEXT_HOLDER||first[1]!=c->video_context){
   snprintf(out->error,sizeof(out->error),"4.93 AV context identity changed; inspect again");return -1;
  }
  for(int h=0;h<2;h++){
   patch_cached_head *head=&out->head[h];
   memcpy(head->raster,first+2+h*7,sizeof(head->raster));
   const uint64_t *request=first+16+h*5;
   head->state=(uint32_t)(h?first[26]:first[26]>>32);
   head->vid=(uint32_t)(request[1]>>32);
   head->width=(uint32_t)request[1]&0xffffu;
   head->height=(uint32_t)(request[2]>>32)&0xffffu;
   head->pitch=(uint32_t)request[2];
   head->active_lines=((uint32_t)(head->raster[2]>>32)&0xffffu)+1;
   head->total_lines=((uint32_t)head->raster[2]&0xffffu)+1;
   head->scan_control=(uint32_t)(head->raster[6]>>32);
   if(head->state>2 || (head->state==2 && (!head->vid||head->vid>0x2a||
       !head->width||!head->height||!head->pitch||head->active_lines>head->total_lines))){
    snprintf(out->error,sizeof(out->error),"AV cache fields inconsistent; snapshot refused");return -1;
   }
   if(c->log)c->log("AV CACHE head=%d state=%u VID=%x surface=%ux%u pitch=%u active=%u total=%u scan_control=%08x (software cache only)",
    h,head->state,head->vid,head->width,head->height,head->pitch,head->active_lines,head->total_lines,head->scan_control);
  }
  return 0;
 }
 snprintf(out->error,sizeof(out->error),"AV cache changed during read; snapshot refused");return -1;
}
int patch_candidate_in_cache(const patch_context *c,const patch_cached_video *video,int family)
{return patch_candidate_on_head(c,video,family,0)||patch_candidate_on_head(c,video,family,1);}
int patch_candidate_on_head(const patch_context *c,const patch_cached_video *video,int family,int head)
{
 if(!c||!video||!c->ready||video->error[0]||family<0||family>1||head<0||head>1)return 0;
 int first_profile=family?2:0;
 if(video->head[head].state==2){
  if(family==MODE_288P_PAL&&!memcmp(video->head[head].raster,c->candidate+PAL_SPECIAL_RASTER_INDEX,7*sizeof(uint64_t)))return 1;
  for(int p=first_profile;p<first_profile+2;p++)
   if(!memcmp(video->head[head].raster,c->candidate+p*10+3,7*sizeof(uint64_t)))return 1;
 }
 return 0;
}
int patch_state(patch_context *c,int family)
{
 int fam_stock=1,fam_patched=1,shared_patched=1;
 if(!c->ready||family<0||family>1)return STATE_UNKNOWN;
 for(int i=0;i<patch_words(c);i++){
  uint64_t v=read64(c,c->address[i]);
  if(!known(c,i,v))return STATE_UNKNOWN;
  if(c->family[i]==(unsigned)family){
   fam_stock&=v==c->stock[i];
   fam_patched&=v==c->candidate[i];
  }else if(c->family[i]==2){
   shared_patched&=v==c->candidate[i];
  }
 }
 return (fam_patched&&shared_patched)?STATE_PATCHED:fam_stock?STATE_STOCK:STATE_MIXED;
}
int patch_snapshot(patch_context *c)
{
 c->have_saved=0;
 if(patch_state(c,0)==STATE_UNKNOWN||patch_state(c,1)==STATE_UNKNOWN)
  return fail(c,"Unknown timing bytes; no writes performed");
 for(int i=0;i<patch_words(c);i++){
  uint64_t v=read64(c,c->address[i]);
  if(!known(c,i,v))return fail(c,"Timing changed during preflight");
  c->saved[i]=v;
 }
 c->have_saved=1;return 0;
}
static int transaction(patch_context *c,const uint64_t *target)
{
 uint64_t before[PATCH_CAPACITY];int touched[PATCH_CAPACITY],n=0;const int words=patch_words(c);
 if(!c->ready)return fail(c,"LV1 targets have not been verified");
 /* Full preflight precedes the first store. Never accept arbitrary bytes. */
 for(int i=0;i<words;i++){
  before[i]=read64(c,c->address[i]);
  if(!known(c,i,before[i]))return fail(c,"Unknown timing bytes; no writes performed");
 }
 for(int i=0;i<words;i++)if(before[i]!=target[i]){
  if(read64(c,c->address[i])!=before[i])goto rollback;
  touched[n++]=i;c->write(c->user,c->address[i],target[i]);
  if(read64(c,c->address[i])!=target[i])goto rollback;
 }
 /* Recheck the complete state, including unchanged words. */
 for(int i=0;i<words;i++)if(read64(c,c->address[i])!=target[i])goto rollback;
 if(c->log)c->log("Timing transaction verified: %d stores",n);
 return 0;
rollback:
 {
 int bad=0;
 while(n){int i=touched[--n];uint64_t live=read64(c,c->address[i]);
  if(live!=before[i]){
   if(live!=target[i]){bad=1;continue;}
   c->write(c->user,c->address[i],before[i]);
   if(read64(c,c->address[i])!=before[i])bad=1;
  }
 }
 return fail(c,bad?"Readback failed; rollback incomplete. Reboot console":"Timing changed/write failed; stores rolled back");
 }
}
int patch_apply(patch_context *c,int family)
{
 uint64_t target[PATCH_CAPACITY];
 if(family<0||family>2)return fail(c,"Invalid timing family");
 for(int i=0;i<patch_words(c);i++){
  if(family==2)target[i]=c->candidate[i];
  else target[i]=(c->family[i]==(unsigned)family||c->family[i]==2)?c->candidate[i]:c->stock[i];
 }
 /* Single-variable experiment: publish the patched active height in the
  * metadata record. The owner reported no geometry improvement from this
  * A/B. A metadata/raster mismatch alone does not establish the crop cause. */
 if(c->meta_height_mode){
  for(int p=0;p<4;p++){
   int height_index=p*10+2,raster_index=p*10+5;
   if(family!=2&&c->family[height_index]!=(unsigned)family)continue;
   uint32_t active=(uint32_t)((c->candidate[raster_index]>>32)&0xffffu)+1u;
   target[height_index]=(target[height_index]&UINT64_C(0xffffffff))|((uint64_t)active<<32);
  }
 }
 return transaction(c,target);
}
int patch_restore(patch_context *c){return transaction(c,c->stock);}
int patch_undo(patch_context *c)
{return c->have_saved?transaction(c,c->saved):fail(c,"No experiment snapshot");}
/* Return the single analog head currently programmed (AV cache state==2), or
 * -1 when zero or both heads are active. The SD family alone does not fix the
 * head: a PAL console drives 576i on head 1, but an NTSC console was observed
 * driving 480i on head 1 too (GitHub issue #1 log), so the fallback must
 * invalidate the head that is actually live, not a target-derived default. */
int patch_active_head(patch_context *c)
{
 patch_cached_video cv;
 if(!c||!c->ready||!c->video_ready)return -1;
 if(patch_read_cached_video(c,&cv))return -1;
 int h0=cv.head[0].state==2,h1=cv.head[1].state==2;
 if(h0&&!h1)return 0;
 if(h1&&!h0)return 1;
 return -1;
}
static int sd_raster(const patch_context *c,const patch_cached_head *h)
{
 if(h->state!=2)return 0;
 for(int p=0;p<4;p++)
  if(!memcmp(h->raster,c->stock+p*10+3,7*sizeof(uint64_t))||!memcmp(h->raster,c->candidate+p*10+3,7*sizeof(uint64_t)))return 1;
 return !memcmp(h->raster,c->stock+PAL_SPECIAL_RASTER_INDEX,7*sizeof(uint64_t))||
        !memcmp(h->raster,c->candidate+PAL_SPECIAL_RASTER_INDEX,7*sizeof(uint64_t));
}
/* HDMI can stay marked active on head 0 next to AV MULTI on head 1 (owner
 * console, 2026-12-31: 480p and 480i). Clearing the HDMI head then leaves the
 * TV in 480i although the software cache shows 240p. Take the head with an SD
 * timing; every analog log so far shows head 1, so that is the default. */
int patch_analog_head(patch_context *c)
{
 int h=patch_active_head(c);patch_cached_video cv;
 if(h>=0)return h;
 if(!c||!c->ready||!c->video_ready||patch_read_cached_video(c,&cv))return 1;
 return sd_raster(c,&cv.head[0])&&!sd_raster(c,&cv.head[1])?0:1;
}
int patch_head_reprogrammed(patch_context *c)
{
 if(!c||!c->ready||!c->video_ready)return 0;
 uint64_t v=read64(c,c->video_address[26]);
 return (uint32_t)(c->cleared_head?v:v>>32)!=0;
}
int patch_invalidate_head(patch_context *c,int head)
{
 if(!c||head<0||head>1)return -1;
 c->cleared_head=head;
 if(!c->ready||!c->video_ready)return fail(c,"AV context not resolved; cannot invalidate head cache");
 /* video_address[26] maps video_context+0x228: a 64-bit word whose high half
  * is head 0's cached profile-index flag and whose low half is head 1's. The
  * AV mode-setter treats a zero flag as "not programmed" and performs a full
  * RSX/encoder program. Zero only the selected head; preserve the other. */
 uint64_t addr=c->video_address[26];
 uint64_t cur=read64(c,addr);
 uint64_t next=cur&(head?UINT64_C(0xffffffff00000000):UINT64_C(0x00000000ffffffff));
 if(next==cur){
  if(c->log)c->log("AV head %d profile-index cache already clear (%016llx)",
   head,(unsigned long long)cur);
  return 0;
 }
 c->write(c->user,addr,next);
 if(read64(c,addr)!=next)return fail(c,"AV head cache invalidation readback failed");
 if(c->log)c->log("AV head %d profile-index cache invalidated (%016llx->%016llx)",
  head,(unsigned long long)cur,(unsigned long long)next);
 return 0;
}
