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
    (root / "asset.tmp").write_bytes(b"disc data")
    subprocess.run([sys.argv[1], root, blocked, system], check=True, timeout=20)
    if (root / "asset.tmp").exists() or (root / "asset.bin").read_bytes() != b"disc data":
        raise SystemExit("Disc cache rename did not publish the expected file")
    for folder in ("TDATA", "UDATA", "CxbxCache", "CxbxCacheX", "CxbxCacheY"):
        mapped = root / folder / "1234abcd"
        if not mapped.is_dir() or (mapped / "CACHE").is_dir() != (folder == "CxbxCache"):
            raise SystemExit(f"Unexpected guest drive layout in {mapped}")
