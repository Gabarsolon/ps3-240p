# CRT Toolset v1.6.2-dev1: 15 kHz resolutions (SNES / Mega Drive)

Pre-release. Everything in v1.6.1 plus a new menu, **15 kHz resolutions
(SNES / Mega Drive)**, for AV MULTI output on a 15 kHz CRT. Experimental: the
new presets have only been tried on the owner's console.

## What it does

The analog encoder runs from a fixed 54 MHz clock. The presets change how long
each framebuffer pixel lasts, not the clock or the line rate.

| Menu entry | Ticks per pixel | For |
|---|---|---|
| SNES 256 width, NTSC 240p | 5 | 256-wide games drawn at 2x (512 px) |
| SNES 256 width, PAL 288p | 5 | the same, 50 Hz |
| Standard 240p / 288p | 4 | Mega Drive 320-wide games drawn at 2x (640 px) |

- With the SNES preset, a 2x SNES picture gets 10 ticks per SNES pixel, so every
  column has the same width. Mega Drive H32 (256-wide) games use it too.
- The SNES preset cuts 72 framebuffer pixels from each side. The XMB and the
  app menu lose their edges; a centred 512-wide picture fits.
- Each preset is tested for 15 seconds and restored unless you press Cross. A
  kept preset lasts until reboot.
- You can change between presets without a reboot. Selecting a standard or
  stock mode removes the SNES width.
- The menu sits after "Stock 576i".

## What to test

Use CFW 4.93 (Evilnat + Cobra) and AV MULTI. Install from the XMB with no game
or app running. In the emulator, use an exact 2x picture, centred, with no
bilinear filter. Calculated custom viewports, not yet confirmed by testers:

| System | Preset | Framebuffer | Viewport | X, Y |
|---|---|---|---|---|
| SNES, 224 lines | SNES 256 width, NTSC | 720x480 | 512x448 | 104, 16 |
| SNES, 224 lines | SNES 256 width, PAL | 720x576 | 512x448 | 104, 64 |
| Mega Drive 320x224 | Standard 240p | 720x480 | 640x448 | 40, 16 |
| Mega Drive 320x224 | Standard 288p | 720x576 | 640x448 | 40, 64 |

A PAL game that shows 239 or 240 lines needs a taller viewport (2x its lines)
and a smaller Y.

Please report on [issue #12](https://github.com/Gabarsolon/ps3-240p/issues/12):

1. Console model, CFW, cable, TV, and NTSC or PAL.
2. Emulator, core, game and viewport.
3. Whether text columns are even, with a close photo of some text.
4. Whether the picture is centred and complete.
5. Whether the TV kept sync when changing presets and when returning to stock.
6. `/dev_hdd0/tmp/ps3_240p.log`.

## Known limits

- PROVEN (owner, 2026-11-21, one CRT): the NTSC SNES width picture is right.
- UNKNOWN: SNES and Mega Drive emulator results from other people, other
  consoles and TVs, and measured pixel widths. No separate owner result is
  recorded here for the PAL SNES preset.
- PROVEN (source): the bundled HDMI helper does not recognise a kept SNES
  preset and refuses its 540p and 1024x768 modes without writing anything.
  Select a stock mode or reboot first.
- The framebuffer stays 720 wide. An emulator that stretches the picture still
  shows uneven columns.
- Other widths, such as 384 for arcade games, are not included.
- HDMI 240p/288p is not in this build.

## Build

`python -B tools/build_ps3_app.py --sd-timing-fix` at commit `59e3193` ->
`CRT-Toolset-1.6.2-dev1.pkg` (384512 bytes), APP_VER 01.83, in-app
`1.6.2-dev1`. Both helpers and the SCART RGB DVD plugin are byte-identical to
v1.6.1.

SHA-256: `3470e547cee2a4b1a629245137846a564e881ed7ee63be26b4aa0a08ec834fcb`

## If something looks wrong

Wait 15 seconds without pressing Cross, or reboot. The presets are only in RAM,
and the saved boot default is not changed.
