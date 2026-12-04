"""Open a disposable JPG sequence in Stylos and check background and foreground cache reuse."""
import argparse
from pathlib import Path
import struct
import sys
import tempfile
import time

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "better-canvas" / "bench"))
from desktop import launch, user, windows


def wait(get, message, seconds):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        value = get()
        if value:
            return value
        time.sleep(.1)
    raise AssertionError(message)


def check(exe, timeout, count, extension):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        scratch = root / "temp"
        scratch.mkdir()
        for index in range(1, count + 1):
            image = Image.new("RGB", (96, 96), "white")
            ink = ImageDraw.Draw(image)
            ink.line([(20, 15), (20 + 14 * index, 48), (65, 78)], fill="black", width=3)
            image.save(root / f"A{index:04}.{extension}", quality=95)
        with launch(exe, root / f"A0001.{extension}", {"TMP": str(scratch), "TEMP": str(scratch)}) as app:
            def cached():
                return sorted(scratch.glob("StylosRasterLines/*/*.lsv"))
            def find(cls, parent=None):
                return next((w for w, k in windows(app.pid, parent) if k == cls), 0)
            frame = wait(lambda: find("DrawFrameWnd"), "Stylos frame did not open", 30)
            canvas = wait(lambda: find("CCelWindow", frame), "No image canvas", 30)
            wait(lambda: len(cached()) >= count, "No completed background vector cache for every loaded image", timeout)
            before = {p: p.stat().st_mtime_ns for p in cached()}
            for p in before:
                with p.open("rb") as stream:
                    magic, paths = struct.unpack("<4sI", stream.read(8))
                assert magic == b"LSV1" and paths, p
            print(f"{len(before)} image(s) recognized before tool activation", flush=True)
            user.PostMessageW(frame, 0x111, 0x7468, 0)
            pane = wait(lambda: user.FindWindowExW(canvas, 0, "StylosLineSelectionInput", None),
                        "Selection pane did not open", 15)
            wait(lambda: user.FindWindowExW(pane, 0, "StylosLineSelectionSurface", None),
                 "Selection surface did not become ready", timeout)
            assert before == {p: p.stat().st_mtime_ns for p in cached()}, "Foreground recognized the same layer again"
            print("Foreground selection reused the completed background result")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--count", type=int, choices=(1, 2, 3), default=2)
    parser.add_argument("--format", choices=("jpg", "jpeg", "png", "bmp", "tif", "tiff", "tga"), default="jpg")
    args = parser.parse_args()
    check(args.exe.resolve(strict=True), args.timeout, args.count, args.format)
