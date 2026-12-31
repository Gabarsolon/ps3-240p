/* SPDX-License-Identifier: MIT. Data-only HDMI 240p/288p candidates. */
#ifndef HDMI_LOW_TABLES_H
#define HDMI_LOW_TABLES_H
#include <stdint.h>
#define LL_CAND_WORDS 8 /* 7 raster qwords + metadata multiplier/width qword */
/* Target VAs: pal=0 profile 5 (480p -> 240p), pal=1 profile 6 (576p -> 288p). */
const uint32_t *ll_cand_targets(int pal);
/* FP_VCRTC (0x680808) sets the CRTC/output vertical phase. NTSC default 258
 * and PAL default 310 were measured live on the capture card (2026-11-24/25:
 * 240p row k == 480p row 2k; 288p row k == 576p row 2k). With the corrected
 * horizontal FP words (2026-11-25) the top line is clean; one line still
 * alternates every frame (half-line parity, UNKNOWN cause). NTSC 259 puts
 * it on the last line (row 239). PAL 310 is not re-measured with the fix.
 * vcrtc_shift adjusts it, bounded to VCRTC <= total-1. 0 ok, -1 refuses
 * (identity differs or shift out of range). */
/* Audited stock 4.93 words (standard CEA 480p/576p timing numbers) for the
 * same targets, so a running state can be recognised without a snapshot. */
void ll_cand_stock(int pal,uint64_t out[LL_CAND_WORDS]);
/* vtotal_extra (0 or 1) adds one line to the frame (263/313 total). */
int ll_cand_build(int pal,const uint64_t stock[LL_CAND_WORDS],uint64_t out[LL_CAND_WORDS],int vcrtc_shift);
int ll_cand_build_ex(int pal,const uint64_t stock[LL_CAND_WORDS],uint64_t out[LL_CAND_WORDS],int vcrtc_shift,int vtotal_extra);
#endif
