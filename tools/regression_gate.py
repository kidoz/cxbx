#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rebuild the current checkout and run host and optional guest regression checks."""

import argparse
import json
import os
import subprocess
import sys
import tempfile
import tomllib
from pathlib import Path

import check_emulation_fix
import compatibility
import nightly_regression
import run_title

DEFAULT_TESTS = ["host-input-translation", "host-nv2a-pgraph-transform-state"]

# Select related subsystems together. A D3D8 change can reach the same
# vertex or texture code as a raw NV2A submission.
GRAPHICS = ("d3d-", "nv2a-", "vsh-", "psh-", "yuy2-")
AUDIO = ("dsound-", "pcm-", "xbox-adpcm", "null-audio")
KERNEL = ("stack-", "system-memory-", "seh-", "fs-content-", "guest-file-", "pci-")


def changed_files(staged: bool) -> list[str]:
    # Disable rename detection so moving code across subsystems covers both.
    commands = [
        ["diff", "--name-only", "--no-renames", "-z", "--cached" if staged else "HEAD", "--"]
    ]
    if not staged:
        commands.append(["ls-files", "--others", "--exclude-standard", "-z", "--"])
    paths: list[str] = []
    for command in commands:
        data = subprocess.check_output(["git", *command], timeout=30)
        paths.extend(os.fsdecode(path) for path in data.split(b"\0") if path)
    return paths


def subsystem(path: str) -> str | None:
    name = path.lower().replace("\\", "/")
    if name.endswith(("meson.build", "meson_options.txt", "meson.options", ".wrap", ".ini")):
        return "shared"
    if not name.endswith(
        (
            ".cpp",
            ".c",
            ".h",
            ".hpp",
            ".inl",
            ".inc",
            ".vert",
            ".frag",
            ".asm",
            ".glsl",
            ".comp",
            ".xbe",
        )
    ):
        return None
    parts = name.split("/")
    stem = parts[-1].split(".")[0]
    if "probes" in parts:
        stem = parts[parts.index("probes") + 1]
    if "nv2a" in parts or stem.startswith(("nv2a", "vsh", "psh")):
        return "nv2a"
    if "vulkan" in parts or stem.startswith("vulkan"):
        return "vulkan"
    if "d3d8" in parts or stem.startswith(("d3d", "yuy2")):
        return "d3d8"
    if "audio" in parts or stem.startswith(
        ("dsound", "ds_", "xact", "pcm", "xbox_adpcm", "null_audio", "process_loopback")
    ):
        return "audio"
    if {"xapi", "input"} & set(parts) or stem.startswith(("xapi", "input", "xinput")):
        return "input"
    if "kernel" in parts or stem.startswith("kernel"):
        return "kernel"
    return "shared"


SUITES = {
    "nv2a": GRAPHICS,
    "vulkan": GRAPHICS,
    "d3d8": GRAPHICS,
    "audio": AUDIO,
    "input": ("input-", "launcher-"),
    "kernel": KERNEL,
}


def select_tests(paths: list[str], available: set[str]) -> list[str]:
    tests = set(DEFAULT_TESTS)
    for path in paths:
        area = subsystem(path)
        if area == "shared":
            return sorted(tests | available)
        if area:
            tests.update(t for t in available if t.removeprefix("host-").startswith(SUITES[area]))
    return sorted(tests)


def impact(paths: list[str]) -> compatibility.Row:
    """Prioritize scenarios by configured code path, retaining other titles as controls."""
    files = {path: area for path in paths if (area := subsystem(path))}
    areas = set(files.values())
    selected = set(areas)
    if "shared" in areas:
        selected.update(SUITES)
    if selected & {"d3d8", "nv2a", "vulkan"}:
        selected.update({"d3d8", "nv2a", "vulkan"})
    probes = []
    for plan in (nightly_regression.SHARED, nightly_regression.AUDIO):
        for row in tomllib.loads(plan.read_text(encoding="utf-8-sig"))["scenario"]:
            if subsystem(row["xbe"]) in selected:
                probes.append(row["name"])
    games = []
    for game in tomllib.loads(nightly_regression.GAMES.read_text(encoding="utf-8-sig"))["scenario"]:
        profile = run_title.TITLE_PROFILES.get(game["title_id"].lower(), {})
        direct = bool(areas - {"nv2a", "d3d8"})
        direct |= "nv2a" in areas and profile.get("CXBX_NV2A_RASTER") == "1"
        direct |= "d3d8" in areas and "D3D8" not in profile.get("CXBX_HLE_SKIP", "").split(",")
        if areas:
            games.append(
                {
                    "name": game["name"],
                    "goal": game["review_goal"],
                    "priority": "primary" if direct else "control",
                }
            )
    return {"files": files, "subsystems": sorted(areas), "probes": probes, "games": games}


def affected_tests(build: Path, paths: list[str]) -> list[str]:
    entries = json.loads((build / "meson-info/intro-tests.json").read_bytes())
    available = {
        row["name"]
        for row in entries
        if row["name"].startswith("host-") and row["suite"] == ["cxbx"]
    }
    if not available:
        raise ValueError("no ordinary Meson host tests found")
    return select_tests(paths, available)


def classify(batch: compatibility.Row) -> int:
    """Only repeatable failures with comparable inputs should mark a revision bad."""
    verdicts: dict[str, set[str]] = {}
    for attempt in batch["attempts"]:
        status = attempt["status"]
        comparison = attempt.get("comparison", {})
        if status not in {"pass", "fail", "different"} or comparison.get("verdict") not in {
            "match",
            "different",
        }:
            return 2
        verdicts.setdefault(attempt["name"], set()).add(status)
    if not verdicts or any(len(statuses) != 1 for statuses in verdicts.values()):
        return 2
    return int(any(statuses != {"pass"} for statuses in verdicts.values()))


def check(args: argparse.Namespace) -> int:
    build = args.build_dir.resolve()
    metadata = json.loads((build / "meson-info/meson-info.json").read_bytes())
    if not Path(metadata["directories"]["source"]).samefile(Path.cwd()):
        raise ValueError("Meson build belongs to another checkout")
    if args.pre_commit and subprocess.run(["git", "diff", "--quiet", "--"], timeout=30).returncode:
        raise ValueError("unstaged tracked edits would change the build being checked")
    if bool(args.plan) != bool(args.baseline):
        raise ValueError("provide a plan and its reviewed batch.json together")
    rows = []
    if args.plan:
        rows = compatibility.scenarios(args.plan.resolve())
        compatibility.baseline_paths(rows, args.baseline, None)
        # A bisect search can use a fixed runner from another worktree.
        for row in rows:
            row["argv"].extend(["--source-root", str(Path.cwd())])
    folder = Path(tempfile.mkdtemp(prefix="gate-", dir=build))
    print(f"Regression results in {folder}", flush=True)
    head = subprocess.run(
        ["git", "rev-parse", "--verify", "HEAD"], capture_output=True, text=True, timeout=30
    )
    if head.returncode == 0:
        (folder / "revision.txt").write_text(head.stdout, encoding="utf-8")
    # Bisect must run the same tests at every revision regardless of its diff.
    paths = [] if args.bisect else changed_files(args.pre_commit)
    if not args.bisect:
        (folder / "impact.json").write_text(
            json.dumps(impact(paths), indent=2) + "\n", encoding="utf-8"
        )
    tests = args.test or (DEFAULT_TESTS if args.bisect else affected_tests(build, paths))
    (folder / "tests.json").write_text(json.dumps(tests, indent=2) + "\n", encoding="utf-8")
    print(f"Selected {len(tests)} host tests", flush=True)
    code = check_emulation_fix.build_and_test(build, tests, folder)
    if code == 1 and args.bisect:
        # A nonzero Meson exit alone can be a runner or configuration error.
        log = build / "meson-logs" / f"{folder.name}.json"
        with log.open(encoding="utf-8") as results:
            if not any(
                row["result"] == "FAIL" and row["name"].split(":")[-1] in tests
                for row in map(json.loads, results)
            ):
                return 2
    if code or not rows:
        return code
    exe = build / "src/cxbx/cxbx.exe"
    if not exe.is_file() or not exe.with_name("Cxbx.dll").is_file():
        raise ValueError("candidate build lacks cxbx.exe or Cxbx.dll")
    code = compatibility.execute(rows, folder, exe, args.baseline, None, dashboard=True)
    if args.bisect:
        return classify(json.loads((folder / "batch.json").read_bytes()))
    return code


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--bisect", action="store_true", help="skip inconclusive revisions with 125")
    mode.add_argument("--pre-commit", action="store_true")
    parser.add_argument(
        "--impact", action="store_true", help="print recommended scenarios without building"
    )
    parser.add_argument("--build-dir", type=Path, default=os.getenv("CXBX_GATE_BUILD", "build-min"))
    parser.add_argument("--test", action="append", help="exact Meson host test name, repeatable")
    parser.add_argument("--plan", type=Path, default=os.getenv("CXBX_GATE_PLAN"))
    parser.add_argument("--baseline", type=Path, default=os.getenv("CXBX_GATE_BASELINE"))
    args = parser.parse_args(argv)
    try:
        if args.impact:
            print(json.dumps(impact(changed_files(args.pre_commit)), indent=2))
            return 0
        code = check(args)
    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        subprocess.SubprocessError,
        SystemExit,
    ) as exc:
        print(f"regression_gate: {exc}", file=sys.stderr)
        code = 2
    return 125 if args.bisect and code == 2 else code


if __name__ == "__main__":
    sys.exit(main())
