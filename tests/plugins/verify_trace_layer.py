"""Verify a traced native DGA layer, its planes, physical width, undo, redo and reopen.
Pass a disposable QA installation configured for fast recognition and a nonempty DGA.
Only copies of the drawing are edited. The preference is restored after the test.
"""

import argparse
import ctypes as C
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "better-canvas/bench"))
from desktop import launch, user, windows


class Reader:
    def __init__(self, data):
        self.data = memoryview(data)
        self.pos = 0

    def take(self, n):
        end = self.pos + n
        assert end <= len(self.data)
        value = self.data[self.pos : end]
        self.pos = end
        return value

    def word(self):
        return int.from_bytes(self.take(4), "big")

    def section(self):
        return Reader(self.take(self.word()))


def common(reader):
    reader.take(12)
    (dpi,) = struct.unpack(">d", reader.take(8))
    name = bytes(reader.take(int.from_bytes(reader.take(2), "big"))).decode("gbk")
    return dpi, name


def layers(path):
    archive = Reader(path.read_bytes())
    assert bytes(archive.take(4)) == b"CDGA"
    archive.take(2)
    archive.section()
    archive.section()
    table = archive.section()
    count = table.word()
    table.word()
    result = []
    for _ in range(count):
        family = table.word()
        obj = table.section()
        dpi, name = common(obj.section())
        geometry = obj.section()
        planes = obj.section()
        plane_count = planes.word()
        planes.word()
        info = []
        for _ in range(plane_count):
            kind = planes.word()
            plane = planes.section()
            attributes = plane.section()
            _, label = common(attributes)
            attributes.take(20)
            color = int.from_bytes(attributes.take(8), "big")
            references = []
            if family == 0x22100000 and kind in (0x21210001, 0x21220001):
                geometry_data = plane.section()
                geometry_data.section()
                ref = geometry_data.section()
                references = [ref.word() for _ in range(ref.word())]
            info.append((kind, label, color, references))
        result.append((family, name, dpi, info, bytes(geometry.data)))
    return result


def check_geometry(layer, width):
    family, name, dpi, planes, data = layer
    labels = ["品红", "黄", "蓝", "绿", "红", "黑"]
    assert family == 0x22100000 and name == "自动识别"
    assert [(p[0], p[1]) for p in planes] == [
        (0x21210001 if color == "黑" else 0x21220001, f"自动识别（{color}）")
        for color in labels
    ]
    geometry = Reader(data)
    geometry.section()
    pools = geometry.section()
    for _ in range(5):
        pools.section()
    lines = pools.section()
    colors = {i: p[2] for p in planes for i in p[3]}
    assert len(colors) == sum(len(p[3]) for p in planes)
    count = 0
    while lines.pos < len(lines.data):
        identity = lines.word()
        if identity == 0xFFFFFFFF:
            break
        line = lines.section()
        line.take(8 * line.word())
        (half_width,) = struct.unpack(">f", line.take(4))
        assert int.from_bytes(line.take(8), "big") == colors[identity]
        assert abs(half_width * 25.4 / (dpi * 8) - width) < 1e-5, (
            half_width,
            dpi,
            width,
        )
        count += 1
    assert count > 0 and count == len(colors)
    return count


def wait(get, desc):
    end = time.monotonic() + 40
    while time.monotonic() < end:
        value = get()
        if value:
            return value
        time.sleep(0.04)
    raise AssertionError(desc)


def check(exe, source, width):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        drawing = root / source.name
        shutil.copyfile(source, drawing)
        original = layers(drawing)
        env = {"TEMP": directory, "TMP": directory}
        with launch(exe, drawing, env) as app:

            def find(cls, parent=None):
                return next((w for w, k in windows(app.pid, parent) if k == cls), 0)

            frame = wait(lambda: find("DrawFrameWnd"), "frame")
            wait(lambda: find("CCelWindow", frame), "canvas")

            def preference(value):
                send = user.SendMessageW
                api = user.RegisterWindowMessageW("RETAS.Stylos.DevKit.v1")
                page = user.RegisterWindowMessageW(
                    "RETAS.Stylos.Settings.line-selection"
                )
                wait(lambda: send(frame, api, 6, page), "settings")
                dialog = wait(
                    lambda: next(
                        (
                            w
                            for w, k in windows(app.pid)
                            if k == "#32770" and user.GetDlgItem(w, 0x6E66)
                        ),
                        0,
                    ),
                    "settings dialog",
                )
                edit = wait(
                    lambda: next(
                        (
                            w
                            for w, k in windows(app.pid, dialog)
                            if user.GetDlgCtrlID(w) == 4060 and user.IsWindowVisible(w)
                        ),
                        0,
                    ),
                    "trace width",
                )
                text = C.create_unicode_buffer(32)
                send(edit, 13, 32, text)
                send(edit, 12, 0, str(value))
                user.PostMessageW(dialog, 273, 1, 0)
                wait(lambda: not user.IsWindow(dialog), "save preference")
                return text.value

            old = preference(width)
            try:
                menu = user.GetSubMenu(user.GetMenu(frame), 1)
                assert user.GetMenuState(menu, 0x7469, 0) != -1
                user.SendMessageW(frame, 273, 0x7469, 0)

                def idle():
                    for w, cls in windows(app.pid):
                        if cls == "#32770" and user.IsWindowVisible(w):
                            labels = []
                            for child, kind in windows(app.pid, w):
                                if kind == "Static":
                                    text = C.create_unicode_buffer(300)
                                    user.SendMessageW(child, 13, 300, text)
                                    labels.append(text.value)
                            raise AssertionError(labels)
                    user.SendMessageW(frame, 0x117, menu, 1)
                    return not (user.GetMenuState(menu, 0x7469, 0) & 3)

                wait(idle, "trace transaction")

                def saved(count):
                    user.PostMessageW(frame, 273, 0x4E24, 0)

                    def read():
                        try:
                            current = layers(drawing)
                        except (OSError, AssertionError, struct.error):
                            return False
                        return current if len(current) == count else False

                    return wait(read, "save updated drawing")

                result = saved(len(original) + 1)
                added = next(
                    layer
                    for layer in result
                    if layer[1] == "自动识别" and layer not in original
                )
                strokes = check_geometry(added, width)
                user.SendMessageW(frame, 273, 0x9C47, 0)
                saved(len(original))
                user.SendMessageW(frame, 273, 0x9C46, 0)
                restored = saved(len(original) + 1)
                assert added in restored
            finally:
                if user.IsWindowEnabled(frame):
                    preference(old)
        with launch(exe, drawing, env) as app:
            frame = wait(
                lambda: next(
                    (w for w, k in windows(app.pid) if k == "DrawFrameWnd"), 0
                ),
                "reopen frame",
            )
            wait(
                lambda: next(
                    (w for w, k in windows(app.pid, frame) if k == "CCelWindow"), 0
                ),
                "reopen drawing",
            )
        print(
            f"{source.name}: one editable six-plane vector layer, {strokes} strokes at {width} mm, undo/redo/save/reopen passed"
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--drawing", type=Path, required=True)
    parser.add_argument("--width", type=float, default=0.2)
    args = parser.parse_args()
    check(args.exe.resolve(), args.drawing.resolve(), args.width)
