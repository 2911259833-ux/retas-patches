"""Link the headless native preview worker from the user's verified Stylos image."""
import hashlib
import struct

import pefile
from delta import transition


def worker_image(original):
    data = bytearray(original)
    with pefile.PE(data=original) as pe:
        # In the headless image the editor's network-import descriptor is
        # unused. Reuse its loader-managed thunk, without changing any PE
        # headers or the interactive host's imports.
        lib = next(d for d in pe.DIRECTORY_ENTRY_IMPORT if d.dll.lower() == b"wininet.dll")
        first = lib.imports[0]
        if (lib.struct.Name, lib.struct.OriginalFirstThunk,
                first.hint_name_table_rva, first.name) != (
                0x6606e8, 0x65f8f0, 0x6606c2, b"InternetSetOptionA"):
            raise ValueError("Unsupported worker import layout")
        def edit(rva, replacement):
            off = pe.get_offset_from_rva(rva)
            data[off:off+len(replacement)] = replacement
        edit(lib.struct.Name, b"CelSave.dll\0")
        edit(first.hint_name_table_rva, b"\0\0CelWorkerMain\0")
        edit(lib.struct.OriginalFirstThunk+4, bytes(4))
        entry = pe.get_offset_from_rva(0x17f60)
        if data[entry:entry+6] != bytes.fromhex("8b44240450e8"):
            raise ValueError("Unsupported editor entry")
        edit(0x17f60, b"\xff\x25" + struct.pack("<I", first.address))
    return bytes(data)


def prepare(images):
    variants = ["chs", "chs-laa"]
    if (images.refs / "precanvas" / "base.exe").is_file():
        variants.append("precanvas")
    for variant in variants:
        original = images.reference(variant, "base").read_bytes()
        delta = transition(original, worker_image(original))
        key = "patches/" + hashlib.sha256(delta).hexdigest() + ".bin"
        images.members[key] = delta
        boot = images.linked(variant, "base").read_bytes()
        images.layout["variants"][hashlib.sha256(boot).hexdigest()] = dict(
            images=[dict(image="StylosSaveWorker.exe",delta=key)])
