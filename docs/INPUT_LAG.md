# PS1/PS2 input lag, with and without the mod (issue #10)

**Status:** the tool passes synthetic tests. Nothing has been measured on a
console, so there is no result yet.

Question: does 240p change the delay between a button press and the picture,
compared with stock 480i? One frame is 16.7 ms.

## Methods compared

| Method | Sees | Main errors | Use |
|---|---|---|---|
| Phone slow motion of the CRT and a PC flash, Pico pad | the real AV MULTI picture | filming step 4.2 ms at 240 fps; PC monitor refresh, up to 16.7 ms at 60 Hz | **chosen** |
| Same, webMAN virtual pad | same | adds network and HTTP delay, size **UNKNOWN**; needs more presses | fallback |
| Capture card with timestamps | HDMI only | 16.7 ms frame step; the card's own delay may differ between 480p and 240p | extra check |
| Phone filming a controller LED | the CRT | no LED on a normal pad shows a press; needs soldering | not used |

- **PROVEN (source, private `ps3_controller.py`, not in this repository):** the owner's Pico 2
  bridge accepts `DOWN`, `UP` and `RELEASE` over a serial port (COM9).
  **UNKNOWN:** its internal delay; the firmware source was not found. A fixed
  delay cancels, because both modes use the same bridge.
- **PROVEN ([webMAN `vpad.h`](https://github.com/aldostools/webMAN-MOD/blob/master/include/feat/vpad.h)):**
  its virtual pad waits 500 ms when it registers and holds a button for 70 ms.
  The tool registers it before the run. **UNKNOWN:** whether the PS1 emulators
  accept it as player 1.
- PS2: **CLAIMED** (issue #9) the PS2 emulator replaces the system, so the mod
  does not run there and there is nothing to compare yet. webMAN would not
  answer either. Measure PS1 first.

## What a result can show

- Phone method: the full delay difference on the CRT, from pad to light.
- Card method: only the console side over HDMI. It says **nothing** about the
  analog encoder or the CRT. A card difference can also come from the card. Run
  the same test in the XMB in both modes and subtract that difference.
- The delay in milliseconds is not the real input lag. It contains an unknown
  constant. Only the difference between two runs with one setup is valid.
- One game and emulator is one result. Others can differ.

## Number of presses

The console reads the pad once per frame, so a press waits 0 to 16.7 ms. That
alone gives a spread (standard deviation) of 4.8 ms. **INFERRED:** with a 60 Hz
monitor, filming and some game jitter, about 7 to 10 ms in total. The random gap
between presses covers the whole frame.

For spread `s` and `n` presses per mode, the 95% interval is about
`+-1.96 * s * sqrt(2 / n)`:

| Spread | 30 presses | 60 presses | 120 presses |
|---:|---:|---:|---:|
| 7 ms | 3.5 ms | 2.5 ms | 1.8 ms |
| 10 ms | 5.1 ms | 3.6 ms | 2.5 ms |
| 15 ms | 7.6 ms | 5.4 ms | 3.8 ms |

60 presses per run and two runs per mode (120) are enough to see one frame, and
usually half a frame. The synthetic test with a 10 ms spread found a one-frame
difference in 60 of 60 trials with 60 presses.

The tool prints `NO RESULT` instead of a number when:

- fewer than 30 usable presses per mode, or more than 20% unusable in a run;
- two runs of one mode differ by more than half a frame;
- the interval is wider than one frame;
- flashes do not match the press log, or card frames were lost;
- the runs used different setups.

## Steps (about 30 minutes)

Needs: Pico bridge on USB, AV MULTI to the CRT, a phone with 240 fps slow motion
(120 is the minimum) on a stand.

1. Set the PC monitor to its highest refresh rate. Put it next to the CRT so the
   phone sees both. Do not move the phone between runs.
2. Start the PS1 game and note its ID and the emulator. Open a **still** menu
   where Up and Down move a bright cursor and nothing else moves.
3. Set stock 480i. In the project folder:

   ```powershell
   python tools/input_lag.py record local_only/lag/480i-1.json --label 480i --game "ID, emulator, AV MULTI" --start
   ```

   Start the phone recording during the five-second countdown and stop it after
   the last flash, about 95 seconds later. Without `--start` nothing is pressed.
4. Change to 240p, return to the same menu, and record `240p-1.json` with
   `--label 240p` and the same `--game` text. Then record `240p-2.json`, go back
   to 480i and record `480i-2.json`. This order cancels slow drift.
5. Copy the original videos to the PC (not a messenger copy) and analyze each:

   ```powershell
   python tools/input_lag.py analyze local_only/lag/480i-1.json --video 480i-1.mp4
   ```

   Draw a box on the PC flash, press Enter, then a box on the menu, press Enter.
6. Compare. Positive means 240p is slower:

   ```powershell
   python tools/input_lag.py compare --a local_only/lag/480i-1.json local_only/lag/480i-2.json --b local_only/lag/240p-1.json local_only/lag/240p-2.json
   ```

`picture moving before press` means the menu is animated or the box is too large.
`no reaction` means the cursor did not move, for example at the end of a list.

Other setups: `--pad webman --host <PS3-IP>`, or `--source card --mode 480p`
(then `240p`) over HDMI with OBS closed and `tools/capture_unmute.py --watch`
running. For the card, repeat both runs in the XMB as the control.

A run stops after at most 200 presses or 7 minutes. The pad is released when the
run ends or fails. The tool does not read console memory.

## Results

| Date | Game ID, emulator | Connector | Presses 480i / 240p | Median 480i / 240p (relative) | Difference, 95% interval | Video evidence |
|---|---|---|---|---|---|---|
| | | | | | | |

Test: `python -B tests/test_input_lag.py` (synthetic frames only).
