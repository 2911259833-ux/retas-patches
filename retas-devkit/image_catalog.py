"""Index or compare the EXE/DLL files in a Stylos distribution, without executing them."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

BLOCK = 65536


def digest(data):
    return hashlib.sha256(data).hexdigest()


def features(data):
    if len(data) < 64 or data[:2] != b"MZ":
        raise ValueError("Missing DOS header")
    pe = struct.unpack_from("<I", data, 60)[0]
    if pe+24 > len(data) or data[pe:pe+4] != b"PE\0\0":
        raise ValueError("Invalid PE header")
    count = struct.unpack_from("<H", data, pe+6)[0]
    table = pe+24+struct.unpack_from("<H", data, pe+20)[0]
    if table+count*40 > len(data):
        raise ValueError("Truncated section table")
    sections = []
    for index in range(count):
        at = table+40*index
        name = data[at:at+8].rstrip(b"\0").decode("ascii", "replace")
        rva, size, raw = struct.unpack_from("<III", data, at+12)
        if raw+size > len(data):
            raise ValueError("Section exceeds file: "+name)
        sections.append(dict(name=name, rva=rva, size=size, offset=raw, sha256=digest(data[raw:raw+size])))
    return sections


def catalog(source):
    files = [source] if source.is_file() else sorted(source.rglob("*"))
    result = {}
    for file in files:
        if not file.is_file() or file.suffix.lower() not in (".exe", ".dll"):
            continue
        data = file.read_bytes()
        name = file.name if source.is_file() else file.relative_to(source).as_posix()
        result[name] = dict(size=len(data), sha256=digest(data), sections=features(data),
                            blocks=[digest(data[i:i+BLOCK]) for i in range(0,len(data),BLOCK)])
    if not result:
        raise ValueError("No executables or DLLs found")
    return {"format":"retas.images/1", "blockSize":BLOCK, "images":result}


def compare(prior, current):
    if prior["format"] != current["format"] or prior["blockSize"] != BLOCK:
        raise ValueError("Incompatible image catalog")
    left,right = prior["images"], current["images"]
    for name in sorted(left.keys() | right.keys()):
        if name not in left or name not in right:
            yield dict(image=name, change="added" if name in right else "removed")
            continue
        a,b = left[name], right[name]
        if a["sha256"] == b["sha256"]:
            continue
        sections = {s["name"]:s for s in a["sections"]}
        yield dict(image=name, before=a["sha256"], after=b["sha256"],
                   changedBlocks=[i*BLOCK for i in range(max(len(a["blocks"]),len(b["blocks"])))
                                  if a["blocks"][i:i+1] != b["blocks"][i:i+1]],
                   sections=[dict(name=s["name"],rva=s["rva"],sameContent=sections.get(s["name"],{}).get("sha256")==s["sha256"])
                             for s in b["sections"]], removedSections=sorted(sections.keys()-{s["name"] for s in b["sections"]}))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action",required=True)
    index = sub.add_parser("index")
    index.add_argument("source",type=Path)
    index.add_argument("output",type=Path)
    diff = sub.add_parser("compare")
    diff.add_argument("index",type=Path)
    diff.add_argument("source",type=Path)
    args=parser.parse_args()
    if args.action=="index":
        args.output.write_text(json.dumps(catalog(args.source),ensure_ascii=False,indent=2),encoding="utf-8")
    else:
        print(json.dumps(list(compare(json.loads(args.index.read_bytes()),catalog(args.source))),ensure_ascii=False,indent=2))
