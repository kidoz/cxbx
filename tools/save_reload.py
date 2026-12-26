#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run save and reload scenarios in separate guests sharing one fresh title data root."""

import argparse
import json
import sys
import tempfile
from pathlib import Path

import compare_runs
import compatibility
import run_audit

type Row = compatibility.Row


def transfers(log: Path, phase: str) -> dict[str, int]:
    audit = run_audit.Files(1)
    paths: dict[str, int] = {}
    overwritten: set[str] = set()
    operations = {"write", "write-completion"} if phase == "save" else {"read", "read-completion"}
    for row in run_audit.transfers(log, audit):
        path = (row.get("path") or "").casefold()
        size = row.get("info")
        if phase == "reload" and row["op"] == "write":
            # A title can create a default save on startup and immediately read it.
            overwritten.add(path)
        if (
            row["op"] in operations
            and row["status"] == "0x00000000"
            and path.startswith("u:\\")
            and path not in overwritten
            and not path.endswith(("\\savemeta.xbx", "\\saveimage.xbx"))
            and size
            and size != 0xFFFFFFFF
            and size <= (row.get("len") or 0)
        ):
            paths[path] = paths.get(path, 0) + size
    if any(audit.totals[k] for k in ("malformed", "untracked", "missing_status")):
        raise ValueError(f"{phase}: incomplete file audit")
    return paths


def check(plan: Path, exe: Path, out: Path) -> int:
    entries = compatibility.read_plan(plan.resolve())
    if [s["name"] for s in entries.entries] != ["save", "reload"]:
        raise ValueError("expected save then reload")
    for entry in entries.entries:
        env = entry.setdefault("env", {})
        if not isinstance(env, dict) or "CXBX_TITLE_DATA_ROOT" in env:
            raise ValueError("the runner manages the title data root")
        env["CXBX_FILEIO_TRACE"] = "2"
        if entry["repeat"] != 1 or entry.get("performance") or entry.get("audio_prime"):
            raise ValueError("use one functional attempt per phase without audio priming")
    rows = compatibility.scenarios(entries)
    if rows[0]["argv"][0] != rows[1]["argv"][0] or not all(r["checkpoints"] for r in rows):
        raise ValueError("use the same XBE and explicit checkpoints for both phases")
    if not exe.is_file():
        raise ValueError("missing emulator executable")
    out.mkdir(parents=True, exist_ok=True)
    folder = Path(tempfile.mkdtemp(prefix="persistence-", dir=out)).resolve()
    store = folder / "data"
    store.mkdir()
    print(folder / "persistence.json", flush=True)
    report: Row = {"schema_version": 1, "phases": {}, "status": "inconclusive"}
    try:
        for row in rows:
            phase = row["name"]
            argv = row["argv"]
            index = argv.index("--isolated-data")
            argv[index : index + 1] = ["--data-root", str(store)]
            trial = folder / phase
            trial.mkdir()
            code = compatibility.execute([row], trial, exe.resolve(), None, None)
            attempt = json.loads((trial / "batch.json").read_bytes())["attempts"][0]
            report["phases"][phase] = {"status": attempt["status"]}
            if code:
                report["status"] = "fail" if code == 1 else "inconclusive"
                return code
            summary = trial / attempt["summary"]
            run = compare_runs.load(summary)
            if run["settings"].get("data_root") != str(store) or run["settings"]["isolated_data"]:
                raise ValueError("guest used a different title data root")
            identity = {key: run["provenance"][key] for key in ("xbe", "exe", "dll")}
            if not all(identity.values()) or identity != report.setdefault("identity", identity):
                raise ValueError("guest or emulator image changed")
            files = transfers(summary.with_name("run.log"), phase)
            report["phases"][phase]["bytes_by_path"] = files
            if not files:
                raise ValueError(f"{phase}: no confirmed U: transfer")
        saved = report["phases"]["save"]["bytes_by_path"]
        loaded = report["phases"]["reload"]["bytes_by_path"]
        common = sorted(saved.keys() & loaded.keys())
        report["shared_files"] = common
        if not common:
            raise ValueError("reload did not read a file written during save")
        report["status"] = "pass"
        print(f"Matched {len(common)} user data file(s) and both sets of checkpoints")
        return 0
    except (OSError, ValueError, KeyError, TypeError) as error:
        report["error"] = str(error)
        raise
    finally:
        (folder / "persistence.json").write_text(
            json.dumps(report, indent=2) + "\n", encoding="utf-8"
        )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plan", type=Path)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--out", type=Path, default=Path(__file__).parent / "run")
    args = parser.parse_args()
    try:
        return check(args.plan, args.exe, args.out)
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
        print(f"save_reload: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
