"""Owner-authorized stock SD HDMI controls with console-side timed recovery.

Separate helper, staged/read-back files, no app replacement or boot settings.
Evidence stays private. The 240p action is the data-only tier-0 raster candidate (profile 5 vertical words only).
"""
import argparse
from datetime import datetime, timezone
import hashlib
import io
import json
from pathlib import Path
import secrets
import struct
import subprocess
import sys
import time
from urllib.request import urlopen

from hd540_auto_test import Capture, Console

ROOT = Path(__file__).resolve().parents[1]
MAGIC = 0x4C4C4E31
BASE = "/dev_hdd0/tmp/crt_lowline"
FLAG = "/dev_hdd0/tmp/240p_enforcer.on"
TERMINAL = {0, 4, 5, 6}
ACTIONS = {"inspect": 1, "480p": 2, "576p": 3, "240p": 5, "288p": 6}


class NoCapture:
    """Direct-monitor tests: the owner reports the picture; nothing is recorded."""
    def start(self): pass
    def frame(self, destination): return {"picture_detected": 0}, 0
    def close(self): pass


class Lowline(Console):
    def __init__(self, host, folder):
        super().__init__(host, folder)
        self.paused = None

    def state(self):
        data = self.read(BASE + ".reply", True)
        if not data or len(data) != 16:
            return None
        magic, seq, state, detail = struct.unpack(">4I", data)
        if magic != MAGIC or state > 6:
            raise RuntimeError("Unexpected low-line reply ABI/state")
        return {"sequence": seq, "state": state, "detail": detail}

    def preflight(self):
        if self.read("/dev_hdd0/tmp/240p_app.active", True) is not None:
            raise RuntimeError("App active; no automatic mode change")
        slots = self.slots()
        if any(s["name"] not in ("NULL", "WWWD", "crt_lowline") for s in slots.values()):
            raise RuntimeError("Another resident helper is loaded; no change")
        resident = [s for s in slots.values() if s["name"] == "crt_lowline"]
        if resident:
            reply = self.state()
            fresh_idle = reply is None and self.read(BASE + ".request", True) is None
            if len(resident) != 1 or (not fresh_idle and
                    (not reply or reply["state"] not in TERMINAL or reply["state"] == 6)):
                raise RuntimeError("Low-line helper busy, unverified or recovery failed")
        return slots, resident

    def stage(self, path, data):
        if self.read(path, True) is not None:
            raise RuntimeError("Unique staging path exists: " + path)
        self.ftp.storbinary("STOR " + path, io.BytesIO(data))
        if self.read(path) != data:
            raise RuntimeError("Staged readback differs: " + path)

    def prepare(self, deploy):
        slots, resident = self.preflight()
        helper = (ROOT / "build/hdmi-lowline/plugin/vsh_240p.sprx").read_bytes()
        digest = hashlib.sha256(helper).hexdigest()
        path = "/dev_hdd0/plugins/crt_lowline-" + digest[:16] + ".sprx"
        remote = self.read(path, True)
        if remote is None:
            if not deploy:
                raise RuntimeError("Use --deploy for the isolated test helper")
            self.stage(path, helper)
        elif remote != helper:
            raise RuntimeError("Existing helper path has unexpected bytes")
        if resident:
            if resident[0]["path"] != path or self.read(BASE + ".v1.ready", True) is None:
                raise RuntimeError("Loaded helper differs from checked build; no replacement")
        else:
            if not deploy:
                raise RuntimeError("No resident helper; use --deploy")
            free = [i for i in range(2, 7) if slots[i] == {"name": "NULL", "path": None}]
            if not free:
                raise RuntimeError("No independently empty slot")
            old = self.read(BASE + ".log", True)
            with urlopen(f"http://{self.host}/vshplugin.ps3mapi?load_slot={free[0]}&prx={path}", timeout=15) as response:
                (self.folder / "load.html").write_bytes(response.read())
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                if (self.read(BASE + ".v1.ready", True) is not None and
                        self.read(BASE + ".log", True) != old and
                        self.slots()[free[0]] == {"name": "crt_lowline", "path": path}):
                    break
                time.sleep(.5)
            else:
                raise RuntimeError("Fresh helper load not verified; no test sent")
        # Preserve the user's SD preference. There is no SD helper in the live
        # slots. Pausing this marker does not change active timing or defaults.
        flag = self.read(FLAG, True)
        if flag is not None:
            backup = FLAG + ".paused-lowline-" + secrets.token_hex(8)
            if self.read(backup, True) is not None:
                raise RuntimeError("Unique flag backup exists")
            (self.folder / "saved-enforcer-flag.bin").write_bytes(flag)
            self.ftp.rename(FLAG, backup)
            self.paused = (backup, flag)
            if self.read(backup) != flag or self.read(FLAG, True) is not None:
                raise RuntimeError("SD preference pause not verified")
        (self.folder / "helper.json").write_text(json.dumps({"path": path, "sha256": digest, "slots": self.slots()}, indent=2))

    def publish_action(self, action, value=0):
        self.preflight()
        reply = self.state()
        previous = self.read(BASE + ".request", True)
        if previous and (len(previous) != 16 or not reply or
                         struct.unpack(">2I", previous[:8]) != (MAGIC, reply["sequence"])):
            raise RuntimeError("Previous request is not acknowledged")
        seq = secrets.randbelow(0xFFFFFFFE) + 1
        while previous and seq == struct.unpack(">4I", previous)[1]:
            seq = secrets.randbelow(0xFFFFFFFE) + 1
        data = struct.pack(">4I", MAGIC, seq, action, value & 0xFFFFFFFF)
        staged = BASE + f".request.{seq}.stage"
        self.stage(staged, data)
        if self.read(BASE + ".request", True) != previous:
            raise RuntimeError("Inbox changed during staging")
        if previous is not None:
            self.ftp.rename(BASE + ".request", BASE + f".request.{seq}.previous")
        self.ftp.rename(staged, BASE + ".request")
        if self.read(BASE + ".request") != data:
            raise RuntimeError("Published request differs")
        return seq

    def cancel(self):
        # Cancellation may replace only this runner's acknowledged active inbox.
        reply = self.state()
        request = self.read(BASE + ".request", True)
        if not reply or not request or len(request) != 16 or reply["state"] in TERMINAL:
            return
        magic, seq, _, _ = struct.unpack(">4I", request)
        if magic != MAGIC or reply["sequence"] != seq:
            raise RuntimeError("Cannot cancel an unacknowledged/foreign inbox")
        cancel_seq = seq % 0xFFFFFFFF + 1
        staged = BASE + f".cancel.{cancel_seq}.stage"
        self.stage(staged, struct.pack(">4I", MAGIC, cancel_seq, 4, 0))
        self.ftp.rename(BASE + ".request", BASE + f".cancel.{cancel_seq}.previous")
        self.ftp.rename(staged, BASE + ".request")

    def resume_preference(self):
        if self.paused:
            backup, data = self.paused
            if self.read(FLAG, True) is not None or self.read(backup) != data:
                raise RuntimeError("Preference ownership changed; backup retained")
            self.ftp.rename(backup, FLAG)
            if self.read(FLAG) != data:
                raise RuntimeError("SD preference restoration not verified")
            self.paused = None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=ACTIONS)
    parser.add_argument("--host", default="192.168.0.169")
    parser.add_argument("--deploy", action="store_true")
    parser.add_argument("--vcrtc", type=int, default=0, help="240p/288p: FP_VCRTC shift from the default (NTSC 258 measured, PAL 304 unmeasured)")
    parser.add_argument("--vtotal-extra", type=int, choices=(0, 1), default=0, help="240p/288p: one extra line per frame (263/313)")
    parser.add_argument("--no-capture", action="store_true", help="No capture card (monitor test); picture is judged by the owner")
    parser.add_argument("--timing", action="store_true", help="Separate sparse receiver measurement; may disrupt capture")
    args = parser.parse_args()
    out = ROOT / "local_only/hdmi_lowline" / (args.action + "-" + datetime.now().strftime("%Y%m%d-%H%M%S"))
    out.mkdir(parents=True, exist_ok=False)
    console = Lowline(args.host, out)
    capture = NoCapture() if args.no_capture else Capture(out)
    terminal = None
    rows = []
    try:
        capture.start()
        capture.frame(out / "before.jpg")
        console.prepare(args.deploy)
        seq = console.publish_action(ACTIONS[args.action], ((args.vcrtc & 0xFF) | (args.vtotal_extra << 8)) if args.action in ("240p", "288p") else 0)
        print("Published", args.action, "sequence", seq, "evidence", out, flush=True)
        start = time.monotonic()
        sampled = False
        active_since = None
        while time.monotonic() - start < 55:
            state = console.state()
            stats, stamp = capture.frame(out / f"frame-{len(rows):03d}.jpg")
            row = {"elapsed": round(time.monotonic() - start, 3), "state": state, "frame_mtime": stamp, **stats}
            rows.append(row)
            if state and state["sequence"] == seq:
                if len(rows) == 1 or state != rows[-2]["state"]:
                    print(state, flush=True)
                if state["state"] == 2:
                    if active_since is None:
                        active_since = time.monotonic()
                    if args.timing and not sampled and time.monotonic() - active_since >= 5:
                        sampled = True
                        with (out / "receiver.json").open("wb") as stream:
                            subprocess.run([sys.executable, "-B", str(ROOT / "tools/capture_input_status.py"), "--timing-once", "--json"], stdout=stream, check=True, timeout=8)
                if state["state"] in TERMINAL:
                    terminal = state
                    break
            time.sleep(.5)
        if terminal is None:
            raise RuntimeError("No terminal acknowledgement before runner deadline")
        if terminal["state"] == 6:
            raise RuntimeError("Recovery failed; stop sequence, preference backup retained")
        console.resume_preference()
        time.sleep(3)
        capture.frame(out / "after.jpg")
        log = console.read(BASE + ".log", True)
        if log:
            (out / "helper.log").write_bytes(log)
        if terminal["state"] != 4 or terminal["detail"]:
            raise RuntimeError("Control refused or failed; inspect helper.log")
        active = [row for row in rows if row["state"] and row["state"]["sequence"] == seq and row["state"]["state"] == 2]
        mature = [row for row in active if row["elapsed"] >= active[0]["elapsed"] + 3] if active else []
        if not args.no_capture and args.action != "inspect" and (len(mature) < 5 or sum(row["picture_detected"] for row in mature) < len(mature)*.8):
            raise RuntimeError("Software recovered, but stock picture control failed; no candidate is allowed")
    finally:
        try:
            state = console.state()
            if state and state["state"] not in TERMINAL:
                console.cancel()
                end = time.monotonic() + 25
                while time.monotonic() < end:
                    state = console.state()
                    if state and state["state"] in TERMINAL:
                        break
                    time.sleep(.5)
            if state and state["state"] in (4, 5):
                console.resume_preference()
            elif state is None and console.read(BASE + ".request", True) is None:
                console.resume_preference()  # Fresh idle helper; no request sent.
            log = console.read(BASE + ".log", True)
            if log:
                (out / "helper.log").write_bytes(log)
        finally:
            capture.close()
            (out / "report.json").write_text(json.dumps({"utc": datetime.now(timezone.utc).isoformat(), "action": args.action, "terminal": terminal, "samples": rows, "paused_preference_backup": console.paused}, indent=2, default=str))
            console.ftp.close()
    print("Control completed and stock restoration acknowledged. Inspect actual saved frames.", flush=True)


if __name__ == "__main__":
    main()
