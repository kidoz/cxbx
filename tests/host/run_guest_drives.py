"""Exercise guest drive setup inside an isolated title storage directory."""

import subprocess
import sys
import tempfile
from pathlib import Path

with tempfile.TemporaryDirectory(prefix="cxbx-drives-") as directory:
    root = Path(directory)
    blocked = root / "blocked"
    blocked.mkdir()
    (blocked / "CxbxCacheY").touch()
    system = root / "system"
    (system / "XDASH").mkdir(parents=True)
    (system / "XDASHDATA").mkdir()
    subprocess.run([sys.argv[1], root, blocked, system], check=True, timeout=20)
    for folder in ("TDATA", "UDATA", "CxbxCache", "CxbxCacheX", "CxbxCacheY"):
        mapped = root / folder / "1234abcd"
        if not mapped.is_dir() or (mapped / "CACHE").is_dir() != (folder == "CxbxCache"):
            raise SystemExit(f"Unexpected guest drive layout in {mapped}")
