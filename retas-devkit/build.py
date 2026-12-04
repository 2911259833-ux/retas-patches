"""Export the standalone plugin-author SDK."""
import argparse
import json
from pathlib import Path
import sys
sys.path.insert(0,str(Path(__file__).resolve().parent))
from pack import archive, versioned_name
from release_output import add_output_options, output_directory, write_archive
from release_docs import publish_documents

VERSION = "0.9.1"

if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    add_output_options(cli)
    args=cli.parse_args()
    sdk=Path(__file__).resolve().parent
    files={name:(sdk/name).read_bytes() for name in
           ("plugin.h","background_tasks.h","motion_preview.h","exposure_sheet.h","cel_canvas.h","cel_file_types.h","timeline_canvas.h","reference_render.h","config_backup.h","modifiers.h","line_selection.h","retas.h","module.def","pack.py","delta.py","PatchMap.cs","ShortcutBinding.cs","ImageIdentity.cs","image_catalog.py","host260.json","entries.json","retas_client.py","README.md")}
    for p in (sdk/"examples").rglob("*"):
        if p.is_file() and (p.suffix in (".c",".json") or p.name=="contributor"):
            files[p.relative_to(sdk).as_posix()]=p.read_bytes()
    files["LICENSE"]=(sdk.parent/"LICENSE").read_bytes()
    files["sdk.json"]=json.dumps({"version":VERSION}).encode()
    out = output_directory(args, "retas-devkit", VERSION)
    name = versioned_name("Retas-DevKit.zip",VERSION)
    write_archive(out/name, archive(files))
    if args.manual or args.out is not None:
        publish_documents(out, overview=args.out is not None, manuals=["retas-devkit"] if args.manual else ())
