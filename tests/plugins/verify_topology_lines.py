"""Exercise the worker graph contract, partial matching and one-copy corridor output."""

import argparse
import json
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from verify_raster_lines import strokes


def run(worker, root, image, name):
    source = root / (name + ".bmp")
    lines = root / (name + ".lsv")
    graph = root / (name + ".json")
    image.save(source)
    subprocess.run([worker, source, lines, "--topology", graph], check=True)
    data = json.loads(graph.read_text())
    assert data["version"] == 1
    edges = {row["id"]: np.array(row["points"]) for row in data["edges"]}
    armnode = {}
    for node in data["nodes"]:
        for a in node["arms"]:
            assert a not in armnode
            armnode[a] = tuple(node["at"])
            assert np.allclose(edges[a // 2][-(a % 2)], node["at"], atol=1.0e-6)
    assert len(armnode) == 2 * len(edges)
    used = set()
    for a, b in data["routing"]:
        assert a != b and a not in used and b not in used and armnode[a] == armnode[b]
        used.update((a, b))
    length = lambda line: np.linalg.norm(np.diff(line, axis=0), axis=1).sum()
    assert (
        abs(sum(map(length, edges.values())) - sum(map(length, strokes(lines)))) < 0.001
    )
    return data, strokes(lines)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("worker", type=Path)
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        worker = a.worker.resolve()
        page = Image.new("RGB", (160, 160), "white")
        g, paths = run(worker, root, page, "empty")
        assert not paths and g["nodes"] == []
        pen = ImageDraw.Draw(page)
        pen.line((27, 80, 133, 80), fill=(196, 35, 54), width=2)
        pen.line((80, 30, 80, 134), fill=(24, 96, 178), width=2)
        g, paths = run(worker, root, page, "cross")
        assert len(g["routing"]) >= 2 and any(len(n["arms"]) == 4 for n in g["nodes"])
        page = Image.new("RGB", (160, 160), "white")
        pen = ImageDraw.Draw(page)
        for points in [
            [(25, 54), (63, 79), (95, 79), (135, 102)],
            [(25, 105), (63, 79), (95, 79), (135, 56)],
        ]:
            pen.line(points, fill="black", width=2)
        g, _ = run(worker, root, page, "corridor")
        marked = [e for e in g["edges"] if e["shared_corridor"]]
        assert (
            len(marked) == 1
            and np.linalg.norm(
                np.subtract(marked[0]["points"][0], marked[0]["points"][-1])
            )
            > 20
        )
        assert all(not item["preferred_pairs"] for item in g["across_corridor"])
        print(
            "Blank graph, mutually exclusive X routing and single-copy monochrome shared span passed"
        )
