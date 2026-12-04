"""Measure cold worker processes, with identical input and byte-for-byte output checks."""

import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import random
import re
import statistics
import subprocess
import tempfile
import time


def compare_geometry(bitmap, previous, current):
    import sys
    import cv2
    import numpy as np
    from PIL import Image

    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from verify_raster_lines import strokes

    with Image.open(bitmap) as image:
        width, height = image.size
    masks = []
    for file in (previous, current):
        curves = strokes(file)
        mask = np.zeros((height * 2, width * 2), np.uint8)
        for line in curves:
            xy = np.rint((np.asarray(line) - 0.5) * 2).astype(np.int32)
            cv2.polylines(mask, [xy], False, 1)
        masks.append(mask)
        print(file.name, len(curves), "paths,", sum(map(len, curves)), "points")
    for name, source, target in (
        ("reference to fast", *masks),
        ("fast to reference", *reversed(masks)),
    ):
        if not source.any():
            print(name, "no source paths")
            continue
        distances = (
            cv2.distanceTransform(1 - target, cv2.DIST_L2, cv2.DIST_MASK_PRECISE)[
                source != 0
            ]
            / 2
        )
        print(
            name,
            {px: round(100 * float(np.mean(distances <= px)), 2) for px in (1, 2, 3)},
        )


def benchmark(exe, bitmap, repeats, reference=None):
    cases = [(isa, n) for isa in ("generic", "avx2", "avx512") for n in (1, 2, 4)]
    values = {case: [] for case in cases}
    runs = cases * repeats
    random.Random(101).shuffle(runs)
    unavailable = set()
    baseline = None
    with tempfile.TemporaryDirectory() as directory:
        out = Path(directory) / "drawing.lsv"
        for case in runs:
            isa, threads = case
            if isa in unavailable:
                continue
            env = dict(
                os.environ,
                STYLOS_FAST_PROFILE="1",
                STYLOS_FAST_ISA=isa,
                STYLOS_RASTER_THREADS=str(threads),
            )
            start = time.perf_counter()
            with subprocess.Popen(
                [exe, bitmap, out],
                env=env,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
                text=True,
            ) as proc:
                _, stderr = proc.communicate()
                ticks = [ctypes.c_uint64() for _ in range(4)]
                if not ctypes.windll.kernel32.GetProcessTimes(
                    ctypes.c_void_p(int(proc._handle)),
                    *(ctypes.byref(v) for v in ticks),
                ):
                    raise ctypes.WinError()
            elapsed = (time.perf_counter() - start) * 1000
            if proc.returncode and "instruction set unavailable" in stderr:
                unavailable.add(isa)
                print(isa, "unavailable")
                continue
            if proc.returncode:
                raise RuntimeError(stderr)
            digest = hashlib.sha256(out.read_bytes()).digest()
            if baseline is None:
                baseline = digest
            assert digest == baseline, case
            stages = {
                k: float(t)
                for k, t in re.findall(r"^(\w+) ([0-9.]+) ms$", stderr, re.MULTILINE)
            }
            values[case].append(
                dict(
                    wall=elapsed,
                    cpu_cores=(ticks[2].value + ticks[3].value) / 10000 / elapsed,
                    **stages,
                )
            )
        if reference:
            compare_geometry(bitmap, reference, out)
    for case, samples in values.items():
        if samples:
            print(
                *case,
                {
                    k: round(statistics.median(s[k] for s in samples), 2)
                    for k in samples[0]
                },
            )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("bitmap", type=Path)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument(
        "--reference",
        type=Path,
        help="Compare geometry with an existing full-page LSV1",
    )
    args = parser.parse_args()
    benchmark(
        args.exe.resolve(strict=True),
        args.bitmap.resolve(strict=True),
        args.repeats,
        args.reference,
    )
