"""Compare two Windows motion workers using the same saved sheet and empty caches."""
import argparse
import hashlib
import re
import struct
import subprocess
import tempfile
import time
import zlib
from pathlib import Path


def snapshot(cache):
    files = {}
    for file in cache.iterdir():
        if file.suffix not in (".map", ".frm"):
            continue
        data = file.read_bytes()
        if file.suffix == ".map":
            digest, payload = data[:32], data[32:]
            if len(payload) % 4 or hashlib.sha256(payload).digest() != digest:
                raise ValueError(f"Invalid exposure map: {file.name}")
            files[file.name] = digest
        elif file.suffix == ".frm":
            magic, width, height, size, digest = struct.unpack_from("<4I32s", data)
            payload = data[48:]
            if size != len(payload):
                raise ValueError(f"Truncated frame: {file.name}")
            if magic == 0x34525053:
                import lz4.block
                if hashlib.sha256(payload).digest() != digest:
                    raise ValueError(f"Invalid playback checksum: {file.name}")
                pixels = lz4.block.decompress(payload, uncompressed_size=4 * width * height)
            elif magic == 0x5A525053:
                pixels = zlib.decompress(payload)
                if hashlib.sha256(pixels).digest() != digest:
                    raise ValueError(f"Invalid pixel checksum: {file.name}")
            else:
                raise ValueError(f"Unknown frame encoding: {file.name}")
            if len(pixels) != 4 * width * height:
                raise ValueError(f"Invalid frame dimensions: {file.name}")
            files[file.name] = (width, height, hashlib.sha256(pixels).digest())
    return files


def run(worker, sheet, cache, prefs):
    start = time.perf_counter()
    result = subprocess.run([worker, sheet, cache, prefs], capture_output=True, check=True)
    elapsed = time.perf_counter() - start
    output = result.stdout.decode(errors="replace")
    summary = re.search(r"Rendered (\d+) of (\d+) distinct exposures using (\d+) threads", output)
    if summary is None or int(summary[1]) == 0 or int(summary[1]) != int(summary[2]):
        raise ValueError(f"{worker}: incomplete render\n{result.stderr.decode(errors='replace')}")
    files = snapshot(cache)
    frames = {int(n): files[name] for n, name in re.findall(r"^Frame (\d+) (w-[a-f0-9]{64}\.frm)\s*$", output, re.M)}
    if len(frames) != int(summary[1]):
        raise ValueError("Cache does not contain every reported exposure")
    return frames, elapsed, summary.group()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("baseline", "candidate", "sheet", "preferences"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        results = []
        for label in ("baseline", "candidate"):
            worker = getattr(args, label).resolve(strict=True)
            files, elapsed, summary = run(worker, args.sheet.resolve(strict=True),
                                          Path(temp) / label, args.preferences.resolve(strict=True))
            print(f"{label}: {elapsed:.2f}s, {summary}", flush=True)
            results.append((files, elapsed))
        if results[0][0] != results[1][0]:
            raise SystemExit("Exposure numbers, dimensions or pixel digests differ")
        print(f"Identical exposure pixels. Speedup {results[0][1] / results[1][1]:.2f}x")


if __name__ == "__main__":
    main()
