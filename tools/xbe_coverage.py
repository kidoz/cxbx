#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rank static kernel imports and join HLE registrations, candidates and runtime evidence."""

import argparse
import csv
import hashlib
import json
import re
import sys
from collections import Counter
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
for directory in (HERE, HERE / "oovpa", HERE / "xdkaudit", HERE / "kernelaudit"):
    sys.path.insert(0, str(directory))

import check_kernel_thunks as kernel  # noqa: E402
import xdk_audit  # noqa: E402

import scan_oovpa  # noqa: E402
import xbe_api_usage  # noqa: E402
from xbe_metadata import Image  # noqa: E402

type Row = dict[str, Any]


def inputs(paths: list[Path]) -> list[Path]:
    result = []
    for p in paths:
        if p.is_dir():
            result.extend(
                sorted(
                    q for q in p.rglob("*") if q.suffix.lower() in (".iso", ".xbe") and q.is_file()
                )
            )
        else:
            result.append(p)
    if not result:
        raise ValueError("no title images")
    return result


def kernel_report(paths: list[Path], probes: Path) -> Row:
    users: dict[int, list[str]] = {}
    linked: dict[int, list[str]] = {}
    images: dict[str, Row] = {}
    probe_rows = []
    incomplete = False
    for p in paths:
        image = Image(p)
        key = hashlib.sha256(image.raw).hexdigest()
        if key in images:
            images[key]["paths"].append(str(p))
            continue
        imports = image.imports()
        images[key] = {"paths": [str(p)], "imports": imports}
        for n in imports or []:
            users.setdefault(n, []).append(key)
    for d in sorted(probes.iterdir()):
        if not ((d / "Makefile").exists() or (d / "build.py").exists()):
            continue
        binary = d / "bin/default.xbe"
        status = "missing"
        if binary.is_file():
            imports = Image(binary).imports()
            newer = any(
                f.stat().st_mtime > binary.stat().st_mtime
                for f in d.iterdir()
                if f.is_file()
                and (f.name in ("Makefile", "build.py") or f.suffix in (".c", ".cpp", ".h"))
            )
            status = "unknown" if imports is None else "source-newer" if newer else "built"
            for n in imports or []:
                linked.setdefault(n, []).append(d.name)
        incomplete |= status != "built"
        probe_rows.append({"name": d.name, "status": status})
    if not probe_rows:
        raise ValueError("no probe recipes found")
    thunks = kernel.load_thunks()
    with (HERE / "kernelaudit/xboxkrnl_ordinals.csv").open(encoding="utf-8") as file:
        entries = csv.DictReader(line for line in file if not line.startswith("#"))
        rows: list[Row] = []
        for r in entries:
            n = int(r["ordinal"])
            if n in users:
                rows.append(
                    dict(
                        ordinal=n,
                        name=r["name"],
                        kind=r["kind"],
                        titles=users[n],
                        count=len(users[n]),
                        probes=linked.get(n, []),
                        wired=n in thunks and kernel.derive_name(thunks[n]) is not None,
                    )
                )
    rows.sort(key=lambda r: (bool(r["probes"]), -r["count"], r["ordinal"]))
    return {
        "schema_version": 1,
        "images": images,
        "probes": probe_rows,
        "incomplete_probe_set": incomplete,
        "imports": rows,
        "unprobed": sum(not r["probes"] for r in rows),
    }


def runtime(path: Path) -> dict[str, Row]:
    result: dict[str, Row] = {}
    current = None
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            if m := re.search(r"Locating HLE Information for (\w+) ([\d.]+?)\.\.\.(.*)", line):
                current = result.setdefault(
                    m[1] + " " + m[2], {"passes": [], "patches": [], "misses": [], "xrefs": []}
                )
                current["passes"].append(m[3].strip())
            if current is None:
                continue
            if m := re.search(r"HLE\| miss entry=(\d+)", line):
                current["misses"].append(int(m[1]))
            if m := re.search(r"HLE\| patch entry=(\d+) addr=0x(\w+) redirect=0x(\w+)", line):
                current["patches" if int(m[3], 16) else "xrefs"].append(
                    {"entry": int(m[1]), "address": int(m[2], 16)}
                )
    return result


def hle_report(
    path: Path, scan: bool, log: Path | None, sdk_map: Path | None, sections: list[str]
) -> Row:
    image = Image(path)
    digest = hashlib.sha256(image.raw).hexdigest()
    records = runtime(log) if log else {}
    verified = False
    if log and log.with_name("summary.json").is_file():
        saved = (
            json.loads(log.with_name("summary.json").read_bytes()).get("provenance", {}).get("xbe")
        )
        if saved and saved != digest:
            raise ValueError("run summary belongs to a different XBE")
        verified = bool(saved)
    patches = {p["address"] for lib in records.values() for p in lib["patches"]}
    sdk = {}
    if sdk_map:
        for line in sdk_map.read_text(encoding="utf-8").splitlines():
            if match := re.match(r"(0x[0-9A-Fa-f]+)\s+(\S+)", line):
                sdk[int(match[1], 16)] = {"name": match[2], "suspect": "!!" in line}
    calls: Counter[int] = Counter()
    scanned = []
    if sections:
        xbe = xbe_api_usage.Xbe(path)
        for name in sections:
            if name not in xbe.sections:
                raise ValueError(f"unknown section {name}")
            bounds = xbe.sections[name]
            scanned.append(bounds)
            calls.update(
                t for _, t, _ in xbe_api_usage.scan_calls(xbe, bounds, bounds, patches | sdk.keys())
            )
    tables = {(r["library"], r["version"]): r["table"] for r in xdk_audit.parse_hle_database(ROOT)}
    files = sorted((ROOT / "src/cxbx/src/hle/dispatch").glob("*.inl"))
    signatures = scan_oovpa.parse_signatures(files) if scan else {}
    mapped = image.mapped() if scan else b""
    libraries = xdk_audit.library_versions(image.raw, path)
    candidates: set[int] = set()
    for lib in libraries:
        classification, table = xdk_audit.classify_requirement(
            lib["library"], lib["version"], tables
        )
        lib.update(classification=classification, table=table)
        if not scan or not table:
            continue
        try:
            entries = scan_oovpa.parse_table(files, table)
        except SystemExit as error:
            lib["scan_error"] = str(error)
            continue
        rows = []
        for sig, fn, all_matches in entries:
            spec = signatures.get(sig)
            hits = []
            if spec:
                pairs = sorted(spec["pairs"])
                hits = [image.base + h for h in scan_oovpa.find_matches(mapped, pairs)]
                candidates.update(hits)
            rows.append(
                dict(
                    signature=sig,
                    function=fn,
                    byte_candidates=hits if spec else None,
                    patch_all=all_matches,
                    requires_xrefs=bool(spec and spec["xrefcount"]),
                    observed_hooks=sorted(patches.intersection(hits)),
                )
            )
        lib["scan"] = rows
    return {
        "schema_version": 1,
        "sha256": digest,
        "libraries": libraries,
        "runtime": records,
        "log_identity_verified": verified,
        "addresses": [
            {
                "address": f"0x{v:08X}",
                "sdk": sdk.get(v),
                "direct_sites": calls[v] if any(lo <= v < hi for lo, hi in scanned) else None,
                "byte_candidate": v in candidates if scan else None,
                "observed_hook": v in patches if patches else None,
            }
            for v in sorted(patches | calls.keys() | sdk.keys())
        ],
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="command", required=True)
    k = sub.add_parser("kernel", help="deduplicate XBE and root disc images and rank imports")
    k.add_argument("paths", type=Path, nargs="+")
    k.add_argument("--probes", type=Path, default=ROOT / "tests/suite/probes")
    h = sub.add_parser("hle", help="inspect one XBE or disc")
    h.add_argument("image", type=Path)
    h.add_argument(
        "--scan", action="store_true", help="scan byte candidates without resolving xrefs"
    )
    h.add_argument("--log", type=Path)
    h.add_argument("--sdk-map", type=Path, help="xdklib map output for this image")
    h.add_argument(
        "--section", action="append", default=[], help="count direct branch sites with Capstone"
    )
    ap.add_argument("--out", type=Path)
    args = ap.parse_args()
    try:
        if args.command == "kernel":
            report = kernel_report(inputs(args.paths), args.probes)
        else:
            report = hle_report(args.image, args.scan, args.log, args.sdk_map, args.section)
        data = json.dumps(report, indent=2) + "\n"
        if args.out:
            args.out.write_text(data, encoding="utf-8")
        else:
            sys.stdout.write(data)
        return 0
    except (OSError, ValueError, ImportError, xdk_audit.AuditError) as error:
        print(f"xbe_coverage: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
