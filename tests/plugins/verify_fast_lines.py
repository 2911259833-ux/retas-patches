"""Exercise the installed fast x64 worker on known geometry and optional CPU ISAs."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from PIL import Image, ImageDraw
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from verify_raster_lines import strokes, connectivity


def verify(exe):
    with tempfile.TemporaryDirectory() as directory:
        source = Path(directory) / "layer.bmp"
        output = source.with_suffix(".lsv")

        def run(image, isa="generic", threads=1):
            image.save(source)
            env = dict(
                os.environ, STYLOS_FAST_ISA=isa, STYLOS_RASTER_THREADS=str(threads)
            )
            return subprocess.run([exe, source, output], env=env, capture_output=True)

        def check(image):
            run(image).check_returncode()
            return strokes(output)

        def sheet():
            return Image.new("RGB", (385, 192), "white")

        assert not check(sheet())
        for shift in (0, 13, 50):
            page = sheet()
            pen = ImageDraw.Draw(page)
            # Fix the crop origin so translating the geometry changes tile boundaries.
            pen.point((0, 0), fill="black")
            pen.line((20 + shift, 95, 280 + shift, 95), fill="black", width=3)
            pen.line((150 + shift, 15, 150 + shift, 175), fill="black", width=3)
            curves = check(page)
            assert len(connectivity(curves)) == 4, curves
            ends = [p for line in curves for p in (line[0], line[-1])]
            assert max(ends.count(p) for p in ends) == 4
            assert any(abs(p[0] - 20 - shift) < 3 for p in ends)
            assert any(abs(p[0] - 280 - shift) < 3 for p in ends)

        page = sheet()
        pen = ImageDraw.Draw(page)
        pen.ellipse((12, 12, 138, 138), outline="black", width=3)
        pen.line((160, 30, 350, 30), fill=(233,) * 3)
        pen.line((160, 35, 350, 35), fill="black")
        pen.line((160, 85, 225, 85), fill="black")
        pen.line((230, 85, 350, 85), fill="black")
        curves = check(page)
        assert len(curves) == 5 and sum(c[0] == c[-1] for c in curves) == 1
        assert any(
            min(x for x, y in c) < 162
            and max(x for x, y in c) > 349
            and all(abs(y - 30.5) < 1 for x, y in c)
            for c in curves
        )
        reference = output.read_bytes()
        for isa in ["generic", "avx2", "avx512", "auto"]:
            for threads in (1, 2, 4):
                result = run(page, isa, threads)
                if (
                    result.returncode
                    and b"instruction set unavailable" in result.stderr
                ):
                    print(f"{isa} unavailable on this CPU")
                    break
                result.check_returncode()
                assert output.read_bytes() == reference, (isa, threads)
        print(
            "Blank, faint and parallel strokes, gap, cross-tile junction, closed loop and ISA/thread equivalence passed"
        )


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("--exe", type=Path, required=True)
    verify(args.parse_args().exe.resolve(strict=True))
