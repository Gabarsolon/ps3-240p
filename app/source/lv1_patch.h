/* Experimental RAM-only timing editor. No console I/O in this module. */
#ifndef LV1_PATCH_H
#define LV1_PATCH_H
#include <stdint.h>
#include <stddef.h>

enum PatchMode { MODE_240P_NTSC, MODE_288P_PAL, MODE_ALL_SD };
enum PatchState { STATE_UNKNOWN=-1, STATE_STOCK, STATE_PATCHED, STATE_MIXED };
#define PATCH_WORDS 54
/* Up to 13 whitelisted experiment targets appended after the 54 timing
 * words: sysmgr clock-record/index/placement words and LV1 flip-path words. */
#define PATCH_AUX_MAX 13
#define PATCH_CAPACITY (PATCH_WORDS+PATCH_AUX_MAX)
#define PATCH_PRESETS 2 /* SNES 256 width, arcade 384 width */
#define PAL_SPECIAL_META_INDEX 44
#define PAL_SPECIAL_RASTER_INDEX 47
#define VIDEO_PROBE_WORDS 27
#define METADATA_PROBE_PROFILES 4
typedef struct {
 uint32_t state,vid,width,height,pitch,active_lines,total_lines,scan_control;
 uint64_t raster[7];
} patch_cached_head;
typedef struct {patch_cached_head head[2];char error[128];} patch_cached_video;
typedef uint64_t (*patch_read_fn)(void *,uint64_t);
typedef void (*patch_write_fn)(void *,uint64_t,uint64_t);
typedef void (*patch_log_fn)(const char *,...);
typedef struct {
 patch_read_fn read; patch_write_fn write; void *user; patch_log_fn log;
 uint64_t address[PATCH_CAPACITY],stock[PATCH_CAPACITY],candidate[PATCH_CAPACITY];
 uint64_t saved[PATCH_CAPACITY];
 uint64_t video_address[VIDEO_PROBE_WORDS];
 uint32_t video_context;
 unsigned sysmgr_pid;
 unsigned family[PATCH_CAPACITY];
 /* A third accepted live value per word (a kept 15 kHz preset), so a later
  * test can rewrite it without a reboot. has_alt[i]==0: none.
  * One value per preset, so a kept preset can also be replaced by another. */
 uint64_t alt[PATCH_PRESETS][PATCH_CAPACITY];
 unsigned char has_alt[PATCH_CAPACITY];
 /* 1 when the preset patch sites were verified (presets usable). */
 int presets_ready;
 /* Words in the transaction: PATCH_WORDS plus accepted aux targets. */
 int words;
 int aux_count;
 uint32_t aux_va[PATCH_AUX_MAX];
 uint64_t aux_value[PATCH_AUX_MAX];
 /* Full NTSC 240p raster override (profile 1/2 candidate), no half-word
  * mixing with stock. Set only through patch_set_raster(). */
 int raster_override;
 uint64_t raster_words[7];
 int ready,have_saved,video_ready;
 int cleared_head; /* last head passed to patch_invalidate_head */
 /* 0 = metadata keeps the stock framebuffer height (current behaviour),
  * 1 = metadata publishes the patched active height (240). Single-variable
  * experiment for the stretched/cropped XMB; see timing_payloads.h. */
 int meta_height_mode;
 /* Horizontal-clock experiment (NTSC 240p only): replaces raster words 0
  * and 1 (active/total, hsync start/end; quarter-pixel units) of the
  * candidate. Set only through patch_set_hclock(), which bounds them. */
 int hclock_override;
 uint64_t hclock_w0,hclock_w1;
 /* Sample-multiplier experiment (NTSC 240p only): replaces metadata word 1
  * (high half = ticks per source pixel, low half = active ticks). */
 int meta1_override;
 uint64_t meta1_word;
 /* 0 = override NTSC profiles 1/2, 1 = PAL profiles 3/4 + PAL special. */
 int meta1_pal;
 /* Family the aux targets belong to (0 NTSC 240p, 1 PAL 288p). */
 int aux_family;
 /* 1 = request the experimental scaler code edits. This flag does not
  * establish that the edits executed or that hardware scaling is active. */
 int scaler_mode;
 /* Metadata records for profiles 1..4, captured after successful resolve.
  * These are table RAM, not live scaler registers or per-head descriptors. */
 uint64_t metadata_probe[METADATA_PROBE_PROFILES][3];
 char error[160];
} patch_context;
int patch_resolve(patch_context *);
/* Bounded horizontal-clock override. Returns 0 if accepted, -1 if refused. */
int patch_set_hclock(patch_context *,uint64_t word0,uint64_t word1);
/* Bounded metadata-word-1 override: multiplier 3..6, ticks 0x800..0x10e1. */
int patch_set_meta1(patch_context *,uint64_t word);
/* Whitelisted aux target (pixel-clock record / index word). 0 ok, -1 refused. */
int patch_set_aux(patch_context *,uint32_t va,uint64_t value);
/* Full raster override; vertical fields must equal the proven 240p raster. */
int patch_set_raster(patch_context *,const uint64_t words[7]);
/* SNES 256 width preset (5 ticks/pixel, window end 2879, scanout +288 B)
 * for NTSC 240p (pal=0) or PAL 288p (pal=1). 0 ok, -1 refused. */
int patch_set_snes_width(patch_context *,int pal);
/* Arcade 384 width preset (6 ticks/pixel, window end 2879, scanout +480 B).
 * EXPERIMENTAL, not yet run on a console; see docs/WIDTHS_15KHZ.md. */
int patch_set_arcade_width(patch_context *,int pal);
/* Resolve ordinary service RAM through the current protection-page list.
 * Read-only discovery; callers must validate their own complete record identity. */
int patch_map_targets(patch_context *,const uint32_t *,uint64_t *,unsigned);
int patch_state(patch_context *,int family);
int patch_snapshot(patch_context *);
int patch_apply(patch_context *,int family); /* Also restores the other family. */
int patch_restore(patch_context *);
int patch_undo(patch_context *); /* Restore exact pre-experiment snapshot. */
int patch_read_cached_video(patch_context *,patch_cached_video *);
/* Zero the AV manager's cached per-head profile-index "valid" flag
 * (video_context+0x228: head 0 high word, head 1 low word). The next mode
 * request for that head is then seen as a profile change and reprograms the
 * RSX CRTC from the patched table, even when the request repeats the current
 * mode. This lets a console that cannot configure the opposite SD family apply
 * the timing without a 480i<->576i flip. The head to clear is the one actually
 * programmed (patch_analog_head), not a target-derived default: region does not
 * fix the head/family mapping (GitHub issue #1: NTSC 480i on head 1). */
int patch_invalidate_head(patch_context *,int head);
/* Analog head currently programmed (AV cache state==2), or -1 if 0 or 2 heads. */
int patch_active_head(patch_context *);
/* The AV MULTI head, also when an HDMI head is marked active as well. */
int patch_analog_head(patch_context *);
/* 1 = the mode-setter programmed the last invalidated head again. */
int patch_head_reprogrammed(patch_context *);
/* AV-service software cache match only; not a physical waveform measurement. */
int patch_candidate_in_cache(const patch_context *,const patch_cached_video *,int family);
int patch_candidate_on_head(const patch_context *,const patch_cached_video *,int family,int head);
#endif
