"""Per-launch scratch directories shared by the Windows guest runners."""

import shutil
import sys
import tempfile
import time
from collections.abc import Iterator
from contextlib import contextmanager
from pathlib import Path


@contextmanager
def launch_directory(prefix: str, *, keep: bool = False) -> Iterator[Path]:
    """Allow a terminating Windows job time to release its mapped EXE and DLL."""
    directory = Path(tempfile.mkdtemp(prefix=prefix))
    try:
        yield directory
    finally:
        if not keep:
            deadline = time.monotonic() + 3
            while True:
                try:
                    shutil.rmtree(directory)
                    break
                except FileNotFoundError:
                    break
                except OSError as error:
                    if time.monotonic() >= deadline:
                        print(f"Could not remove {directory} ({error})", file=sys.stderr)
                        break
                    time.sleep(0.05)
