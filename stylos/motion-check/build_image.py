def prepare(images):
    # The foreground hooks still use the original motion-linked host image.
    # The standalone renderer is a managed file, independent of the host variant.
    for variant in ("chs", "chs-laa", "precanvas"):
        images.variant(images.linked(variant, "base").read_bytes(),
                       images.linked(variant, "main").read_bytes())

    # Apply after linked variants so other modules can still recognize their
    # baseline. Dispatch player commands during the first bitmap pass as well.
    images.members["input-gate.bin"] = bytes.fromhex("75 12")
    images.members["input-dispatch.bin"] = bytes.fromhex("eb 12")
    images.layout["edits"] = [dict(rva=0x27EE15, expected="input-gate.bin", data="input-dispatch.bin")]
