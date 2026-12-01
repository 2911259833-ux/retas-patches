"""Keep native conflict checks and the tool page's existing allow-single-key flag."""
def prepare(folder, zig, work, members):
    # The recorder has already converted the physical key into Stylos' binding
    # code and applied its reserved-digit/navigation filter. Keep the original
    # modifier requirement for letters. OEM punctuation is now assignable.
    members["before.bin"] = bytes.fromhex("53 e8 0b f4 d0 ff 83 c4 04 85 c0 74 05")
    members["after.bin"] = bytes.fromhex("0f b7 c3 0c 20 83 e8 61 83 f8 19 77 05")
    members["site.bin"] = bytes.fromhex("f6 86 a4 00 00 00 01 75 12") + members["before.bin"] + bytes.fromhex("66 85 ff 74 11")
    return {"edits":[{"section":".text","signature":"site.bin","offset":9,"expected":"before.bin","data":"after.bin"}]}
