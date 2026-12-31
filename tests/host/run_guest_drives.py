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
    cache = root / "CxbxCache" / "1234abcd"
    (cache / "CACHE" / "nested").mkdir(parents=True)
    (cache / "CACHE" / "nested" / "old").touch()
    (cache / "old").touch()
    preserved = [
        root / name / "1234abcd" / "keep" for name in ("UDATA", "TDATA", "CxbxCacheX", "CxbxCacheY")
    ]
    preserved.append(root / "CxbxCache" / "1234abce" / "keep")
    for marker in preserved:
        marker.parent.mkdir(parents=True)
        marker.write_bytes(b"keep")
    subprocess.run([sys.argv[1], root, blocked, system], check=True, timeout=20)
    if list(cache.iterdir()) != [cache / "CACHE"] or any((cache / "CACHE").iterdir()):
        raise SystemExit("Utility drive format left stale files")
    if any(marker.read_bytes() != b"keep" for marker in preserved):
        raise SystemExit("Utility drive format changed another title or drive")
    if (root / "asset.tmp").exists() or (root / "asset.bin").read_bytes() != b"disc data":
        raise SystemExit("Disc cache rename did not publish the expected file")
    for folder in ("TDATA", "UDATA", "CxbxCache", "CxbxCacheX", "CxbxCacheY"):
        mapped = root / folder / "1234abcd"
        if not mapped.is_dir() or (mapped / "CACHE").is_dir() != (folder == "CxbxCache"):
            raise SystemExit(f"Unexpected guest drive layout in {mapped}")
