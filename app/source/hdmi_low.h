/* SPDX-License-Identifier: MIT. HDMI 240p/288p (15 kHz) for the CRT Toolset app. */
#ifndef HDMI_LOW_H
#define HDMI_LOW_H
#include "lv1_patch.h"
#include "hd540_cache.h"
#include "hdmi_low_tables.h"
#define HL_TRAMP_QWORDS 3
enum { HL_STOCK=0, HL_ACTIVE=1 };
typedef struct {
 patch_context *c;
 hd540_cache wrap;
 int pal,state,ready,wrap_ready;
 /* Both SD families are patched together: the pitch doubler cannot tell
  * 480p from 576p, so a stock SD table must never meet a doubled pitch. */
 uint64_t tab_pa[2][LL_CAND_WORDS],tab_stock[2][LL_CAND_WORDS],tab_cand[2][LL_CAND_WORDS];
 uint64_t br_pa,br_stock,br_cand;
 uint64_t tr_pa[HL_TRAMP_QWORDS],tr_words[HL_TRAMP_QWORDS];
 char error[160];
} hdmi_low;
/* Read-only: verifies the audited 4.93 words and classifies the live state
 * of both SD families (480p->240p and 576p->288p) as STOCK or ACTIVE.
 * `pal` only records which mode the caller will switch to. Anything else
 * (foreign/partial edits) is refused. */
int hdmi_low_resolve(hdmi_low *,patch_context *,int pal);
/* STOCK -> ACTIVE: trampoline, tables, pitch-writer branch; attaches the
 * native cache wrapper so the next mode change flushes the edited line.
 * Partial failure rolls back what it wrote. */
int hdmi_low_apply(hdmi_low *);
/* ACTIVE -> code/tables back to stock (trampoline kept until finish);
 * attaches the wrapper so the next mode change flushes the restored line. */
int hdmi_low_unapply(hdmi_low *);
/* After the mode change: detach the wrapper and clear its arena; when the
 * family is no longer active also clear the trampoline. 0 ok. */
int hdmi_low_finish(hdmi_low *);
#endif
