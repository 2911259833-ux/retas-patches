"""Compare ncnn keypoint precision on Windows, including per-process GPU engine counters."""

import argparse
import ctypes as C
import ctypes.wintypes as W
import json
import os
import statistics
import subprocess
import sys
import time
from pathlib import Path
import numpy as np
import cv2

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument(
    "--ncnn-bin", type=Path, required=True, help="ncnn SDK x64/bin directory"
)
parser.add_argument(
    "--output",
    type=Path,
    required=True,
    help="Directory for measured heatmaps and statistics",
)
parser.add_argument(
    "--samples",
    type=Path,
    required=True,
    help="N x H x W normalized float32 .npy, H and W multiples of eight",
)
parser.add_argument(
    "--int8-model", type=Path, help="Calibrated ncnn .param with matching .bin"
)
parser.add_argument("--model-dir", type=Path, required=True, help="Directory containing the reference keypoints.param and keypoints.bin")
parser.add_argument("--worker", type=int, help=argparse.SUPPRESS)
args = parser.parse_args()
d = args.output.resolve()
d.mkdir(parents=True, exist_ok=True)
src = args.model_dir.resolve()
nc = args.ncnn_bin.resolve() / "ncnn.dll"
cases = [
    ("cpu1", "cpu", 1, "fp32", 1),
    ("cpu2", "cpu", 2, "fp32", 1),
    ("cpu4", "cpu", 4, "fp32", 1),
    ("cpu4-unpacked", "cpu", 4, "fp32", 0),
    ("cpu4-f16weights", "cpu", 4, "fp16w", 1),
    ("cpu4-int8", "cpu", 4, "int8", 1),
    ("vk-fp32", "vk", 4, "fp32", 1),
    ("vk-fp16s", "vk", 4, "fp16s", 1),
    ("vk-fp16a", "vk", 4, "fp16a", 1),
    ("vk-int8", "vk", 4, "int8", 1),
]


def run(case):
    tag, dev, threads, fmt, pack = case
    directory = os.add_dll_directory(str(nc.parent))
    lib = C.CDLL(str(nc))
    P = C.c_void_p
    I = C.c_int
    S = C.c_char_p

    def fun(name, ret, *args):
        a = getattr(lib, "ncnn_" + name)
        a.restype = ret
        a.argtypes = list(args)
        return a

    net = fun("net_create", P)()
    opt = fun("net_get_option", P, P)(net)
    for key, val in [
        ("num_threads", threads),
        ("use_packing_layout", pack),
        ("use_vulkan_compute", dev == "vk"),
        ("use_fp16_packed", fmt in ("fp16s", "fp16a")),
        ("use_fp16_storage", fmt in ("fp16s", "fp16a")),
        ("use_fp16_arithmetic", fmt == "fp16a"),
        ("use_int8_packed", fmt == "int8"),
        ("use_int8_storage", fmt == "int8"),
        ("use_int8_arithmetic", fmt == "int8"),
    ]:
        fun("option_set_" + key, None, P, I)(opt, int(val))
    model = (
        args.int8_model.resolve()
        if fmt == "int8"
        else d / "f16w"
        if fmt == "fp16w"
        else src / "keypoints"
    )
    for suffix in ["param", "bin"]:
        status = fun("net_load_" + ("model" if suffix == "bin" else "param"), I, P, S)(
            net, str(model.with_suffix("." + suffix)).encode()
        )
        assert status == 0, (suffix, status)
    iname = fun("net_get_input_name", S, P, I)(net, 0)
    oname = fun("net_get_output_name", S, P, I)(net, 0)
    inp = np.ascontiguousarray(np.load(args.samples), dtype=np.float32)
    count, h, w = inp.shape
    assert count and h % 8 == 0 and w % 8 == 0
    data = fun("mat_get_data", P, P)
    channel = fun("mat_get_channel_data", P, P, I)
    make = fun("mat_create_3d", P, I, I, I, P)
    create = fun("extractor_create", P, P)
    feed = fun("extractor_input", I, P, S, P)
    get = fun("extractor_extract", I, P, S, C.POINTER(P))
    destroy = fun("extractor_destroy", None, P)
    drop = fun("mat_destroy", None, P)
    output = np.empty((count, 4, h, w), np.float32)

    def forward(image, idx):
        ten = make(w, h, 1, None)
        C.memmove(data(ten), image.ctypes.data, image.nbytes)
        ext = create(net)
        res = P()
        assert feed(ext, iname, ten) == 0 and get(ext, oname, C.byref(res)) == 0
        assert (
            fun("mat_get_elemsize", C.c_size_t, P)(res) == 4
            and fun("mat_get_elempack", I, P)(res) == 1
        )
        for k in range(4):
            C.memmove(output[idx, k].ctypes.data, channel(res, k), 4 * w * h)
        drop(res)
        destroy(ext)
        drop(ten)

    forward(inp[0], 0)
    (d / (tag + ".start")).touch()
    times = []
    start = time.perf_counter()
    cpu = time.process_time()
    for it in range(3):
        for i, a in enumerate(inp):
            t = time.perf_counter()
            forward(a, i)
            times.append(time.perf_counter() - t)
    elapsed = time.perf_counter() - start
    cpu = (time.process_time() - cpu) / elapsed
    (d / (tag + ".done")).touch()
    np.save(d / (tag + ".npy"), output)
    (d / (tag + ".json")).write_text(
        json.dumps(dict(ms=1000 * statistics.median(times), total=elapsed, cpu=cpu))
    )
    fun("net_destroy", None, P)(net)
    if dev == "vk":
        release = getattr(lib, "?destroy_gpu_instance@ncnn@@YAXXZ", None)
        if release:
            release()


def gpu_meter(pid, tag):
    pdh = C.WinDLL("pdh")
    qhandle = C.c_void_p()
    ctr = C.c_void_p()

    class Val(C.Structure):
        _fields_ = [("status", W.DWORD), ("value", C.c_double)]

    class Item(C.Structure):
        _fields_ = [("name", W.LPWSTR), ("val", Val)]

    result = []
    status = pdh.PdhOpenQueryW(None, 0, C.byref(qhandle))
    if not status:
        status = pdh.PdhAddEnglishCounterW(
            qhandle, r"\GPU Engine(*)\Utilization Percentage", 0, C.byref(ctr)
        )
    if status:
        return None, hex(status & 0xFFFFFFFF)
    pdh.PdhCollectQueryData(qhandle)

    def sample():
        pdh.PdhCollectQueryData(qhandle)
        size = W.DWORD()
        cnt = W.DWORD()
        pdh.PdhGetFormattedCounterArrayW(ctr, 0x200, C.byref(size), C.byref(cnt), None)
        if not size.value:
            return {}
        buf = C.create_string_buffer(size.value)
        if pdh.PdhGetFormattedCounterArrayW(
            ctr, 0x200, C.byref(size), C.byref(cnt), buf
        ):
            return {}
        tab = C.cast(buf, C.POINTER(Item))
        v = {}
        for i in range(cnt.value):
            row = tab[i]
            if row.name.startswith(f"pid_{pid}_") and row.val.status in (0, 1):
                v[row.name] = max(0, min(100, row.val.value))
        return v

    return (qhandle, sample), None


def peaks(a):
    out = []
    for sample in a:
        heat = sample[0]
        xy = (heat > 0.5) & (heat >= cv2.dilate(heat, np.ones((3, 3), np.uint8)))
        xy[[0, -1], :] = 0
        xy[:, [0, -1]] = 0
        out.append(
            [
                (int(y), int(x), int(sample[1:, y, x].argmax()))
                for y, x in zip(*np.where(xy))
            ]
        )
    return out


def match(ref, cur):
    tp = 0
    for a, b in zip(ref, cur):
        used = set()
        for y, x, k in a:
            ds = [
                ((yy - y) ** 2 + (xx - x) ** 2, i)
                for i, (yy, xx, kk) in enumerate(b)
                if i not in used and kk == k and (yy - y) ** 2 + (xx - x) ** 2 <= 4
            ]
            if ds:
                used.add(min(ds)[1])
                tp += 1
    return (tp, sum(map(len, ref)), sum(map(len, cur)))


if args.worker is not None:
    run(cases[args.worker])
    sys.exit()
subprocess.run(
    [
        nc.parent / "ncnnoptimize.exe",
        src / "keypoints.param",
        src / "keypoints.bin",
        d / "f16w.param",
        d / "f16w.bin",
        "65536",
    ],
    stdout=subprocess.DEVNULL,
    stderr=subprocess.DEVNULL,
    check=True,
)
for i, case in enumerate(cases):
    tag = case[0]
    if case[3] == "int8" and args.int8_model is None:
        continue
    for ext in ["start", "done"]:
        (d / (tag + "." + ext)).unlink(missing_ok=True)
    with (d / (tag + ".log")).open("w") as f:
        p = subprocess.Popen(
            [sys.executable, __file__, *sys.argv[1:], "--worker", str(i)],
            stdout=f,
            stderr=f,
        )
    meter, err = gpu_meter(p.pid, tag)
    samples = []
    engines = set()
    while p.poll() is None:
        if meter:
            vals = meter[1]()
            if (
                (d / (tag + ".start")).exists()
                and not (d / (tag + ".done")).exists()
                and vals
            ):
                samples.append(max(vals.values()))
                engines.update(
                    k.split("engtype_")[-1] for k, v in vals.items() if v > 0
                )
        time.sleep(0.20)
    if meter:
        C.windll.pdh.PdhCloseQuery(meter[0])
    if p.returncode:
        raise RuntimeError(f"{tag} failed with status {p.returncode}. See {tag}.log")
    meta = json.loads((d / (tag + ".json")).read_text())
    a = np.load(d / (tag + ".npy"))
    ref = np.load(d / "cpu1.npy")
    meta.update(
        gpu_mean=np.mean(samples) if samples else None,
        gpu_peak=max(samples, default=None),
        gpu_samples=len(samples),
        err=err,
        engines=sorted(engines),
        mae=float(abs(a - ref).mean()),
        match=match(peaks(ref), peaks(a)),
    )
    (d / (tag + ".summary")).write_text(json.dumps(meta))
    print(tag, meta, flush=True)
