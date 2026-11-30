"""Verify screen reflections in a disposable Stylos lab with canvas-flip installed."""
import argparse
import ctypes as C
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from PIL import Image, ImageChops, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench"))
from desktop import capture, launch, user, wait_for, windows


SIZE = (360, 260)
MARKERS = [((110, 85), "red"), ((229, 110), "green"), ((176, 194), "blue")]
HORIZONTAL, VERTICAL = 40143, 40144


def marker_centers(canvas):
    image = capture(canvas)
    centers = []
    for _, color in MARKERS:
        difference = ImageChops.difference(image, Image.new("RGB", image.size, color))
        red, green, blue = difference.split()
        distance = ImageChops.lighter(ImageChops.lighter(red, green), blue)
        box = distance.point(lambda v: 255 if v == 0 else 0).getbbox()
        if not box:
            raise AssertionError(f"Missing {color} marker")
        centers.append(((box[0] + box[2] - 1) / 2, (box[1] + box[3] - 1) / 2))
    return centers


def check_view(frame, canvas):
    def command(item):
        user.SendMessageW(frame, 0x111, item, 0)

    def angle():
        text = C.create_unicode_buffer(32)
        user.SendDlgItemMessageW(canvas, 122, 13, len(text), text)
        return int(text.value)

    command(40138)  # 100% scale
    command(40142)  # normal orientation
    upright = marker_centers(canvas)
    for degrees in (0, 35, -27, 90, 180):
        edit = user.GetDlgItem(canvas, 122)
        user.SendMessageW(edit, 12, 0, str(degrees))
        user.SendMessageW(canvas, 0x111, (1 << 16) | 122, edit)  # commit native angle edit
        before = marker_centers(canvas)
        if degrees and before == upright:
            raise AssertionError(f"Native rotation to {degrees} did not move the markers")
        horizontal = vertical = False
        for item in (HORIZONTAL, HORIZONTAL, VERTICAL, VERTICAL,
                     HORIZONTAL, VERTICAL, HORIZONTAL, VERTICAL):
            command(item)
            horizontal ^= item == HORIZONTAL
            vertical ^= item == VERTICAL
            assert angle() == (-degrees if horizontal != vertical else degrees)
            for (x, y), (actual_x, actual_y) in zip(before, marker_centers(canvas)):
                # At 100%, Stylos mirrors about the center of this bitmap.
                expected_x = SIZE[0] - 1 - x if horizontal else x
                expected_y = SIZE[1] - 1 - y if vertical else y
                assert abs(actual_x - expected_x) <= 1.5 and abs(actual_y - expected_y) <= 1.5, (
                    degrees, item, (expected_x, expected_y), (actual_x, actual_y))
        command(HORIZONTAL)
        command(40142)  # reset angle, retaining the active horizontal flip
        command(HORIZONTAL)
        assert angle() == 0 and marker_centers(canvas) == upright


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("lab", type=Path, help="Disposable Studio/, profile/, local/ and tmp/ tree")
    lab = parser.parse_args().lab.resolve()
    with TemporaryDirectory() as temp:
        document = Path(temp) / "markers.bmp"
        image = Image.new("RGB", SIZE, "white")
        draw = ImageDraw.Draw(image)
        for (x, y), color in MARKERS:
            draw.rectangle((x - 10, y - 10, x + 10, y + 10), fill=color)
        image.save(document)
        env = dict(APPDATA=lab/"profile", LOCALAPPDATA=lab/"local", TEMP=lab/"tmp", TMP=lab/"tmp")
        with launch(lab/"Studio/Stylos/Stylos.exe", document, env) as process:
            def find_canvas():
                for frame, kind in windows(process.pid):
                    if kind == "DrawFrameWnd":
                        for child, kind in windows(process.pid, frame):
                            if kind == "CCelWindow" and user.GetDlgItem(child, 122):
                                return frame, child
            check_view(*wait_for(find_canvas, "Missing editable canvas"))
    print("PASS screen-axis reflections, angle display, repeated flips and native reset")


if __name__ == "__main__":
    main()
