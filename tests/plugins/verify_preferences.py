"""Exercise the manager buttons and scrollable preference tabs on a private desktop."""
import argparse
import ctypes as C
from ctypes import wintypes as W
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
from desktop import launch, windows, user, wait_for

def caption(w):
    buf = C.create_unicode_buffer(256)
    user.SendMessageW(w, 13, len(buf), buf)
    return buf.value

def prepare(lab, args):
    host = lab / "Studio/Stylos"
    host.mkdir(parents=True)
    for name in ("rcwCmn.dll", "rcwRes.dll", "rtwUtl.dll", "zlib.dll", "share.sys", "InitStup.dat", "InitExcl.exe", "InitInfo.exe"):
        shutil.copy2(args.studio / "Stylos" / name, host / name)
    shutil.copytree(args.studio / "Common Files", host.parent / "Common Files")
    shutil.copy2(args.base, host / "Stylos.exe")
    shutil.copytree(args.profile, lab / "profile")
    (lab / "temp").mkdir()
    env = dict(os.environ, APPDATA=str(lab/"profile"), LOCALAPPDATA=str(lab/"local"),
               TEMP=str(lab/"temp"), TMP=str(lab/"temp"))
    with zipfile.ZipFile(args.manager) as z:
        z.extract("StylosPluginManager.exe", lab)
    sdk = ROOT / "retas-devkit"
    dll = lab / "sample.dll"
    subprocess.run([args.zig, "cc", "-target", "x86-windows-gnu", "-shared", "-s", "-I", sdk,
                    sdk/"examples/view-info/view-info.c", sdk/"module.def", "-o", dll], check=True)
    packages = [args.multiple]
    for i in range(48):
        name = f"page-{i:02d}"
        manifest = dict(schema=4, id=name, name=name, settings=name, version="1.0.0",
                        module=dll.name, host="stylos-2.6.0-x86")
        if i == 1:
            manifest["requires"] = [{"id": "page-00"}]
        path = lab / (name + ".zip")
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("plugin.json", json.dumps(manifest))
            z.write(dll, dll.name)
        packages.append(path)
    result = subprocess.run([lab/"StylosPluginManager.exe", "--install", host, *packages], env=env, capture_output=True)
    assert result.returncode==0, result.stderr.decode("utf8",errors="replace")
    return host, env

def check(host, env):
    send, post, item = user.SendMessageW, user.PostMessageW, user.GetDlgItem
    with launch(host/"StylosPluginManager.exe", None, env) as proc:
        manager = wait_for(lambda: next((w for w,c in windows(proc.pid) if "插件管理器" in caption(w)),0), "manager")
        def control(title):
            return next(w for w,c in windows(proc.pid, manager) if caption(w)==title)
        start, close = control("启动 Stylos"), control("关闭 Stylos")
        assert user.IsWindowEnabled(start) and not user.IsWindowEnabled(close)
        post(control("筛选…"),0xf5,0,0)
        filter_dialog = wait_for(lambda: next((w for w,c in windows(proc.pid) if caption(w)=="筛选插件"),0),"filter")
        choices = [w for w,c in windows(proc.pid,filter_dialog) if "COMBOBOX" in c.upper()]
        def labels(combo):
            result = []
            for i in range(send(combo,0x146,0,0)):
                buf = C.create_unicode_buffer(256)
                send(combo,0x148,i,buf)
                result.append(buf.value)
            return result
        parent_choice = next(w for w in choices if labels(w)==["全部插件", "page-00 (page-00)"])
        send(parent_choice,0x14e,1,0)  # select only parent
        send(user.GetParent(parent_choice),273,(1<<16)|(user.GetDlgCtrlID(parent_choice)&0xffff),parent_choice)
        confirm=next(w for w,c in windows(proc.pid,filter_dialog) if caption(w)=="确定")
        post(confirm,0xf5,0,0)
        wait_for(lambda: not user.IsWindow(filter_dialog),"apply filter")
        rows=next(w for w,c in windows(proc.pid,manager) if "SYSListView32".upper() in c.upper())
        wait_for(lambda:send(rows,0x1004,0,0)==2,"parent and dependent rows")
        post(control("清除筛选"),0xf5,0,0)
        wait_for(lambda:send(rows,0x1004,0,0)==49,"restore full catalog")
        post(start,0xf5,0,0)
        frame = wait_for(lambda: user.FindWindowW("DrawFrameWnd",None), "Stylos launched", 30)
        pid = W.DWORD()
        user.GetWindowThreadProcessId(frame,C.byref(pid))
        try:
            wait_for(lambda: user.IsWindowEnabled(close) and not user.IsWindowEnabled(start), "launch buttons")
            def prefs():
                return wait_for(lambda: next((w for w,c in windows(pid.value) if c=="#32770" and item(w,0x6e66)),0),"preferences")
            def switch(tab, idx):
                send(tab,0x1330,idx,0)  # TCM_SETCURFOCUS sends TCN_SELCHANGE
                assert send(tab,0x130b,0,0)==idx
            post(frame,273,40048,0)
            dialog = prefs()
            tabs, tree, lst = (item(dialog,i) for i in (0x6e65,1762,0x6e66))
            wait_for(lambda:send(lst,0x18b,0,0)==48,"all settings pages")
            assert user.IsWindowVisible(tree) and not user.IsWindowVisible(lst)
            # Search the renamed tree item using native incremental selection.
            send(tree,0x102,ord("原"),1)
            wait_for(lambda:any("原版插件路径" in caption(w) for w,c in windows(pid.value,dialog)),"native plugin path")
            switch(tabs,1)
            assert user.IsWindowVisible(lst) and not user.IsWindowVisible(tree)
            send(lst,0x20a,(-120 & 0xffff)<<16,0)
            assert send(lst,0x18e,0,0)>0  # wheel scrolls before changing the selection
            send(lst,0x100,0x23,0)
            assert send(lst,0x188,0,0)==47 and send(lst,0x18e,0,0)>0
            page=wait_for(lambda:next((w for w,c in windows(pid.value,dialog) if "画布倍率" in caption(w)),0),"selected plugin page")
            send(page,12,0,"test draft")
            switch(tabs,0)
            assert any("原版插件路径" in caption(w) for w,c in windows(pid.value,dialog))
            switch(tabs,1)
            assert send(lst,0x188,0,0)==47 and user.IsWindowVisible(page) and caption(page)=="test draft"
            post(dialog,273,2,0)
            wait_for(lambda:not user.IsWindow(dialog),"cancel")
            api=user.RegisterWindowMessageW("RETAS.Stylos.DevKit.v1")
            page=user.RegisterWindowMessageW("RETAS.Stylos.Settings.page-47")
            assert send(frame,api,6,page)
            dialog=prefs()
            lst=item(dialog,0x6e66)
            wait_for(lambda:user.IsWindowVisible(lst) and send(lst,0x188,0,0)==47,"open settings directly")
            post(dialog,273,1,0)
            wait_for(lambda:not user.IsWindow(dialog) and user.IsWindowEnabled(frame),"accept")
            post(close,0xf5,0,0)
            wait_for(lambda:not user.IsWindow(frame) and user.IsWindowEnabled(start),"normal exit",20)
        finally:
            # Only the instance launched by this test on its private desktop.
            if user.IsWindow(frame):
                for w,c in windows(pid.value):
                    if c=="#32770": post(w,273,2,0)
                post(frame,0x10,0,0)
                wait_for(lambda:not user.IsWindow(frame),"close test host",15)
    print("PASS parent-only dropdown, start/close, native page, 48 plugin pages, scrolling, selection and direct settings")

if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    for name in ("studio","profile","base","manager","multiple"):
        cli.add_argument("--"+name, type=Path, required=True)
    cli.add_argument("--zig",default="zig")
    args=cli.parse_args()
    with tempfile.TemporaryDirectory(prefix="retas-preferences-") as tmp:
        check(*prepare(Path(tmp),args))
