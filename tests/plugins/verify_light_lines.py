"""Check centerline geometry and the editable Gaussian span output."""

import argparse
import math
from pathlib import Path
import subprocess
import tempfile

from PIL import Image, ImageDraw

from verify_raster_lines import strokes


def verify(gaussian):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        image, output, splats = [
            root / f for f in ("page.bmp", "lines.lsv", "curve.txt")
        ]
        for shape in ("cross", "tee", "gap", "loop", "white"):
            page = Image.new("RGB", (257, 195), "white")
            pen = ImageDraw.Draw(page)
            if shape in ("cross", "tee"):
                pen.line((32, 92, 215, 92), fill="black", width=3)
                pen.line(
                    (128, 32, 128, 162 if shape == "cross" else 92),
                    fill="black",
                    width=3,
                )
            elif shape == "gap":
                for a, b in [(32, 119), (125, 215)]:
                    pen.line((a, 92, b, 92), fill="black", width=3)
            elif shape == "loop":
                pen.ellipse((32, 32, 150, 150), outline="black", width=3)
            page.save(image)
            subprocess.run([gaussian, image, output, "--splats", splats], check=True)
            paths = strokes(output)
            if shape in ("cross", "tee"):
                assert len(paths) == (4 if shape == "cross" else 3)
            elif shape == "gap":
                assert len(paths) == 2
                assert all(
                    max(p[0] for p in row) < 122 or min(p[0] for p in row) > 122
                    for row in paths
                )
            elif shape == "loop":
                assert len(paths) == 1 and paths[0][0] == paths[0][-1]
            else:
                assert not paths
            rows = [
                list(map(float, line.split()))
                for line in splats.read_text().splitlines()
                if line
            ]
            assert bool(rows) == bool(paths)
            assert all(
                len(r) == 11
                and all(map(math.isfinite, r))
                and min(r[8:10]) > 0
                and 0 < r[10] <= 1
                for r in rows
            )
    print("X/T branches, gaps, loops, blank output and Gaussian spans passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("gaussian", type=Path)
    args = parser.parse_args()
    verify(args.gaussian.resolve())
