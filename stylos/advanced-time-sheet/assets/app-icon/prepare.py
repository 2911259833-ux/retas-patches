#!/usr/bin/env python3
"""Generate Windows and macOS icon assets from the adjacent approved PNG on macOS."""
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile


ICON = Path(__file__).resolve().with_name("AdvancedTimeSheet")
WINDOWS_SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)
MAC_SIZES = (16, 32, 128, 256, 512)


def png_layout(data):
    if data[:16] != b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR" or data[25] != 6:
        raise ValueError("Expected an RGBA PNG with a transparent background")
    return struct.unpack_from(">II", data, 16)


def windows_dib(scaled, size):
    # DIB frames let WinForms and legacy shortcut extractors read the smaller sizes.
    converted = scaled.with_suffix(".bmp")
    subprocess.run(["sips", "-s", "format", "bmp", str(scaled), "--out", str(converted)],
                   stdout=subprocess.DEVNULL, check=True)
    data = converted.read_bytes()
    offset, = struct.unpack_from("<I", data, 10)
    width, height, planes, depth = struct.unpack_from("<iiHH", data, 18)
    masks = struct.unpack_from("<IIII", data, 54)
    if (width, abs(height), planes, depth, masks) != (size, size, 1, 32, (0xff0000, 0xff00, 0xff, 0xff000000)):
        raise ValueError("sips did not produce a 32-bit BGRA bitmap")
    stride = size * 4
    order = range(size - 1, -1, -1) if height < 0 else range(size)
    xor_rows = bytearray()
    and_rows = bytearray()
    for y in order:
        row = data[offset + y * stride:offset + (y + 1) * stride]
        xor_rows.extend(row)
        mask = bytearray(((size + 31) // 32) * 4)
        for x in range(size):
            if row[x * 4 + 3] == 0:
                mask[x // 8] |= 128 >> (x % 8)
        and_rows.extend(mask)
    header = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, len(xor_rows), 0, 0, 0, 0)
    return header + xor_rows + and_rows


def make():
    master = ICON.with_suffix(".png")
    width, height = png_layout(master.read_bytes())
    if width != height or width < 1024:
        raise ValueError("Expected a square master of at least 1024 pixels")
    with tempfile.TemporaryDirectory(prefix="ats-app-icon-") as folder:
        work = Path(folder)
        iconset = work / "AdvancedTimeSheet.iconset"
        iconset.mkdir()
        sizes = set(WINDOWS_SIZES) | set(MAC_SIZES) | {2 * size for size in MAC_SIZES}
        for size in sorted(sizes):
            scaled = work / f"{size}.png"
            subprocess.run(["sips", "-z", str(size), str(size), str(master), "--out", str(scaled)],
                           stdout=subprocess.DEVNULL, check=True)
            if png_layout(scaled.read_bytes()) != (size, size):
                raise ValueError(f"Invalid {size}px icon")

        directory = bytearray(struct.pack("<HHH", 0, 1, len(WINDOWS_SIZES)))
        images = bytearray()
        for size in WINDOWS_SIZES:
            scaled = work / f"{size}.png"
            pixels = scaled.read_bytes() if size == 256 else windows_dib(scaled, size)
            side = size % 256
            offset = 6 + 16 * len(WINDOWS_SIZES) + len(images)
            directory.extend(struct.pack("<BBBBHHII", side, side, 0, 0, 1, 32, len(pixels), offset))
            images.extend(pixels)
        for size in MAC_SIZES:
            shutil.copyfile(work / f"{size}.png", iconset / f"icon_{size}x{size}.png")
            shutil.copyfile(work / f"{size * 2}.png", iconset / f"icon_{size}x{size}@2x.png")
        subprocess.run(["iconutil", "-c", "icns", str(iconset)], check=True)
        ICON.with_suffix(".ico").write_bytes(directory + images)
        shutil.copyfile(iconset.with_suffix(".icns"), ICON.with_suffix(".icns"))


if __name__ == "__main__":
    make()
