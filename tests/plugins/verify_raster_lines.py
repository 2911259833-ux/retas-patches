"""Run the installed native x64 backend with explicit CPU and the configured device."""
from pathlib import Path
from collections import Counter, defaultdict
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

def connectivity(curves):
    """Count links between endpoints/junctions; joining at a degree-two endpoint is equivalent."""
    ends = [tuple(tuple(round(v, 6) for v in p) for p in (line[0], line[-1])) for line in curves]
    adjacent = defaultdict(list)
    for i, (a, b) in enumerate(ends):
        adjacent[a].append(i)
        adjacent[b].append(i)
    used = set()
    links = Counter()

    def walk(point, edge):
        while edge not in used:
            used.add(edge)
            a, b = ends[edge]
            point = b if point == a else a
            candidates = adjacent[point]
            if len(candidates) != 2:
                break
            edge = candidates[1] if candidates[0] == edge else candidates[0]
        return point

    for point, edges in adjacent.items():
        if len(edges) != 2:
            for edge in edges:
                if edge not in used:
                    links[tuple(sorted((point, walk(point, edge))))] += 1
    for i, (a, _) in enumerate(ends):
        if i not in used:
            walk(a, i)
            links["closed loop"] += 1
    return links


def samples(a, b, spacing):
    steps = max(1, math.ceil(math.dist(a, b) / spacing))
    for i in range(steps + 1):
        t = i / steps
        yield a[0] + t*(b[0]-a[0]), a[1] + t*(b[1]-a[1])


def directed_deviation(source, target):
    buckets = defaultdict(list)
    def cell(x, y):
        return math.floor(x / 8), math.floor(y / 8)
    for line in target:
        for a, b in zip(line, line[1:]):
            vx, vy = b[0] - a[0], b[1] - a[1]
            segment = (a[0], a[1], vx, vy, vx*vx + vy*vy)
            for key in {cell(x, y) for x, y in samples(a, b, 4)}:
                buckets[key].append(segment)
    maximum = 0.
    for line in source:
        for a, b in zip(line, line[1:]):
            for x, y in samples(a, b, 1):
                cx, cy = cell(x, y)
                best = math.inf
                for i in range(cx-1, cx+2):
                    for j in range(cy-1, cy+2):
                        for px, py, vx, vy, vv in buckets.get((i, j), ()):
                            dx, dy = x-px, y-py
                            t = max(0., min(1., (dx*vx + dy*vy) / vv)) if vv else 0.
                            best = min(best, (dx-t*vx)**2 + (dy-t*vy)**2)
                maximum = max(maximum, best)
    return math.sqrt(maximum)


def compare_sample(reference, candidate, sample, root):
    runs = []
    for exe, name in ((reference, "reference"), (candidate, "candidate")):
        output = root / (name + ".lsv")
        start = perf_counter()
        subprocess.run([exe, sample, output], check=True)
        runs.append((perf_counter() - start, strokes(output)))
    (old_time, old), (new_time, new) = runs
    assert connectivity(old) == connectivity(new), f"{sample}: endpoints or branch connectivity changed"
    deviation = max(directed_deviation(old, new), directed_deviation(new, old))
    print(f"{sample.name}: {old_time:.2f}s -> {new_time:.2f}s; "
          f"{len(old)} -> {len(new)} paths; maximum sampled curve distance {deviation:.6f} source pixels")
    assert deviation < .25, f"{sample}: curves differed by more than a quarter pixel"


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
