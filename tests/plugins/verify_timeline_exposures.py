"""Exercise every frame in both passes of the shared editing/playback renderer on Windows."""
import argparse
import ctypes as C
import hashlib
import mmap
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))
from verify_motion_preview import Control

class Editing(C.Structure):
    _fields_ = [(key, C.c_int32) for key in ("split", "bank", "interactive", "groups", "failed")] + [
        ("included", C.c_ubyte * 100)
    ]

class Skin(C.Structure):
    _fields_ = [("path", C.c_wchar * 260), ("color", C.c_uint32), ("opacity", C.c_uint32)]


class Skins(C.Structure):
    _fields_ = [("count", C.c_uint32), ("items", Skin * 20)]


def verify(worker, sheet, label, bank, directory, onion, serial):
    prefix = f"Local\\StylosPreview1-{os.getpid()}-{serial}-0-"
    kernel = C.windll.kernel32
    kernel.CreateEventW.restype = C.c_void_p
    with mmap.mmap(-1, C.sizeof(Control), tagname=prefix+"ctl") as control, \
         mmap.mmap(-1, C.sizeof(Editing), tagname=prefix+"editing") as mapping, \
         mmap.mmap(-1, C.sizeof(Skins), tagname=prefix+"onions") as skin_map:
        skins = Skins.from_buffer(skin_map)
        ctl, editing = Control.from_buffer(control), Editing.from_buffer(mapping)
        ctl.version, ctl.sheet = 1, str(sheet)
        ctl.threads, ctl.memory_mib, ctl.disk_mib, ctl.directory = 4, 1024, 2048, str(directory)
        event = C.c_void_p(kernel.CreateEventW(None, False, False, prefix+"go"))
        assert event.value
        log = directory / f"pass-{serial}.log"
        with log.open("wb") as output, subprocess.Popen(
            [worker, "--preview", str(os.getpid()), str(serial), "0"],
            stderr=output, stdout=output, creationflags=subprocess.CREATE_NO_WINDOW,
            env=dict(os.environ, APPDATA=str(directory), LOCALAPPDATA=str(directory))
        ) as process:
            def wait(predicate):
                until = time.monotonic() + 120
                while not predicate():
                    if ctl.state == 3 or process.poll() is not None or time.monotonic() > until:
                        raise RuntimeError((ctl.error, ctl.frame, process.poll()))
                    time.sleep(.005)

            def render(frame, interactive):
                ctl.frame, editing.interactive = frame, interactive
                ctl.request += 1
                assert kernel.SetEvent(event)
                wait(lambda: ctl.response == ctl.request)
                assert not editing.failed, (frame, interactive)

            started = time.monotonic()
            try:
                wait(lambda: ctl.state == 1)
                offset = bank * ctl.layers
                editing.bank = bank
                editing.split = next(i for i in range(ctl.layers) if ctl.labels[offset+i].value == label)
                for i in range(ctl.layers):
                    editing.included[i] = ctl.selected[offset+i] = 1
                render(0, True)
                groups = editing.groups
                if onion:
                    skins.count = 1
                    skins.items[0] = Skin(str(onion.resolve()), 0x378be6, 128)
                    render(0, True)
                    assert editing.groups & 4
                    surface = f"Local\\StylosTimeline-{os.getpid()}-{serial}-{ctl.request}-2"
                    with mmap.mmap(-1, ctl.width*ctl.height*4, tagname=surface, access=mmap.ACCESS_READ) as pixels:
                        assert pixels.find(bytes([255])*4) >= 0
                        assert pixels[:].count(255) < len(pixels)
                    skins.count = 0
                for i in range(ctl.layers):
                    ctl.selected[offset+i] = int(i == editing.split)
                render(0, True)
                assert editing.groups == 0
                for i in range(ctl.layers):
                    ctl.selected[offset+i] = 1
                render(0, True)
                assert editing.groups == groups
                samples = []
                for frame in range(ctl.frames):
                    render(frame, False)
                    if frame in (0, ctl.frames//2, ctl.frames-1):
                        with mmap.mmap(-1, ctl.width*ctl.height*4, tagname=prefix+"pixels",
                                       access=mmap.ACCESS_READ) as pixels:
                            samples.append(hashlib.sha256(pixels).digest())
                print(f"{ctl.layers} tracks, {ctl.frames} frames, {time.monotonic()-started:.2f} s")
            finally:
                process.terminate()
                process.wait()
                kernel.CloseHandle(event)
                del ctl, editing, skins
    hits = sum(map(int, re.findall(r"finalHits=(\d+)", log.read_text(errors="replace"))))
    print(f"shared exposure cache hits: {hits}")
    return samples, hits

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worker", type=Path)
    parser.add_argument("sheet", type=Path)
    parser.add_argument("layer", help="Editing track label, e.g. E_go")
    parser.add_argument("--bank", choices=("key","inbetween"), default="inbetween")
    parser.add_argument("--onion", type=Path, help="Nonblank cel to check at partial opacity")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        params = (args.worker.resolve(), args.sheet.resolve(), args.layer,
                  int(args.bank == "inbetween"), Path(tmp),args.onion)
        first, _ = verify(*params, 1)
        second, hits = verify(*params, 2)
        assert first == second and hits > 0
