"""Exercise 2.6.0 shortcut dialogs on a private desktop with a disposable installed copy.
The reference profile uses Ctrl+N and W for a command and a native tool respectively.
Requires hover-plane-picker, hold-rotate-eraser, rotation-shortcuts, extended-shortcuts
and multiple-instances enabled in the copy.
"""
import argparse
import ctypes as C
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "better-canvas/bench"))
from desktop import callback, launch, user, wait_for, windows


def text(window):
    buf = C.create_unicode_buffer(256)
    user.SendMessageW(window, 13, len(buf), buf)
    return buf.value


def children(parent):
    result = []

    @callback
    def visit(window, _):
        result.append(window)
        return True

    user.EnumChildWindows(parent, visit, 0)
    return result


def fixture(work, host, env, zig):
    sdk = ROOT / "retas-devkit"
    source = work / "fixture.c"
    source.write_text("""
#include "plugin.h"
enum { FixtureCommand=0x6e74 };
static const RetasShortcutsV2 *keys;
static DWORD chord=VK_F22;
static DWORD WINAPI read_key(void){return chord;}
static BOOL WINAPI valid(DWORD value){return value<=0x7ff;}
static BOOL WINAPI save(DWORD value){chord=value;return TRUE;}
static BOOL WINAPI invoke(const MSG *message){return FALSE;}
static void WINAPI probe(MSG *message){
    static BOOL finished;
    if(finished)return;
    RetasKeyOwner owner;
    DWORD newCel='N'|256;
    if(keys->query(RETAS_KEYS_LIVE,FixtureCommand,newCel,&owner)!=RETAS_KEY_OCCUPIED)return;
    finished=TRUE;
    BOOL ok=owner.kind==RETAS_KEY_COMMAND &&
        keys->query(RETAS_KEYS_LIVE,0,'W',&owner)==RETAS_KEY_OCCUPIED && owner.kind==RETAS_KEY_NATIVE_TOOL &&
        keys->query(RETAS_KEYS_LIVE,owner.id,'W',NULL)==RETAS_KEY_FREE &&
        keys->query(RETAS_KEYS_LIVE,0,VK_F22,&owner)==RETAS_KEY_OCCUPIED &&
        owner.kind==RETAS_KEY_PLUGIN && owner.id==FixtureCommand &&
        keys->query(RETAS_KEYS_DRAFT,FixtureCommand,VK_F22,NULL)==RETAS_KEY_UNAVAILABLE &&
        keys->assign(RETAS_KEYS_LIVE,FixtureCommand,newCel,NULL)==RETAS_ASSIGN_CONFLICT && chord==VK_F22 &&
        keys->assign(RETAS_KEYS_LIVE,FixtureCommand,0,NULL)==RETAS_ASSIGN_OK && !chord &&
        keys->assign(RETAS_KEYS_LIVE,FixtureCommand,VK_F22,NULL)==RETAS_ASSIGN_OK && chord==VK_F22;
    WCHAR path[MAX_PATH];
    DWORD n=GetEnvironmentVariableW(L"RETAS_SHORTCUT_PROBE",path,MAX_PATH);
    if(n && n<MAX_PATH){
        HANDLE f=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_NEW,0,NULL);
        if(f!=INVALID_HANDLE_VALUE){DWORD written;WriteFile(f,ok?"PASS":"FAIL",4,&written,NULL);CloseHandle(f);}
    }
}
BOOL WINAPI RetasPluginInit(const RetasHost *host, RetasPlugin *plugin){
    keys=host->service(RETAS_SHORTCUT_SERVICE_V2);
    plugin->message=probe;
    const RetasToolShortcut definition={FixtureCommand,L"DevKit QA",read_key,valid,save,VK_F22};
    return keys && keys->registration.control(&definition,invoke);
}
""", encoding="utf-8")
    dll = work / "fixture.dll"
    subprocess.run([zig, "cc", "-target", "x86-windows-gnu", "-shared", "-s", "-I", sdk,
                    source, sdk / "module.def", "-o", dll], check=True)
    package = work / "fixture.zip"
    manifest = dict(schema=4, host="stylos-2.6.0-x86", id="shortcut-conflict-qa",
                    name="Shortcut fixture", version="1.0.0", module=dll.name)
    with zipfile.ZipFile(package, "w") as archive:
        archive.write(dll, dll.name)
        archive.writestr("plugin.json", json.dumps(manifest))
    subprocess.run([host/"StylosPluginManager.exe", "--install", host, package], env=env, check=True)


def backup_control_checks(page, mirror, menu_page):
    """Exercise the DevKit control in the dialog draft. The caller cancels it."""
    import winreg
    send = user.SendMessageW
    item = user.GetDlgItem
    row = send(mirror, 0x1a2, -1, "配置备份管理器")
    assert row >= 0, "Missing backup manager control"
    send(mirror, 0x186, row, 0)
    send(page, 273, 0x16ec1, mirror)
    current = item(page, 0x6cd)
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\RETAS\ConfigBackup") as key:
            saved, _ = winreg.QueryValueEx(key, "Shortcut")
    except FileNotFoundError:
        saved = 0
    if not saved:
        assert text(current) == "", "An unassigned control has a live shortcut"
    # Choose a free function key, stage it, then check both ways to unbind.
    for action in (0x6dd, 0x6dc):  # Clear, Restore default
        for vk in range(0x80, 0x85):
            send(item(page, 0x6ec2), 0x100, vk, 1)
            if user.IsWindowEnabled(item(page, 0x6da)):
                break
        else:
            raise AssertionError("No free test chord for backup manager")
        send(page, 273, 0x6da, item(page, 0x6da))
        assert text(current)
        send(page, 273, action, item(page, action))
        assert text(current) == ""

    # The same control is also listed by its menu command. Edits made there
    # must update the Tools draft without creating an unnamed native binding.
    categories = item(menu_page, 0x6d3)
    commands = item(menu_page, 0x6d0)
    for category in range(send(categories, 0x18b, 0, 0)):
        send(categories, 0x186, category, 0)
        send(menu_page, 273, 0x106d3, categories)
        ids = [send(commands, 0x199, i, 0) for i in range(send(commands, 0x18b, 0, 0))]
        if 0x6e78 in ids:
            send(commands, 0x186, ids.index(0x6e78), 0)
            send(menu_page, 273, 0x106d0, commands)
            break
    else:
        raise AssertionError("Missing backup manager menu command")
    assert not text(item(menu_page, 0x6cd))
    for vk in range(0x74, 0x85):
        send(item(menu_page, 0x6cf), 0x100, vk, 1)
        if user.IsWindowEnabled(item(menu_page, 0x6da)):
            break
    else:
        raise AssertionError("No free menu shortcut for backup manager")
    send(menu_page, 273, 0x6da, item(menu_page, 0x6da))
    assigned = text(item(menu_page, 0x6cd))
    send(page, 273, 0x16ec1, mirror)
    assert assigned and text(current) == assigned
    send(menu_page, 273, 0x6dd, item(menu_page, 0x6dd))
    send(page, 273, 0x16ec1, mirror)
    assert not text(current)


def dialog_checks(proc, backup_enabled):
    send = user.SendMessageW
    item = user.GetDlgItem
    frame = wait_for(lambda: next((w for w,c in windows(proc.pid) if c=="DrawFrameWnd"),0), "frame")
    wait_for(lambda: any(c=="CCelWindow" for _,c in windows(proc.pid,frame)), "document canvas")
    user.PostMessageW(frame, 273, 40049, 0)

    def mirror_list():
        for dialog,cls in windows(proc.pid):
            if cls=="#32770":
                for w in children(dialog):
                    if user.GetDlgCtrlID(w)==0x6ec1:
                        return w
    mirror = wait_for(mirror_list, "registered tools")
    page = user.GetParent(mirror)
    dialog = user.GetParent(page)
    picker = send(mirror, 0x1a2, -1, "悬停选色")  # LB_FINDSTRINGEXACT
    assert picker >= 0

    def select(index):
        send(mirror, 0x186, index, 0)
        send(page, 273, 0x16ec1, mirror)

    # The rotation commands belong on the Menu page, and hold-to-rotate
    # should appear only on Tools. Check the IDs, independent of menu text.
    menu_page = next(user.GetParent(w) for w in children(dialog)
                     if user.GetDlgCtrlID(w)==0x6d0 and user.IsWindowVisible(w))
    categories = item(menu_page,0x6d3)
    commands = item(menu_page,0x6d0)
    ids = set()
    for index in range(send(categories,0x18b,0,0)):
        send(categories,0x186,index,0)
        send(menu_page,273,0x106d3,categories)
        ids.update(send(commands,0x199,n,0) for n in range(send(commands,0x18b,0,0)))
    assert {0x6e50,0x6e51,0x6e52} <= ids and 0x6e54 not in ids
    send(categories,0x186,0,0)
    send(menu_page,273,0x106d3,categories)
    if backup_enabled:
        backup_control_checks(page, mirror, menu_page)
    rotate = send(mirror,0x1a2,-1,"快速旋转")
    assert rotate >= 0
    select(rotate)
    send(item(page,0x6ec2),0x100,0x85,1)  # F22 already belongs to the control fixture
    assert "DevKit QA" in text(item(page,0x6d5)) and not user.IsWindowEnabled(item(page,0x6da))
    select(picker)
    capture = item(page,0x6ec2)
    assign = item(page,0x6da)
    for vk in (0xdb,0xdd,0xdc,0xbf,0xba,0xde):
        send(capture, 0x100, vk, 1)
        if user.IsWindowEnabled(assign):
            break
    else:
        raise AssertionError("No free punctuation key in reference profile")
    send(page, 273, 0x6da, assign)
    select(0)
    recorders = [w for w in children(dialog) if user.GetDlgCtrlID(w)==0x6cf]
    assert len(recorders)==3
    for edit in recorders:
        native = user.GetParent(edit)
        send(edit, 0x100, vk, 1)
        assert "悬停选色" in text(item(native,0x6d5))
        assert not user.IsWindowEnabled(item(native,0x6da))
        previous = text(item(native,0x6cd))
        send(native,273,0x6da,item(native,0x6da))
        assert text(item(native,0x6cd))==previous
    user.PostMessageW(dialog,273,2,0)
    wait_for(lambda: not user.IsWindow(dialog), "cancel shortcut draft")

    api = user.RegisterWindowMessageW("RETAS.Stylos.DevKit.v1")
    target = user.RegisterWindowMessageW("RETAS.Stylos.Settings.hover-plane-picker")
    assert send(frame,api,6,target)
    pref = wait_for(lambda: next((w for w,c in windows(proc.pid) if c=="#32770" and item(w,1762)),0), "preferences")
    hot = wait_for(lambda: next((w for w in children(pref) if user.GetDlgCtrlID(w)==4501),0), "picker hotkey")
    picker_page = user.GetParent(hot)

    def candidate(key):
        send(hot, 0x401, key, 0)  # HKM_SETHOTKEY
        send(picker_page,273,(0x300<<16)+4501,hot)
        return text(item(picker_page,4502))

    assert "已分配" in candidate(0x24e)  # HOTKEYF_CONTROL + N
    send(hot,0x100,ord("W"),1)
    send(hot,0x101,ord("W"),0xc0000001)
    assert "已分配" in text(item(picker_page,4502))
    assert "DevKit QA" in candidate(0x85)  # VK_F22
    user.PostMessageW(pref,273,1,0)
    alert = wait_for(lambda: next((w for w,c in windows(proc.pid) if c=="#32770" and text(w)=="悬停选色"),0), "conflict veto")
    button = wait_for(lambda: next((w for w in children(alert) if text(w)=="确定"),0), "warning button")
    user.PostMessageW(button,0xf5,0,0)
    wait_for(lambda: not user.IsWindow(alert), "close warning")
    assert user.IsWindow(pref)
    assert "已分配" not in candidate(vk)  # previous dialog's draft was cancelled
    assert "已分配" not in candidate(0)
    user.PostMessageW(pref,273,2,0)
    print("PASS native menu, tool and Other drafts, preferences, native and external control conflicts, cancel and OK guard")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--folder", type=Path, required=True)
    cli.add_argument("--profile", type=Path, required=True)
    cli.add_argument("--zig", default="zig")
    args = cli.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        host = work/"studio/Stylos"
        shutil.copytree(args.folder, host)
        shutil.copytree(args.folder.parent/"Common Files", host.parent/"Common Files")
        shutil.copytree(args.profile, work/"profile")
        env = dict(os.environ, APPDATA=str(work/"profile"), LOCALAPPDATA=str(work), TEMP=str(work), TMP=str(work))
        fixture(work, host, env, args.zig)
        result = work/"sdk-probe.txt"
        env["RETAS_SHORTCUT_PROBE"] = str(result)
        from PIL import Image
        drawing = work/"drawing.bmp"
        Image.new("RGB",(16,16),"white").save(drawing)
        import configparser
        features = configparser.ConfigParser(interpolation=None)
        features.read(host/".stylos-plugins/modules.ini", encoding="utf-16")
        with launch(host/"Stylos.exe", drawing, env) as proc:
            wait_for(lambda: result.exists() and result.stat().st_size==4, "live DevKit query and assignment")
            assert result.read_bytes()==b"PASS"
            dialog_checks(proc, features.getboolean("Features", "ConfigBackup", fallback=False))
