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
from pack import archive, package_labels, license_bytes, versioned_name
from release_output import add_output_options, output_directory, write_archive
from release_docs import publish_documents
sys.path.insert(0,str(Path(__file__).resolve().parent))
from package_selection import add_selection_options, selection_from_args


def build(manifest,args):
    p=json.loads(manifest.read_bytes());folder=manifest.parent
    recipe=json.loads((folder/"build.json").read_bytes())
    filename=versioned_name(recipe["package"],p["version"])
    guide=(folder/recipe.get("guide","README.md")).read_bytes().replace(recipe["package"].encode(),filename.encode())
    members={"LICENSE":license_bytes(folder,recipe.get("licenseFile"),recipe.get("licenseText")),
             "README.md":guide}
    members["plugin.json"]=package_labels(p, folder, args.tag, args.author)
    with TemporaryDirectory() as temp:
        d=Path(temp)
        if recipe.get("sources"):
            res=[]
            # The host throws MSVC C++ exceptions. Compile cleanup frames with
            # its x86 SEH ABI, then link them into the regular MinGW plugin.
            for source in recipe.get("sehSources", []):
                obj=d/(Path(source).stem+".obj")
                subprocess.run([args.zig,"cc","-target","x86-windows-msvc","-nostdlib","-nostdinc",
                                "-fno-stack-protector","-fexceptions","-O2","-c",ROOT/source,"-o",obj],check=True)
                res.append(obj)
            if recipe.get("resource"):
                page=d/"page.res"
                subprocess.run([args.zig,"rc","/c65001","/fo",page,ROOT/recipe["resource"]],check=True)
                res.append(page)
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
            if recipe.get("runtimeCMake"):
                extra += ["-BuildDirectory", str(args.build_dir or d), "-CMake", args.cmake]
            env=dict(os.environ,PATH=str(Path(args.zig).resolve().parent)+os.pathsep+os.environ["PATH"])
            subprocess.run([shutil.which("pwsh") or "powershell","-NoProfile","-ExecutionPolicy","Bypass","-File",folder/recipe["runtimeBuild"],
                            "-OutputDirectory",d,*extra],env=env,check=True)
            for name in p.get("files", []):
                path=d/name if (d/name).exists() else folder/name
                members["files/"+name]=path.read_bytes()
            if recipe.get("assetDirectory"):
                tree = d / recipe["assetDirectory"]
                if not tree.is_dir():
                    raise ValueError(f"Missing worker assets at {tree}")
                p["assets"] = sorted(path.relative_to(d).as_posix() for path in tree.rglob("*") if path.is_file())
                members["plugin.json"] = package_labels(p, folder, args.tag, args.author)
            for name in p.get("assets", []):
                members["payload/"+name]=(d/name).read_bytes()
            for name in recipe.get("runtimeNotices", []):
                members[name]=(d/name).read_bytes()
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
            leaf=Path(source).name
            if any(name.casefold()==leaf.casefold() for name in members):
                raise ValueError(f"{manifest}: notice filename collides with a package member: {leaf}")
            members[leaf]=(folder/source).read_bytes()
        out = output_directory(args, p["id"], p["version"])
        write_archive(out / filename, archive(members))
        print(filename,flush=True)
        return out


if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    add_output_options(cli)
    cli.add_argument("--refs",type=Path)
    cli.add_argument("--inbetween",type=Path,help=argparse.SUPPRESS)  # compatibility with older builds
    cli.add_argument("--zig",default="zig")
    cli.add_argument("--tcc",default="tcc.exe")
    cli.add_argument("--only",help="Build one component by ID")
    add_selection_options(cli)
    cli.add_argument("--tag", action="append", default=[], help="Add a tag to the selected packages (repeatable)")
    cli.add_argument("--author", action="append", default=[], help="Add an author to the selected packages (repeatable)")
    cli.add_argument("--build-dir",type=Path,help="Keep the standalone worker's incremental build here")
    cli.add_argument("--cmake",default="cmake")
    cli.add_argument("--trace",action="store_true",help="Instrument a canvas module in a disposable lab")
    args=cli.parse_args()
    manifests={json.loads(m.read_bytes())["id"]:m
               for base in (ROOT/"better-canvas",ROOT/"stylos")
               for m in sorted(base.rglob("plugin.json")) if m.with_name("build.json").is_file()}
    components=[*manifests,"plugin-manager","retas-devkit"]
    requested=selection_from_args(cli,components,args)
    if "plugin-manager" in requested and (not args.refs or not all(
            (args.refs/variant/"base.exe").is_file() for variant in ("chs","chs-laa"))):
        cli.error("plugin-manager requires --refs with chs/base.exe and chs-laa/base.exe")
    destination=["--out",args.out] if args.out is not None else ["--latest"] if args.latest else []
    docs_by_dir={}
    if args.manual:
        destination.append("--MANUAL")
    for name in requested:
        if name in manifests:
            out=build(manifests[name],args)
            docs_by_dir.setdefault(out,[]).append(name)
        elif name=="plugin-manager":
            subprocess.run([sys.executable,ROOT/"plugin-manager/build.py","--zig",args.zig,
                            "--base",args.refs/"chs/base.exe","--base",args.refs/"chs-laa/base.exe",
                            *destination],check=True)
        else:
            subprocess.run([sys.executable,SDK/"build.py",*destination],check=True)
    if args.out is not None:
        docs_by_dir.setdefault(args.out,[])
    if args.manual or args.out is not None:
        for out, names in docs_by_dir.items():
            publish_documents(out, overview=args.out is not None, manuals=names if args.manual else ())
