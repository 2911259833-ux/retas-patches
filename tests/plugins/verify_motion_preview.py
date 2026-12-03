"""Exercise the x86/x64 preview protocol on Windows with a saved, nonblank SXF fixture."""
import argparse
import ctypes as C
import hashlib
import mmap
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
from zipfile import ZipFile

PathField = C.c_wchar * 260
Word = C.c_int32


class Control(C.Structure):
    _fields_ = ([("version", Word), ("exporting", Word), ("sheet", PathField),
                 ("temporary", PathField), ("encoder", PathField)] +
                [(key, Word) for key in ("threads", "memory_mib", "disk_mib")] +
                [("directory", PathField)] +
                [(key, Word) for key in ("frames", "fps", "layers", "width", "height")] +
                [("labels", (C.c_wchar * 64) * 200), ("enabled", C.c_ubyte * 200),
                 ("selected", C.c_ubyte * 200)] +
                [(key, Word) for key in ("frame", "state", "request", "response", "progress")] +
                [("error", C.c_wchar * 256)])


class Viewport(C.Structure):
    _fields_ = [(name, Word) for name in ("client_width", "client_height", "image_width", "image_height")]


def session(worker, encoder, sheet, directory, exporting, *, viewport=False, suffix=".mp4", partial=None):
    kernel = C.windll.kernel32
    kernel.CreateEventW.restype = C.c_void_p
    prefix = f"Local\\StylosPreview1-{os.getpid()}-1-{int(exporting)}-"
    with mmap.mmap(-1, C.sizeof(Control), tagname=prefix + "ctl") as mapping:
        view_map = mmap.mmap(-1, C.sizeof(Viewport), tagname=prefix+"viewport") if viewport else None
        view = Viewport.from_buffer(view_map) if view_map else None
        ctl = Control.from_buffer(mapping)
        ctl.version, ctl.exporting, ctl.sheet = 1, exporting, str(sheet)
        event = C.c_void_p(kernel.CreateEventW(None, False, False, prefix + "go"))
        assert event.value
        log = directory / ("export.log" if exporting else "preview.log")
        with log.open("wb") as output, subprocess.Popen(
            [worker, "--preview", str(os.getpid()), "1", str(int(exporting))],
            env=dict(os.environ, APPDATA=str(directory), LOCALAPPDATA=str(directory)),
            stdout=output, stderr=output,
        ) as process:
            def wait(predicate):
                deadline = time.monotonic() + 90
                while not predicate():
                    if ctl.state == 3 or process.poll() is not None or time.monotonic() >= deadline:
                        raise AssertionError((ctl.state, ctl.error, process.poll()))
                    time.sleep(.01)

            try:
                wait(lambda: ctl.state == 1)
                assert ctl.frames > 1 and ctl.layers > 0 and ctl.fps > 0
                if exporting:
                    movie = directory / ("动检 预览" + suffix)
                    ctl.directory, ctl.temporary, ctl.encoder = str(directory), str(movie), str(encoder)
                    ctl.threads, ctl.memory_mib, ctl.disk_mib = 1, 1024, 512
                    kernel.SetEvent(event)
                    wait(lambda: ctl.state == 2)
                    assert process.wait(5) == 0 and ctl.progress == ctl.frames
                    data = movie.read_bytes()
                    if suffix == ".avi":
                        assert data[:4] == b"RIFF" and data[8:12] == b"AVI "
                        header = data.index(b"avih")
                        assert struct.unpack_from("<I", data, header + 24)[0] == ctl.frames
                    elif suffix == ".mkv":
                        assert data.startswith(bytes.fromhex("1a45dfa3")) and b"matroska" in data[:80]
                    else:
                        # MP4 sample table must retain holds and use the sheet's actual time base.
                        stts = data.index(b"stts")
                        entries, = struct.unpack_from(">I", data, stts + 8)
                        runs = [struct.unpack_from(">II", data, stts + 12 + i*8) for i in range(entries)]
                        mdhd = data.index(b"mdhd")
                        timescale, = struct.unpack_from(">I", data, mdhd + (24 if data[mdhd+4] else 16))
                        assert sum(n for n, delta in runs) == ctl.frames
                        assert all(delta * ctl.fps == timescale for n, delta in runs)
                    print(f"{suffix[1:].upper()}: {ctl.frames} frames at {ctl.fps} fps, {ctl.width} x {ctl.height}")
                else:
                    def pixels(frame, flags):
                        ctl.frame, ctl.selected[:] = frame, flags
                        ctl.request += 1
                        kernel.SetEvent(event)
                        wait(lambda: ctl.response == ctl.request)
                        with mmap.mmap(-1, ctl.width * ctl.height * 4, prefix + "pixels",
                                       access=mmap.ACCESS_READ) as image:
                            size = view.image_width * view.image_height * 4 if view else len(image)
                            return hashlib.sha256(memoryview(image)[:size]).digest()
                    mask = bytes(ctl.enabled)
                    blank = pixels(0, bytes(200))
                    for frame in range(ctl.frames):
                        composite = pixels(frame, mask)
                        if composite != blank:
                            assert pixels(frame, bytes(200)) == blank
                            assert pixels(frame, mask) == composite
                            break
                    else:
                        raise AssertionError("Fixture must have at least one visible exposure")
                    if partial:
                        number, label = partial.split(":", 1)
                        index = next(i for i in range(ctl.layers, 2 * ctl.layers)
                                     if ctl.labels[i].value == label and mask[i])
                        target = int(number) - 1
                        assert 0 <= target < ctl.frames
                        valid = bytearray(mask)
                        valid[index] = 0
                        alone = bytearray(200)
                        alone[index] = 1
                        with_missing = pixels(target, mask)
                        assert pixels(target, valid) == with_missing != blank
                        assert pixels(target, alone) not in (blank, with_missing)
                        assert pixels(target, mask) == with_missing
                    if view:
                        view.client_width, view.client_height = max(1,ctl.width//3), max(1,ctl.height//3)
                        reduced = pixels(frame, mask)
                        assert 0 < view.image_width <= view.client_width
                        assert 0 < view.image_height <= view.client_height
                        revision = ctl.progress
                        assert pixels(frame, mask) == reduced and ctl.progress == revision
                        assert pixels(frame, bytes(200)) != reduced and pixels(frame, mask) == reduced
                        view.client_width = view.client_height = 0
                        assert pixels(frame, mask) == composite
                        assert (view.image_width, view.image_height) == (ctl.width, ctl.height)
                    print(f"Timeline: {2 * ctl.layers} tracks, restored pixels at frame {frame+1}")
            finally:
                if process.poll() is None:
                    process.terminate()
                process.wait()
                kernel.CloseHandle(event)
                del ctl, view
                if view_map:
                    view_map.close()
    return log.read_text(errors="replace")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("cel_cache_zip", "export_zip", "sheet"):
        cli.add_argument(name, type=Path)
    cli.add_argument("--viewport", action="store_true", help="Also check resizing, holds and cached track switches")
    cli.add_argument("--partial", metavar="FRAME:ANIMATION_TRACK",
                     help="Check a known missing drawing alongside visible tracks (nd3 example: 27:D)")
    args = cli.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        worker = directory / "StylosRender64.exe"
        with ZipFile(args.cel_cache_zip) as archive:
            worker.write_bytes(archive.read("files/" + worker.name))
        with ZipFile(args.export_zip) as archive:
            for entry in archive.namelist():
                if entry.startswith("payload/"):
                    (directory / Path(entry).name).write_bytes(archive.read(entry))
            assert hashlib.sha256(archive.read("ffmpeg-7.1.3.tar.xz")).hexdigest() == (
                "f0bf043299db9e3caacb435a712fc541fbb07df613c4b893e8b77e67baf3adbe")
        params = worker, directory / "StylosVideoEncoder.dll", args.sheet.resolve(), directory
        session(*params, False, viewport=args.viewport, partial=args.partial)
        session(*params, True)
        log = session(*params, True)
        hits = [line for line in log.splitlines() if "finalHits=" in line]
        assert hits and all("finalHits=1 " in line for line in hits), hits
        print("Warm export reused every distinct exposure")
        for suffix in (".avi", ".mkv"):
            session(*params, True, suffix=suffix)
