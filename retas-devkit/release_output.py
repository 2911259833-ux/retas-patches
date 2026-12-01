"""Shared output layout for release builders in this checkout."""
from pathlib import Path
import re
from tempfile import NamedTemporaryFile

PACKAGES = Path(__file__).resolve().parents[1] / "packages"


def find_package(directory, basename):
    """Prefer the highest numbered release; allow historical unsuffixed archives."""
    stem = Path(basename).stem
    pattern = re.compile(re.escape(stem) + r"-([0-9]+)\.([0-9]+)\.([0-9]+)\.zip", re.I)
    candidates = []
    for path in directory.glob(stem + "-*.zip"):
        match = pattern.fullmatch(path.name)
        if match and path.is_file():
            candidates.append((tuple(map(int, match.groups())), path))
    return max(candidates)[1] if candidates else directory / basename


def add_output_options(parser):
    parser.add_argument("--MANUAL", "--manual", dest="manual", action="store_true",
                        help="Write selected component guides as Markdown in manuals/")
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--out", "--OUTDIR", "--outdir", dest="out", type=Path,
                        help="Write ZIPs directly to this directory")
    output.add_argument("--latest", action="store_true", help="Write ZIPs directly to packages/latest")


def output_directory(args, component, version):
    if args.out is not None:
        return args.out
    return PACKAGES / "latest" if args.latest else PACKAGES / component / version


def write_archive(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    # Only replace a prior release after the complete new ZIP is on disk.
    temporary = NamedTemporaryFile(dir=path.parent, delete=False)
    pending = Path(temporary.name)
    try:
        with temporary:
            temporary.write(data)
        pending.replace(path)
    finally:
        if pending.exists():
            pending.unlink()
