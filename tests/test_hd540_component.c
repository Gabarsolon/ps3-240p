/* Component (AV MULTI, head 1) edition: the real service, backend, patches and
 * wrapper payload run against a small synthetic display. HDMI stays unplugged,
 * so head 0 keeps an unrelated 720x480 surface, as seen live on 2026-11-26. */
#ifndef CRT_HD540_COMPONENT
#error "compile with -DCRT_HD540_COMPONENT"
#endif
#include "hd540_fixture.h"
#include "../plugin/hd540_service.h"
#include "../plugin/vsh_hd540.h"
#include "../plugin/vsh_video.h"
enum {COMPONENT_FLAGS=0x11102,CONTEXT_RASTER=0xa0023f88,CONTEXT_REQUEST=0xa0023ff8,
      MODE_1080I=0x123,MODE_720P=5,HEAD0_PITCH=2880,SOURCE_PITCH=8192};
static vsh_video_state native;
static uint64_t now;
static unsigned submits;
static int switch_connector;
uint64_t mock_hd_read(uint64_t a){return get(NULL,a);}
void mock_hd_write(uint64_t a,uint64_t v){set(NULL,a,v);}
int mock_hd_flag(const char *path){(void)path;return 0;}
uint64_t mock_hd_time(void){return now;}
int vsh_video_query(vsh_video_state *s){*s=native;return 0;}
int vsh_video_hd720(uint32_t *flags,uint32_t *mode){*flags=COMPONENT_FLAGS;*mode=MODE_720P;return 0;}

static void head_cache(unsigned head,const uint64_t *raster,unsigned vid,unsigned width,unsigned height,unsigned pitch)
{
 for(unsigned i=0;i<7;i++)put64(physical(CONTEXT_RASTER+head*56+i*8),raster[i]);
 put64(physical(CONTEXT_REQUEST+head*40+8),((uint64_t)vid<<32)|width);
 put64(physical(CONTEXT_REQUEST+head*40+16),((uint64_t)height<<32)|pitch);
}
/* Display register value for one head; offsets are relative to the head. */
static uint32_t display_register(unsigned space,unsigned offset)
{
 unsigned head=offset>=0x2000;offset&=0x1fff;
 int candidate=get(NULL,hd.address[13])!=hd.original[13];
 int doubled=get(NULL,physical(0x800036c8))!=UINT64_C(0x6000000060000000);
 if(space==9)return offset==0x820?(head?native.pitch*(doubled?2u:1u):HEAD0_PITCH):1079;
 if(!head)return 0xdead0000u|offset;
 switch(offset){
  case 0x848:return candidate?0x11003011:0x11003111;
  case 0x880:return candidate?0x21101110:0x21101100;
  case 0x818:return candidate?539:1079;
  case 0x89c:return candidate?0x1fff0000:0x10000000;
  default:return 0;
 }
}
/* Execute only the telemetry pairs of the staged payload: each display load
 * into r12 is followed by its store into the trace block. */
static void run_wrapper(void)
{
 if(get(NULL,physical(0xc0003350))!=UINT64_C(0x8003f800))return;
 uint32_t code[HD540_CACHE_QWORDS*2],trace[12]={0};
 for(unsigned i=0;i<HD540_CACHE_QWORDS;i++){
  uint64_t word=get(NULL,physical(0x8003f800+i*8));
  code[i*2]=(uint32_t)(word>>32);code[i*2+1]=(uint32_t)word;
 }
 unsigned loads=0;
 for(unsigned i=0;i+1<HD540_CACHE_QWORDS*2;i++)if((code[i]>>16)==0x818a||(code[i]>>16)==0x8189){
  assert((code[i+1]>>16)==0x918b);unsigned slot=(code[i+1]&0xffff)/4;assert(slot<12);
  trace[slot]=display_register((code[i]>>16)&31,code[i]&0xffff);loads++;
 }
 assert(loads==7);
 trace[0]=(uint32_t)(get(NULL,physical(0xc000de00))>>32)+1;
 for(unsigned i=0;i<6;i++)put64(physical(0xc000de00+i*8),((uint64_t)trace[i*2]<<32)|trace[i*2+1]);
}
int vsh_video_hd_submit(const vsh_video_state *surface,uint32_t flags,uint32_t mode)
{
 assert(surface->format==7&&flags==COMPONENT_FLAGS&&(mode==MODE_1080I||mode==MODE_720P));submits++;
 int progressive=mode==MODE_720P;
 native.raw[8]=native.raw[9]=progressive?2:1;native.mode=mode;native.flags=flags;
 if(switch_connector)native.flags=0x11105;
 if(progressive){
  uint64_t raster[7]={0,0,(UINT64_C(719)<<32)|749,0,0,0,0};
  head_cache(1,raster,9,1280,720,SOURCE_PITCH);
 }else{
  uint64_t raster[7];for(unsigned i=0;i<7;i++)raster[i]=get(NULL,hd.address[13+i]);
  head_cache(1,raster,7,1920,1080,SOURCE_PITCH);
 }
 run_wrapper();return 0;
}
static void reset(void)
{
 hd_setup();
 uint64_t sd[7]={0,0,(UINT64_C(479)<<32)|524,0,0,0,0};
 head_cache(0,sd,5,720,480,HEAD0_PITCH);head_cache(1,hd.original+13,7,1920,1080,SOURCE_PITCH);
 put64(physical(0xa0024168),(UINT64_C(2)<<32)|2);
 memset(&native,0,sizeof(native));native.raw[8]=native.raw[9]=1;native.flags=COMPONENT_FLAGS;
 native.mode=MODE_1080I;native.format=7;native.pitch=SOURCE_PITCH;
 now=1;submits=0;switch_connector=0;
}
static hd540_service service;
static unsigned sequence;
static uint64_t active_us;
/* One request to a final state at 50 ms per tick. */
static unsigned request(unsigned action)
{
 hd540_request q={HD540_MAGIC,++sequence,action,HD540_EXPERIMENTAL_VALUE};hd540_reply reply;active_us=0;
 for(unsigned i=0;i<1200;i++){
  hd540_service_tick(&service,vsh_hd540_ops(),now,i?NULL:&q,&reply);
  if(!hd540_service_busy(&service)&&service.state!=HD540_WAIT_APP_EXIT)break;
  if(service.state==HD540_ACTIVE)active_us+=50000;
  now+=50000;
 }
 return service.state;
}
static void stock_everywhere(void)
{
 hd_stock();assert(native.mode==MODE_1080I&&native.flags==COMPONENT_FLAGS);
 assert(get(NULL,physical(0xc0003350))==UINT64_C(0x8000d8ec));
 for(unsigned i=0;i<HD540_CACHE_QWORDS;i++)assert(!get(NULL,physical(0x8003f800+i*8)));
 assert(get(NULL,physical(0x800399c0))==UINT64_C(0x123456789a05bcde)); /* HDMI AVI builder untouched. */
}
int main(void)
{
 reset();assert(request(HD540_TEST)==HD540_REFUSED&&!stores&&!submits); /* Roundtrip first. */
 assert(request(HD540_ROUNDTRIP)==HD540_DONE);
 assert(!service.had_error&&service.roundtrip_ok&&!stores&&submits==2);stock_everywhere();
 assert(request(HD540_TEST)==HD540_DONE);
 assert(!service.had_error&&active_us>=14900000&&active_us<=15100000);stock_everywhere();
 /* A connector change during the test is never accepted as success. */
 switch_connector=1;assert(request(HD540_TEST)==HD540_RECOVERY_FAILED&&service.had_error);hd_stock();
 /* HDMI head sharing the 1080i records, or an HDMI connector, is refused. */
 reset();memset(&service,0,sizeof(service));head_cache(0,hd.original+13,7,1920,1080,SOURCE_PITCH);
 assert(request(HD540_ROUNDTRIP)==HD540_REFUSED&&!stores&&!submits);
 reset();memset(&service,0,sizeof(service));native.flags=0x11105;
 assert(request(HD540_ROUNDTRIP)==HD540_REFUSED&&!stores&&!submits);
 puts("PASS: component 540p service/backend/wrapper roundtrip, 15 s hold, head 1 telemetry, stock restoration, connector and shared-head refusal");
 return 0;
}
