/* SPDX-License-Identifier: MIT. CFW-only, reversible WXGA active-width experiment. */
#ifndef XGA_PATCH_H
#define XGA_PATCH_H
#include "../../app/source/lv1_patch.h"
#define XGA_WORDS 20u
/* Geometry 6 only (1024x768 at ~69.4 Hz, docs/VGA_70HZ.md): the per-profile
 * clock-index word, then the unchanged 74.25 MHz record in both PLL banks. */
#define XGA_CLOCK_WORDS 5u
#define XGA_CAPACITY (XGA_WORDS+XGA_CLOCK_WORDS)
typedef struct {
 patch_context *transport;
 uint64_t address[XGA_CAPACITY],original[XGA_CAPACITY],candidate[XGA_CAPACITY];
 unsigned geometry,words;
 int ready,dirty;
 char error[160];
} xga_patch;
int xga_patch_resolve(xga_patch *,patch_context *,unsigned);
int xga_patch_apply(xga_patch *);
int xga_patch_restore(xga_patch *);
int xga_patch_cache(xga_patch *,int);
#endif
