"""Publish Markdown next to release ZIPs, including parallel CMake builds."""
from contextlib import contextmanager
from dataclasses import dataclass
from hashlib import sha256
import json
import os
from pathlib import Path
import re
from tempfile import gettempdir
from urllib.parse import quote, unquote, urlsplit
from zipfile import ZipFile

from release_output import find_package, write_archive

ROOT = Path(__file__).resolve().parents[1]
UPSTREAM = "https://github.com/kevin-zf1123/retas-patches"


@dataclass
class Component:
    package: Path
    name: str
    source: Path
    aliases: tuple = ()
    frozen: bool = False
    notices: tuple = ()


@contextmanager
def document_lock(directory):
    # Individual CMake targets can publish to the same OUTDIR concurrently.
    name = sha256(os.path.normcase(str(directory)).encode()).hexdigest()
    with (Path(gettempdir()) / ("retas-release-docs-" + name + ".lock")).open("a+b") as lock:
        lock.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(lock.fileno(), msvcrt.LK_LOCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def catalog(directory):
    """Only index components actually present; the released manifest names the version."""
    components = {}
    for base in ("better-canvas", "stylos"):
        for recipe_path in (ROOT / base).rglob("build.json"):
            if not recipe_path.with_name("plugin.json").is_file():
                continue
            recipe = json.loads(recipe_path.read_bytes())
            package = find_package(directory, recipe["package"])
            if not package.is_file():
                continue
            folder = recipe_path.parent
            with ZipFile(package) as z:
                released = json.loads(z.read("plugin.json"))
            key = released["id"]
            guide = folder / recipe.get("guide", "README.md")
            manual = ROOT / "docs/manuals" / (key + ".md")
            frozen = released["version"] != json.loads((folder / "plugin.json").read_bytes())["version"]
            source = manual if manual.is_file() and not frozen else guide
            notices = tuple(folder / path for path in recipe.get("notices", ()))
            components[key] = Component(package, released["name"], source,
                                        (guide, folder, folder / "README.md", manual), frozen, notices)
    manager = find_package(directory, "Stylos-Plugin-Manager-x86.zip")
    if manager.is_file():
        components["plugin-manager"] = Component(manager, "Stylos 插件管理器", ROOT / "plugin-manager/README.md")
    sdk = find_package(directory, "Retas-DevKit.zip")
    if sdk.is_file():
        components["retas-devkit"] = Component(sdk, "RETAS DevKit", ROOT / "retas-devkit/README.md")
    return components


def relocate(markdown, source, destination, local):
    def link(match):
        url = match.group(1)
        parts = urlsplit(url)
        if not parts.path or parts.scheme or parts.netloc:
            return match.group()
        target = (source.parent / unquote(parts.path)).resolve()
        fragment = "#" + parts.fragment if parts.fragment else ""
        if target in local:
            path = os.path.relpath(local[target], destination.parent)
            return "](" + quote(Path(path).as_posix(), safe="/.") + fragment + ")"
        path = quote(target.relative_to(ROOT).as_posix(), safe="/.")
        kind = "tree" if target.is_dir() else "blob"
        return f"]({UPSTREAM}/{kind}/main/{path}{fragment})"

    return re.sub(r"\]\(([^\s()]+)\)", link, markdown)


def publish_documents(directory, *, overview, manuals=()):
    directory = directory.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    with document_lock(directory):
        items = catalog(directory)
        docs = directory / "manuals"
        requested = set(manuals)
        existing = {key for key in items if (docs / (key + ".md")).is_file()}
        included = (requested | existing) & items.keys()
        local = {}
        for key in included:
            component = items[key]
            for ref in (component.source, *component.aliases):
                local[ref.resolve()] = docs / (key + ".md")
            if component.notices:
                with ZipFile(component.package) as z:
                    for notice in component.notices:
                        if notice.name in z.namelist():
                            path = docs / "notices" / key / notice.name
                            local[notice.resolve()] = path
                            write_archive(path, z.read(notice.name))
        if included:
            local[(ROOT / "docs/manuals/README.md").resolve()] = docs / "README.md"
        if overview:
            for name in ("LICENSE", "CONTRIBUTING.md", "CONTRIBUTORS.md"):
                local[ROOT / name] = directory / name

        def copy_text(source, destination, text=None):
            if source.resolve() != destination.resolve():
                if text is None:
                    text = source.read_text(encoding="utf-8-sig")
                for component in items.values():
                    filename = component.package.name
                    base = re.sub(r"-[0-9]+\.[0-9]+\.[0-9]+\.zip$", ".zip", filename)
                    text = text.replace(base, filename)
                body = relocate(text, source, destination, local)
                write_archive(destination, body.encode("utf-8"))

        if included:
            index = ["# 插件使用手册", ""]
            for key in sorted(included):
                component = items[key]
                text = None
                if component.frozen:
                    with ZipFile(component.package) as z:
                        text = z.read("README.md").decode("utf-8-sig")
                copy_text(component.source, docs / (key + ".md"), text)
                index.append(f"- [{component.name}]({key}.md)")
            write_archive(docs / "README.md", ("\n".join(index) + "\n").encode())
        if not overview:
            return
        for name in ("CONTRIBUTING.md", "CONTRIBUTORS.md"):
            copy_text(ROOT / name, directory / name)
        if directory != ROOT:
            write_archive(directory / "LICENSE", (ROOT / "LICENSE").read_bytes())
        readme = ["# Stylos 插件分发包", "",
                  "已安装管理器 0.4.1 或更新版本时，可在「从安装包安装…」中直接选择整个合集 ZIP，也可选择下表的功能插件 ZIP。核对列表后点击「应用更改」。",
                  "首次安装请先解压管理器组件，运行 StylosPluginManager.exe 并选择 Stylos.exe。合集中的管理器和 DevKit 会在插件导入时跳过。", "",
                  "| 组件 | 安装包 | 使用手册 |", "|---|---|---|"]
        for key, component in sorted(items.items()):
            manual = f"[阅读](manuals/{key}.md)" if key in included else "见组件 ZIP 中的 README.md"
            filename = component.package.name
            readme.append(f"| {component.name} | [{filename}]({quote(filename)}) | {manual} |")
        readme += ["", "各组件的许可证见其 ZIP 根目录的 LICENSE。"
                   "[项目许可证](LICENSE) · [贡献者](CONTRIBUTORS.md) · [贡献指南](CONTRIBUTING.md)"]
        if "motion-export" in items:
            package = quote(items["motion-export"].package.name)
            readme += ["", "导出动检预览视频使用 [FFmpeg](https://ffmpeg.org/)，遵循 "
                       "[LGPL 2.1 或更高版本](https://ffmpeg.org/legal.html)。"
                       f"[下载对应源码、许可证和构建脚本（随插件 ZIP）]({package})。"]
        if directory != ROOT:
            write_archive(directory / "README.md", ("\n".join(readme) + "\n").encode())
