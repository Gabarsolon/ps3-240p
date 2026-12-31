# PS1 240p/480i switching (issue #7)

Goal: 240p while a PS1 game draws 240 lines, stock 480i while it selects
480i, without patching the emulator.

## Where the mode lives

**PROVEN (offline, private 4.93 emulator ELFs):** each emulator registers a
handler for writes to the PS1 GPU ports at `0x1f801810`. Port offset 4 is GP1;
command 08h (display mode) updates a GPUSTAT shadow at a fixed address:

| Emulator | GPU write handler | GPUSTAT shadow |
|---|---|---|
| `ps1_emu` | `0x5e168` | `0x11f0d14` |
| `ps1_netemu` | `0x10c48c` | `0xd70c20` |
| `ps1_newemu` | `0x24618` | `0x299138` |

**PROVEN (same handlers):** bit 19 is the 480-line bit and bit 22 the
interlace bit. `ps1_emu` and `ps1_newemu` set bit 22 only when both were
requested. The watcher requires both bits in every emulator.
**PROVEN (live and `ps1_emu` handler):** bit 23 is not a usable display-off flag.
`ps1_emu` keeps that state at context offset `0x50`, and the shadow bit stayed set
with a visible picture. The watcher ignores it.

## Live result (owner console, 4.93, slim, AV MULTI, 576i, 2026-12-31)

Gran Turismo 2 PAL in `ps1_emu`. **PROVEN (console logs in ignored
`local_only/ps1_switch/live/`):** menus are 576i and races 288p. A race load goes
288p for 1.7 s, 576i for 1.9 to 5 s, then 288p. Each change was detected in about
0.1 s and applied 0.3 to 0.4 s later. Closing the game during a race returned 576i
(tested with the earlier refresh method, not yet with the final one).
**CLAIMED (owner, on the CRT):** "works perfectly" with the final method.

**PROVEN (live):** a request with the VSH refresh flag `0x10000000` applies the
timing but blanks the picture (about 0.5 s). Changing the pixel format from 5 to
3 and back applies it without that blank. VSH `0x126e18` maps the application
formats XRGB and XBGR to 5 and 3.

**PROVEN (console log, CRT Toolset 1.6.2-dev5, same day):** Gran Turismo 2 Plus
NTSC-U Arcade in `ps1_emu`, started from 240p kept by the app with the background
enforcer armed. Four switches (480i, 240p, 480i, 240p), all by pixel format, each
about 0.33 to 0.35 s after detection. After quitting in a 240p scene the output
was still 240p, as before the game. **CLAIMED (owner):** the PS1 switch works.

**PROVEN (console log, v1.7.0, same day):** GT2 NTSC from stock 480i. The launch
signal changed to 3 about 1.5 s before the emulator process appeared. The boot logo
stayed 480i, races were 240p, and quitting in a 240p scene returned 480i with the
XMB's own mode change, without an extra request. **CLAIMED (owner):** all good.

**PROVEN (live, 1.6.2-dev7):** without clearing the head first, the XMB stayed in
240p after quitting although the software cache showed 480i. The tables and the
head are now changed together, before the display changes hands.

**UNKNOWN:** `ps1_netemu` and `ps1_newemu`, other games and consoles, and a PAL game
with NTSC enforced (and the reverse).

## Stage 1: read-only logger (`crt_ps1_switch`, tested)

`experiments/ps1_switch/`; host test `tests/test_ps1_switch.c`.

- Process list at most every 5 s; no emulator memory read for 15 s after the
  game process appears (fast process polling during launch coincided with two
  freezes on 2026-11-16).
- A 128-byte code hash must match before the shadow is read. Unknown builds
  are refused.
- Then one 4-byte read every 40 ms; three equal samples count as a mode.
- No LV1 access, video request, hook or write to the emulator.
- Remaining risk, **INFERRED** from the Cobra source: a read racing process
  exit. The PID is looked up on each call, so the window is one short copy.

Build (the SDK moved to drive D on this PC):

```powershell
$env:PS3DK='D:\Tools\ps3dk\ps3-sdk-v0.26.0-windows-x86_64'
python -B experiments/ps1_switch/build.py
python -B tests/test_plugin.py build/ps1-switch/plugin/crt_ps1_switch.elf --module-name crt_ps1_switch
```

Console test: from the idle XMB, load the SPRX into a confirmed empty VSH slot,
start a game with 480i screens (Tekken 3 was named in issue #7) and play for
two minutes, including a 240p/480i change. Then fetch
`/dev_hdd0/tmp/crt_ps1_switch.log`. Expected: `found`, `verified`, then
`mode_240p` / `mode_480i` lines matching the screens. Repeat per emulator.

## Stage 2: switching (`crt_ps1_auto`)

`experiments/ps1_switch/{control,auto}.c`, built with `build.py --auto`. Tests:
`tests/test_ps1_control.c` (decisions) and `tests/test_ps1_auto.c` (the real patch
code on simulated service RAM and a simulated AV mode-setter).

- At the first known game mode it records the active timing: stock, or 240p/288p
  kept through CRT Toolset. Any other state is refused without a write.
- **Launch:** `vsh::GetCooperationMode` (vshmain NID `0xeb757101`) tells the
  plugin that a PS1/PSP emulator starts. **PROVEN** (4.93 `vsh.elf`, `0xbb908`): it
  only returns a variable. **CLAIMED** (webMAN MOD `vsh/vshmain.h`): 0 = XMB,
  1 = PS3 game, 2 = video player, 3 = PS1/PSP emulator. The process list is then
  read once, and every 0.5 s for at most 10 s until the emulator is there. With a
  confirmed signal it is not read on the XMB or for a video player.
- **Boot logo:** the BIOS logo screens are 480i (**PROVEN**, GPUSTAT `1cce220a` in
  the v1.7.0 log). The reset value before them is ignored. The tables change before
  the emulator takes the display over, so its own mode change applies them.
- **Game:** emulator memory is read once the emulator owns the display, then every
  20 ms. Three equal samples count, and every change is followed at once, without a
  minimum time or a limit (owner decision).
- **Quit:** the exact earlier tables are written immediately, so the XMB's own mode
  change uses them. The plugin checks the picture after the handover.
- NTSC and PAL tables change together. The background enforcer only corrects the
  TV region (**PROVEN**, `plugin/vsh_240p.c` and `enforcer_mode.h`), so it does not
  undo a 480i scene. If it moves a PAL game to 60 Hz, switching continues there.
  Enabling the enforcer in the app also starts this plugin, unless the user has
  switched it off under **PS1 games**.
- Twice per second it checks that the output still shows the wanted timing. It
  corrects at most five times per scene.
- A failed switch returns to the earlier timing and stops until the next game.
- Only the analog head is reprogrammed. HDMI is refused.
- `/dev_hdd0/tmp/crt_ps1_auto.off` disables it; the app writes this file.
- Log: `/dev_hdd0/tmp/crt_ps1_auto.log`.

CRT Toolset v1.7.0 bundles it under **PS1 games**. It is on by default and starts
when the app opens. **Start with the PS3** is a separate checkbox, off by default,
that adds one line to `boot_plugins.txt`. Both work on the owner's console.

**PROVEN (live):** a stopped VSH plugin keeps its slot until the next restart.
