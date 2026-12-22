#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Group title-run failures by matching exception code and symbolized location."""

import argparse
import json
import re
import sys
from collections import defaultdict, deque
from pathlib import Path
from typing import Any

import guest_stack

type Row = dict[str, Any]
HEX = r"(0x[0-9a-fA-F]+)"
FAULT = re.compile(r"^Emu \((0x\w+)\): Vectored exception \[" + HEX + r"\]@" + HEX)
MODULE = re.compile(r"^Emu \((0x\w+)\): Vectored EIP = (.+?)\+" + HEX)
UNHANDLED = re.compile(r"^UNHANDLED\| code=" + HEX + " eip=" + HEX)
EXIT = re.compile(r"^cxbx: batch process exited with code (-?\d+)")
SECTION = re.compile(r"section\s+(\S+)\s+" + HEX + r"\.\." + HEX)
SYMBOL = re.compile(r"symbol (\S+) " + HEX)
HOOK = re.compile(r"hle-(?:hook|xref)\s+(\S+)\s+entry=(\d+) addr=" + HEX)


def guest_location(path: Path, address: int, title: str) -> tuple[str, str | None]:
    raw = f"0x{address:08X}"
    if not path.is_file():
        return raw, None
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    for line in lines:
        if (
            line.startswith("title_id ")
            and line.partition(" ")[2].partition(" ")[0].lower().removeprefix("0x") != title.lower()
        ):
            return raw, None
    for line in lines:
        section = SECTION.match(line)
        if not section or not int(section[2], 16) <= address < int(section[3], 16):
            continue
        base = int(section[2], 16)
        label = f"{section[1]}+0x{address - base:X}"
        nearest = None
        lower = base
        for item in lines:
            if hook := HOOK.match(item):
                if int(hook[3], 16) == address:
                    return label, f"{hook[1]} entry {hook[2]}"
            if sym := SYMBOL.match(item):
                start = int(sym[2], 16)
                if lower <= start <= address:
                    lower = start
                    nearest = sym[1] if start == address else f"near {sym[1]}+0x{address - start:X}"
        return label, nearest
    return raw, None


def identify(folder: Path, summary: Row, image_path: Path | None = None) -> Row | None:
    log = folder / "run.log"
    if not log.is_file():
        return None
    code = summary.get("log", {}).get("batch_exit")
    if code == 0:
        return None
    # Limit work on archived polling logs. Never follow paths supplied inside a summary.
    with log.open("rb") as stream:
        start = max(0, log.stat().st_size - 2 * 1024 * 1024)
        stream.seek(start)
        if start:
            stream.readline()
        lines = stream.read().decode("utf-8", errors="replace").splitlines()
    if code is None:
        code = next((int(m[1]) for line in reversed(lines) if (m := EXIT.match(line))), None)
    if not code:
        return None
    code &= 0xFFFFFFFF
    unhandled = next(
        (
            int(m[2], 16)
            for line in reversed(lines)
            if (m := UNHANDLED.match(line)) and int(m[1], 16) == code
        ),
        None,
    )
    address = unhandled
    tid = None
    module = None
    details: list[str] = []
    stack: list[str] = []
    preceding: deque[Row] = deque(maxlen=8)
    history: list[Row] = []
    current: Row | None = None
    for line in lines:
        if match := FAULT.match(line):
            tid = None
            candidate = int(match[3], 16)
            current = None
            if int(match[2], 16) == code:
                current = dict(thread=match[1], eip=f"0x{candidate:08X}")
            if int(match[2], 16) == code and (unhandled is None or unhandled == candidate):
                tid, address, module = match[1], candidate, None
                history = [row for row in preceding if row["thread"] == tid]
                details.clear()
                stack.clear()
            if current:
                preceding.append(current)
        elif name := MODULE.match(line):
            location = f"{name[2].lower()}+0x{int(name[3], 16):X}"
            if current and current["thread"] == name[1]:
                current["location"] = location
            if tid == name[1]:
                module = location
        elif current and line.startswith(f"Emu ({current['thread']}): Vectored last D3D call: "):
            current["last_d3d_call"] = line.rsplit(": ", 1)[-1][:120]
        elif tid and line.startswith(f"Emu ({tid}): Vectored "):
            entry = line.partition("Vectored ")[2]
            if len(stack) < 312 and entry.startswith(("chain[", "ESP=", "bytes:", "stack")):
                stack.append(entry[:256])
            if entry.startswith(("access ", "bytes:", "ESP=", "EAX=", "frame[", "stack[")):
                if len(details) < 24:
                    details.append(entry[:256])
    if address is None:
        return None
    title = summary.get("title_id", "")
    symbol = None
    if module:
        location = module
    else:
        location, symbol = guest_location(folder / "symbols.txt", address, title)
    provenance = summary.get("provenance", {})
    walk = guest_stack.unwind(stack, address, image_path, provenance.get("xbe"))
    for frame in walk["frames"] + walk["scan_candidates"]:
        frame["location"], frame["symbol"] = guest_location(
            folder / "symbols.txt", frame["return_address"], title
        )
    image = provenance.get("xbe") or title or folder.name
    return {
        "code": f"0x{code:08X}",
        "location": location,
        "symbol": symbol,
        "eip": f"0x{address:08X}",
        "evidence": "unhandled" if unhandled is not None else "matching exit",
        "image": image,
        "title_id": title,
        "runtime": provenance.get("dll"),
        "identity": "hash" if provenance.get("xbe") else "unverified",
        "fault_context": details,
        "preceding_matching_faults": history,
        "stack": walk,
    }


def group(root: Path) -> Row:
    groups: dict[tuple[str, str, str], list[Row]] = defaultdict(list)
    scanned = 0
    errors = []
    for path in sorted(root.rglob("summary.json")):
        scanned += 1
        try:
            failure = identify(path.parent, json.loads(path.read_bytes()))
            if failure:
                key = (failure["image"], failure["code"], failure["location"])
                groups[key].append({**failure, "run": str(path.parent.relative_to(root))})
        except (OSError, ValueError, TypeError, AttributeError, IndexError) as exc:
            errors.append(f"{path.relative_to(root)}: {exc}")
    return {
        "scanned": scanned,
        "errors": errors,
        "groups": [
            {
                "image": key[0],
                "code": key[1],
                "location": key[2],
                "count": len(items),
                "runs": items,
            }
            for key, items in sorted(groups.items(), key=lambda entry: -len(entry[1]))
        ],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument(
        "--json", action="store_true", help="emit all groups and examples on stdout"
    )
    args = parser.parse_args()
    if not args.directory.is_dir():
        parser.error("provide a directory of completed runs")
    data = group(args.directory)
    if args.json:
        print(json.dumps(data, indent=2))
    else:
        print(f"{data['scanned']} summaries, {len(data['groups'])} groups")
        for entry in data["groups"]:
            item = entry["runs"][0]
            print(
                f"{entry['count']:4}  {item['title_id']} {item['code']} {item['location']} "
                f"{item['symbol'] or ''} [{item['identity']}]  {item['run']}"
            )
        for error in data["errors"]:
            print(error, file=sys.stderr)
    return 2 if data["errors"] else 0


if __name__ == "__main__":
    sys.exit(main())
