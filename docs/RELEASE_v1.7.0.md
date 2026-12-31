# CRT Toolset v1.7.0: PS1 games switch between 240p and 480i by themselves

Everything in v1.6.1, plus automatic 240p/480i switching for PS1 games, 240p and
288p over HDMI, and pixel widths for SNES and Mega Drive emulators.

## PS1 games: automatic 240p / 288p

Many PS1 games play in 240p (288p on PAL) and show menus or videos in 480i
(576i). The PS3 output now follows the game: real 240p in 240p scenes, normal
480i in 480i scenes. When you quit, the mode you had before comes back.

- **On by default.** It starts when you open CRT Toolset and keeps running after
  you exit, until the PS3 restarts.
- **PS1 games > Start with the PS3** loads it at every start, so you do not need to
  open the app. This adds one line to `/dev_hdd0/boot_plugins.txt`, after a
  one-time backup.
- It works with or without the 240p background enforcer.
- The game, the disc image and the PS1 emulator are not modified.
- It needs AV MULTI at 480i or 576i. HDMI is not switched.

Each change takes about 0.3 seconds.

## Also new

- **240p works on the first try.** With HDMI also marked active, "Enable 240p"
  could leave the TV in 480i until you returned to the XMB. Fixed.
- **HDMI 240p / 288p.** The same "Enable 240p" and "Enable 288p" entries work when
  the PS3 uses HDMI at 480p or 576p. The display must accept a 15 kHz signal.
- **15 kHz resolutions menu.** A SNES width (256 pixels) for 240p and 288p, the
  standard width for Mega Drive (320 pixels), and an experimental arcade width
  (384 pixels). Each one restores after 15 seconds unless you press Cross.
- **Stock 480i / 576i** keeps the picture you confirmed when webMAN cannot save the
  boot default.
- The two "Test" entries are gone from the main menu. "Enable" has the same
  15-second preview.

## Install

1. Needs CFW 4.93 (tested on Evilnat with Cobra) and webMAN MOD.
2. Quit all games and apps. Install `CRT-Toolset-1.7.0.pkg` from the XMB.
3. Restart the PS3, then open CRT Toolset once.

If the PS3 does not start after you add any plugin, start Recovery Mode and choose
Restart System. On Evilnat this starts without plugins.

## What was tested

- PROVEN (owner's slim PS3, 4.93, AV MULTI, console logs): Gran Turismo 2, PAL and
  NTSC, in `ps1_emu`. Boot logo, menus, races, quitting during a race, and starting
  with the PS3.
- PROVEN (owner, capture card): HDMI 240p and 288p.
- PROVEN (owner, one CRT): SNES width at NTSC 240p.
- UNKNOWN: other PS1 games, `ps1_netemu` and `ps1_newemu`, other PS3 models,
  HDMI 240p on other displays, and the PAL SNES width.
- **Never tried on a console:** the arcade 384 width, and the Stock 480i change with
  webMAN stopped.

Reports are welcome. Please include the PS3 model, cable, TV, game, and these files:
`/dev_hdd0/tmp/ps3_240p.log` and `/dev_hdd0/tmp/crt_ps1_auto.log`.

## Credits

- SCART RGB DVD fix: `disc_rgb_fix` by **WeebLabs** (MIT), unmodified:
  https://github.com/WeebLabs/RGB-DVD-Patch-for-PS3
- webMAN MOD by aldostools, for the documented VSH function that reports what the
  console is running: https://github.com/aldostools/webMAN-MOD

## Build

`python -B tools/build_ps3_app.py --sd-timing-fix` -> `CRT-Toolset-1.7.0.pkg`,
APP_VER 01.90, in-app `1.7.0`.

Build the two helpers first: `python tools/build_plugin.py --pid-compatibility` and
`python tools/build_plugin.py --hdmi-custom`. The package contains the same two
helper files as v1.6.1. The HDMI helper source has changed since then, and those
changes are not in this package. PS3 signing is random, so rebuilt files never match
byte for byte; the unsigned app and PS1 switcher do.

SHA-256: `45672d7fbcca9a25bd23826b6e8e2584f956f333d051eb0e52350648b7ef0cdf`
