# VGA 4:3 modes near 70 Hz (issue #3)

**Status:** the 1024x768 candidate is built and passes host tests. It has
**never run on a console**. 640x480 at 72 Hz is audit only.

Binary: private 4.93 `sysmgr_ss.elf`, SHA-256
`07c0bd2a2403f65b6d741e11a15106114365cb78165833bac726476f671b64c9`.

## Reference timings

**CLAIMED** ([Linux v6.12 `drm_dmt_modes`](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/drm_edid.c#L268-L324),
entries `0x05` and `0x11`; quoted fields are clock kHz, active, sync start,
sync end, total):

| Mode | Clock | Horizontal | Vertical | Sync |
|---|---:|---|---|---|
| 640x480@72 | 31500 | 640, 664, 704, 832 | 480, 489, 492, 520 | -H -V |
| 1024x768@70 | 75000 | 1024, 1048, 1184, 1328 | 768, 771, 777, 806 | -H -V |

## Clock records

**PROVEN (binary):** the usable frequencies are 54.0 (fixed path), 74.175,
74.25, 79.5, 85.5, 108.0, 148.35, 148.5 and 154.0. There is no 75.0 or 31.5.
Both PLL banks (`0x800393e8`, `0x80039460`) hold the same frequencies.

**INFERRED (arithmetic), 1024x768 with the DMT 1328x806 totals:**

| Record | MHz | Refresh | Line rate |
|---:|---:|---:|---:|
| 2 | 74.175 | 69.30 Hz | 55.86 kHz |
| **4** | **74.25** | **69.37 Hz** | **55.91 kHz** |
| 6 | 79.5 | 74.27 Hz | 59.86 kHz |

Record 4 is 1% below the DMT rate of 70.07 Hz. Stock 720p50, 1080i50 and 1080i60
(profile 7) already use it.

## Is changing only the clock-index byte coherent?

**PROVEN (binary control flow, 4.93):**

- The mode setter selects a record by `byte[0x800394d8 + profile]`
  (`0x800006c0`) and copies its frequency and divider fields together. Profile
  16 (1280x768, reused by the XGA experiment) is byte `0x800394e8`; stock value 6.
- The PLL writer `0x800015b4` and the later consumer `0x800044c0` get that copy.
- The check at `0x80001f28` compares a measured line period with
  `54 * horizontal total / record frequency` and accepts a difference of one.
  It uses the same copy and the new raster. Expected count: 965.8 for the
  candidate, 1130.3 for stock profile 16.
- The PLL is reprogrammed only when the old and new profiles have different
  index bytes (`0x80000c98`). The probe starts from 1080p60 only (profile 12,
  record 3), so record 4 is programmed on entry. After restoration profile 16
  reads 6 again, which also differs from 3, so 1080p gets its own clock back.
- If the check fails twice, the setter returns an error. The probe then never
  reaches its target state and restores after its 5-second timeout.

**PROVEN (all 13 single-multiplier progressive records):** the packed raster
words follow one rule. With `c = hsync start - total/2`, they hold
`c + width/2`, `c`, `c`, `c - width`, vsync end and vsync start. The candidate
uses this rule.

**UNKNOWN**

- Whether the HDMI transmitter setup, chosen by video ID and not by this clock,
  accepts 74.25 MHz under this ID. It accepted 79.5 MHz with the same ID.
- HDMI audio at the changed clock.
- Whether a given HDMI-to-VGA adapter or VGA CRT accepts the mode.
- Games. 60 fps content on a 70 Hz output will judder.
- The analog VGA cable path. This candidate is HDMI only.

## The candidate

Profile 10 of the isolated XGA probe, compiled only with `CRT_XGA_70HZ=1`:

- same 1024x768 source path as profile 9 (`xga-native`), which showed the full
  XMB picture at 59.87 Hz;
- raster 1328x806, metadata rate 69.37, index byte 6 to 4;
- sync polarity unchanged from the accepted 1280x768 record. DMT wants -H -V;
  **INFERRED** from the stock records, this record is -H +V.

No clock record or divider is edited. The index word and both 74.25 MHz records
have their own fingerprint; a mismatch refuses before any write. Writes are
read back, any failure rolls back, and the 15-second restore is unchanged.
Profiles 4 to 9 keep their 20-word fingerprint and values and never read the
five new words.

Source: `experiments/display_probe/xga_patch.c`. Test: `tests/test_xga_patch.c`.

## 640x480 at 72 Hz: blocked

- **INFERRED (arithmetic):** no record gives 31.5 MHz. The 54 MHz record with
  the stock 2x sample multiplier gives 27 MHz, or 62.4 Hz at the DMT totals.
- 74.25 MHz with multiplier 2 gives 37.125 MHz. A total of 980x520 would then
  match the DMT line and frame rates (37.88 kHz, 72.85 Hz), with a picture about
  15% narrower that the monitor's width control must correct.
- **UNKNOWN:** multiplier 2 with a PLL clock. Every stock multiplier-2 profile
  uses the fixed 54 MHz path.
- No audited 640x480 source path exists in the probe.

## Console test

Requires the build and runner options listed in the issue #3 hand-off.

1. HDMI, 1080p60, idle XMB, nothing running, SD enforcement off, OBS closed.
2. Load the profile-10 helper into a confirmed empty VSH slot. Do not replace
   an installed helper.
3. Run the `xga-native` control first. If it fails, stop.
4. Run `caps`, then the 70 Hz profile. The picture holds for 15 seconds and
   1080p returns without the PC.
5. Record the receiver's live size and the monitor's displayed refresh rate.
   Expected: 1024x768 at about 69.4 Hz.
6. Only after the capture card passes, repeat with the HDMI-to-VGA adapter and
   CRT.
