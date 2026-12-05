"""Check coloured line centering across tile seams beside a filled region."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from PIL import Image, ImageDraw
from verify_raster_lines import strokes, samples


def check(exe):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, dest = root / "paint.bmp", root / "lines.lsv"
        page = Image.new("RGB", (600, 160), "white")
        page.save(src)
        subprocess.run([exe, src, dest], check=True)
        assert not strokes(dest)
        pen = ImageDraw.Draw(page)
        pen.rectangle((20, 65, 568, 101), fill=(251, 186, 201))
        pen.line((16, 64, 577, 64), fill=(207, 39, 56), width=2)
        page.save(src)
        subprocess.run([exe, src, dest], check=True)
        points = [
            point
            for path in strokes(dest)
            for a, b in zip(path, path[1:])
            for point in samples(a, b, 0.5)
        ]
        known = set(range(26, 560))
        hit = {round(x) for x, y in points if abs(y - 65) <= 2}
        assert (
            len(hit & known) / len(known) > 0.98
        ), "Interrupted or displaced red stroke"
        false = {round(x) for x, y in points if 26 < x < 560 and 70 < y < 105}
        assert len(false) < len(known) * 0.02, "Traced broad pink paint as thin ink"
        print("Blank page and cross-tile red stroke over pink paint passed")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("worker", type=Path)
    check(p.parse_args().worker.resolve())
