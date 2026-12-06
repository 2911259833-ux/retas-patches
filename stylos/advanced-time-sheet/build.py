#!/usr/bin/env python3
"""Build the WinForms editor and package it for RETAS Plugin Manager."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
CORE = ("Model.cs", "Conversion.cs", "Tabular.cs", "NativeBridge.cs", "Editing.cs", "Reports.cs", "DrawingList.cs", "QuickFill.cs")


def windows(path):
    return "Z:" + str(path.resolve()).replace("/", "\\")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--devkit", type=Path, required=True)
    parser.add_argument("--upstream", type=Path, help="Pinned retas-patches source checkout (defaults to the DevKit parent)")
    parser.add_argument("--cc", default="i686-w64-mingw32-clang")
    parser.add_argument("--cxx", default="x86_64-w64-mingw32-clang++")
    parser.add_argument("--out", type=Path, default=ROOT / "dist")
    parser.add_argument("--compiler", default="csc")
    parser.add_argument("--framework-refs", type=Path, help="Override the .NET Framework 4.8 reference assembly directory")
    parser.add_argument("--wine", type=Path)
    parser.add_argument("--bottle")
    parser.add_argument("--mono", type=Path, help="CrossOver Mono 4.5 assembly directory")
    parser.add_argument("--test", action="store_true")
    parser.add_argument("--sxf-fixture", type=Path, help="Exercise the packaged reader against a real saved SXF")
    parser.add_argument("--sxf-candidate", type=Path, help="Compare an independently edited copy of the SXF fixture")
    parser.add_argument("--workbook-fixture", type=Path, help="Write a workbook from the test suite's long-timing fixture")
    parser.add_argument("--real-workbook", type=Path, help="Export an edited copy of the real SXF test fixture")
    parser.add_argument("--smoke-image", type=Path, help="Save rendered WinForms regression screenshots")
    options = parser.parse_args()
    if options.wine and not (options.bottle and options.mono):
        parser.error("--wine requires --bottle and --mono")
    if options.sxf_fixture and not options.test:
        parser.error("--sxf-fixture requires --test")
    if options.sxf_candidate and not options.sxf_fixture:
        parser.error("--sxf-candidate requires --sxf-fixture")
    if options.workbook_fixture and not options.test:
        parser.error("--workbook-fixture requires --test")
    upstream = (options.upstream or options.devkit.resolve().parent).resolve()
    rebuild = upstream / "stylos/motion-check/worker/rebuild"
    output = options.out.resolve()
    output.mkdir(parents=True, exist_ok=True)
    environment = dict(os.environ, WINDIR=os.environ.get("WINDIR", "C:/windows"))
    runner = [str(options.wine), "--bottle", options.bottle] if options.wine else []
    convert = windows if options.wine else str
    references = options.framework_refs
    if references is None:
        references = (options.mono.parent / "4.8-api" if options.wine else
                      Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) /
                      "Reference Assemblies/Microsoft/Framework/.NETFramework/v4.8")
    if not (references / "mscorlib.dll").is_file():
        parser.error("Missing .NET Framework 4.8 references. Install the targeting pack or set --framework-refs.")
    version = json.loads((ROOT / "plugin.json").read_text(encoding="utf-8"))["version"]

    def compile_app(target, destination, sources, libraries, resources=()):
        compiler = [windows(options.mono / "mcs.exe")] if options.wine else [options.compiler]
        refs = [convert((references / name).resolve())
                for name in ["mscorlib.dll", "System.dll", "System.Core.dll"] + libraries]
        subprocess.run(runner + compiler + [
            "/noconfig", "/nostdlib+", "/nologo", "/warnaserror", "/optimize+", "/codepage:65001", "/target:" + target,
            "/out:" + convert(destination),
        ] + ["/r:" + ref for ref in refs] + ["/resource:" + convert(p) + ",Lucide." + p.name
                                                for p in resources] + [convert(ROOT / s) for s in sources],
                       env=environment, check=True)

    with tempfile.TemporaryDirectory(prefix="advanced-timesheet-build-") as temp:
        work = Path(temp)
        package = work / "package"
        files = package / "files"
        files.mkdir(parents=True)
        exe = files / "AdvancedTimeSheet.exe"
        reader = files / "AdvancedTimeSheetSxf.exe"
        refs = ["System.Runtime.Serialization.dll", "System.Xml.dll", "System.IO.Compression.dll"]
        subprocess.run([options.cxx, "-std=c++23", "-O2", "-static", "-s", "-municode",
                        "-I" + str(rebuild / "include"), str(ROOT / "native/SxfRead.cpp"),
                        str(rebuild / "src/io/score.cpp"), str(rebuild / "src/io/score_objects.cpp"), str(rebuild / "src/io/score_csv.cpp"),
                        str(rebuild / "src/core/byte_storage.cpp"), "-o", str(reader)], check=True)
        subprocess.run([options.cc, "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-s",
                        "-I" + str(options.devkit.resolve()), str(ROOT / "native/Launcher.c"),
                        str(ROOT / "native/Launcher.def"), "-o", str(package / "AdvancedTimeSheetLauncher.dll"),
                        "-lcomctl32", "-lshell32", "-luser32", "-lgdi32", "-ladvapi32"], check=True)
        compile_app("winexe", exe, CORE + ("Editor.cs", "Desktop.cs", "Dialogs.cs", "DrawingWorkspace.cs", "Aqua.cs", "SheetScroll.cs"),
                    refs + ["System.Windows.Forms.dll", "System.Drawing.dll"],
                    sorted((ROOT / "assets/lucide").glob("*.png")))
        if options.test:
            tests = work / "CoreTests.exe"
            compile_app("exe", tests, CORE + ("tests/CoreTests.cs",), refs)
            fixture = [convert(options.sxf_fixture.resolve())] if options.sxf_fixture else []
            candidate = [convert(options.sxf_candidate.resolve())] if options.sxf_candidate else []
            if candidate:
                shutil.copyfile(reader, work / reader.name)
            subprocess.run(runner + [convert(tests)] + (fixture + candidate if candidate else []),
                           env=environment, check=True)
            if options.workbook_fixture:
                subprocess.run(runner + [convert(tests), "--workbook-fixture", convert(options.workbook_fixture.resolve())],
                               env=environment, check=True)
            if options.real_workbook and fixture:
                shutil.copyfile(reader, work / reader.name)
                subprocess.run(runner + [convert(tests), "--real-workbook"] + fixture + [
                    convert(options.real_workbook.resolve())], env=environment, check=True)
            screenshots = [convert(options.smoke_image.resolve())] if options.smoke_image and fixture else []
            subprocess.run(runner + [convert(exe), "--smoke-test"] + fixture + screenshots, env=environment, check=True)
        shutil.copyfile(ROOT / "plugin.json", package / "plugin.json")
        shutil.copyfile(exe, output / exe.name)
        shutil.copyfile(reader, output / reader.name)
        license_text = f"Advanced Time Sheet {version}. Preview.\n\n"
        license_text += (upstream / "LICENSE").read_text(encoding="utf-8")
        license_text += "\n" + (ROOT / "AQUA-LICENSE.txt").read_text(encoding="utf-8")
        license_text += "\n" + (ROOT / "assets/lucide/LICENSE").read_text(encoding="utf-8")
        (package / "LICENSE").write_text(license_text, encoding="utf-8")
        shutil.copyfile(package / "LICENSE", output / "LICENSE")
        subprocess.run([sys.executable, str(options.devkit / "pack.py"), str(package),
                        str(output / f"Stylos-Advanced-Time-Sheet-{version}.zip")], check=True)


if __name__ == "__main__":
    main()
