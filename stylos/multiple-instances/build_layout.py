"""Keep handle failure handling, allow starting the UI when the instance mutex exists."""
def prepare(folder, zig, work, members):
    members["site.bin"] = bytes.fromhex(
        "68 70 33 9d 00 6a 00 6a 00 ff 15 7c f2 9c 00 8b d8 85 db "
        "89 5c 24 14 74 40 ff 15 88 f2 9c 00 3d b7 00 00 00 74 33")
    members["single.bin"] = bytes.fromhex("74 33")
    members["multiple.bin"] = bytes.fromhex("90 90")
    return {"edits":[{"section":".text","signature":"site.bin","offset":len(members["site.bin"])-2,
                      "expected":"single.bin","data":"multiple.bin"}]}
