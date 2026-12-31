# 540p: component output, 4:3 picture, persistence, and PC-mode scaling

2026-12-24. Offline work for issues #13 and #4. Nothing here was run on a
console in this step. Labels: PROVEN, INFERRED, CLAIMED, UNKNOWN.

## Summary

| Part | State |
|---|---|
| HDMI 540p | Works (dev19, and the in-app preview in the HDMI custom edition). Unchanged here. |
| Component 540p helper | Built. Two faults found and fixed offline. Never reached the 540p picture on a console. |
| 4:3 at 540p | Geometry is known and LV1 already supports it. Blocked by an unaudited 1440-wide XMB source. No code added. |
| Keeping 540p | Session keep exists for HDMI only. Component keep and games: design below. |
| Scaling for PC modes | 1280x768, 1280x1024 and 1920x1200 already letterbox the 16:9 picture. |

## Component 540p

**PROVEN (source):** `tools/build_plugin.py --hd540-component` builds an isolated
helper, module `crt_hd540c`, with its own request, reply and ready files. It
drives AV head 1 (analog), refuses HDMI, and runs a stock round trip before the
15-second candidate.

**PROVEN (live, 2026-11-26):** the only recorded run stopped in the round trip
with "HDMI head is active; unplug HDMI for the component test". No timing was
changed. Evidence: ignored `local_only/hd540/component/20261126-162814/`.

Two faults would have stopped every later run:

1. `at_alternate()` and `at_original()` in `plugin/vsh_hd540.c` still required
   connector 5 (HDMI). On component the stock round trip failed and went to
   recovery. They now require the connector recorded at the start. For HDMI that
   value is always 5, so HDMI behaviour is the same.
2. The cache wrapper read its telemetry from display head 0. The candidate check
   and the recovery check compare the fetch pitch from that telemetry, so on
   component neither could pass, and the test ended in "recovery failed" with
   the wrapper still attached. The component build now adds `0x2000` to the seven
   telemetry loads (`app/source/hd540_cache.c`). HDMI payload words are identical.

**PROVEN (binary):** the native placement routine `0x80002ca4` and pitch writer
`0x8000369c` select head 1 with the same `0x2000` offset.

**PROVEN (host test):** `tests/test_hd540_component.c` runs the real service,
backend, patches and staged payload against a synthetic display whose head 0
stays at 720x480. It failed on each fault before its fix. It now passes the round
trip, the 15-second hold, full stock restoration, and refusal of HDMI or a
shared 1080i head.

**UNKNOWN**

- Whether the analog encoder accepts 540p. **PROVEN (binary,
  [HD_CRT_540P.md](HD_CRT_540P.md)):** the encoder uses a fixed register
  template per video ID, here the 1080i one. If it generates interlaced sync
  itself, the picture may roll or stay interlaced even though every software
  check passes.
- HD CRT acceptance of 562 lines at 33.75 kHz (about 60 Hz).

## 4:3 picture at 540p

### What "4:3" can mean on a 4:3 HD CRT

**INFERRED (geometry):** there are two cases, and the TV decides which applies.

- The TV shows 1080i/540p over the **whole tube**. A 16:9 picture then looks tall.
  4:3 content is correct only if it fills all 1920 columns. No new timing is
  needed: set the emulator or game to full-screen/stretch.
- The TV **squeezes** 1080i/540p to a 16:9 band. 4:3 content must then sit in the
  middle 1440 columns. Emulators that keep 4:3 inside 1920x1080 already do that.

So 4:3 games can be tested with the existing 540p mode. What is missing is a
pillarboxed XMB, and pillarboxing for content that always fills the frame.
**UNKNOWN:** which case applies to a given TV. The tester must report it.

### Exact geometry

| Item | Value |
|---|---|
| Raster | unchanged: 1920 active of 2200, 540 of 562, stock clock |
| Picture | 1440 columns, 240..1679, with 240 black columns on each side |
| Rows | 0..539, every second source row, as today |
| X step | `0x10000000` (one source pixel per output pixel) |
| Source | 1440x1080 surface |

**PROVEN (offline, `tests/test_hd540_placement.py` on the private 4.93
module):** given a 1440-wide source, the unmodified placement routine
programs exactly this window on both heads, in stock 1080i and with the 540p
patch. **PROVEN (binary):** the source validator accepts a width that is a
multiple of 8 and no larger than 1920 (`0x80025fac`..`0x80025fcc`). No LV1 patch
is needed for the 4:3 window.

The same check gives scaler value `0x01101110` for the full 1920-wide 540p case.
The low bits match the `0x21101110` read back live in [dev15](HD540_DEV15.md).

### Options

| Option | Result | Verdict |
|---|---|---|
| A. 1440-wide source, native centring | Exact 4:3 | Best. Blocked, see below. |
| B. Shrink 1920 columns to 1440 in the scaler | Exact 4:3 on paper | Rejected. **PROVEN:** reducing 1280 to 1024 always cropped ([XGA](XGA_DEVELOPMENT.md)), and vertical reduction failed the same way (dev17). |
| C. Faster pixel clock, wider blanking | 108 MHz, total 3200: 68.75% width, shape 1.22:1 | Not 4:3. Exact 4:3 needs 99 MHz, total 2933. |
| D. 1440 active at 54 MHz, total 1600 | Same line rate, about 3% wide; fills the tube with a 1440-wide source | Needs the same source as A. |

For C, **PROVEN (arithmetic):** every PLL record in the firmware matches
`27 MHz * a/b * c/d / 2^(post-1)`, with intermediate frequencies of 216 to
342 MHz. None gives 99 MHz: that needs 198 or 396 MHz, outside the stock range.
**UNKNOWN:** whether the PLL is reliable there. C also does nothing on a digital
HDMI display, which ignores blanking. It would only show on an analog display.

### What blocks option A

- The XMB must allocate a 1440x1080 surface and the AV request must say 1440. The
  audited VSH edit covers only mode 11 (720p). 1080i is mode 10, whose size
  constants are shared with 1080p and lie outside the fingerprinted regions.
- For 1024x768 the AV request kept the old size even after both VSH lookups
  changed. A wrapper had to correct it. 1440 may need the same: new wrapper code
  and a new offline emulation of it.

**PROVEN (binary), new lead:** VSH already has internal modes 17 and 18 whose
allocation lookup returns 1440x1080, while its other size lookup returns 1920 for
them (tables at `0x00430784` and `0x0043057c`). **INFERRED:** they belong to the
documented 1440x1080 game resolution, one interlaced and one progressive.
**UNKNOWN:** what width they put in the AV request, who stretches the picture,
and whether the XMB can draw in them.

First step for A: with stock LV1, request mode 17, then 18, for 15 seconds from
1080i and log the head cache width and pitch. If the width is 1440, the pillarbox
appears without any patch and A becomes a small change. If it is 1920, the VSH
path needs a full audit.

## Keeping 540p

**PROVEN (source):** `hd540_service_keep()` turns the timed test into a held state
without a deadline. The HDMI custom edition uses it: Cross keeps the mode, its
health is checked every second, a game or app launch restores stock, and the
mode returns at idle XMB (`experiments/hdmi_custom/service.c`, `backend.c`).

### Step 1: session, XMB only

Give the component helper the same behaviour:

- a new keep action, accepted only while the candidate is active and only with
  the sequence number of that test; no answer still means restore after 15 seconds;
- a health check every second with `is_original(1)`; three failures restore stock;
- restore before any app or game starts, return after three seconds of idle XMB;
- cancel always works, and a failed recovery stays latched until reboot.

Nothing is saved, so a reboot always returns to stock 1080i.

### Step 2: across games

**PROVEN (source):** the raster edits touch only the two 1080i profiles, but the
four scaler and pitch edits are unconditional. A game that switches to 720p or
480p while they are active would get a doubled pitch and a 540-line window. Today's
suspend on launch is therefore required, not just cautious.

The smallest safe route is to make those edits depend on the request: the wrapper
would select 540p or stock instructions according to video ID and source size
before each native call. **UNKNOWN:** whether the wrapper may write to that code
page from its own context. This needs an audit and emulation before any test.
Until then, games run in stock 1080i.

### Step 3: across reboots

Only after step 2 has worked on several games: a saved choice, applied by the
helper from the existing boot-plugin list after the XMB is idle, with the same
15-second confirmation on the first boot, a button held at boot to skip it, and
automatic disarming if the previous session did not end with a confirmed restore.

**PROVEN (source):** the component test must start from XMB 1080i. The HDMI custom
edition accepts 1080i or 1080p and switches by itself.

## 4:3, 5:4 and scaling (issue #4)

**PROVEN:** the placement check gives the windows below for the three stock PC
modes, and saved frames from 2026-11-14 show the same bars: 15% to 85% of the
height at 1280x1024, 5% to 95% at 1920x1200. The 16:9 picture keeps its shape.
This corrects the statement in [HDMI custom resolutions](HDMI_CUSTOM_RESOLUTIONS.md)
that the source fills each raster.

| Output | Shape | Picture today | Other scaling |
|---|---|---|---|
| 1280x768 | 5:3 | 1280x720, 24-line bars | Fill: blocked (needs a native source) |
| 1280x1024 | 5:4 | 1280x720, 152-line bars | Fill: blocked (needs a native source) |
| 1920x1200 | 16:10 | 1920x1080, 60-line bars. This is the letterbox request. | Fill: blocked |
| 1024x768 | 4:3 | Full frame. The XMB is drawn into 1024x768, so it looks tall on a 4:3 screen. | Letterbox 1024x576: possible in principle with a 1024x576 source; the scaler version cropped |
| 1920x540 | 16:9 raster | Full frame | 4:3 pillarbox: blocked, see option A |
| 1440x1080 in 1080i/1080p | 4:3 | Not offered | Same lead as option A |
| 1280x960, 1600x1200 | 4:3 | None | Blocked: no stock timing record; needs new raster and clock work |

Rules behind the table:

- **PROVEN:** sources equal to or smaller than the output are centred with black
  bars by stock code.
- **PROVEN (trials):** reducing a larger source always cropped.
- **INFERRED:** "fill" needs a source with the same size as the output, so each
  size needs its own VSH source audit, as 1024x768 did.
- **UNKNOWN:** games. They draw their own surface size, and a game drawn for 16:9
  is not turned into 4:3 by any of these modes.

### Menu proposal

One list, each entry naming the output and what happens to the picture:

```text
1920x1200  16:10  keep 16:9 shape (bars)
1280x1024  5:4    keep 16:9 shape (bars)
1280x768   5:3    keep 16:9 shape (bars)
1024x768   4:3    fill screen
1920x540   540p   fill screen
```

Show a second "Picture" choice (keep shape / fill / 4:3 pillarbox) only for
outputs where both versions have been seen working. Do not list blocked
combinations. Every choice keeps the 15-second confirmation. The label-only part
can be done now.

## Console tests

### A. Owner, HDMI: check that nothing changed

1. Idle XMB, nothing running, 1080i or 1080p, SD enforcement off, OBS closed.
2. Run 540p from the HDMI custom build as before. Expect a full picture for 15
   seconds, then stock output.

### B. Component

Use a real component display, or a component-to-HDMI converter for the electrical
check only. A converter that rejects 540p says nothing about a CRT.

1. Rebuild with `python tools/build_plugin.py --hd540-component`. Helpers built
   before this change cannot pass.
2. Unplug HDMI. Set the XMB to component, 1080i, and confirm a stable picture.
3. Clean reboot, nothing running, SD enforcement off. Load `crt_hd540c` into an
   empty VSH slot. Do not replace another plugin.
4. With a capture card on the converter:
   `python tools/hd540_auto_test.py --component` runs the round trip only. Add
   `--candidate` after it passes.
5. Expect a short 720p step, 540p for 15 seconds, then 1080i again.
6. If the picture is lost, wait 40 seconds for the automatic restore. If it does
   not return, reboot. No setting is saved.
7. Keep `/dev_hdd0/tmp/crt_hd540c.log` and note the TV model.

A tester without the capture card needs a small app menu for the same two
requests. That menu does not exist yet.

### C. What the tester should report

- Did the TV lock? Did it show 540p, 1080i or nothing? Rolling or flicker?
- Is the 16:9 XMB shown in a band, or stretched over the whole 4:3 tube?
- With a photo: are the left and right edges of the XMB visible?

## Reproduce the offline checks

```text
python tests/test_hd540_placement.py <private sysmgr_ss.elf>
```

`tests/test_hd540_component.c` needs `-DCRT_HD540_COMPONENT=1`,
`-DVSH_HD540_HOST_TEST=1` and `-DTIMING_OFFLINE_TEST=1`, with the same sources as
`vsh-hd540` in `tools/test_app.py` plus `plugin/hd540_service.c`.
