"""Resolve package IDs and ordered UTF-8 distribution lists for both builders."""
import argparse
from pathlib import Path


def select_packages(known, explicit=(), lists=()):
    known = list(known)
    selected = set() if explicit or lists else set(known)

    def check(name, where):
        name = "retas-devkit" if name == "devkit" else name
        if name not in known:
            raise ValueError(f"{where}unknown package {name!r}. Available: {', '.join(sorted(known))}")
        return name

    for path in lists:
        path = Path(path)
        for line_number, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
            line = line.partition("#")[0].strip()
            if not line:
                continue
            where = f"{path}:{line_number}: "
            name, sep, setting = line.partition(":")
            setting = setting.strip().lower()
            if not sep or setting not in ("on", "off"):
                raise ValueError(where + "expected package-id : on or package-id : off")
            name = check(name.strip(), where)
            if setting == "on":
                selected.add(name)
            else:
                selected.discard(name)

    for name in explicit:
        if name.upper() == "ALL":
            selected.update(known)
        else:
            selected.add(check(name, ""))
    return [name for name in known if name in selected]


def add_selection_options(parser):
    parser.add_argument("--PACKAGE", "--package", dest="packages", action="append", nargs="+",
                        default=[], metavar="ID", help="Include package IDs or ALL (repeatable)")
    parser.add_argument("--PACKAGELIST", "--packagelist", dest="lists", action="append", nargs="+",
                        default=[], type=Path, metavar="FILE", help="Read ordered package-id : on/off lists")


def selection_from_args(parser, known, args):
    explicit = [name for group in args.packages for name in group]
    if getattr(args, "only", None):
        explicit.append(args.only)
    try:
        return select_packages(known, explicit, [p for group in args.lists for p in group])
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    # CMake consumes the result at configure time to wire up target dependencies.
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--known", nargs="+", required=True)
    add_selection_options(cli)
    args = cli.parse_args()
    print(";".join(selection_from_args(cli, args.known, args)))
