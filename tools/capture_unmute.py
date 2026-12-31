"""Unmute SD (480p/576p/240p/288p) HDMI input on the owner's UltraSemi USB capture card.

The card (345f:2131, release 3100) locks SD HDMI signals but its firmware sets
a mute bit (XDATA 0xf6e9 bit 0), so OBS/FFmpeg show black. This clears that bit
with one volatile HID RAM write. Nothing is written to flash or EEPROM; a card
replug restores the firmware's own behaviour. PROVEN live 2026-11-24
(docs: local_only/capture_card/unmute/). The firmware sets the bit again on
every input mode change, so use --watch during tests.

The card's scaler stays configured for 1080p: capture at 1920x1080 and crop
the top-left (720x480 for 480p, 1440x240 for 240p). A 720x480 capture shows a
stale frame with a small live inset.

Usage:
    python tools/capture_unmute.py            # clear once
    python tools/capture_unmute.py --watch    # keep clearing until Ctrl+C
"""

import argparse
import sys
import time

from capture_input_status import _read_report

MUTE = 0xF6E9


def open_card(hid):
    devices = [d for d in hid.enumerate(0x345F, 0x2131) if d.get("interface_number") == 4]
    if len(devices) != 1 or devices[0].get("release_number") != 0x3100:
        sys.exit("Expected one UltraSemi 345f:2131 interface 4, release 3100; stopped.")
    device = hid.device()
    device.open_path(devices[0]["path"])
    if _read_report(device, 0xF800, 1) != b"\x00":
        device.close()
        sys.exit("Unexpected chip-family register; stopped.")
    return device


def clear(device):
    """Return the mute byte seen before clearing (bit 0 set = was muted)."""
    value = _read_report(device, MUTE, 1)[0]
    if value & 1:
        request = bytes([0, 0xB6, MUTE >> 8, MUTE & 255, value & 0xFE, 0, 0, 0, 0])
        if device.send_feature_report(request) != len(request):
            raise RuntimeError("Incomplete HID write")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--watch", action="store_true", help="keep clearing the mute bit until Ctrl+C")
    parser.add_argument("--interval", type=float, default=0.5, help="seconds between checks with --watch")
    args = parser.parse_args()
    try:
        import hid
    except ImportError:
        sys.exit("Requires hidapi: python -m pip install hidapi")
    device = open_card(hid)
    try:
        if not args.watch:
            before = clear(device)
            time.sleep(0.2)
            after = _read_report(device, MUTE, 1)[0]
            print(f"mute byte {before:02x} -> {after:02x}" + ("" if before & 1 else " (was not muted)"))
            return
        print("Watching; Ctrl+C to stop.", flush=True)
        while True:
            if clear(device) & 1:
                print(time.strftime("%H:%M:%S"), "unmuted", flush=True)
            time.sleep(args.interval)
    except KeyboardInterrupt:
        pass
    finally:
        device.close()


if __name__ == "__main__":
    main()
