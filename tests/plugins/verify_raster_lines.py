"""Run the installed native x64 backend on CPU and the default Vulkan/CPU device."""
from pathlib import Path
import argparse
import math
import struct
import subprocess
from tempfile import TemporaryDirectory

def bitmap(path, cross):
    rows = bytearray()
    for y in range(128):
        for x in range(128):
            ink = cross and ((12 <= x <= 116 and abs(y-64) <= 1) or
                             (12 <= y <= 116 and abs(x-64) <= 1))
            rows.extend(bytes([0 if ink else 255])*3)
    path.write_bytes(struct.pack("<HIHHI", 0x4d42, 54+len(rows), 0, 0, 54)
                     + struct.pack("<IiiHHIIiiII", 40, 128, -128, 1, 24, 0, len(rows), 0, 0, 0, 0) + rows)

def strokes(file):
    data = file.read_bytes()
    magic, count = struct.unpack_from("<4sI", data)
    assert magic == b"LSV1"
    curves = []
    offset = 8
    for _ in range(count):
        n, = struct.unpack_from("<I", data, offset)
        offset += 4
        assert n >= 2
        curves.append(list(struct.iter_unpack("<dd", data[offset:offset+n*16])))
        offset += n*16
    assert offset == len(data)
    return curves

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    exe = parser.parse_args().executable.resolve(strict=True)
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        image, output = root / "input.bmp", root / "paths.lsv"
        bitmap(image, False)
        subprocess.run([exe, image, output], check=True, timeout=120)
        assert not strokes(output)
        bitmap(image, True)
        for extra in (["--cpu"], []):
            subprocess.run([exe, image, output, *extra], check=True, timeout=180)
            curves = strokes(output)
            points = [p for curve in curves for p in curve]
            assert curves and all(math.isfinite(v) for p in points for v in p)
            for end in ((12,64), (116,64), (64,12), (64,116)):
                assert min(math.dist(p,end) for p in points) < 5

if __name__ == "__main__":
    main()
