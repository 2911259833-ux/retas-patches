"""Offline regression tests for binding packages, LAA drift, and dependency ranges."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import zipfile

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"retas-devkit"))
from release_output import find_package


def verify(manager, base, plugins):
    with TemporaryDirectory() as tmp:
        work = Path(tmp)
        host = work / "host"
        host.mkdir()
        exe = host / "Stylos.exe"
        shutil.copyfile(base, exe)
        appdata = work / "profile"
        profile = appdata / "CELSYS/RETAS STUDIO/Stylos/2.0/Preference/shortcut.rac"
        profile.parent.mkdir(parents=True)
        profile.write_bytes(b"CARC" + struct.pack("<HI", 256, 4) + b"SLTS" + struct.pack("<4I",4,0,4,0))
        env = {**os.environ, "APPDATA": str(appdata)}

        def run(*args, success=True):
            r = subprocess.run([manager, args[0], host, *args[1:]], capture_output=True, env=env)
            assert (r.returncode == 0) == success, (args, r.stderr)

        def package(name, version, requires=None, shortcuts=None):
            manifest = dict(schema=4, host="stylos-2.6.0-x86", id=name, name=name, version=version)
            if shortcuts is not None:
                manifest["shortcuts"] = shortcuts
            if requires is not None:
                manifest["requires"] = requires
            path = work / (name + ".zip")
            with zipfile.ZipFile(path, "w") as z:
                z.writestr("plugin.json",json.dumps(manifest))
                z.writestr("layout.json","{}")
            return path

        run("--setup")
        # Default unmodified keys must leave native tools alone. A plugin
        # version update must also preserve keys the user explicitly cleared.
        saved = profile.read_bytes()
        tool = struct.pack("<IIIIB", 13, 1, 5, 42, ord("W"))
        with_tool = saved[:-8] + tool
        profile.write_bytes(with_tool)
        bindings = [dict(command="QA_ACTION", modifiers=0, candidates="WX")]
        run("--install", package("binding-probe","1.0.0",shortcuts=bindings))
        assigned = profile.read_bytes()
        assert b"QA_ACTION" + struct.pack("<HH",ord("X"),0) in assigned
        profile.write_bytes(with_tool)
        run("--install", package("binding-probe","1.0.1",shortcuts=bindings))
        assert profile.read_bytes() == with_tool
        run("--uninstall","binding-probe")
        profile.write_bytes(saved)

        # Resolve a masked anchor without an RVA, name its edit and use it as
        # a relocation target. Repeated signatures must fail without changes.
        original = exe.read_bytes()
        pe = struct.unpack_from("<I",original,60)[0]
        table = pe+24+struct.unpack_from("<H",original,pe+20)[0]
        rva,size,raw = struct.unpack_from("<III",original,table+12)
        section_name = original[table:table+8].rstrip(bytes(1)).decode()
        section = original[raw:raw+size]
        position = next(i for i in range(64,4096) if section.count(section[i+1:i+16]) == 1)
        expected = section[position:position+4]
        probe = package("probe","1.0.0")
        def anchor(signature):
            with zipfile.ZipFile(probe,"w") as z:
                z.writestr("plugin.json",json.dumps(dict(schema=4,host="stylos-2.6.0-x86",id="probe",name="probe",version="1.0.0")))
                z.writestr("layout.json",json.dumps(dict(
                    edits=[dict(name="anchor",section=section_name,signature="sig",mask="mask",expected="expected",data="value")],
                    relocations=[dict(region="anchor",address=0,target="anchor",addend=0)])))
                z.writestr("sig",signature)
                z.writestr("mask",bytes([0])+bytes([255])*(len(signature)-1))
                z.writestr("expected",expected)
                z.writestr("value",bytes(4))
        anchor(bytes([section[position]^255])+section[position+1:position+16])
        run("--install",probe)
        assert struct.unpack_from("<I",exe.read_bytes(),raw+position)[0]==rva+position
        run("--uninstall","probe")
        assert exe.read_bytes()==original
        anchor(bytes(5))
        run("--install",probe,success=False)
        assert exe.read_bytes()==original
        consumer = package("consumer","1.0.0",[dict(id="library",ranges=[
            dict(minimum="0.3",includeMinimum=False,maximum="0.4"),dict(minimum="0.6",maximum="0.7"),dict(minimum="1.0.2")])])
        state = host / ".stylos-plugins/installed-v2.json"
        before = state.read_bytes()
        for version in ["0.3.0","0.4.0","0.5.2","0.7.0","1.0.1"]:
            run("--install",consumer,package("library",version),success=False)
            assert before == state.read_bytes()
        for version in ["0.3.1","0.6.78","1.0.2","2.3.4"]:
            run("--install",consumer,package("library",version))
        before = state.read_bytes()
        run("--disable","library",success=False)
        run("--uninstall","library",success=False)
        run("--install",package("library","1.0.2",[dict(id="consumer")]),success=False)
        assert before == state.read_bytes()
        run("--disable","consumer")
        run("--uninstall","library")
        run("--enable","consumer",success=False)

        data = bytearray(exe.read_bytes())
        pe = struct.unpack_from("<I",data,60)[0]
        data[pe+22] ^= 32
        large = data[pe+22] & 32
        struct.pack_into("<I",data,pe+88,0)
        exe.write_bytes(data)
        run("--verify")
        run("--install",find_package(plugins,"Stylos-ConfigBackup-x86.zip"),find_package(plugins,"Stylos-Shortcut-Backup-x86.zip"),find_package(plugins,"Stylos-Extended-Shortcuts-x86.zip"))
        assert exe.read_bytes()[pe+22] & 32 == large
        archive = work/"version.skeys"
        run("--backup-keys",archive)
        with zipfile.ZipFile(archive) as z:
            assert z.read("shortcut.rac") == profile.read_bytes()
            assert json.loads(z.read("version.json"))["hash"] == hashlib.sha256(profile.read_bytes()).hexdigest()
        run("--import-keys",profile,work/"native.skeys")
        raw = work/"broken.rac"
        raw.write_bytes(profile.read_bytes()[:-1])
        run("--import-keys",raw,work/"invalid.skeys",success=False)
        assert not (work/"invalid.skeys").exists()

        # Change a byte outside the PE header. An LAA exemption must not mask it.
        valid = exe.read_bytes()
        data = bytearray(valid)
        data[0x10004] ^= 1
        exe.write_bytes(data)
        run("--verify",success=False)
        run("--disable","extended-shortcuts",success=False)
        run("--self-uninstall",success=False)
        assert exe.read_bytes() == data
        exe.write_bytes(valid)
        run("--self-uninstall")
        assert exe.read_bytes() == base.read_bytes()
        print("PASS range boundaries, batch ordering, cycle and reverse dependencies, LAA, code drift, shortcut archives, uninstall")


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ("manager","base","plugins"):
        parser.add_argument("--"+name,required=True,type=Path)
    args=parser.parse_args()
    verify(args.manager.resolve(),args.base.resolve(),args.plugins.resolve())
