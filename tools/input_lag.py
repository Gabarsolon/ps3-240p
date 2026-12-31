"""Compare controller-to-picture delay between two video modes (issue #10).

Method, limits and owner steps: docs/INPUT_LAG.md.

  record    timed presses, with a white flash on this PC's screen for a phone
            (--source phone) or frames from the USB capture card (--source card)
  analyze   phone video + press log -> one delay per press
  compare   two sets of runs -> difference with a 95% confidence interval

Absolute delays include an unknown constant (controller bridge, monitor or
capture card). Only differences between runs made with one setup mean anything.
"""
import argparse
import http.client
import json
import math
import random
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np

GRID = 32                 # the region is reduced to GRID x GRID mean levels
MIN_SAMPLES = 30          # per side of a comparison
MAX_REJECTED = 0.20       # share of presses without a usable reaction
WINDOW_S = 0.6            # a reaction later than this counts as missed
BASELINE_S = 0.4          # still picture needed before each press
MIN_CHANGE = 12.0         # grey levels
MAX_PRESSES, MAX_SECONDS = 200, 420
ACTIVE = {"480p": (720, 480), "576p": (720, 576), "240p": (1440, 240), "288p": (1440, 288)}
BUTTONS = {"cross", "circle", "square", "triangle", "up", "down", "left", "right", "l1", "r1", "start", "select"}


class Insufficient(Exception):
    """The data cannot support a result."""


# ---- Detection --------------------------------------------------------------

def reactions(frames, starts, fps):
    """First frame that gets brighter after each start (float frame index).

    frames: N x GRID x GRID levels. Returns (delay in frames or None, reason).
    A CRT filmed at high speed is lit band by band, so each frame is replaced by
    the maximum over one refresh. That keeps the first lit frame exact, and it
    is why only brightening counts.
    """
    frames = np.asarray(frames, np.float32)
    hold = max(1, math.ceil(fps / 50 - 0.2)) if fps > 75 else 1
    held = frames.copy()
    for k in range(1, hold):
        held[k:] = np.maximum(held[k:], frames[:-k])
    base_n, window = int(BASELINE_S * fps), int(WINDOW_S * fps)
    top = max(4, GRID * GRID // 50)

    def level(block, base):
        rise = np.maximum(block - base, 0).reshape(len(block), -1)
        return np.sort(rise, axis=1)[:, -top:].mean(axis=1)

    out = []
    for start in starts:
        first = math.ceil(start)
        if first - base_n - hold < 0 or first + window + 2 * hold > len(held):
            out.append((None, "outside recording"))
            continue
        half = first - base_n // 2
        base = held[first - base_n:half].max(axis=0)
        noise = float(level(held[half:first], base).max())
        if noise > MIN_CHANGE:
            out.append((None, "picture moving before press"))
            continue
        rise = level(held[first:first + window + 2 * hold], base)
        over = rise > max(MIN_CHANGE, 2.5 * noise)
        # A real cursor stays: ignore a flicker that is gone two refreshes later.
        hits = [i for i in range(window) if over[i] and over[i + 2 * hold]]
        out.append((first + hits[0] - start, "ok") if hits else (None, "no reaction"))
    return out


def flash_edges(levels):
    """Frame indices where the PC flash turns on."""
    low, high = np.percentile(levels, [2, 98])
    if high - low < 30:
        raise Insufficient("No clear PC flash in the chosen flash region.")
    on = np.asarray(levels) > (low + high) / 2
    return np.flatnonzero(on[1:] & ~on[:-1]) + 1


def match_flashes(edges, presses):
    """Pair flashes with logged presses; returns (press numbers, real fps).

    The random gaps between presses make the pairing unique, and the fit gives
    the real frame rate even if the phone stored slow motion at 30 fps.
    """
    edges, presses = np.asarray(edges, float), np.asarray(presses, float)
    if len(edges) < MIN_SAMPLES:
        raise Insufficient(f"Only {len(edges)} flashes found; need {MIN_SAMPLES}.")
    if len(edges) > len(presses):
        raise Insufficient("More flashes than logged presses; choose a tighter flash region.")
    best = None
    for skip in range(len(presses) - len(edges) + 1):
        t = presses[skip:skip + len(edges)]
        fps, offset = np.polyfit(t, edges, 1)
        error = float(np.abs(edges - (fps * t + offset)).max()) / fps if fps > 0 else math.inf
        if best is None or error < best[0]:
            best = (error, skip, float(fps))
    if best[0] > 0.040:
        raise Insufficient(f"Flashes do not follow the press log (worst error {best[0] * 1000:.0f} ms): "
                           "missed flash, wrong log, or variable frame rate.")
    return list(range(best[1], best[1] + len(edges))), best[2]


def summarize(results, frame_s, setup):
    good = [round(d * frame_s * 1000, 2) for d, why in results if d is not None]
    reasons = {}
    for _, why in results:
        reasons[why] = reasons.get(why, 0) + 1
    return {"setup": setup, "presses": len(results), "outcomes": reasons, "latency_ms": good}


# ---- Comparison -------------------------------------------------------------

def trimmed_mean(values, axis=-1):
    values = np.sort(values, axis=axis)
    cut = values.shape[axis] // 10
    return np.take(values, range(cut, values.shape[axis] - cut), axis=axis).mean(axis=axis)


def compare(side_a, side_b, hz=59.94):
    """Difference B - A. Raises Insufficient instead of giving a weak answer."""
    frame = 1000 / hz
    if len({json.dumps(r["setup"], sort_keys=True) for r in side_a + side_b}) != 1:
        raise Insufficient("Runs used different setups; their constant offsets differ.")
    report, pooled = {}, []
    for name, runs in (("a", side_a), ("b", side_b)):
        for run in runs:
            lost = 1 - len(run["latency_ms"]) / max(1, run["presses"])
            if lost > MAX_REJECTED:
                raise Insufficient(f"Side {name}: {lost:.0%} of presses unusable {run['outcomes']}.")
        medians = [float(np.median(r["latency_ms"])) for r in runs]
        if max(medians) - min(medians) > frame / 2:
            raise Insufficient(f"Side {name}: repeated runs disagree, medians {medians} ms.")
        values = np.concatenate([np.asarray(r["latency_ms"], float) for r in runs])
        if len(values) < MIN_SAMPLES:
            raise Insufficient(f"Side {name}: {len(values)} samples; need {MIN_SAMPLES}.")
        q1, q3 = np.percentile(values, [25, 75])
        report[name] = {"n": len(values), "median_ms": round(float(np.median(values)), 1),
                        "iqr_ms": round(float(q3 - q1), 1), "run_medians_ms": [round(m, 1) for m in medians]}
        pooled.append(values)
    rng = np.random.default_rng(1)
    draws = [trimmed_mean(v[rng.integers(0, len(v), (4000, len(v)))]) for v in pooled]
    low, high = np.percentile(draws[1] - draws[0], [2.5, 97.5])
    if high - low > frame:
        raise Insufficient(f"Interval {low:.1f}..{high:.1f} ms is wider than one frame; record more presses.")
    difference = float(trimmed_mean(pooled[1]) - trimmed_mean(pooled[0]))
    report.update(difference_ms=round(difference, 1), ci95_ms=[round(float(low), 1), round(float(high), 1)],
                  difference_frames=round(difference / frame, 2),
                  repeated_runs=len(side_a) > 1 and len(side_b) > 1,
                  verdict="B is slower" if low > 0 else "B is faster" if high < 0 else "no difference shown",
                  one_frame_excluded=bool(low > -frame and high < frame))
    return report


# ---- Live part --------------------------------------------------------------

class PicoPad:
    """Owner's Pico USB controller bridge (same commands as ps3_controller.py)."""

    def __init__(self, port):
        import serial
        self.port = serial.Serial(port, 115200, timeout=0.2, write_timeout=1)
        time.sleep(0.2)
        self.port.reset_input_buffer()
        self.port.write(b"STATUS\r\n")
        if not self.port.readline().strip():
            self.port.close()
            raise SystemExit(f"No answer from the controller bridge on {port}.")

    def press(self, button, after_send):
        started = time.perf_counter()
        self.port.write(f"DOWN {button.upper()}\r\n".encode())
        after_send()
        time.sleep(max(0, 0.07 - (time.perf_counter() - started)))
        self.port.write(f"UP {button.upper()}\r\n".encode())
        self.port.reset_input_buffer()
        return started

    def release(self):
        self.port.write(b"RELEASE\r\n")
        self.port.flush()

    def close(self):
        self.port.close()


class WebmanPad:
    """webMAN virtual pad. It holds a button for 70 ms by itself."""

    def __init__(self, host):
        self.host = host
        self.release()          # registers the virtual pad, which takes 0.5 s
        time.sleep(1)

    def _get(self, path, after_send=lambda: None):
        link = http.client.HTTPConnection(self.host, 80, timeout=5)
        try:
            link.connect()
            started = time.perf_counter()
            link.request("GET", path)
            after_send()
            link.getresponse().read()
            return started
        finally:
            link.close()

    def press(self, button, after_send):
        return self._get("/pad.ps3?" + button, after_send)

    def release(self):
        self._get("/pad.ps3?release")

    def close(self):
        pass


class Card:
    """Region of the USB capture card, one timestamp per frame on arrival."""

    def __init__(self, mode, region):
        width, height = ACTIVE[mode]
        x, y, w, h = region
        crop = f"crop={max(GRID, int(w * width))}:{max(GRID, int(h * height))}:{int(x * width)}:{int(y * height)}"
        self.frames, self.times, self.failed = [], [], None
        self.process = subprocess.Popen(
            ["ffmpeg", "-hide_banner", "-nostdin", "-loglevel", "error", "-fflags", "nobuffer",
             "-f", "dshow", "-rtbufsize", "128M", "-vcodec", "mjpeg", "-video_size", "1920x1080", "-framerate", "60",
             "-i", "video=USB3 Video", "-an", "-vf", f"{crop},scale={GRID}:{GRID}:flags=area,format=gray",
             "-fps_mode", "passthrough", "-f", "rawvideo", "-"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        threading.Thread(target=self._read, daemon=True).start()
        deadline = time.monotonic() + 15
        while len(self.frames) < 60:
            if self.process.poll() is not None or time.monotonic() > deadline:
                self.close()
                raise SystemExit("No frames from the card. Close OBS and check the cable.")
            time.sleep(0.05)
        if np.max(self.frames[-1]) < 20:
            self.close()
            raise SystemExit("The card shows black. Run tools/capture_unmute.py --watch in another window.")

    def _read(self):
        size = GRID * GRID
        while True:
            data = b""
            while len(data) < size:
                part = self.process.stdout.read(size - len(data))
                if not part:
                    return
                data += part
            self.times.append(time.perf_counter())
            self.frames.append(np.frombuffer(data, np.uint8).reshape(GRID, GRID))

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
            self.process.wait(timeout=5)


def card_results(frames, times, presses):
    """Card frames arrive with jitter: fit a steady clock, refuse lost frames."""
    times = np.asarray(times, float)
    period = float(np.median(np.diff(times[60:])))
    index = np.arange(len(times))
    fit = np.polyfit(index[60:], times[60:], 1)
    error = np.abs(times[60:] - np.polyval(fit, index[60:]))
    if abs(period - 1 / 60) > 0.001 or np.percentile(error, 99) > 0.012:
        raise Insufficient(f"Card timing unsteady (period {period * 1000:.2f} ms, "
                           f"99% error {np.percentile(error, 99) * 1000:.1f} ms): frames were lost or delayed.")
    starts = [(t - fit[1]) / fit[0] for t in presses]
    return reactions(np.stack(frames), starts, 1 / fit[0]), float(fit[0])


def record(args):
    buttons = [b.strip().lower() for b in args.buttons.split(",")]
    if not set(buttons) <= BUTTONS:
        raise SystemExit(f"Unknown button; use: {', '.join(sorted(BUTTONS))}")
    if not MIN_SAMPLES <= args.presses <= MAX_PRESSES:
        raise SystemExit(f"--presses must be {MIN_SAMPLES}..{MAX_PRESSES}")
    setup = {"source": args.source, "pad": args.pad, "buttons": buttons, "game": args.game}
    print(json.dumps({**setup, "label": args.label, "presses": args.presses,
                      "about_seconds": round(args.presses * 1.45 + 8)}))
    if not args.start:
        print("Plan only. Add --start to press buttons on the console.")
        return
    if args.output.exists():
        raise SystemExit(f"{args.output} exists; choose another name.")
    show = lambda white: None
    if args.source == "phone":
        import cv2
        images = [np.zeros((500, 700), np.uint8), np.full((500, 700), 255, np.uint8)]

        def show(white):
            cv2.imshow("input lag flash", images[white])
            cv2.waitKey(1)
        show(0)
    pad = card = None
    presses, error = [], None
    limit = time.monotonic() + MAX_SECONDS
    try:
        if args.source == "card":
            card = Card(args.mode, args.region)
        pad = PicoPad(args.port) if args.pad == "pico" else WebmanPad(args.host)
        for left in range(5, 0, -1):
            print(f"Starting in {left} s. Start the phone recording now." if args.source == "phone" else f"Starting in {left} s", end="\r")
            show(0)
            time.sleep(1)
        print()
        for number in range(args.presses):
            if time.monotonic() > limit:
                raise RuntimeError("Time limit reached.")
            if card and card.process.poll() is not None:
                raise RuntimeError("Capture stopped.")
            presses.append(pad.press(buttons[number % len(buttons)], lambda: show(1)))
            time.sleep(0.15)
            show(0)
            # Random gap: spreads presses over the whole frame.
            time.sleep(1.1 + random.random() * 0.4)
    except (Exception, KeyboardInterrupt) as problem:
        error = f"{type(problem).__name__}: {problem}"
    finally:
        if pad:
            try:
                pad.release()
            finally:
                pad.close()
        if card:
            card.close()
    if error:
        raise SystemExit(f"Stopped after {len(presses)} presses, pad released. Nothing saved. {error}")
    run = {"label": args.label, "setup": setup, "press_s": [round(t - presses[0], 6) for t in presses]}
    if card:
        results, frame_s = card_results(card.frames, card.times, presses)
        run.update(summarize(results, frame_s, setup))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(run, indent=1), encoding="utf-8")
    print(f"Saved {args.output}", run.get("outcomes", "- now run analyze with the phone video"))


# ---- Phone video ------------------------------------------------------------

def read_video(path, flash, region):
    import cv2
    video = cv2.VideoCapture(str(path))
    ok, image = video.read()
    if not ok:
        raise SystemExit(f"Cannot read {path}")
    choose = lambda title: cv2.selectROI(title, image, showCrosshair=False)
    if flash is None:
        flash = choose("Select the PC flash, then Enter")
    if region is None:
        region = choose("Select the CRT picture, then Enter")
    cv2.destroyAllWindows()
    levels, frames = [], []
    while ok:
        grey = cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)
        x, y, w, h = flash
        levels.append(float(grey[y:y + h, x:x + w].mean()))
        x, y, w, h = region
        frames.append(cv2.resize(grey[y:y + h, x:x + w], (GRID, GRID), interpolation=cv2.INTER_AREA))
        ok, image = video.read()
    print("Regions used: --flash", ",".join(map(str, flash)), "--region", ",".join(map(str, region)))
    return np.asarray(levels), np.stack(frames)


def phone_results(levels, frames, presses):
    edges = flash_edges(levels)
    _, fps = match_flashes(edges, presses)
    if fps < 110:
        raise Insufficient(f"Phone recorded {fps:.0f} frames/s; use slow motion (240, at least 120).")
    return reactions(frames, edges, fps), 1 / fps


def analyze(args):
    run = json.loads(args.run.read_text(encoding="utf-8"))
    if run["setup"]["source"] != "phone":
        raise SystemExit("Card runs are analyzed while recording.")
    levels, frames = read_video(args.video, args.flash, args.region)
    results, frame_s = phone_results(levels, frames, run["press_s"])
    run.update(summarize(results, frame_s, run["setup"]))
    run["phone_fps"] = round(1 / frame_s, 2)
    args.run.write_text(json.dumps(run, indent=1), encoding="utf-8")
    print(run["outcomes"], f"median {np.median(run['latency_ms']):.1f} ms" if run["latency_ms"] else "no samples")


def numbers(kind):
    def parse(text):
        values = tuple(kind(v) for v in text.split(","))
        if len(values) != 4 or min(values) < 0 or min(values[2:]) <= 0:
            raise argparse.ArgumentTypeError("use x,y,width,height")
        return values
    return parse


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("record")
    p.add_argument("output", type=Path)
    p.add_argument("--start", action="store_true", help="Really press buttons; without it only the plan is shown")
    p.add_argument("--label", required=True, help="For example: 480i or 240p")
    p.add_argument("--game", required=True, help="Game ID, emulator and connector; must match between runs")
    p.add_argument("--source", choices=("phone", "card"), default="phone")
    p.add_argument("--pad", choices=("pico", "webman"), default="pico")
    p.add_argument("--port", default="COM9")
    p.add_argument("--host", help="PS3 address, for --pad webman")
    p.add_argument("--buttons", default="down,up", help="Used in turn; each must move a menu cursor")
    p.add_argument("--presses", type=int, default=60)
    p.add_argument("--mode", choices=sorted(ACTIVE), help="Signal seen by the card, for --source card")
    p.add_argument("--region", type=numbers(float), default=(0.05, 0.05, 0.9, 0.9), help="Card: fractions of the picture")
    p = commands.add_parser("analyze")
    p.add_argument("run", type=Path)
    p.add_argument("--video", type=Path, required=True)
    p.add_argument("--flash", type=numbers(int), help="Pixels; omit to select with the mouse")
    p.add_argument("--region", type=numbers(int), help="Pixels; omit to select with the mouse")
    p = commands.add_parser("compare")
    p.add_argument("--a", type=Path, nargs="+", required=True)
    p.add_argument("--b", type=Path, nargs="+", required=True)
    p.add_argument("--hz", type=float, default=59.94)
    args = parser.parse_args(argv)
    if args.command == "record":
        if args.pad == "webman" and not args.host:
            parser.error("--pad webman needs --host")
        if args.source == "card" and (not args.mode or args.region[0] + args.region[2] > 1 or args.region[1] + args.region[3] > 1):
            parser.error("--source card needs --mode and a region inside the picture")
    try:
        if args.command == "record":
            record(args)
        elif args.command == "analyze":
            analyze(args)
        else:
            load = lambda paths: [json.loads(p.read_text(encoding="utf-8")) for p in paths]
            sides = load(args.a), load(args.b)
            if any("latency_ms" not in run for side in sides for run in side):
                raise SystemExit("Run analyze on every phone recording first.")
            print(json.dumps(compare(*sides, hz=args.hz), indent=1))
    except Insufficient as why:
        print(f"NO RESULT: {why}")
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
