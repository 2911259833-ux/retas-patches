"""Shared output layout for release builders in this checkout."""
from pathlib import Path
from tempfile import NamedTemporaryFile

PACKAGES = Path(__file__).resolve().parents[1] / "packages"


def add_output_options(parser):
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--out", type=Path, help="Write ZIPs directly to this directory")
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
