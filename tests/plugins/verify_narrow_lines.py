"""A nearby separate dash and a real attached tip must survive the narrow worker."""

import argparse
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from PIL import Image, ImageDraw
from verify_raster_lines import strokes


def check(worker):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for separate in (False, True):
            im = Image.new("RGB", (160, 160), "white")
            draw = ImageDraw.Draw(im)
            draw.line((39, 76, 121, 84), fill="#191919")
            draw.line((39, 84, 121, 76), fill="#191919")
            if separate:
                draw.line((60, 73, 64, 73), fill="black", width=2)
            else:
                draw.line((105, 78, 105, 73), fill="black")
            im.save(root / "page.bmp")
            subprocess.run(
                [worker, root / "page.bmp", root / "curves.lsv", "--cpu"], check=True
            )
            lines = [np.array(p) for p in strokes(root / "curves.lsv")]
            tips = np.concatenate([line[[0, -1]] for line in lines])
            if separate:
                assert any(
                    np.linalg.norm(line[0] - [60.5, 73.5]) < 2
                    and np.linalg.norm(line[-1] - [64, 73.5]) < 2
                    or np.linalg.norm(line[-1] - [60.5, 73.5]) < 2
                    and np.linalg.norm(line[0] - [64, 73.5]) < 2
                    for line in lines
                )
            else:
                assert np.linalg.norm(tips - [105.5, 73.5], axis=1).min() < 1.75
    print("Detached dash and attached short-arm endpoint preserved")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worker", type=Path)
    check(parser.parse_args().worker.resolve())
