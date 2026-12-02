"""Exercise manifest resolution and the post-init bridge with disposable plugins."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
cli = argparse.ArgumentParser()
cli.add_argument("--manager", required=True, type=Path)
cli.add_argument("--base", required=True, type=Path)
cli.add_argument("--zig", default="zig")
args = cli.parse_args()

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    host = work / "host"
    host.mkdir()
    shutil.copy2(args.base, host / "Stylos.exe")
    env = dict(os.environ, APPDATA=str(work / "profile"), LOCALAPPDATA=str(work))
    def manager(action, *params, ok=True):
        run = subprocess.run([args.manager, action, host, *params], capture_output=True, env=env)
        assert (run.returncode == 0) == ok, (action, run.returncode, run.stdout, run.stderr)

    probe = work / "probe.c"
    probe.write_text(r'''
#include <stdio.h>
#include "retas-devkit/plugin.h"
static void emit(char ch){FILE* f=fopen("events","ab");if(f){fputc(ch,f);fclose(f);}}
static void WINAPI ready(const RetasHost* h){emit(IS_PROVIDER?'P':'C');}
BOOL WINAPI RetasPluginInit(const RetasHost* h,RetasPlugin* p){
  emit(IS_PROVIDER?'p':'c');
  RetasWhenOptionalReady when=h->service(RETAS_OPTIONAL_DEPENDENCY);
  return when && when(IS_PROVIDER?L"consumer":L"provider",ready) && !FAIL_INIT;
}
''', encoding="ascii")
    runner = work / "runner.c"
    runner.write_text(r'''
#include "plugin-manager/host/modules.c"
RetasShortcutsV2 shortcut_api_v2;
UINT ShortcutCount(void){return 0;}
void DiscardShortcuts(UINT n){}
int NativeTile(void*a,void*b,void*c,void*d,void*e,void*f,void*g,void*h){return 0;}
int main(void){LoadModules();return 0;}
''', encoding="ascii")
    cc = [args.zig, "cc", "-target", "x86-windows-gnu", "-O2", "-I", ROOT]
    subprocess.run([*cc, runner, "-luser32", "-o", host / "runner.exe"], check=True)
    def package(name, version, optional, fail=False, required=()):
        dll = work / (name + ".dll")
        subprocess.run([*cc,"-shared",probe,ROOT/"retas-devkit/module.def",
                        "-DIS_PROVIDER="+str(int(name=="provider")), "-DFAIL_INIT="+str(int(fail)),
                        "-o",dll], check=True)
        path = work / (name + ".zip")
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("plugin.json", json.dumps(dict(schema=4, host="stylos-2.6.0-x86", id=name,
                name=name, version=version, module="module.dll", optionalRequires=optional,
                requires=required, order=20 if name=="provider" else 1)))
            z.write(dll, "module.dll")
            z.write(ROOT/"LICENSE","LICENSE")
        return path
    def loaded(expected):
        log = host / "events"
        log.write_bytes(b"")
        subprocess.run([host / "runner.exe"], cwd=host, env=env, check=True)
        actual = log.read_text("ascii")
        # Uppercase callbacks must all follow the final lowercase init.
        assert actual[:len(actual.rstrip("CP"))].islower() and sorted(actual)==sorted(expected), actual

    manager("--setup")
    opt = [{"id":"provider","ranges":[{"minimum":"2.0.0"}]}]
    manager("--install", package("consumer","1.0.0",opt))
    loaded("c")
    manager("--install", package("provider","1.0.0",[{"id":"consumer"}]))
    loaded("cpP")  # provider sees consumer, consumer rejects the older provider
    manager("--install", package("provider","2.0.0",[{"id":"consumer"}]))
    loaded("cpCP")
    manager("--disable","provider")
    loaded("c")
    manager("--enable","provider")
    manager("--install", package("provider","2.0.1",[{"id":"consumer"}],fail=True))
    loaded("cp")  # no callback into or dependent on the failed DLL
    manager("--install", package("consumer","1.0.1",opt,required=[{"id":"provider"}]),ok=False)
    manager("--uninstall","provider")
    loaded("c")
    file_only = work / "file-only.zip"
    with zipfile.ZipFile(file_only,"w") as z:
        z.writestr("plugin.json",json.dumps(dict(schema=4,host="stylos-2.6.0-x86",id="provider",
                    name="File-only provider",version="2.0.2",files=["OptionalFixture.txt"])))
        z.writestr("files/OptionalFixture.txt","present")
        z.write(ROOT/"LICENSE","LICENSE")
    manager("--install",file_only)
    loaded("cC")
    print("PASS absent, incompatible, compatible, reciprocal, disabled, failed init, file-only and duplicate declarations")
