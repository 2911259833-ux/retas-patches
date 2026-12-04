"""x64 recognition entry point. Coordinates in LSV1 are document pixels."""
import os
from pathlib import Path
import runpy
import struct
import subprocess
import sys
import tempfile

def write_lines(output, strokes, offset=(0, 0)):
    import numpy as np
    count = total = 0
    with output.open("wb") as stream:
        stream.write(b"LSV1\0\0\0\0")
        for stroke in strokes:
            points = np.asarray(stroke, dtype="<f8").reshape(-1, 2)
            if len(points) < 2:
                continue
            total += len(points)
            if total > 1_000_000 or not np.isfinite(points).all():
                raise ValueError("Invalid recognizer geometry")
            stream.write(struct.pack("<I", len(points)))
            stream.write(np.asarray(points + offset, dtype="<f8").tobytes())
            count += 1
        stream.seek(4)
        stream.write(struct.pack("<I", count))

def svg_lines(svg, size):
    from svgpathtools import Document
    import numpy as np
    import xml.etree.ElementTree as ET
    root = ET.parse(svg).getroot()
    box = root.get("viewBox")
    if box:
        x, y, w, h = map(float, box.replace(",", " ").split())
    else:
        x = y = 0
        w, h = (float(root.get(k, str(v)).removesuffix("px")) for k, v in zip(("width", "height"), size))
    scale = np.array([size[0] / w, size[1] / h])
    for path in Document(str(svg)).paths():
        for part in path.continuous_subpaths():
            points = []
            for segment in part:
                n = max(1, int(np.ceil(segment.length() * max(scale) / 2)))
                if n > 100000:
                    raise ValueError("Curve exceeds sample limit")
                for i in range(n):
                    p = segment.point(i / n)
                    points.append((p.real, p.imag))
            if points:
                points.append((part.end.real, part.end.imag))
                yield (np.array(points) - (x, y)) * scale

def involution(image, out, network):
    # The author CLI plots the routed strokes with Matplotlib. Capture the
    # same output arrays before the SVG backend converts them to figure units.
    main = Path(os.environ["STYLOS_INVOLUTION_ROOT"]).resolve() / "main"
    sys.path.insert(0, str(main))
    os.chdir(main)
    import plotutils.plotutils as plot
    if network:
        import centerline
        centerline.load_model = lambda: lambda image: network(image)[0]
    strokes = []
    def capture(ax, lines, *args, **kwargs):
        strokes.extend(line.reshape(-1, 2).copy() for line in lines)
    plot.plot_polylines = capture
    sys.argv = [str(main / "main.py"), str(image), "-o", str(out), "--deg3", "--sharp"]
    runpy.run_path(str(main / "main.py"), run_name="__main__")
    if not list(out.rglob("*_result_linenoise0.svg")):
        raise RuntimeError("Involution pipeline did not finish")
    return strokes

def recognize(method, source, output):
    if struct.calcsize("P") != 8:
        raise RuntimeError("Recognition requires 64-bit Python")
    from PIL import Image, ImageChops
    with Image.open(source) as loaded:
        gray = loaded.convert("L")
    bounds = ImageChops.invert(gray).getbbox()
    if not bounds:
        write_lines(output, [])
        return
    # Preserve pixel scale and supply blank context for strokes at page edges.
    left, top, right, bottom = bounds
    gray = gray.crop(bounds)
    padded = Image.new("L", (max(64, gray.width + 32), max(64, gray.height + 32)), 255)
    padded.paste(gray, (16, 16))
    with tempfile.TemporaryDirectory(dir=source.parent) as temp:
        work = Path(temp)
        inputs, out = work / "input", work / "output"
        inputs.mkdir()
        out.mkdir()
        image = inputs / "ink.png"
        padded.save(image)
        if method == "StylosDeepSketch64":
            root = Path(os.environ["STYLOS_DEEP_SKETCH_ROOT"]).resolve()
            sys.path.insert(0, str(root))
            os.chdir(root)
            from network.keypoint import PyramidalNet
            import dataset.preprocess as previews
            # The CLI rasterizes the finished SVG solely for a diagnostic PNG.
            # Its documented empty-preview path avoids an Inkscape subprocess.
            previews.svg_to_numpy = lambda *args, **kwargs: None
            backend = selected_network(method)
            if backend:
                def forward(self, image):
                    topology, *heads = backend(image)
                    return topology, heads
                PyramidalNet.forward_with_downscale_outs = forward
            udf = weights_path(method)
            ndc = udf.with_name(udf.name.replace("udf_", "ndc_"))
            sys.argv = ["predict_s1.py", "--input", str(inputs), "--output", str(out), "--device", "cpu",
                        "--model_udf", str(udf), "--model_ndc", str(ndc), "--refine"]
            try:
                runpy.run_path(str(root / "predict_s1.py"), run_name="__main__")
            finally:
                if backend:
                    backend.close()
            found = list(out.rglob("*_final.svg"))
            if len(found) != 1:
                raise RuntimeError("Deep Sketch did not emit the final vectorization")
            strokes = svg_lines(found[0], padded.size)
        elif method == "StylosInvolution64":
            backend = selected_network(method)
            try:
                strokes = involution(image, out, backend)
            finally:
                if backend:
                    backend.close()
        else:
            raise ValueError("Unknown recognition method")
        write_lines(output, strokes, (left - 16, top - 16))

if __name__ == "__main__":
    if sys.argv[1] == "--prepare-vulkan":
        prepare_vulkan(Path(__file__).stem)
    else:
        recognize(sys.argv[1], Path(sys.argv[2]).resolve(), Path(sys.argv[3]).resolve())
