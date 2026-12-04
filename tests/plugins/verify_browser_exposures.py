"""Check that changing only the A-track browser registration redirects cached exposures.

The fixture is the animation practice cut 001-001-0053. Its A track registers
0.5, 1, 4, 5, 10, 11 and 12 independently of the seven JPEG filenames.
"""
import argparse
import ctypes as C
import hashlib
import mmap
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from verify_motion_preview import Control
from verify_timeline_exposures import Editing


def exchange_catalog_paths(folder):
    """Exchange equal-length filenames; preserve labels and every other byte."""
    cf = folder / "cfinfo.cf6"
    data = bytearray(cf.read_bytes())
    assert data[:4] == b"CF06"
    left, right = data.index(b"1.jpg"), data.index(b"3.jpg")
    assert data[left+5:left+10] == b"\x00\x030.5"
    assert data[right+5:right+8] == b"\x00\x015"
    data[left:left+5], data[right:right+5] = data[right:right+5], data[left:left+5]
    cf.write_bytes(data)


def other_bank(sheet):
    """Use the same nonstandard browser numbers in the inbetween bank."""
    data = sheet.read_bytes()
    out = bytearray(data[:8])
    pos = 8
    while pos < len(data):
        tag, size = struct.unpack_from(">HI", data, pos)
        payload = data[pos+6:pos+6+size]
        if tag == 0xff03:
            primary = payload
        if tag == 0xff04:
            payload = primary
        out += struct.pack(">HI", tag, len(payload)) + payload
        pos += 6+size
    sheet.write_bytes(out)
    dest = sheet.parent / "Inbetween/A"
    shutil.rmtree(dest)
    shutil.copytree(sheet.parent / "Key Animation/A", dest, copy_function=shutil.copyfile)


def frames(worker, sheet, cache, bank, serial):
    kernel = C.windll.kernel32
    kernel.CreateEventW.restype = C.c_void_p
    base = f"Local\\StylosPreview1-{os.getpid()}-{serial}-0-"
    with mmap.mmap(-1, C.sizeof(Control), tagname=base+"ctl") as control, \
         mmap.mmap(-1, C.sizeof(Editing), tagname=base+"editing") as edit_map:
        ctl, edit = Control.from_buffer(control), Editing.from_buffer(edit_map)
        ctl.version, ctl.sheet = 1, str(sheet)
        ctl.directory, ctl.threads, ctl.memory_mib, ctl.disk_mib = str(cache), 2, 512, 512
        event = C.c_void_p(kernel.CreateEventW(None, False, False, base+"go"))
        assert event.value
        with subprocess.Popen([worker, "--preview", str(os.getpid()), str(serial), "0"],
                              env=dict(os.environ, APPDATA=str(cache), LOCALAPPDATA=str(cache)),
                              creationflags=subprocess.CREATE_NO_WINDOW) as proc:
            def wait(check):
                until = time.monotonic()+90
                while not check():
                    if ctl.state == 3 or proc.poll() is not None or time.monotonic() > until:
                        raise RuntimeError((ctl.error, proc.poll(), ctl.frame))
                    time.sleep(.01)
            try:
                wait(lambda: ctl.state == 1)
                col = next(i for i in range(ctl.layers) if ctl.labels[bank*ctl.layers+i].value == "A")
                edit.bank, edit.split, edit.included[col] = bank, col, 1
                ctl.selected[bank*ctl.layers+col] = 1
                digests = []
                for frame in (0, 6, 15, 21, 24, 27):
                    ctl.frame = frame
                    ctl.request += 1
                    assert kernel.SetEvent(event)
                    wait(lambda: ctl.response == ctl.request)
                    with mmap.mmap(-1, ctl.width*ctl.height*4, tagname=base+"pixels",
                                   access=mmap.ACCESS_READ) as image:
                        digests.append(hashlib.sha256(image).digest())
                # Drawings 7 and 6 have no browser entry in this fixture.
                assert digests[4] == digests[5] and len(set(digests[:5])) == 5
                return digests
            finally:
                proc.terminate()
                proc.wait()
                kernel.CloseHandle(event)
                del ctl, edit


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("worker", type=Path)
    cli.add_argument("sheet", type=Path)
    args = cli.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        cut = Path(tmp)/"cut"
        shutil.copytree(args.sheet.parent, cut, copy_function=shutil.copyfile)
        cache = Path(tmp)/"cache"
        cache.mkdir()
        sheet = cut/args.sheet.name
        for bank, folder in enumerate(("Key Animation", "Inbetween")):
            if bank:
                other_bank(sheet)
            originals = frames(args.worker.resolve(), sheet, cache, bank, 1+bank*2)
            exchange_catalog_paths(cut/folder/"A")
            after = frames(args.worker.resolve(), sheet, cache, bank, 2+bank*2)
            assert after == [originals[3], originals[1], originals[2], originals[0], *originals[4:]]
            print(f"{folder}: 0.5 and 5 exchanged images, 1 and 4 stayed fixed, 6/7 stayed blank")
            # Restore the pristine registration before cloning it to the other bank.
            shutil.copyfile(args.sheet.parent/"Key Animation/A/cfinfo.cf6", cut/folder/"A/cfinfo.cf6")
