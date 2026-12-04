"""Run the installed native x64 backend on CPU and the default Vulkan/CPU device."""
from pathlib import Path
import argparse
import math
import struct
import subprocess
from time import perf_counter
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

def compare_sample(reference, candidate, sample, root):
    runs = []
    for exe, name in ((reference, "reference"), (candidate, "candidate")):
        output = root / (name + ".lsv")
        start = perf_counter()
        subprocess.run([exe, sample, output], check=True)
        runs.append((perf_counter() - start, strokes(output)))
    (old_time, old), (new_time, new) = runs
    assert len(old) == len(new), f"{sample}: path count changed"
    max_displacement = 0.0
    for before, after in zip(old, new):
        assert len(before) == len(after), f"{sample}: point count changed"
        assert math.dist(before[0], after[0]) < 1e-6 and math.dist(before[-1], after[-1]) < 1e-6
        max_displacement = max(max_displacement, max(math.dist(a, b) for a, b in zip(before, after)))
    print(f"{sample.name}: {old_time:.2f}s -> {new_time:.2f}s; "
          f"{len(new)} paths; maximum displacement {max_displacement:.6f} source pixels")
    assert max_displacement < .25, f"{sample}: displacement exceeded a quarter pixel"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--reference", type=Path, help="Previous worker for a cold-run comparison")
    parser.add_argument("--sample", type=Path, action="append", help="Representative layer BMP")
    args = parser.parse_args()
    if bool(args.reference) != bool(args.sample):
        parser.error("--reference and --sample must be supplied together")
    exe = args.executable.resolve(strict=True)
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        image, output = root / "input.bmp", root / "paths.lsv"
        for sample in args.sample or []:
            compare_sample(args.reference.resolve(strict=True), exe, sample.resolve(strict=True), root)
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
