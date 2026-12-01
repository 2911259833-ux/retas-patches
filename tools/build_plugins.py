"""Release builder for the maintained plugins. This program is not part of the manager."""
import argparse
import runpy
import struct
import json
import os
import shutil
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT=Path(__file__).resolve().parents[1]
SDK=ROOT/"retas-devkit"
sys.path.insert(0,str(SDK))
from delta import transition
from pack import archive
from release_output import add_output_options, output_directory, write_archive


def build(manifest,args):
    p=json.loads(manifest.read_bytes());folder=manifest.parent
    recipe=json.loads((folder/"build.json").read_bytes())
    members={"plugin.json":manifest.read_bytes(),"LICENSE":(ROOT/"LICENSE").read_bytes(),"README.md":(folder/recipe.get("guide","README.md")).read_bytes()}
    with TemporaryDirectory() as temp:
        d=Path(temp)
        if recipe.get("sources"):
            res=[]
            if recipe.get("resource"):
                res=[d/"page.res"]
                subprocess.run([args.zig,"rc","/c65001","/fo",res[0],ROOT/recipe["resource"]],check=True)
            module=d/p["module"]
            trace=["-DSTYLOS_NAV_TRACE",ROOT/"better-canvas/bench/trace.c",
                   *[ROOT/x for x in recipe.get("traceSources",[])]] if args.trace else []
            subprocess.run([args.zig,"cc","-target","x86-windows-gnu","-march=pentium4","-O3","-ffp-contract=off",*trace,
                            "-shared","-s","-I",ROOT,*["-D"+x for x in recipe.get("defines",[])],
                            *[ROOT/x for x in recipe["sources"]],SDK/"module.def",*res,"-o",module,
                            "-luser32","-lcomctl32","-lgdi32",*["-l"+lib for lib in recipe.get("libraries",[])]],check=True)
            data=bytearray(module.read_bytes())
            struct.pack_into("<I",data,struct.unpack_from("<I",data,60)[0]+8,0)
            members[p["module"]]=bytes(data)
        if recipe.get("runtimeBuild"):
            if recipe.get("workerBuild"):
                worker=recipe["workerBuild"]
                subprocess.run([sys.executable,folder/worker["script"],"--build",
                                (args.build_dir or d)/worker["directory"],"--out",d/worker["output"],
                                "--cmake",args.cmake],check=True)
            extra=["-Tcc",args.tcc] if recipe.get("usesTcc") else []
            env=dict(os.environ,PATH=str(Path(args.zig).resolve().parent)+os.pathsep+os.environ["PATH"])
            subprocess.run([shutil.which("pwsh") or "powershell","-NoProfile","-ExecutionPolicy","Bypass","-File",folder/recipe["runtimeBuild"],
                            "-OutputDirectory",d,*extra],env=env,check=True)
            for name in p["files"]:
                path=d/name if (d/name).exists() else folder/name
                members["files/"+name]=path.read_bytes()
        if recipe.get("imageBuilder"):
            sys.path.insert(0,str(Path(__file__).resolve().parent))
            from linked_images import LinkedImages
            images=LinkedImages(folder,args.refs,args.zig,d,members)
            runpy.run_path(str(folder/recipe["imageBuilder"]))["prepare"](images)
            members["layout.json"]=json.dumps(images.layout,separators=(",",":")).encode()
        if recipe.get("layoutBuilder"):
            layout=runpy.run_path(str(folder/recipe["layoutBuilder"]))["prepare"](folder,args.zig,d,members)
            members["layout.json"]=json.dumps(layout,separators=(",",":")).encode()
        for source in recipe.get("notices",[]):
            members[Path(source).name]=(folder/source).read_bytes()
        out = output_directory(args, p["id"], p["version"])
        write_archive(out / recipe["package"], archive(members))
        print(recipe["package"],flush=True)


if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    add_output_options(cli)
    cli.add_argument("--refs",type=Path)
    cli.add_argument("--inbetween",type=Path,help=argparse.SUPPRESS)  # compatibility with older builds
    cli.add_argument("--zig",default="zig")
    cli.add_argument("--tcc",default="tcc.exe")
    cli.add_argument("--only")
    cli.add_argument("--build-dir",type=Path,help="Keep the standalone worker's incremental build here")
    cli.add_argument("--cmake",default="cmake")
    cli.add_argument("--trace",action="store_true",help="Instrument a canvas module in a disposable lab")
    args=cli.parse_args()
    found=False
    for base in (ROOT/"better-canvas",ROOT/"stylos"):
        for m in sorted(base.rglob("plugin.json")):
            if not args.latest and not args.only and "cross-over-mac" in m.parts:continue
            if (m.parent/"build.json").is_file() and (not args.only or json.loads(m.read_bytes())["id"]==args.only):
                found=True;build(m,args)
    if not found:cli.error("Unknown component")
