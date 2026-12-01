"""Check contributor metadata and selected-package builds without host images."""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "retas-devkit"))
from pack import pack, license_bytes, versioned_name
from release_output import find_package
sys.path.insert(0, str(ROOT / "tools"))
from package_selection import select_packages


def manifest(path):
    with zipfile.ZipFile(path) as archive:
        return json.loads(archive.read("plugin.json"))


with TemporaryDirectory() as tmp:
    work = Path(tmp)
    source = work / "source"
    source.mkdir()
    (source / "plugin.json").write_text('{"schema":4,"id":"test","version":"2.1.0","tags":["Art"]}', encoding="utf-8")
    (source / "contributor").write_text("Richard\n\n珠峰\nrichard\n", encoding="utf-8-sig")
    (source / "LICENSE").write_text("Sample plugin license", encoding="utf-8")
    archive = work / "sample.zip"
    archive = pack(source, archive, tags=["art", "修饰键"], authors=["珠峰"])
    assert archive.name == "sample-2.1.0.zip"
    assert versioned_name(archive.name,"2.1.0") == archive.name
    assert versioned_name("sample-1.0.0.zip","2.1.0") == archive.name
    result = manifest(archive)
    with zipfile.ZipFile(archive) as z:
        assert z.read("LICENSE") == b"Sample plugin license"
    assert license_bytes(source, text="custom terms") == b"custom terms"
    for file, text in [(None, None), ("LICENSE", "ambiguous"), (None, "  ")]:
        try:
            license_bytes(source, file, text)
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid license declaration accepted")
    assert result["authors"] == ["Richard", "珠峰"] and result["tags"] == ["Art", "修饰键"]

    output = work / "only these packages"
    build = [sys.executable, str(ROOT / "tools/build_plugins.py"), "--OUTDIR", str(output)]
    subprocess.run([*build, "--PACKAGE", "shortcut-backup", "retas-devkit"], check=True)
    archives = list(output.glob("*.zip"))
    assert len(archives) == 2
    sdk = find_package(output,"Retas-DevKit.zip")
    with zipfile.ZipFile(sdk) as z:
        assert sdk.name == versioned_name("Retas-DevKit.zip",json.loads(z.read("sdk.json"))["version"])
    plugin = manifest(output / "Stylos-Shortcut-Backup-x86-1.0.0.zip")
    assert plugin["authors"] == ["珠峰"] and plugin["tags"] == []
    assert (output / "README.md").is_file() and not (output / "manuals").exists()
    assert (output / "LICENSE").read_bytes() == (ROOT / "LICENSE").read_bytes()
    assert subprocess.run([*build, "--PACKAGE", "does-not-exist"], capture_output=True).returncode != 0
    known = ["plugin-manager", "retas-devkit"] + [
        json.loads(path.read_bytes())["id"] for top in ("better-canvas", "stylos")
        for path in (ROOT / top).rglob("plugin.json") if path.with_name("build.json").exists()]
    assert select_packages(known) == select_packages(known, ["ALL"]) == known
    distribution = ROOT / "distribute.txt"
    assert set(known) - set(select_packages(known, lists=[distribution])) == {
        "crossover-pressure", "crossover-shortcuts", "high-dpi", "windows-ink", "tablet-native"}
    first, second = work / "first.txt", work / "second.txt"
    first.write_text("shortcut-backup : on\nretas-devkit : on\n", encoding="utf-8-sig")
    second.write_text("# local override\nretas-devkit : off\n", encoding="utf-8")
    assert select_packages(known, ["ALL"], [first, second]) == known
    listed = work / "list output"
    subprocess.run([sys.executable, str(ROOT / "tools/build_plugins.py"),
                    "--PACKAGELIST", str(first), str(second), "--OUTDIR", str(listed), "--MANUAL"], check=True)
    assert [p.name for p in listed.glob("*.zip")] == ["Stylos-Shortcut-Backup-x86-1.0.0.zip"]
    assert sorted(p.name for p in (listed / "manuals").iterdir()) == ["README.md", "shortcut-backup.md"]
    assert "(manuals/shortcut-backup.md)" in (listed / "README.md").read_text("utf-8")
    subprocess.run([sys.executable, str(ROOT / "tools/package_bundle.py"), str(listed), "Sample", "8.3.0",
                    "--OUTDIR", str(work)], check=True)
    with zipfile.ZipFile(work / "Sample-8.3.0.zip") as z:
        assert "Stylos-Shortcut-Backup-x86-1.0.0.zip" in z.namelist()
        assert "(Stylos-Shortcut-Backup-x86-1.0.0.zip)" in z.read("README.md").decode()
    old = work / "old names"
    old.mkdir()
    for name in ("widget.zip","widget-1.1.9.zip","widget-1.1.10.zip"):
        (old / name).touch()
    assert find_package(old,"widget.zip").name == "widget-1.1.10.zip"
