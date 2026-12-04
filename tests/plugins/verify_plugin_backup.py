"""Exercise backup compatibility and selective recovery on a temporary Stylos baseline."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from zipfile import ZipFile


def check(manager, baseline):
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        host = root / "Stylos"
        host.mkdir()
        shutil.copyfile(baseline, host / "Stylos.exe")
        env = dict(os.environ, APPDATA=str(root / "profile"))

        def run(command, *args, success=True):
            result = subprocess.run([manager, command, host, *args], env=env, capture_output=True)
            assert (result.returncode == 0) == success, (command, result.stdout, result.stderr)
            return result.stdout

        for key in ("aaa", "bbb"):
            with ZipFile(root / (key + ".zip"), "w") as package:
                manifest = dict(schema=4, host="stylos-2.6.0-x86", id=key, name="同名/测试", version="1.10.2",
                                files=[key + ".txt"])
                package.writestr("plugin.json", json.dumps(manifest))
                package.writestr("files/" + key + ".txt", key)
        run("--install", root / "aaa.zip", root / "bbb.zip")
        backup = root / "backup.zip"
        run("--backup", backup)
        with ZipFile(backup) as package:
            manifest = json.loads(package.read("backup.json"))
            assert manifest["format"] == "retas.packages/3"
            rows = manifest["plugins"]
            assert [r["file"] for r in rows] == ["同名_测试-1.10.2.zip", "同名_测试-1.10.2 (bbb).zip"]
            members = {r["id"]: package.read("packages/" + r["file"]) for r in rows}
            assert all(hashlib.sha256(members[r["id"]]).hexdigest() == r["hash"] for r in rows)

        legacy = root / "legacy.zip"
        with ZipFile(legacy, "w") as archive:
            archive.writestr("backup.json", json.dumps(dict(format="retas.packages/2", scope="all",
                            plugins=[{k: v for k, v in r.items() if k != "file"} for r in rows])))
            for r in rows:
                archive.writestr("packages/" + r["hash"] + ".zip", members[r["id"]])
        run("--restore", legacy, "--disable", "bbb")
        assert b"bbb disabled" in run("--list")
        assert not (host / "bbb.txt").exists()
        run("--restore", backup)
        assert b"bbb enabled" in run("--list")

        damaged = root / "damaged.zip"
        with ZipFile(damaged, "w") as archive:
            archive.writestr("backup.json", json.dumps(manifest))
            for r in rows:
                archive.writestr("packages/" + r["file"], members[r["id"]] if r["id"] == "aaa" else b"bad ZIP")
        before = (host / ".stylos-plugins/installed-v2.json").read_bytes()
        run("--restore", damaged, success=False)
        assert before == (host / ".stylos-plugins/installed-v2.json").read_bytes()
        run("--restore", damaged, "--disable", "bbb")
        assert b"bbb disabled" in run("--list")
        run("--uninstall", "bbb")
        run("--restore", damaged, "--disable", "bbb")
        assert b"bbb " not in run("--list")
        run("--verify")
        # Reapplying a cached layout must still detect changes to managed files.
        installed = host / "aaa.txt"
        installed.write_bytes(b"external edit")
        run("--install", root / "aaa.zip", success=False)
        assert installed.read_bytes() == b"external edit"
        print("Readable names, collisions, v2/v3 restore, disabled and missing damaged packages passed.")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("manager", type=Path)
    cli.add_argument("baseline", type=Path)
    args = cli.parse_args()
    check(args.manager.resolve(strict=True), args.baseline.resolve(strict=True))
