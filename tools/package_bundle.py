"""Assemble a versioned release bundle from built component ZIPs."""
import argparse
import json
from pathlib import Path
import re
import shutil
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "retas-devkit"))
from pack import archive, versioned_name
from release_docs import catalog, publish_documents
from release_output import write_archive
sys.path.insert(0, str(Path(__file__).resolve().parent))
from package_selection import add_selection_options, selection_from_args


def component_name(key, package):
    with ZipFile(package) as z:
        manifest = {"plugin-manager": "update.json", "retas-devkit": "sdk.json"}.get(key, "plugin.json")
        if key == "retas-devkit" and manifest not in z.namelist():
            if not re.fullmatch(r"Retas-DevKit-[0-9]+\.[0-9]+\.[0-9]+\.zip", package.name):
                raise ValueError(f"{package}: legacy SDK version missing from filename")
            return package.name
        version = json.loads(z.read(manifest))["version"]
    return versioned_name(package.name, version)


def bundle(directory, destination, name, version, items, selected, manual):
    if not selected:
        raise ValueError("No components selected for bundle")
    target = destination / versioned_name(name + ".zip", version)
    if any(target.resolve() == items[key].package.resolve() for key in selected):
        raise ValueError("Bundle output would overwrite a component ZIP")
    with TemporaryDirectory() as temp:
        stage = Path(temp)
        for key in selected:
            source = items[key].package
            shutil.copyfile(source, stage / component_name(key, source))
        guides = [key for key in selected if manual or (directory / "manuals" / (key + ".md")).is_file()]
        publish_documents(stage, overview=True, manuals=guides)
        members = {p.relative_to(stage).as_posix(): p.read_bytes() for p in stage.rglob("*") if p.is_file()}
        write_archive(target, archive(members))
    return target


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("directory", type=Path, help="Directory containing built component ZIPs")
    cli.add_argument("name", help="Bundle basename, e.g. Stylos-Distribution")
    cli.add_argument("version", help="Bundle release version, e.g. 0.4.2")
    cli.add_argument("--OUTDIR", "--outdir", type=Path, dest="out")
    cli.add_argument("--MANUAL", "--manual", action="store_true", dest="manual")
    add_selection_options(cli)
    args = cli.parse_args()
    items = catalog(args.directory)
    known = list(items)
    if args.lists:
        known = ["plugin-manager", "retas-devkit"] + [
            json.loads(p.read_bytes())["id"] for top in ("stylos", "better-canvas")
            for p in (ROOT / top).rglob("plugin.json") if p.with_name("build.json").is_file()]
    selected = selection_from_args(cli, known, args)
    missing = set(selected) - items.keys()
    if missing:
        cli.error("Missing built packages in input directory: " + ", ".join(sorted(missing)))
    print(bundle(args.directory, args.out or args.directory.parent, args.name, args.version,
                 items, selected, args.manual))
