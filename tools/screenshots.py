#!/usr/bin/env python3
"""Capture real Filament Flipper screenshots from a connected Flipper.

Drives the app over the Flipper's RPC interface (the one qFlipper uses):
starts it, presses buttons, and saves each screen as a PNG in media/.
Result screens come from .nfc dumps opened by path, so no spool is needed.

Usage:
    tools/screenshots.py --port /dev/cu.usbmodemflip_XXX --proto-dir PATH NAME=FILE.nfc ...

--proto-dir is a checkout of github.com/flipperdevices/flipperzero_protobuf_py.
Each NAME=FILE pair uploads FILE, opens it in the app, and captures the
result screen, scrolled, as media/NAME-1.png, NAME-2.png, ...
Close qFlipper first: it holds the serial port. Do not send text CLI
commands to the Flipper right before this script: leftover CLI output
breaks the RPC handshake. --catalog-only renames bambu.tsv over RPC instead.
"""

from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
MEDIA = ROOT / "media"
APP = "/ext/apps/NFC/filament_flipper.fap"
DEMO_DIR = "/ext/nfc"
SCALE = 4
BG = (255, 130, 0)  # Flipper screen orange
FG = (0, 0, 0)


def frame_to_png(data: bytes, path: Path) -> None:
    # 128x64, 1 bit per pixel, 8 rows per byte, pages of 128 columns (u8g2 layout).
    img = Image.new("RGB", (128, 64), BG)
    px = img.load()
    for i, byte in enumerate(data[:1024]):
        x, page = i % 128, i // 128
        for bit in range(8):
            if byte >> bit & 1:
                px[x, page * 8 + bit] = FG
    img.resize((128 * SCALE, 64 * SCALE), Image.NEAREST).save(path)
    print(f"  saved {path.relative_to(ROOT)}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", required=True)
    parser.add_argument("--proto-dir", required=True, type=Path)
    parser.add_argument("--scrolls", type=int, default=3, help="extra screens per result, scrolling down")
    parser.add_argument("--prefix", default="", help="prefix for result screenshot names")
    parser.add_argument("--no-menus", action="store_true", help="skip the menu, scan and About screens")
    parser.add_argument(
        "--catalog-only",
        action="store_true",
        help="set bambu.tsv aside on the SD card while capturing, and put it back after",
    )
    parser.add_argument("dumps", nargs="*", help="NAME=FILE.nfc")
    args = parser.parse_args()

    sys.path.insert(0, str(args.proto_dir))
    from flipperzero_protobuf.flipper_proto import FlipperProto

    import serial

    MEDIA.mkdir(exist_ok=True)
    # Opening the port makes the Flipper print a banner ending in a ">: "
    # prompt. The library's handshake flushes that, then waits (no timeout)
    # for a prompt that never comes. Do the handshake here instead: drain the
    # banner, start the session, and keep a read timeout so a stuck Flipper
    # fails fast rather than hanging.
    port = serial.Serial(args.port, 230400, timeout=10)
    time.sleep(1.0)
    port.read(port.in_waiting or 1)
    while port.in_waiting:
        port.read(port.in_waiting)
        time.sleep(0.2)
    port.write(b"start_rpc_session\r")
    port.read_until(b"\n")  # the echoed command line
    proto = FlipperProto(serial_port=port)  # a Serial object skips the library handshake
    proto._in_session = True

    def shot(name: str) -> None:
        time.sleep(0.6)
        frame_to_png(proto.rpc_gui_snapshot_screen(), MEDIA / f"{name}.png")

    def press(key: str, times: int = 1) -> None:
        for _ in range(times):
            proto.rpc_gui_send_input(f"SHORT {key}")
            time.sleep(0.25)

    def restart(path: str = "") -> None:
        try:
            proto.rpc_app_exit()
        except Exception:
            pass  # nothing started over RPC
        time.sleep(0.5)
        for _ in range(6):
            try:
                proto.rpc_app_start(APP, path)
                break
            except Exception:
                # Another app is open (started outside RPC): back out of it.
                press("BACK", 3)
                time.sleep(0.5)
        time.sleep(1.2)

    tag_map = "/ext/apps_data/filament_flipper/bambu.tsv"
    uploaded: list[str] = []
    set_aside = False
    try:
        names = [e["name"] for e in proto.rpc_storage_list(tag_map.rsplit("/", 1)[0])]
        if "bambu.tsv.off" in names and "bambu.tsv" not in names:
            set_aside = True  # left over from an interrupted run; restored below
        if args.catalog_only and not set_aside and "bambu.tsv" in names:
            proto.rpc_rename_file(tag_map, tag_map + ".off")
            set_aside = True
        if not args.catalog_only and set_aside:
            proto.rpc_rename_file(tag_map + ".off", tag_map)
            set_aside = False
        if not args.no_menus:
            restart()
            shot("menu")
            press("OK")  # Read spool tag
            shot("scan-waiting")
            press("BACK")
            time.sleep(0.5)
            press("DOWN", 2)
            press("OK")  # About database
            shot("about-1")
            press("DOWN", 6)
            shot("about-2")

        for spec in args.dumps:
            name, local = spec.split("=", 1)
            name = args.prefix + name
            remote = f"{DEMO_DIR}/filament_flipper_demo_{name}.nfc"
            proto.rpc_write(remote, Path(local).read_bytes())
            uploaded.append(remote)
            restart(remote)
            shot(f"{name}-1")
            for i in range(args.scrolls):
                press("DOWN", 5)
                shot(f"{name}-{i + 2}")
    finally:
        # Always undo what this script changed on the Flipper.
        try:
            proto.rpc_app_exit()
        except Exception:
            pass
        for remote in uploaded:
            proto.rpc_delete(remote)
        if set_aside:
            proto.rpc_rename_file(tag_map + ".off", tag_map)
        # Return the port to text CLI mode. Without this, the next tool that
        # talks to the Flipper waits for a CLI prompt that never comes.
        try:
            proto.rpc_stop_session()
        except AttributeError:
            pass  # the library sends the stop, then trips on a typo (self.flip)
    return 0


if __name__ == "__main__":
    sys.exit(main())
