# PS2 games, backward-compatible consoles and 240p

Offline analysis for issues #8 (backward-compatible fat models) and #9 (PS2
240p, direct output). Nothing here was run on a console.

Labels: **PROVEN** = checked in a binary or in our source for this document.
**INFERRED** = reasoned from proven facts. **CLAIMED** = somebody reported it.
**UNKNOWN** = not established.

## Short answers

| Question | Answer | Certainty |
|---|---|---|
| Do 240p PS2 games request a 240p output mode? | No. All PS2 emulators request the normal 480i/576i modes. | PROVEN |
| Do our patched timings cover those modes? | Yes, profiles 1, 2 and 4 are the ones we patch. | PROVEN |
| Does the patch survive the start of a PS2 disc on a backward-compatible model? | Yes: the system manager switches partitions in place. | PROVEN code path, INFERRED result |
| Does it survive the start of `ps2_netemu` (PS2 Classics, ISO)? | No: that launch goes through a full reboot. | PROVEN code path, INFERRED result |
| Can netemu games be 240p without changing the emulator? | Not with a RAM patch made from GameOS. | INFERRED |

## Files examined (firmware 4.93 unless noted)

| File | SHA-256 starts with |
|---|---|
| `sysmgr_ss.elf` | `07c0bd2a2403f65b` |
| `ps2_netemu` | `c50fad4fdf329adc` |
| `ps2_gxemu` | `fcc613b671c1cb8a` |
| `ps2_emu` | `f6811f8772a9fcae` |

## 1. What happens to the patch when a PS2 title starts

The timing tables are data inside `sysmgr_ss`, which belongs to LV1 and not to
GameOS. What matters is whether LV1 keeps running during the launch.

**PROVEN (static, `sysmgr_ss`):**

- Next-operation requests are handled near `0x8001beac`. Operation `0x82`
  carries a selector for the partition to start.
- Partition constructors: `PS3_LPAR` (`0x8001e464`) is type 1, index 1 and has
  ability bits `0x3fbf7ee`. The PS2 disc partitions (`0x8001e2a8`,
  `0x8001e248`) are type 2, index 2. `PS2_NE_LPAR` (`0x8001e308`) is type 4,
  index 3.
- **Selector 4 (netemu):** the current partition's ability bit `0x400000` is
  tested, and GameOS has it. The pending operation then becomes `0x32`, and the
  selector is stored for the next boot (`0x80020d78`). Operation `0x32` logs
  "reboot" and ends in the restart hypercall loop (`0x80018d38`, `0x8001889c`).
- **Selector 2 (PS2 disc partitions):** the pending operation is `0x82`.
  `0x80018ac0` then creates and boots the new partition from the same running
  system manager (`0x8001ccf8`, `0x8001c99c`). A reboot is only the fallback
  when no matching partition object exists or an earlier step fails.
- **Return to GameOS (selector 1):** from type 2 it is in place. From type 4
  (netemu) it is another reboot.
- The three functions that use the timing-table pointers (`0x8000045c`,
  `0x800005e4`, `0x8000223c`) only read the tables. No reinitialisation was
  found on the partition-switch path.

**INFERRED:**

- On backward-compatible models with a PS2 disc, the patched tables remain
  active during the game and after it.
- On netemu, LV1 is loaded again from flash, so the game sees stock tables.
  After the game GameOS also starts with stock tables, and 240p has to be
  enabled again. This agrees with the issue #9 report that the patch "stops
  working" there.

**Live evidence from the sibling PS2 project (netemu launches only):** its
notes disagree with each other. An entry from 2026-12-02 says a `sysmgr_ss`
RAM change survived. A test on 2026-12-22, with a corrected procedure, read the
stock value back after the launch, and a GameOS counter had restarted. The later
result matches the code path above. No live test exists for a disc on a
backward-compatible model.

That backward-compatible disc launches use selector 2 on custom firmware is
INFERRED from the partition types and the Cobra parameter names.

## 2. How the emulators choose the output mode

### `ps2_netemu`

**PROVEN (static):**

- A shadow copy of the GS display registers is at `0xb5b108`: SMODE2 at `+0x00`,
  PMODE `+0x70`, SMODE1 `+0x78`, SYNCV `+0x90`. The register names follow from
  the bit fields the code extracts.
- The routine at `0x3fd74` takes the visible line count from SYNCV and stores a
  video standard at `+0x1a8`: 0 = NTSC, 1 = 480p, 2 = PAL, 7 = 1080i. The
  SMODE2 interlace bit only changes line-timing constants there. A 240p NTSC game
  therefore gets the same value as a 480i game.
- The selector at `0x262664` receives that value, the display capabilities and
  the user's upscaling choice, and calls the mode dispatcher `0x1173d4`. It has
  no input for interlaced versus progressive.
- Dispatcher index 0 requests ID `0x10` (or 5 for 480p) and index 2 requests
  `0x11` (or 6 for 576p). See [LV1_AV_TRACE.md](LV1_AV_TRACE.md).
- The compositor at `0x261f18` does look at the interlace bit. For a
  non-interlaced game it halves the source height (240 or 288 lines) and keeps
  a 480- or 576-line destination.

### `ps2_gxemu` (GS chip only, CECHC/E)

**PROVEN (static):** `0x15429c` uses the same standard values 0, 1, 2 and 7. It
picks a 640x480 source for NTSC and 640x576 for PAL, and calls the dispatcher
`0x45a70` only when the output index changes. No 240p case exists in this
selection. Where this emulator decodes SMODE2 was not traced.

### `ps2_emu` (EE and GS chips, CECHA/B)

**PROVEN (static):**

- It measures the real GS signal through a video input block (`0x783bc`) and
  distinguishes 240p (`0x16`) from 480i, and 288p (`0x17`) from 576i. See
  [BC_PS1_EMULATOR_VIDEO.md](BC_PS1_EMULATOR_VIDEO.md).
- The translator `0x49c8c` sends format 0 and `0x16` to one target, and format 1
  and `0x17` to another. 240p and 480i therefore select the same output ID.
- A format change reallocates the picture surfaces (`0x777e4`). The output
  mode is only requested again if the ID changes.

### Would a PS2 game look right on the 240p raster?

**INFERRED:** with 480i output selected and a patch that is still active, a
240p game should show its 240 lines, because each field of the line-doubled
picture contains every source line once. The emulator's scaling filter was not
checked. If the user has 480p, 720p or 1080i selected, the SD tables are not
used and the patch has no effect.

A 480i PS2 game would lose the half-line offset between fields, like the 480i
PS1 games in issue #7.

## 3. Issue #8, symptom by symptom

| Symptom (CLAIMED) | Explanation | Status |
|---|---|---|
| XMB is 240p | The app patches the NTSC and PAL SD families globally (`MODE_ALL_SD`). | PROVEN, expected in the current design |
| PS1 boot logo is 240p | Same cause. | PROVEN cause, expected |
| Tekken 3 (480i) runs poorly | Both fields land on the same lines, so it shakes and loses detail. The issue #7 switcher targets this. Input lag is not explained by the timing change. | Picture INFERRED, lag UNKNOWN |
| PS2 boot animation and picture jump | See below. | INFERRED, needs logs |
| Reverting needed a reboot | Stock 480i already reverts live, but can roll back. See below. | PROVEN code path, cause UNKNOWN |

**The #7 switcher** ([PS1_MODE_SWITCH.md](PS1_MODE_SWITCH.md)) is a read-only
logger so far. When finished it could fix PS1 games. Its design leaves the
emulator alone for the first 15 seconds, so it may miss the boot logo. It cannot
help PS2 games, because GameOS and its plugins do not run during them.

**PS2 jumping, candidate causes (all INFERRED):**

1. Interlaced content on a progressive raster moves up and down by one line.
   The PS2 startup screens are normally interlaced.
2. The patched NTSC field rate is about 60.005 Hz against 59.940 Hz stock
   ([PS1_AUDIO_REPORT.md](PS1_AUDIO_REPORT.md)). If the emulator follows the
   real GS clock, one field is repeated or dropped about every 15 seconds.
3. A change between 50 Hz and 60 Hz during startup causes a new mode request.

A constant shake points to cause 1, a regular hitch to cause 2 and one or two
jumps during startup to cause 3.

**Reverting without a reboot (PROVEN in `app/source/main.c`, `stock_mode()`):**

- On analog output, **Stock 480i** restores the tables, applies them at once,
  and stops background correction. The text on screen says no reboot was
  requested. This code has been present since v1.3.6.
- The new picture must be confirmed with Cross, or the 240p picture returns.
- After confirmation the app saves the boot default through webMAN. If that
  save fails, releases up to v1.6.1 **put the 240p picture back** and show "Default could
  not be saved". A user without a working webMAN registry interface therefore
  cannot leave 240p except by rebooting.

**Changed in source on 2026-12-24, not tested on a console:** when only the save
fails and the old boot setting is intact, the app now keeps the confirmed stock
picture and stops background correction. It still returns to the previous
picture if webMAN could not verify the old setting. Releases up to v1.6.1 have
the old behaviour.

A PS2 title cannot be detected and handled during the game. A future option
could restore stock timing just before a PS2 disc starts. That needs a hook in
the launch path and is not designed yet.

## 4. Issue #9: options

- **Backward-compatible models:** test first. No new code should be needed for
  240p PS2 games if the in-place switch behaves as the code says.
- **netemu:** something must patch LV1 after the reboot, while GameOS is absent.
  The remaining place is the emulator itself, so this is emulator patching.
  Whether a netemu guest can reach the tables on custom firmware is UNKNOWN.
  Flash changes are excluded by the project rules.

### Direct output (no framebuffer)

**PROVEN (static):** netemu composes the picture into one of four display
surfaces (`0x285914`, index 0 to 3) before output. `ps2_emu` allocates three
groups of three picture surfaces (`0x777e4`) for the captured GS signal.

**UNKNOWN:** the resulting delay in frames. Removing these buffers means changing
the emulator. It cannot be done in the timing tables, so it belongs to the
separate emulator-patching work.

## 5. Text for the issue #8 reporter (owner to post)

> Thanks for the report. A few questions so we can separate the problems:
>
> 1. Exact model (CECHA, B, C, E...), firmware and CFW, and CRT Toolset version?
> 2. SCART RGB or another cable? Is the console set to PAL or NTSC, and which
>    resolutions are ticked in Display Settings?
> 3. When you wanted 480i back, did you use **Stock 480i** in the app? Did you
>    press Cross within 15 seconds? Did it say "Default could not be saved"?
> 4. Is webMAN MOD installed and running?
> 5. PS2: which game and region, disc or ISO? Does the picture shake all the
>    time, hitch about every 15 seconds, or only jump during startup?
> 6. Does the same PS2 game look right after a reboot, without enabling 240p?
> 7. After leaving the PS2 game, is the XMB still 240p?
> 8. Tekken 3: which region, and is the lag there in stock 480i too?
>
> Please attach `/dev_hdd0/tmp/ps3_240p.log` and `/dev_hdd0/tmp/vsh_240p.log`,
> copied after the problem and before starting the app again.

Lines to look for:

| Log | Line | Tells us |
|---|---|---|
| app | `BEGIN experiment family=… target=… original_id=…` | Which family was patched and the starting mode |
| app | `Metadata height mode=…` | Which source-height variant was active |
| app | `Post-switch analog AV cache match=… Head0=… Head1=…` | Whether the output accepted the change |
| app | `Saved SD default target=… rc=…` | A non-zero `rc` confirms the rollback trap |
| app | `Stock selected; background correction disarmed` | The live revert completed |
| helper | `target`, `correct`, `correct_sent`, `correct_fail`, `giving_up` | 50/60 Hz correction activity |

## 6. Console tests

1. **Owner's slim:** enable 240p, start a PS2 Classic, leave it, and check the
   XMB. Expected: stock timing during and after the game.
2. **Backward-compatible model with a PS2 disc:** enable 240p with 480i output,
   start a 240p game, then check the line rate or picture and the XMB
   afterwards. Expected: 240p throughout.
3. **Stock 480i with webMAN stopped:** v1.6.1 is expected to return to 240p. The
   new test build is expected to stay in 480i and say the default was not saved.
