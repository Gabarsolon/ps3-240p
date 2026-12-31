# PS1 vertical scaling and doubled lines (issue #14)

Report (**CLAIMED**, one user): Symphony of the Night at 240p shows a doubled
line between the top and middle thirds, and between the middle and bottom
thirds.

## Finding

**PROVEN (offline, private 4.93 emulator ELFs):** in non-interlaced modes the
final compositor leaves out the first and last source line, then draws the
remaining H-2 lines over the full H-line area. With smoothing off the final
draw uses nearest-neighbour sampling. H-2 lines stretched to H means two
extra lines, whatever the height.

**INFERRED (high confidence, not seen on a console):** this causes the report.
The line count matches and the positions fit (below).

| Item | `ps1_emu` | `ps1_netemu` | `ps1_newemu` |
|---|---|---|---|
| Compositor | `0x7fa78` | `0x113f08` | `0x497f4` |
| Final draw | `0x7d974` | same function | not traced |
| Smoothing state | `0x11e93d0` | `0x1f3d950` | not traced |
| Trims one line top and bottom | PROVEN | PROVEN | PROVEN |
| Nearest filter, smoothing off | PROVEN | PROVEN | not traced |

How the compositor works (**PROVEN**, `ps1_emu`; `ps1_netemu` matches):

1. GP1(07h) gives Y1 and Y2. The drawn height is Y2-Y1, or 240 (NTSC) / 288
   (PAL) if Y2 is zero. The top is Y1-16 (NTSC) or Y1-19 (PAL).
2. The PS1 picture is copied 1:1 to a 720x480 intermediate surface, without
   its first and last line. 480-line interlaced modes are not trimmed.
3. The copy is drawn to the framebuffer over the untrimmed height: 2H lines
   of the 480-line output, instead of 2(H-2).

15-bit modes also lose one column on each side in the same way, so the width
is stretched too. That matters for uneven columns (issue #5).

## Line arithmetic

**PROVEN (arithmetic)**, assuming pixel-centre sampling and pass-through
vertex programs (**INFERRED**). Output line j of 2H takes source line
`1 + floor((j + 0.5) * (H - 2) / (2H))`.

**INFERRED** from the retained field fetch: the 240p raster shows even
framebuffer lines in one field and odd lines in the other, at the same screen
position. Repeated raster lines, counted from the top
of the 240:

| H (top offset) | Even field | Odd field |
|---|---|---|
| 240 (0) | 30, 150 | 90, 210 |
| 224 (8) | 36, 148 | 92, 204 |
| 208 (16) | 42, 146 | 94, 198 |

No line is skipped; source lines 0 and H-1 are never shown. Between lines 30-90
and 150-210 the two fields show neighbouring source lines, so a 30 Hz shimmer
or soft double image is also expected there (**INFERRED**).
Without the trim, the same formula repeats nothing.

**PROVEN (public source):** the game uses 240 lines, with the stage clipped to
y=20, height 207. Sources, Xeeynamo/sotn-decomp at `cafbac0`:
[`include/game.h`](https://github.com/Xeeynamo/sotn-decomp/blob/cafbac0fa7957c4c65666deac190e7ef074b9762/include/game.h#L149-L151)
"#define DISP_ALL_H 240", "#define DISP_STAGE_H DISP_ALL_H";
[`src/st/e_bell.h`](https://github.com/Xeeynamo/sotn-decomp/blob/cafbac0fa7957c4c65666deac190e7ef074b9762/src/st/e_bell.h)
"clipRect.y = 20; clipRect.h = 207;". Its `PutDispEnv` in
`src/main/psxsdk/libgpu/sys.c` defaults to Y1=16, Y2=256.

In that 207-line picture, lines 90 and 150 are at 34% and 63% of the height,
close to one third and two thirds. Lines 30 and 210 are at 5% and 92%, near the
edges, where they are easier to miss (**INFERRED**).

## Odd/even field toggle

**PROVEN (`app/source/timing_payloads.h`):** the candidate sets active and
total lines, sync edges and packed window words. No field in it is identified
as a first-line or parity choice. `docs/GEOMETRY_STATUS_2026-11-13.md` lists
electrical field parity as **UNKNOWN**.

**INFERRED:** a toggle would not fix this. Swapping parity only swaps the two
pairs of repeated lines. Showing one field's lines all the time would stop the
shimmer but still leave two doubled lines. The framebuffer already contains
the stretch.

## Test

The smallest reversible test changes no memory: the PS1 **Smoothing** setting.

1. Start the game at 240p with Smoothing off, on a still scene with fine
   detail. Record which emulator runs. Capture or photograph it.
2. Turn Smoothing on, same scene. **PROVEN:** `ps1_emu` then uses linear
   filtering for the final draw. Expected: the doubled lines become a slight
   softness, and the picture still has two extra lines.
3. Smoothing off again: the lines should return at the same positions.

A 240p test pattern with one-pixel horizontal lines is better than a game: the
repeats should be at raster lines 30, 90, 150 and 210.

If confirmed, an exact fix is to remove the one-line trim in RAM: the
non-interlaced texture-coordinate block starting near `0x809f0` in `ps1_emu`,
or at `0x115a58` in `ps1_netemu`. It is code, not a setting: the constant
1.0 it uses is shared with other geometry. No patch has been written.
