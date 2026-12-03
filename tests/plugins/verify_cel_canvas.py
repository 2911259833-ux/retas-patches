"""Run the multi-cel acceptance probe on a private desktop and disposable drawings.

--studio is the directory containing a clean Stylos and its sibling Common Files.
--cut is a disposable-test input project containing Inbetween/A/A0001..0003.dga.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import time
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "better-canvas/bench"))
from desktop import launch, kernel, W, windows, user
import ctypes

parser = argparse.ArgumentParser(description=__doc__)
for name in ("manager", "base", "studio", "cut", "packages"):
    parser.add_argument("--" + name, type=Path, required=True)
parser.add_argument("--zig", default="zig")
parser.add_argument("--browser-drawing", type=Path,
                    help="Time F12, selecting the cut, expanding its category and opening the drawing track")
parser.add_argument("--async-save", action="store_true")
parser.add_argument("--whole",action="store_true",help="Check whole-track loading with the optional cel cache absent")
parser.add_argument("--overlay",action="store_true",help="Capture the native canvas before and after toggling an eye")
parser.add_argument("--modifiers",action="store_true",help="Exercise Alt inspection with modifier-manager enabled")
parser.add_argument("--paging",action="store_true")
parser.add_argument("--neighbors", choices=["skip", "film", "light"], help="Check native reference membership and Delete")
parser.add_argument("--inbetween", action="store_true", help="Include the native extended light-table row layout")
parser.add_argument("--drop-owner", type=Path, help="Copy this DGA and its track for the consecutive-drops regression (12 cels, open the penultimate cel)")
args = parser.parse_args()

components = ["multiple-instances", "background-tasks", "multi-cel", "cel-preload",
              "cel-navigation", "canvas-light-table", "light-table-edit", "cel-cache"]
if args.browser_drawing:
    components.append("file-browser-acceleration")
if args.modifiers:
    components.extend(["config-backup","modifier-manager"])
if args.paging:components.append("better-light-paging")
if args.inbetween:components.append("inbetween")
if args.async_save:
    components.append("async-save")
if args.whole:
    components.remove("cel-cache")
packages = {}
for file in args.packages.glob("*.zip"):
    with ZipFile(file) as z:
        if "plugin.json" in z.namelist():
            manifest = json.loads(z.read("plugin.json"))
            version = tuple(map(int, manifest["version"].split(".")))
            key = manifest["id"]
            if key not in packages or version > packages[key][0]:
                packages[key] = version, file.resolve()

with TemporaryDirectory(prefix="retas-cel-qa-") as temp:
    lab = Path(temp)
    host = lab / "Studio/Stylos"
    host.mkdir(parents=True)
    for name in ("rcwCmn.dll","rcwRes.dll","rtwUtl.dll","zlib.dll","share.sys","InitStup.dat","InitExcl.exe","InitInfo.exe"):
        shutil.copy2(args.studio / "Stylos" / name,host / name)
    shutil.copy2(args.base, host / "Stylos.exe")
    shutil.copytree(args.studio / "Common Files", host.parent / "Common Files")
    cut = lab / "cut"
    shutil.copytree(args.cut, cut)
    for category in ("BG","Layout"):
        folder = lab / category
        folder.mkdir()
        shutil.copyfile(cut / "Key Animation/A/A1.jpg",folder / "A1.jpg")
    source = cut / "Inbetween/A/A0001.dga"
    original = source.read_bytes()
    (lab / "scene").mkdir()
    for i in range(1, 34):
        if i != 8:
            (lab / "scene" / f"A{i:04}.dga").write_bytes(original)
    owner = lab / "scene/A0017.dga"
    ref = lab / "scene/A0018.dga"
    if args.overlay:
        shutil.copyfile(cut / "Inbetween/A/A0002.dga",ref)
    if args.browser_drawing:
        owner = args.browser_drawing.resolve(strict=True)
        browser_cut = owner.parents[2]
        if not any(browser_cut.glob("*.sxf")):
            parser.error("--browser-drawing expects a drawing under cut/category/track")
        original = owner.read_bytes()
    ref_original=ref.read_bytes()
    if args.drop_owner:
        track = lab / "drop-track"
        track.mkdir()
        originals = sorted(args.drop_owner.parent.glob("*.dga"))
        if len(originals) != 12 or originals[-2] != args.drop_owner:
            parser.error("--drop-owner requires the penultimate cel of a 12-cel track")
        for cel in originals:
            shutil.copyfile(cel, track / cel.name)
        owner = track / args.drop_owner.name
        original = owner.read_bytes()
    log = lab / "checks.txt"
    # The native initializer unpacks helpers under TEMP before loading plugins.
    # Sharing TEMP with an interactive Stylos can leave both launches retrying.
    private_temp = lab / "temp"
    private_temp.mkdir()
    env = dict(os.environ, TEMP=str(private_temp), TMP=str(private_temp), APPDATA=str(lab / "profile"), LOCALAPPDATA=str(lab / "local"),
               RETAS_CEL_QA_FAULT=str(lab/"fault.txt"), RETAS_CEL_QA=str(log), RETAS_CEL_QA_BG=str(lab/"BG/A1.jpg"), RETAS_CEL_QA_LAYOUT=str(lab/"Layout/A1.jpg"), RETAS_CEL_QA_FOREIGN=str(cut / "Key Animation/A/A1.jpg"), RETAS_CEL_QA_REFERENCE=str(cut / "Inbetween/A/A0003.dga"))
    # Only this isolated test process sees these settings. Do not rewrite the
    # user's drawing preferences or disk-cache location.
    profile=lab/"profile.c"
    profile.write_text(r'''#include "retas-devkit/plugin.h"
BOOL WINAPI RetasPluginInit(const RetasHost* h,RetasPlugin* p) {
  HKEY key;WCHAR name[128];DWORD one=1;
  if(!GetEnvironmentVariableW(L"RETAS_CEL_TEST_KEY",name,128) ||
     RegCreateKeyExW(HKEY_CURRENT_USER,name,0,NULL,REG_OPTION_VOLATILE,KEY_ALL_ACCESS,NULL,&key,NULL)!=ERROR_SUCCESS ||
     RegOverridePredefKey(HKEY_CURRENT_USER,key)!=ERROR_SUCCESS)return FALSE;
  const WCHAR* settings=L"Software\\CELSYS\\RETAS STUDIO\\Stylos\\MultiCel";
  HKEY config;
  if(RegCreateKeyExW(key,settings,0,NULL,REG_OPTION_VOLATILE,KEY_SET_VALUE,NULL,&config,NULL)!=ERROR_SUCCESS)return FALSE;
  if(GetEnvironmentVariableW(L"RETAS_CEL_QA_WHOLE",NULL,0))RegSetValueExW(config,L"Whole",0,REG_DWORD,(BYTE*)&one,4);
  if(GetEnvironmentVariableW(L"RETAS_CEL_QA_OVERLAY",NULL,0))RegSetValueExW(config,L"Overlay",0,REG_DWORD,(BYTE*)&one,4);
  if(GetEnvironmentVariableW(L"RETAS_CEL_QA_PAGING",NULL,0)){RegSetValueExW(config,L"PagingEnabled",0,REG_DWORD,(BYTE*)&one,4);RegSetValueExW(config,L"OrdinaryDigits",0,REG_DWORD,(BYTE*)&one,4);}
  WCHAR value[2];
  if(GetEnvironmentVariableW(L"RETAS_QA_NEIGHBOR_MODE",value,2) && value[0]!=L'0'){
    DWORD mode=value[0]-L'0';
    RegSetValueExW(config,L"ReferenceNeighbors",0,REG_DWORD,(BYTE*)&mode,4);
  }
  RegCloseKey(config);
  return TRUE;
}
''',encoding="utf-8")
    env["RETAS_CEL_TEST_KEY"]=r"Software\RetasCelTest-"+lab.name
    if args.drop_owner:env["RETAS_CEL_QA_DROP_PAIR"]=originals[-1].name
    if args.async_save:env["RETAS_CEL_QA_SAVE"]="1"
    if args.paging:env["RETAS_CEL_QA_PAGING"]="1"
    if args.overlay:env["RETAS_CEL_QA_OVERLAY"]="1"
    if args.whole:env["RETAS_CEL_QA_WHOLE"]="1"
    if args.neighbors:
        track = lab / "NeighborTrack"
        track.mkdir()
        for i in range(1, 4):
            (track / f"N{i:04}.dga").write_bytes(original)
        env["RETAS_QA_NEIGHBOR_PATH"] = str(track / "N0002.dga")
        env["RETAS_QA_NEIGHBOR_MODE"] = str(["skip", "film", "light"].index(args.neighbors))
    if args.browser_drawing:
        env["RETAS_QA_BROWSER_CUT"] = str(browser_cut)
        env["RETAS_QA_BROWSER_CATEGORY"] = owner.parent.parent.name
        env["RETAS_QA_BROWSER_TRACK"] = owner.parent.name
    test_packages = []
    for key, order, deps, src in [
        ("cel-qa-profile",0,[],profile),
        ("cel-qa", 70, components, ROOT / "tests/plugins/verify_cel_canvas.c")
    ]:
        dll = lab / (key + ".dll")
        subprocess.run([args.zig, "cc", "-target", "x86-windows-gnu", "-O2", "-shared",
                        "-I", ROOT, src, ROOT / "retas-devkit/module.def", "-o", dll,
                        "-luser32", "-ladvapi32", "-lgdi32"], check=True)
        package = lab / (key + ".zip")
        with ZipFile(package, "w") as z:
            z.write(dll, "module.dll")
            z.writestr("plugin.json", json.dumps(dict(schema=4, host="stylos-2.6.0-x86",
                       id=key, name=key, order=order, module="module.dll", version="1.0.0",
                       requires=[dict(id=i) for i in deps if i != "multiple-instances"])))
        test_packages.append(package)
    subprocess.run([args.manager, "--setup", host], check=True, env=env)
    subprocess.run([args.manager, "--install", host, *[packages[i][1] for i in components],
                    *test_packages], check=True, env=env)
    try:
        with launch(host / "Stylos.exe", owner, env) as process:
            deadline = time.monotonic() + 300
            last_progress = time.monotonic()
            result = {}
            while time.monotonic() < min(deadline, last_progress + 100):
                exit_code = W.DWORD()
                if kernel.GetExitCodeProcess(W.HANDLE(process.handle), ctypes.byref(exit_code)) and exit_code.value != 259:
                    raise AssertionError(("Host exited",hex(exit_code.value),result,(lab/"fault.txt").read_text(errors="replace")[-3000:] if (lab/"fault.txt").exists() else ""))
                if log.exists():
                    checks = {k: int(v) for k, v in
                              (line.split() for line in log.read_text().splitlines() if line.strip())}
                    if checks != result:
                        result = checks
                        last_progress = time.monotonic()
                if result.get("finished") and (args.browser_drawing or args.neighbors or args.whole or args.drop_owner or ref.read_bytes() != ref_original):
                    break
                time.sleep(.1)
            else:
                dialogs=[]
                for hwnd,cls in windows(process.pid):
                    if cls == "#32770":
                        for child,kind in windows(process.pid,hwnd):
                            title = ctypes.create_unicode_buffer(256)
                            user.GetWindowTextW(child,title,len(title))
                            dialogs.append((kind,title.value))
                raise AssertionError(("Incomplete workflow or unpublished save", result,dialogs))
            if os.environ.get("RETAS_PANEL_TEST_PNG"):
                from desktop import capture
                for hwnd,cls in windows(process.pid):
                    title=ctypes.create_unicode_buffer(128)
                    user.GetWindowTextW(hwnd,title,len(title))
                    if title.value=="胶片图层": capture(hwnd).save(os.environ["RETAS_PANEL_TEST_PNG"])
            assert owner.read_bytes() == original
            for name, value in result.items():
                if name.endswith("_us"):
                    print("METRIC", name, value)
                    continue
                assert value == {"preloaded": 21, "incremental": 22, "whole_count":32}.get(name, 1), (name, value)
                print("PASS", name, value)
    finally:
        import ctypes
        ctypes.windll.advapi32.RegDeleteTreeW(0x80000001,env["RETAS_CEL_TEST_KEY"])
        time.sleep(.5)  # The shared renderer exits after its parent.
