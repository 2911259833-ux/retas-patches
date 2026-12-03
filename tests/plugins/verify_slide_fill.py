"""Exercise the installed x86 bucket, undo records and preferences on a private desktop.

--studio contains the original Stylos folder and its sibling Common Files.
--manager is the manager EXE, --instances and --package are the two plugin ZIPs.
An optional --profile supplies an APPDATA tree for hosts with first-run dialogs.
"""
import argparse
import ctypes
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import uuid
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "better-canvas/bench"))
from desktop import launch, user, wait_for, windows


def fixture(path):
    def pack(fmt, *values):
        return struct.pack(">" + fmt, *values)

    def section(data):
        return pack("I", len(data)) + data

    def length(value):
        return pack("did", value, 0, 200)

    def common(name, mode, ordinal, selected):
        return (pack("3idH", 64, 32, 32, 200, len(name)) + name
                + pack("5iQii", 0, 1, selected, 0, 0, 0, 0, 0)
                + pack("did", 0, -1, 0) * 2 + pack("iii", 100, mode, ordinal))

    def plane(line):
        # One native tile. Keep invisible white RGB beneath clear alpha.
        image = bytearray([255, 255, 255, 0]) * (256 * 256)
        for y in range(32):
            for x in range(64):
                if line and (x in (0, 10, 20, 22, 30, 40, 50, 56, 63) or y in (0, 8, 31)):
                    pixel = bytes((0, 0, 0, 255))
                elif not line and (30 < x < 40 or 56 < x < 63):
                    pixel = bytes((0, 255, 0, 255))
                elif not line and 47 < x < 50:
                    pixel = bytes((0, 0, 254, 255))
                elif not line and 0 < x < 10 and 0 < y < 8:
                    pixel = bytes((0, 0, 255, 255))
                else:
                    continue
                pos = (256 * y + x) * 4
                image[pos:pos + 4] = pixel
        header = pack("HiiidiB", 256, 64, 32, 32, 200, 1, 3)
        bitmap = section(section(header) + section(pack("4iB", 0, 0, 64, 32, 0))
                         + section(pack("BI", 1, len(image)) + image))
        return (pack("I", 0x11410001 if line else 0x12400001) +
                section(section(common(b"line" if line else b"paint", 5, 1 + line, not line))
                        + section(bitmap)))

    owner = (section(common(b"Shadow", 1, 1, 1)) + section(b"")
             + section(pack("ii", 2, 0) + plane(False) + plane(True)))
    base = (length(64) + length(32) + pack("i", 0) + length(0) * 12
            + pack("d", 100) + length(0) * 2 + pack("ddi", 200, 200, 0))
    path.write_bytes(b"CDGA" + pack("H", 256) + section(b"") + section(base)
                     + section(pack("3I", 1, 0, 0x10040000) + section(owner)))


def preferences(proc, frame):
    api = user.RegisterWindowMessageW("RETAS.Stylos.DevKit.v1")
    page = user.RegisterWindowMessageW("RETAS.Stylos.Settings.slide-fill")
    wait_for(lambda: user.SendMessageW(frame, api, 6, page), "preferences request")

    def checkbox():
        for dialog, cls in windows(proc.pid):
            if cls != "#32770":
                continue
            for child, kind in windows(proc.pid, dialog):
                if kind == "Button" and user.GetDlgCtrlID(child) == 402:
                    return dialog, child
    return wait_for(checkbox, "slide-fill checkbox")


def run(args, lab, registry_key):
    host = lab / "Studio/Stylos"
    host.mkdir(parents=True)
    for name in ("Stylos.exe", "rcwCmn.dll", "rcwRes.dll", "rtwUtl.dll", "zlib.dll",
                 "share.sys", "InitStup.dat", "InitExcl.exe", "InitInfo.exe"):
        shutil.copy2(args.studio / "Stylos" / name, host / name)
    if args.base:
        shutil.copy2(args.base, host / "Stylos.exe")
    shutil.copytree(args.studio / "Common Files", host.parent / "Common Files")
    shutil.copy2(args.manager, host / "StylosPluginManager.exe")
    if args.profile:
        shutil.copytree(args.profile, lab / "profile")
    (lab / "temp").mkdir()
    result = lab / "result.txt"
    env = dict(os.environ, APPDATA=str(lab / "profile"), LOCALAPPDATA=str(lab / "local"),
               TEMP=str(lab / "temp"), TMP=str(lab / "temp"),
               RETAS_FILL_TEST_KEY=registry_key, RETAS_FILL_RESULT=str(result))
    drawing = lab / "cells.dga"
    fixture(drawing)
    dll = lab / "module.dll"
    subprocess.run([args.zig, "cc", "-target", "x86-windows-gnu", "-shared", "-O2",
                    ROOT / "tests/plugins/verify_slide_fill.c", ROOT / "retas-devkit/module.def",
                    "-o", dll, "-luser32", "-ladvapi32"], check=True)
    probe = lab / "probe.zip"
    with ZipFile(probe, "w") as archive:
        archive.write(dll, dll.name)
        # The registry override must load before slide-fill reads its preference.
        manifest = dict(schema=4, host="stylos-2.6.0-x86", id="aaa-slide-fill-test",
                        name="Slide fill test", version="1.0.0", module=dll.name)
        archive.writestr("plugin.json", json.dumps(manifest))
    for package in (args.instances, probe, args.package):
        subprocess.run([host / "StylosPluginManager.exe", "--install", host, package],
                       env=env, check=True)

    def close(dialog, command):
        user.PostMessageW(dialog, 273, command, user.GetDlgItem(dialog, command))
        wait_for(lambda: not user.IsWindow(dialog), "preferences did not close")

    for cover in (False, True):
        with launch(host / "Stylos.exe", drawing, env) as proc:
            frame = wait_for(lambda: next((w for w, c in windows(proc.pid)
                                            if c == "DrawFrameWnd"), 0), "frame")
            canvas = wait_for(lambda: next((w for w, c in windows(proc.pid, frame)
                                             if c == "CCelWindow"), 0), "canvas")
            dialog, box = preferences(proc, frame)
            assert user.SendMessageW(box, 0xf0, 0, 0) == cover
            if not cover:
                user.SendMessageW(box, 0xf5, 0, 0)
                close(dialog, 2)
                dialog, box = preferences(proc, frame)
                assert user.SendMessageW(box, 0xf0, 0, 0) == 0
            close(dialog, 2)
            result.unlink(missing_ok=True)
            user.PostMessageW(frame, user.RegisterWindowMessageW("RETAS.Test.SlideFill"),
                              int(cover), canvas)
            wait_for(lambda: result.exists() and result.stat().st_size, "bucket stroke probe")
            assert result.read_bytes() == b"PASS", f"bucket/undo check failed, overwrite={cover}"
            if not cover:
                dialog, box = preferences(proc, frame)
                user.SendMessageW(box, 0xf5, 0, 0)
                close(dialog, 1)
    print("PASS native fill and same-colour erase, narrow cell, onset on ink, retrace,"
          " untouched cells, exact colour, endpoint, undo/redo,"
          " preferences cancel, accept and restart")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("studio", "manager", "instances", "package"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--profile", type=Path)
    parser.add_argument("--base", type=Path, help="Optional pristine Stylos.exe")
    parser.add_argument("--zig", default="zig")
    key = "Software\\RetasSlideFillTest-" + uuid.uuid4().hex
    try:
        with TemporaryDirectory(prefix="retas-slide-") as work:
            run(parser.parse_args(), Path(work), key)
    finally:
        ctypes.windll.shlwapi.SHDeleteKeyW(0x80000001, key)
