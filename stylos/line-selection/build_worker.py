"""Build the two x64 CEL consumers against the same cached host-independent codec."""
import errno
import msvcrt
from pathlib import Path
import sys
import time

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent / "motion-check" / "worker"))
from build import main

if __name__ == "__main__":
    output = Path(sys.argv[sys.argv.index("--out") + 1]).name
    cache = Path(sys.argv[sys.argv.index("--build") + 1])
    cache.mkdir(parents=True, exist_ok=True)
    # Parallel CMake package targets may request either executable first.
    with (cache / "worker-build.lock").open("a+b") as lock:
        lock.seek(0)
        while True:
            try:
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
                break
            except OSError as error:
                if error.errno != errno.EACCES:
                    raise
                time.sleep(.25)
        main(here, output)
