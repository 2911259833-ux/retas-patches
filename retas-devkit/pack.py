"""Pack a schema-3 or schema-4 plugin directory. No manager checkout, registry or host image required."""
import argparse
import io
import json
from pathlib import Path
import re
import zipfile


def versioned_name(filename, version):
    if not isinstance(version, str) or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError(f"Invalid package version: {version!r}")
    path = Path(filename)
    if path.name != filename or path.suffix.lower() != ".zip":
        raise ValueError(f"Expected a ZIP filename: {filename!r}")
    stem = re.sub(r"-[0-9]+\.[0-9]+\.[0-9]+$", "", path.stem)
    return f"{stem}-{version}.zip"


def archive(members):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        for name, contents in sorted(members.items()):
            z.writestr(zipfile.ZipInfo(name), contents, compress_type=zipfile.ZIP_DEFLATED)
    return out.getvalue()


def package_labels(manifest, source, tags=(), authors=()):
    def labels(field, extra):
        values = manifest.get(field, [])
        if not isinstance(values, list):
            raise ValueError(field + " must be an array")
        result = []
        seen = set()
        for value in [*values, *extra]:
            if not isinstance(value, str) or not value.strip() or len(value.strip()) > 120 or not value.isprintable():
                raise ValueError("Invalid " + field + " entry")
            label = value.strip()
            if label.casefold() not in seen:
                result.append(label)
                seen.add(label.casefold())
        return result
    contributor = source / "contributor"
    names = []
    if contributor.is_file():
        names = [line.strip() for line in contributor.read_text(encoding="utf-8-sig").splitlines() if line.strip()]
    single = [manifest["author"]] if "author" in manifest else []
    result = dict(manifest, tags=labels("tags", tags), authors=labels("authors", [*names, *single, *authors]))
    result.pop("author", None)
    return (json.dumps(result, ensure_ascii=False, indent=2) + "\n").encode("utf-8")


def license_bytes(source, filename=None, text=None):
    if (filename is None) == (text is None):
        raise ValueError("Provide exactly one of licenseFile and licenseText")
    if filename is not None:
        if not isinstance(filename, (str, Path)) or not str(filename).strip():
            raise ValueError("Empty licenseFile")
        data = (source / filename).read_bytes()
    elif isinstance(text, str):
        data = text.encode("utf-8")
    else:
        raise ValueError("licenseText must be a string")
    if not data.strip():
        raise ValueError("Empty license for " + str(source))
    return data


def pack(source, dest, tags=(), authors=(), license_file=None, license_text=None):
    source, dest = source.resolve(), dest.resolve()
    manifest = json.loads((source / "plugin.json").read_bytes())
    dest = dest.with_name(versioned_name(dest.name, manifest.get("version")))
    if manifest.get("schema") not in (3, 4) or not re.fullmatch("[a-z][a-z0-9-]{0,63}", manifest["id"]):
        raise ValueError("Expected schema 3 or 4 and a valid plugin id")
    if source in dest.parents:
        raise ValueError("Write the archive outside the input directory")
    members = {p.relative_to(source).as_posix(): p.read_bytes() for p in source.rglob("*") if p.is_file()}
    members["plugin.json"] = package_labels(manifest, source, tags, authors)
    if license_file is None and license_text is None:
        license_file = "LICENSE"
    members["LICENSE"] = license_bytes(source, license_file, license_text)
    for n in [manifest.get("module"), *["files/" + n for n in manifest.get("files", [])],
              *["payload/" + n for n in manifest.get("assets", [])]]:
        if n and n not in members:
            raise ValueError("Missing payload: " + n)
    dest.parent.mkdir(parents=True,exist_ok=True)
    dest.write_bytes(archive(members))
    return dest


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--tag", action="append", default=[], help="Add a tag (repeatable)")
    parser.add_argument("--author", action="append", default=[], help="Add an author (repeatable)")
    licenses = parser.add_mutually_exclusive_group()
    licenses.add_argument("--license-file", help="License file relative to source (default: LICENSE)")
    licenses.add_argument("--license-text", help="License text to include as LICENSE")
    args = parser.parse_args()
    print(pack(args.source, args.output, args.tag, args.author, args.license_file, args.license_text))
