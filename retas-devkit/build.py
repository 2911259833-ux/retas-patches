"""Export the standalone plugin-author SDK."""
import argparse
from pathlib import Path
import sys
sys.path.insert(0,str(Path(__file__).resolve().parent))
from pack import archive
from release_output import add_output_options, output_directory, write_archive

VERSION = "0.3.2"

if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    add_output_options(cli)
    args=cli.parse_args()
    sdk=Path(__file__).resolve().parent
    files={name:(sdk/name).read_bytes() for name in
           ("plugin.h","retas.h","module.def","pack.py","delta.py","PatchMap.cs","ShortcutBinding.cs","ImageIdentity.cs","image_catalog.py","host260.json","entries.json","retas_client.py","README.md")}
    for p in (sdk/"examples").rglob("*"):
        if p.is_file() and p.suffix in (".c",".json"):files[p.relative_to(sdk).as_posix()]=p.read_bytes()
    files["LICENSE"]=(sdk.parent/"LICENSE").read_bytes()
    out = output_directory(args, "retas-devkit", VERSION)
    name = "Retas-DevKit.zip" if args.latest else f"Retas-DevKit-{VERSION}.zip"
    write_archive(out/name, archive(files))
