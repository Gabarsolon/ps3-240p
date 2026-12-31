# 15 kHz widths and 224p (issues #5 and #15)

Labels: PROVEN / INFERRED / CLAIMED / UNKNOWN as in `AGENTS.md`.

## Rules used

- **PROVEN (`app/source/timing_payloads.h`, `lv1_patch.c`):** the pixel clock
  stays at 54 MHz and a line has 2880 active ticks. The framebuffer is 720
  pixels wide. Metadata word 1 sets whole ticks per framebuffer pixel; this
  project accepts 3 to 6.
- **PROVEN (private 4.93 `sysmgr_ss`, placement routine `0x80002ca4`):** the
  horizontal scale factor is a general division by that tick count. The
  scaler stays off when the active-tick field equals 720 times the count.
- Visible framebuffer pixels = 2880 / ticks: 720 at 4, 576 at 5, 480 at 6.
  At 3 the 720 pixels fill only 2160 ticks, so the line is not filled.
- Columns are even only when the emulator draws at a whole horizontal scale
  that fits both the framebuffer and the visible part.

## Width table

"Original" is 54 MHz divided by the original dot clock. Percentages compare
picture width with the original (arithmetic, not measured on a CRT).

| Source | Original ticks/pixel | Setting | Result ticks/pixel | Width | New preset? |
|---|---:|---|---:|---:|---|
| 256 (SNES, Mega Drive H32) | 10.06 | SNES preset, 2x | 10 | -0.6% | No |
| 320 (Mega Drive, PS1) | 8.05 | standard, 2x | 8 | -0.6% | No |
| 320 (Neo Geo MVS) | 9.00 | standard, 2x | 8 | -11.1% | No; 9 is not reachable |
| 352 (TurboGrafx-16) | 7.54 | standard, 2x | 8 | +6.1% | No |
| 368 (PS1) | 7.04 | 6 ticks, 1x | 6 | -14.8% | Possible, too narrow |
| 384 (CPS1, CPS2) | 6.75 | 6 ticks, 1x | 6 | -11.1% | Added, experimental |
| 512 (SNES hi-res, PS1) | 5.03 | SNES preset, 1x | 5 | -0.6% | No |
| 640 (PS1) | 4.02 | standard, 1x | 4 | -0.6% | No |

- 368 and 384 cannot be drawn at 2x: 736 and 768 exceed the 720 framebuffer.
- Exact original widths for 384 (6.75) and 352 (7.54) are impossible with
  whole ticks.
- **INFERRED:** 7 ticks would suit both 384 (+3.7%) and PS1 368 (-0.6%), with
  411 visible pixels. The checked firmware arithmetic has no obvious limit at
  6; the limit is this project's own bound in `patch_set_meta1()`. It has not
  been raised to 7 and 7 is **UNKNOWN** on hardware.

Sources: dot clocks **CLAIMED** by
<https://pineight.com/mw/page/Dot_clock_rates.xhtml> ("PlayStation (384px)" at
4725/616 MHz, "Capcom CP System and CP System II (384px)" at 8 MHz, "Neo Geo MVS
(320px)" at 6 MHz). The 368-pixel PS1 mode uses the same 7-cycle divider
according to <https://psx-spx.consoledev.net/graphicsprocessingunitgpu/>.
CPS timing is also in MAME's
[`cps1.h`](https://github.com/mamedev/mame/blob/master/src/mame/capcom/cps1.h):
pixel clock 16 MHz / 2, 512 total and 384 visible pixels.

## Arcade 384 preset (experimental, not yet run on a console)

Menu: 15 kHz resolutions, "Test arcade 384 width NTSC 240p (EXPERIMENTAL)".

- 6 ticks per pixel, 4321 active ticks. The extra tick keeps the scaler on, so
  the project bound for that field went from 4320 to 4321.
- The scanout starts 120 pixels (480 bytes) right, so framebuffer columns 120
  to 599 are visible.
- It writes the same eight sites as the SNES preset, with the same checks,
  rollback and 15-second restore.
- Either kept preset is now a known state, so SNES, arcade and standard modes
  can replace each other without a reboot. Host test: `tests/test_patch.c`.

## 224p: not recommended

**PROVEN (MAME `cps1.h`):** CPS1/CPS2 boards use 262 total lines with 224
visible (16 to 240). `cps2.cpp` uses the same constants.

**PROVEN (`timing_payloads.h`):** the NTSC 240p candidate has 522 frame lines,
261 per field, one fewer than the boards.

**INFERRED:** a line total of 261 or 262 sets the 15.7 kHz / 60 Hz scan. The
active count only decides which of those lines are blank. A 224-line mode with
the same total and sync positions therefore puts the same picture on the same
scan lines as 224 lines centred in 240p, with 8 black lines above and below.
It would not make the picture larger or sharper. Shortening the total to
enlarge it would raise the refresh rate by about 6.5% (245 lines per field),
away from the original.

**INFERRED cause of "240p does not scale well":** the emulator stretches 224
lines to the full 480-line framebuffer, a factor of 2.14, so some lines are
drawn thicker. The fix is an emulator setting.

**PROVEN (RetroArch 1.10.0,
[`gfx/video_driver.c`](https://github.com/libretro/RetroArch/blob/v1.10.0/gfx/video_driver.c),
`video_viewport_get_scaled_integer`):** Integer Scale multiplies the core's
height by a whole number, but derives the width from the aspect ratio. It
fixes the lines and can still leave uneven columns. With aspect ratio Custom
the exact viewport size is used.

| Game | Mode | Custom viewport (integer scale off) |
|---|---|---|
| 384x224 arcade | Arcade 384 preset | 384x448, X 168, Y 16 |
| 320x224 | standard 240p | 640x448, X 40, Y 16 |
| 256x224 | SNES preset | 512x448, X 104, Y 16 |

## Console test

1. Start at stock 480i on AV Multi Out with no game running. Run the standard
   240p test first as a control.
2. Run the arcade test and let it expire. Check that the picture is stable,
   that the menu is cut equally on both sides, and that stock returns.
3. Run it again and keep it. Start RetroArch with a CPS1 or CPS2 game and the
   viewport above. Check vertical strokes in text and scrolling backgrounds:
   every column should have the same width.
4. Judge whether the narrower picture is acceptable, or can be corrected with
   the TV's horizontal size.
5. Without rebooting, test the SNES preset and then standard 240p. Each should
   work with no "unknown timing bytes" message.
6. Reboot and confirm normal output.
