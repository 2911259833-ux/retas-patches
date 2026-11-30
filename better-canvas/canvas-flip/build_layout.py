"""Link the view-state update into the original Stylos 2.6.0 setter."""
import json
import subprocess


def prepare(folder, zig, work, members):
    site = json.loads((folder / "host-layout.json").read_bytes())
    start = int(site["rva"], 0)
    original = bytes.fromhex(" ".join(site["expected"]))
    obj = work / "flip.o"
    output = work / "flip.bin"
    # All transfers are PC-relative. Link at zero so section alignment cannot
    # move the entry away from the unaligned host instruction we replace.
    symbols = [f"--defsym={name}={int(site[name], 0) - start}"
               for name in ("rebuild", "finish", "display_angle")]
    subprocess.run([zig, "cc", "-target", "x86-freestanding-none", "-c", "-g0",
                    folder / "flip.S", "-o", obj], check=True)
    subprocess.run([zig, "ld.lld", "-m", "elf_i386", "--oformat=binary",
                    "-Ttext", "0", "-e", "entry", *symbols, obj, "-o", output],
                   check=True)
    code = output.read_bytes()
    if not 0 < len(code) <= len(original) == int(site["rebuild"], 0) - start:
        raise ValueError("Canvas flip code does not fit the native setter")
    members["original.bin"] = original
    members["flip.bin"] = code.ljust(len(original), b"\x90")
    return dict(edits=[dict(rva=start, expected="original.bin", data="flip.bin")])
