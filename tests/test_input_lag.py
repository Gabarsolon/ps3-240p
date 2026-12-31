"""Synthetic checks for tools/input_lag.py. No console, card, phone or window."""
import argparse
import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import input_lag as lag  # noqa: E402

G = lag.GRID
REFRESH = 1 / 59.94


def scene(presses, frames_late, fps, seconds, *, offset=0.0, noise=3.0, missed=(), moving=False, crt=True, seed=0):
    """Frames of a menu whose cursor alternates between two rows of blocks.

    The game samples the pad once per refresh and shows the result frames_late
    refreshes later. With crt=True each filmed frame contains only the band the
    beam drew during it.
    """
    rng = np.random.default_rng(seed)
    shown = [((np.floor(t / REFRESH) + 1 + frames_late) * REFRESH + offset, i) for i, t in enumerate(presses) if i not in missed]
    out = np.empty((int(seconds * fps), G, G), np.float32)
    state, following, rows = 0, 0, np.arange(G)
    for i in range(len(out)):
        begin = i / fps
        # Beam time of each row within this filmed frame.
        beam = (np.floor(begin / REFRESH) + rows / G) * REFRESH
        beam = np.where(beam < begin, beam + REFRESH, beam)
        while following < len(shown) and shown[following][0] <= begin - REFRESH:
            state ^= 1
            following += 1
        pending = following < len(shown)
        picture = np.full((G, G), 40.0)
        for row in list(range(8, 11)) + list(range(18, 21)):
            changed = pending and (beam[row] if crt else begin) >= shown[following][0]
            picture[row, 6:20] = 190 if (row < 14) != bool(state ^ bool(changed)) else 40
        if moving:
            picture[24:30] = rng.uniform(0, 200, (6, G))
        if crt:
            picture[beam >= begin + 1 / fps] = 5
        out[i] = np.clip(picture + rng.normal(0, noise, (G, G)), 0, 255)
    return out


def press_times(count, seed=0, start=2.0):
    return start + np.cumsum(np.random.default_rng(seed).uniform(1.25, 1.65, count))


def expected_ms(presses, frames_late, offset=0.0):
    return np.asarray([((np.floor(t / REFRESH) + 1 + frames_late) * REFRESH + offset - t) * 1000 for t in presses])


def phone_run(frames_late, seed, setup="s", fps=240.0, **kwargs):
    presses = press_times(40, seed)
    frames = scene(presses, frames_late, fps, presses[-1] + 2, seed=seed, **kwargs)
    levels = np.full(len(frames), 12.0)
    for t in presses:
        levels[int(np.ceil(t * fps)):int((t + .15) * fps)] = 230
    results, frame_s = lag.phone_results(levels, frames, presses - presses[0])
    return lag.summarize(results, frame_s, setup), presses


def fake_run(values, setup="s", presses=None):
    return {"setup": setup, "presses": presses or len(values), "outcomes": {}, "latency_ms": list(values)}


class Detection(unittest.TestCase):
    def test_filmed_crt_known_latency(self):
        run, presses = phone_run(3, 1)
        self.assertGreaterEqual(len(run["latency_ms"]), 39)
        # Cursor rows are drawn 8/32 or 18/32 into the refresh.
        # Filming rounds the flash up and the reaction down by half a filmed
        # frame each on average: a constant that cancels between runs.
        truth = expected_ms(presses, 3).mean() + 13 / G * REFRESH * 1000 - 1000 / 240
        self.assertAlmostEqual(np.mean(run["latency_ms"]), truth, delta=2)

    def test_missed_presses_are_counted_not_invented(self):
        run, _ = phone_run(3, 2, missed=(5, 6, 20, 21))
        self.assertEqual(run["outcomes"].get("no reaction"), 4)
        self.assertEqual(len(run["latency_ms"]), 36)

    def test_noise_alone_gives_no_reaction(self):
        run, _ = phone_run(3, 3, missed=range(40), noise=8)
        self.assertEqual(run["latency_ms"], [])

    def test_moving_picture_is_rejected(self):
        run, _ = phone_run(3, 4, moving=True)
        self.assertEqual(run["outcomes"], {"picture moving before press": 40})

    def test_card_frames(self):
        presses = press_times(35, 5)
        seconds = presses[-1] + 2
        frames = scene(presses, 4, 60, seconds, crt=False, seed=5)
        rng = np.random.default_rng(5)
        times = np.arange(len(frames)) / 60 + 0.030 + rng.exponential(.0015, len(frames))
        results, frame_s = lag.card_results(frames, times, presses)
        values = [d * frame_s * 1000 for d, _ in results if d is not None]
        self.assertGreaterEqual(len(values), 34)
        self.assertAlmostEqual(np.mean(values), expected_ms(presses, 4).mean() + 30 + 1.5 + 1000 / 120, delta=4)
        lost = np.delete(np.arange(len(frames)), slice(900, 960))
        with self.assertRaises(lag.Insufficient):
            lag.card_results(frames[lost], times[lost], presses)


class Flashes(unittest.TestCase):
    def test_late_start_and_real_frame_rate(self):
        presses = press_times(50, 6)
        numbers, fps = lag.match_flashes((presses[7:] - 3) * 239.2, presses)
        self.assertEqual(numbers[0], 7)
        self.assertAlmostEqual(fps, 239.2, places=2)

    def test_missing_flash_wrong_log_and_flat_region(self):
        presses = press_times(50, 7)
        with self.assertRaises(lag.Insufficient):
            lag.match_flashes(np.delete(presses, 20) * 240, presses)
        with self.assertRaises(lag.Insufficient):
            lag.match_flashes(press_times(50, 8) * 240, presses)
        with self.assertRaises(lag.Insufficient):
            lag.flash_edges(np.full(1000, 20.0))


class Comparison(unittest.TestCase):
    def test_one_frame_difference_end_to_end(self):
        a = [phone_run(3, s)[0] for s in (11, 12)]
        b = [phone_run(4, s)[0] for s in (13, 14)]
        result = lag.compare(a, b)
        self.assertEqual(result["verdict"], "B is slower")
        self.assertAlmostEqual(result["difference_ms"], 16.7, delta=3)
        self.assertLess(result["ci95_ms"][0], 16.7)
        self.assertGreater(result["ci95_ms"][1], 16.7)
        self.assertEqual(result["a"]["n"], len(a[0]["latency_ms"]) + len(a[1]["latency_ms"]))

    def test_constant_offset_cancels(self):
        plain = lag.compare([phone_run(3, 15)[0]], [phone_run(3, 16)[0]])
        shifted = lag.compare([phone_run(3, 15, offset=.05)[0]], [phone_run(3, 16, offset=.05)[0]])
        for result in (plain, shifted):
            self.assertEqual(result["verdict"], "no difference shown")
            self.assertTrue(result["one_frame_excluded"])
        self.assertAlmostEqual(plain["difference_ms"], shifted["difference_ms"], delta=2)
        self.assertGreater(shifted["a"]["median_ms"], plain["a"]["median_ms"] + 45)

    def test_refusals(self):
        rng = np.random.default_rng(17)
        good = fake_run(rng.uniform(60, 77, 60))
        cases = {
            "samples": (good, fake_run(rng.uniform(60, 77, 29))),
            "unusable": (good, fake_run(rng.uniform(60, 77, 60), presses=80)),
            "setups": (good, fake_run(rng.uniform(60, 77, 60), setup="other")),
            "wider": (good, fake_run(rng.uniform(0, 300, 60))),
        }
        for word, (a, b) in cases.items():
            with self.subTest(word), self.assertRaisesRegex(lag.Insufficient, word):
                lag.compare([a], [b])
        with self.assertRaisesRegex(lag.Insufficient, "disagree"):
            lag.compare([good, fake_run(rng.uniform(80, 97, 60))], [good])

    def test_sample_size_claim(self):
        """docs/INPUT_LAG.md: 60 per side, 10 ms spread, interval half-width about 4 ms."""
        rng = np.random.default_rng(18)
        widths, covered, seen = [], 0, 0
        for _ in range(60):
            a, b = (fake_run(m + rng.uniform(-8.35, 8.35, 60) + rng.normal(0, 8.8, 60)) for m in (80, 96.7))
            result = lag.compare([a], [b])
            low, high = result["ci95_ms"]
            widths.append((high - low) / 2)
            covered += low <= 16.7 <= high
            seen += low > 0
        self.assertLess(np.mean(widths), 4.5)
        self.assertGreaterEqual(covered, 52)
        self.assertEqual(seen, 60)


class Live(unittest.TestCase):
    def args(self, folder, **changes):
        values = dict(output=Path(folder) / "run.json", start=True, label="480p", game="test", source="card",
                      pad="pico", port="COM0", host=None, buttons="down,up", presses=60, mode="480p",
                      region=(.05, .05, .9, .9))
        values.update(changes)
        return argparse.Namespace(**values)

    def run_record(self, args, pad, card):
        with mock.patch.object(lag, "PicoPad", return_value=pad), mock.patch.object(lag, "Card", return_value=card), \
                mock.patch.object(lag.time, "sleep"), contextlib.redirect_stdout(io.StringIO()):
            lag.record(args)

    def test_no_start_presses_nothing(self):
        pad = mock.Mock()
        with tempfile.TemporaryDirectory() as folder:
            self.run_record(self.args(folder, start=False), pad, mock.Mock())
        pad.press.assert_not_called()

    def test_failure_releases_pad_and_saves_nothing(self):
        for problem in (OSError("cable"), KeyboardInterrupt()):
            pad, card = mock.Mock(), mock.Mock()
            card.process.poll.return_value = None
            pad.press.side_effect = [1.0, 2.0, problem]
            with tempfile.TemporaryDirectory() as folder:
                args = self.args(folder)
                with self.assertRaises(SystemExit):
                    self.run_record(args, pad, card)
                self.assertFalse(args.output.exists())
            pad.release.assert_called_once()
            pad.close.assert_called_once()
            card.close.assert_called_once()

    def test_bounds(self):
        with tempfile.TemporaryDirectory() as folder:
            for changes in ({"presses": 201}, {"presses": 10}, {"buttons": "ps"}):
                with self.assertRaises(SystemExit):
                    self.run_record(self.args(folder, **changes), mock.Mock(), mock.Mock())


if __name__ == "__main__":
    unittest.main()
