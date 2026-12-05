"""Optional Vulkan image-network stages. The deployed C API is part of raster-lines."""
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

def weights_path(method):
    if method == "StylosInvolution64":
        from dotenv import dotenv_values
        root = Path(os.environ["STYLOS_INVOLUTION_ROOT"]).resolve() / "main"
        name = os.environ.get("CENTERLINE_MODEL") or dotenv_values(root / "config.env")["CENTERLINE_MODEL"]
        return (root / name).resolve()
    root = Path(os.environ["STYLOS_DEEP_SKETCH_ROOT"]).resolve() / "pretrained"
    light = all((root / name).is_file() for name in ("udf_light.pth", "ndc_light.pth"))
    return root / ("udf_light.pth" if light else "udf_full.pth")

def model_directory(method):
    return Path(os.environ.get("STYLOS_NEURAL_MODELS", Path(os.environ["LOCALAPPDATA"]) / "RETAS" / "RasterModels")) / method

def signature(path):
    with path.open("rb") as stream:
        digest = hashlib.sha256()
        for block in iter(lambda: stream.read(1048576), b""):
            digest.update(block)
        return digest.hexdigest()

class VulkanImageNetwork:
    def __init__(self, folder):
        import numpy as np
        self.np = np
        dll = os.environ.get("STYLOS_NCNN_DLL") or Path(__file__).resolve().parent / ".stylos-plugins/active/raster-lines/native/ncnn.dll"
        self.dll = C.CDLL(str(dll))
        ptr, i, s = C.c_void_p, C.c_int, C.c_char_p
        def bind(name, result, *args):
            fn = getattr(self.dll, "ncnn_" + name)
            fn.restype, fn.argtypes = result, args
            setattr(self, name, fn)
        bind("net_create", ptr)
        bind("net_destroy", None, ptr)
        bind("net_get_option", ptr, ptr)
        for name in ("use_vulkan_compute", "use_fp16_storage", "use_fp16_packed", "use_fp16_arithmetic", "num_threads"):
            bind("option_set_" + name, None, ptr, i)
        bind("option_get_use_vulkan_compute", i, ptr)
        bind("net_load_param_memory", i, ptr, s)
        bind("net_load_model_memory", C.c_size_t, ptr, ptr)
        bind("mat_create_3d", ptr, i, i, i, ptr)
        bind("mat_destroy", None, ptr)
        bind("mat_get_channel_data", ptr, ptr, i)
        for axis in "whc":
            bind("mat_get_" + axis, i, ptr)
        bind("extractor_create", ptr, ptr)
        bind("extractor_destroy", None, ptr)
        bind("extractor_input", i, ptr, s, ptr)
        bind("extractor_extract", i, ptr, s, C.POINTER(ptr))
        self.net = self.net_create()
        opt = self.net_get_option(self.net)
        self.option_set_use_vulkan_compute(opt, 1)
        self.option_set_num_threads(opt, 2)
        for name in ("storage", "packed", "arithmetic"):
            getattr(self, "option_set_use_fp16_" + name)(opt, 0)
        self.weights = C.create_string_buffer((folder / "image.bin").read_bytes())
        if self.net_load_param_memory(self.net, (folder / "image.param").read_bytes()) or not self.net_load_model_memory(self.net, self.weights):
            self.close()
            raise RuntimeError("Cannot load the converted image network")
        if not self.option_get_use_vulkan_compute(opt):
            self.close()
            raise RuntimeError("Vulkan inference is unavailable")
        self.outputs = json.loads((folder / "model.json").read_text())["outputs"]

    def close(self):
        if self.net:
            self.net_destroy(self.net)
            self.net = None
            # Explicit device destruction precedes process and driver teardown on Windows.
            destroy = getattr(self.dll, "?destroy_gpu_instance@ncnn@@YAXXZ")
            destroy.argtypes, destroy.restype = [], None
            destroy()

    def __call__(self, tensor):
        import torch
        array = self.np.ascontiguousarray(tensor.detach().cpu().numpy(), dtype=self.np.float32)
        if array.ndim != 4 or array.shape[0] != 1:
            raise ValueError("Expected one NCHW image")
        _, channels, height, width = array.shape
        mat = self.mat_create_3d(width, height, channels, None)
        ex = self.extractor_create(self.net)
        try:
            for c in range(channels):
                C.memmove(self.mat_get_channel_data(mat, c), array[0, c].ctypes.data, width * height * 4)
            if self.extractor_input(ex, b"in0", mat):
                raise RuntimeError("ncnn rejected the image")
            tensors = []
            for i in range(self.outputs):
                out = C.c_void_p()
                try:
                    if self.extractor_extract(ex, ("out%d" % i).encode(), C.byref(out)) or not out:
                        raise RuntimeError("Vulkan output extraction failed")
                    w, h, c = self.mat_get_w(out), self.mat_get_h(out), self.mat_get_c(out)
                    data = self.np.empty((1, c, h, w), dtype="float32")
                    for k in range(c):
                        C.memmove(data[0, k].ctypes.data, self.mat_get_channel_data(out, k), w * h * 4)
                    tensors.append(torch.from_numpy(data))
                finally:
                    if out:
                        self.mat_destroy(out)
            return tensors
        finally:
            self.extractor_destroy(ex)
            self.mat_destroy(mat)

def prepare_vulkan(method):
    """Export the user's trained image stage; accept it only after numerical parity."""
    import shutil
    import torch
    path = weights_path(method)
    target = model_directory(method)
    target.mkdir(parents=True, exist_ok=True)
    if method == "StylosInvolution64":
        net = torch.jit.load(str(path), map_location="cpu").eval()
    else:
        from types import SimpleNamespace
        import argparse
        root = Path(os.environ["STYLOS_DEEP_SKETCH_ROOT"]).resolve()
        sys.path.insert(0, str(root))
        from network.keypoint import PyramidalNet
        with torch.serialization.safe_globals([argparse.Namespace, SimpleNamespace]):
            state = torch.load(path, map_location="cpu", weights_only=True)
        opts = state["param"]
        if not isinstance(opts, dict):
            opts = vars(opts)
        base = PyramidalNet(n_classes=6, up_scale=opts["up_scale"],
                            hourglass_channels=opts.get("hourglass_channels",96),
                            hourglass_input_channels=opts.get("hourglass_input_channels",64),
                            downsample_depth=opts.get("downsample_depth",3),
                            cardinality=opts.get("cardinality",False)).eval()
        base.load_state_dict(state["model_state_dict"])
        class Heads(torch.nn.Module):
            def __init__(self, model):
                super().__init__()
                self.model = model
            def forward(self, x):
                topo, heads = self.model.forward_with_downscale_outs(x)
                return (topo, *heads)
        net = Heads(base).eval()
    torch.set_num_threads(2)
    torch.manual_seed(41)
    example = torch.rand(1, 1, 64, 64)
    with torch.inference_mode(), tempfile.TemporaryDirectory(dir=target) as temp:
        work = Path(temp)
        if isinstance(net, torch.jit.ScriptModule):
            net.save(str(work / "image.pt"))
        else:
            torch.jit.trace(net, example).save(str(work / "image.pt"))
        import pnnx
        executable = next(Path(pnnx.__file__).parent.rglob("pnnx.exe"))
        subprocess.run([executable, "image.pt", "inputshape=[1,1,64,64]",
                        "inputshape2=[1,1,96,128]", "fp16=0"], cwd=work, check=True)
        for ext in ("param","bin"):
            (work / ("image.ncnn." + ext)).rename(work / ("image." + ext))
        meta = {"sha256": signature(path), "outputs": 1 if method == "StylosInvolution64" else 6}
        (work / "model.json").write_text(json.dumps(meta))
        compiled = VulkanImageNetwork(work)
        try:
            for shape in [(64,64),(96,128)]:
                sample = torch.rand(1,1,*shape)
                reference = net(sample)
                if isinstance(reference, torch.Tensor):
                    reference = (reference,)
                actual = compiled(sample)
                for a, b in zip(actual, reference, strict=True):
                    torch.testing.assert_close(a,b,atol=5e-4,rtol=2e-3)
        finally:
            compiled.close()
        for name in ("image.bin","image.param","model.json"):
            os.replace(work / name, target / name)

def selected_network(method):
    if os.environ.get("STYLOS_RASTER_DEVICE", "cpu").lower() != "vulkan":
        return None
    folder = model_directory(method)
    if not (folder / "model.json").is_file():
        raise RuntimeError("Prepare the Vulkan model or select CPU in Stylos preferences")
    if json.loads((folder / "model.json").read_text())["sha256"] != signature(weights_path(method)):
        raise RuntimeError("The Vulkan model does not match the configured weights")
    return VulkanImageNetwork(folder)
