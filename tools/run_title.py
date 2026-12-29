#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""run_title - boot an arbitrary Xbox title in Cxbx, watch it, collect artifacts.

The launcher owns its guest in a Windows job. This harness stops only the
launcher it started and collects frames from a private temporary directory.

    python tools/run_title.py "other/games/Arx Fatalis" --seconds 40 --shots 4
    python tools/run_title.py path/to/default.xbe --dump-frames --profile trace
    python tools/run_title.py "Samurai Showdown V"        # name under other/games/

What the title sent to the speakers is a number too:
    python tools/run_title.py "other/games/Arx Fatalis" --seconds 60 --shots 0 --audio-levels

Feed the run log straight into crash triage:
    cxbxdbg locate <xbe> --log <run-dir>/run.log
"""

import argparse
import hashlib
import json
import math
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import tomllib
from datetime import datetime
from pathlib import Path
from typing import Any, NoReturn

sys.path.insert(0, str(Path(__file__).resolve().parent))
import audio_level
import audio_regression
import frame_profile
import nv2a_capture
import present_progress
import process_profile
import tool_config
import trace_analysis
import trace_crashes
import trace_report
import visual_frames
from launch_temp import launch_directory

GUEST_IMAGE = "default.exe"

# Named environment recipes. `default` is the standard bring-up combo that lets
# titles survive the FS-swap and IRQL-assert classes (see the bring-up notes).
PROFILES = {
    "raw": {},
    "default": {"CXBX_FS_SWAP": "1", "CXBX_SURVIVE_BUGCHECK": "1"},
    "nv2a": {"CXBX_FS_SWAP": "1", "CXBX_SURVIVE_BUGCHECK": "1", "CXBX_NV2A_RASTER": "1"},
    "trace": {"CXBX_FS_SWAP": "1", "CXBX_SURVIVE_BUGCHECK": "1", "CXBX_EXC_TRACE": "1"},
}

# Bring-up environments keyed by XBE title id (8 hex digits, lowercase).
# Applied automatically on top of the selected --profile, so the per-title
# flag archaeology does not have to be re-derived every session; --env still
# overrides, and --no-title-profile disables the layer entirely.
TITLE_PROFILES: dict[str, dict[str, str]] = {
    # Underground relies on native device state and deferred D3D commands.
    "45410047": {"CXBX_HLE_SKIP": "D3D8", "CXBX_NV2A_RASTER": "1"},
    "4541005A": {"CXBX_HLE_SKIP": "DSOUND"},
    # Samurai Shodown V (SN-004) uses the raw NV2A rasterizer and native
    # network startup. The runtime supplies both defaults for normal launches.
    # XG now uploads Morton-order data, so keep the hardware texture layout.
    "534e0004": {
        "CXBX_HLE_SKIP": "XONLINES",
        "CXBX_NV2A_RASTER": "1",
    },
    # Keep KOF 2002's shader constants ordered with its native D3D draws.
    "534e0006": {
        "CXBX_HLE_SKIP": "XONLINES,D3D8",
        "CXBX_NV2A_RASTER": "1",
    },
}
# Backbuffer/scanout dumps the emulator writes to %TEMP% (ground truth for
# "what did it render", unlike PrintWindow which can come back black).
DUMP_GLOBS = [
    "cxbx_draw",
    "cxbx_nv2a_draw",
    "cxbx_frame*.bmp",
    "cxbx_fb*.bmp",
    "cxbx_tex",
]
CAPTURE_RE = re.compile(
    r"^SAVED width=(?P<width>\d+) height=(?P<height>\d+) "
    r"source=(?P<source>\w+) client=(?P<client_width>\d+)x(?P<client_height>\d+) "
    r"samples=(?P<samples>\d+) nonblack=(?P<nonblack>[0-9.]+) "
    r"colors=(?P<colors>\d+) bbox=(?P<bbox>\S+)"
    r"(?: screen=(?P<screen_x>-?\d+),(?P<screen_y>-?\d+)"
    r" window=(?P<window_x>-?\d+),(?P<window_y>-?\d+))?$"
)
NVCRC_RE = re.compile(
    r"NVCRC\| frame=(\d+) addr=0x([0-9A-Fa-f]+) w=(\d+) h=(\d+) crc=0x([0-9A-Fa-f]+)"
)
NVDRAW_RE = re.compile(r"NVDRAW\| frame=(\d+) draw=(\d+)\s+(\w+)")


def die(msg: str) -> NoReturn:
    print(f"run_title: error: {msg}", file=sys.stderr)
    sys.exit(2)


def resolve_xbe(repo: Path, target: str) -> Path:
    p = Path(target)
    if p.suffix.lower() == ".xbe" and p.is_file():
        return p.resolve()
    for cand in (
        p,
        p / "default.xbe",
        repo / "other" / "games" / target,
        repo / "other" / "games" / target / "default.xbe",
    ):
        if cand.is_file():
            return cand.resolve()
        if cand.is_dir() and (cand / "default.xbe").is_file():
            return (cand / "default.xbe").resolve()
    die(
        f"could not resolve a default.xbe from {target!r} "
        "(pass an .xbe, a folder, or a name under other/games/)"
    )


def slugify(name: str) -> str:
    return "".join(c if c.isalnum() else "-" for c in name).strip("-").lower() or "title"


def read_xbe_info(path: Path) -> dict[str, Any]:
    """Minimal XBE header read: base, image size, title id, section map.

    Sections are (name, vaddr, vsize) with VAs rebased to the image base; the
    section names live in the file's header block, so VA-to-file translation
    inside [0, header size) resolves them without loading the image.
    """
    data = path.read_bytes()
    if len(data) < 0x16C or data[:4] != b"XBEH":
        die(f"{path.name}: not an XBE")
    (base,) = struct.unpack_from("<I", data, 0x104)
    (image_size,) = struct.unpack_from("<I", data, 0x10C)
    (header_size,) = struct.unpack_from("<I", data, 0x108)
    (cert_addr,) = struct.unpack_from("<I", data, 0x118)
    (nsec,) = struct.unpack_from("<I", data, 0x11C)
    (sectbl_addr,) = struct.unpack_from("<I", data, 0x120)
    title_id = 0
    cert_off = cert_addr - base
    if 0 <= cert_off <= len(data) - 0x10:
        (title_id,) = struct.unpack_from("<I", data, cert_off + 0x08)

    def va_to_header_file(va: int) -> int | None:
        off = va - base
        return off if 0 <= off < min(header_size, len(data)) else None

    sections: list[dict[str, Any]] = []
    table_off = sectbl_addr - base
    for i in range(nsec):
        o = table_off + 0x38 * i
        if o < 0 or o + 0x38 > len(data):
            break
        vaddr, vsize = struct.unpack_from("<II", data, o + 4)
        (name_addr,) = struct.unpack_from("<I", data, o + 20)
        name = "?"
        name_off = va_to_header_file(name_addr)
        if name_off is not None:
            end = data.find(b"\0", name_off, min(header_size, len(data)))
            name = data[name_off : end if end >= 0 else min(header_size, len(data))].decode(
                "latin1"
            )
        sections.append({"name": name, "vaddr": vaddr, "vsize": vsize})
    return {"base": base, "image_size": image_size, "title_id": title_id, "sections": sections}


def write_symbol_sidecar(outdir: Path, xbe: Path, logpath: Path, repo: Path) -> Path:
    """One per-run symbol map: sections, oracle symbols, HLE patch list.

    Every later EIP -- from a trace line, a crash dump, or the thread sampler
    -- becomes nameable offline from this file, including on LTCG titles whose
    code carries no archived x86.
    """
    info = read_xbe_info(xbe)
    lines: list[str] = [f"# CXBX symbol sidecar for {xbe}"]
    lines.append(
        f"title_id {info['title_id']:#010x} base {info['base']:#x} "
        f"image_size {info['image_size']:#x}"
    )
    for s in info["sections"]:
        lines.append(f"section {s['name']:10s} {s['vaddr']:#010x}..{s['vaddr'] + s['vsize']:#010x}")

    # HLE patches with their owning library (the install trace interleaves the
    # "Locating HLE Information for <LIB>" lines around the patch lines).
    library = "?"
    patches = 0
    if logpath.is_file():
        with logpath.open(encoding="utf-8", errors="replace") as stream:
            for line in stream:
                m = re.search(r"Locating HLE Information for (\w+)", line)
                if m:
                    library = m.group(1)
                m = re.search(
                    r"HLE\| (patch|miss) entry=(\d+)(?: addr=0x([0-9A-Fa-f]+))?"
                    r"(?: redirect=0x([0-9A-Fa-f]+))?",
                    line,
                )
                if not m:
                    continue
                patches += 1
                kind, entry, addr, redirect = m.groups()
                if kind == "miss":
                    lines.append(f"hle-miss  {library:10s} entry={entry}")
                elif addr:
                    tag = "xref" if redirect == "00000000" else "hook"
                    lines.append(f"hle-{tag}  {library:10s} entry={entry} addr=0x{addr}")

    # XbSymbolDatabase oracle symbols (independent OOVPA database).
    oracle = repo / "build-xsdb" / "projects" / "cli" / "Release" / "XbSymbolDatabaseCLI.exe"
    symbols = 0
    if oracle.is_file():
        try:
            out = subprocess.run(
                [str(oracle), str(xbe)], capture_output=True, text=True, timeout=120, check=True
            ).stdout
            for line in out.splitlines():
                m = re.match(r"(\S+) = (0x[0-9A-Fa-f]+)", line)
                if m:
                    symbols += 1
                    lines.append(f"symbol {m.group(1)} {m.group(2)}")
        except (OSError, subprocess.SubprocessError) as error:
            lines.append(f"# oracle failed: {error}")

    sidecar = outdir / "symbols.txt"
    sidecar.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"  symbols : {sidecar}  ({patches} hle entries, {symbols} oracle symbols)")
    return sidecar


def child_guest_pid(
    parent_pid: int, guest_image: str = GUEST_IMAGE, timeout: float = 15
) -> int | None:
    """The guest exe spawned by our launcher, by PARENT PID (never by name
    alone -- so a concurrent unrelated Cxbx session is never touched). The
    launcher names the temp exe after the XBE stem (default.xbe -> default.exe,
    evoxdash.xbe -> evoxdash.exe)."""
    ps = (
        f'(Get-CimInstance Win32_Process -Filter "ParentProcessId={parent_pid}" '
        "| Where-Object { $_.Name -eq $env:CXBX_EXPECTED_IMAGE } "
        f"| Select-Object -First 1 -ExpandProperty ProcessId)"
    )
    try:
        r = subprocess.run(
            ["powershell", "-NoProfile", "-Command", ps],
            capture_output=True,
            text=True,
            timeout=timeout,
            env=dict(os.environ, CXBX_EXPECTED_IMAGE=guest_image),
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    except OSError, subprocess.SubprocessError:
        return None
    out = r.stdout.strip()
    return int(out) if out.isdigit() else None


def sample_hang(
    folder: Path, parent: int, guest: int | None, image: str, reason: str
) -> dict[str, Any]:
    """Recheck launcher ownership before sampling a still-live guest."""
    result: dict[str, Any] = {"reason": reason, "status": "guest unavailable"}
    if not guest or child_guest_pid(parent, image, 2) != guest:
        return result
    path = folder / "threads.txt"
    try:
        with path.open("w", encoding="utf-8") as output:
            result["path"] = path.name
            proc = subprocess.run(
                [
                    sys.executable,
                    str(Path(__file__).with_name("sampler.py")),
                    str(guest),
                    "--seconds",
                    "0.5",
                    "--include-waits",
                ],
                stdout=output,
                stderr=subprocess.STDOUT,
                timeout=4,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
        sampled = "# tid " in path.read_text(encoding="utf-8", errors="replace")
        result["status"] = "captured" if not proc.returncode and sampled else "no samples"
    except (OSError, subprocess.SubprocessError) as error:
        result["status"] = str(error)
    return result


def parse_capture_result(raw: str) -> dict[str, Any]:
    match = CAPTURE_RE.match(raw)
    if match is None:
        return {"saved": False, "status": raw or "capture-failed"}
    values = match.groupdict()
    bbox = None if values["bbox"] == "none" else [int(v) for v in values["bbox"].split(",")]
    result: dict[str, Any] = {
        "saved": True,
        "status": "saved",
        "source": values["source"],
        "width": int(values["width"]),
        "height": int(values["height"]),
        "client_width": int(values["client_width"]),
        "client_height": int(values["client_height"]),
        "samples": int(values["samples"]),
        "nonblack_fraction": float(values["nonblack"]),
        "sampled_colors": int(values["colors"]),
        "nonblack_bbox": bbox,
    }
    if values["screen_x"] is not None:
        result["client_screen_origin"] = [int(values["screen_x"]), int(values["screen_y"])]
        result["window_screen_origin"] = [int(values["window_x"]), int(values["window_y"])]
    return result


def capture_window(helper: Path, guest_pid: int | None, out_png: Path) -> dict[str, Any]:
    if guest_pid is None:
        return {"saved": False, "status": "no-guest"}
    try:
        r = subprocess.run(
            [sys.executable, str(helper), "--target-pid", str(guest_pid), "--out", str(out_png)],
            capture_output=True,
            text=True,
            timeout=30,
            creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0,
        )
        raw = (r.stdout.strip().splitlines() or ["capture-failed"])[-1]
        return parse_capture_result(raw)
    except OSError, subprocess.SubprocessError:
        return {"saved": False, "status": "capture-failed"}


def capture_is_visible(capture: dict[str, Any], minimum_colors: int) -> bool:
    return bool(
        capture.get("saved", False)
        and capture.get("sampled_colors", 0) >= minimum_colors
        and capture.get("nonblack_fraction", 0.0) >= 0.01
    )


def nv2a_capture_complete(path: Path | None) -> bool:
    if path is None or not path.is_file() or path.stat().st_size < 28:
        return False
    try:
        with path.open("rb") as stream:
            stream.seek(-28, os.SEEK_END)
            return struct.unpack("<II", stream.read(8)) == (6, 20)
    except OSError, struct.error:
        return False


def select_representative_shot(shots: list[dict[str, Any]]) -> dict[str, Any] | None:
    saved = [shot for shot in shots if shot.get("saved", False)]
    if not saved:
        return None
    return max(
        saved,
        key=lambda shot: (
            shot.get("sampled_colors", 0),
            shot.get("nonblack_fraction", 0.0),
        ),
    )


def collect_dumps(dest: Path, t: Path) -> int:
    """Copy this run's emulator BMP dumps out of %TEMP% into the run dir."""
    n = 0
    for g in DUMP_GLOBS:
        for m in sorted(t.glob(g)):
            try:
                if m.is_dir():
                    if m.name == "cxbx_nv2a_draw":
                        draw_dest = dest / m.name
                        draw_dest.mkdir(exist_ok=True)
                        for f in m.iterdir():
                            if f.is_file() and f.suffix.lower() in {".bmp", ".txt"}:
                                shutil.copy2(f, draw_dest / f.name)
                                n += f.suffix.lower() == ".bmp"
                    else:
                        for f in m.glob("*.bmp"):
                            shutil.copy2(f, dest / f"{m.name}_{f.name}")
                            n += 1
                elif m.suffix.lower() == ".bmp":
                    shutil.copy2(m, dest / m.name)
                    n += 1
            except OSError:
                pass
    return n


def collect_bound_textures(outdir: Path, temp: Path) -> list[str]:
    """Keep requested draw textures separate from screenshot and framebuffer evidence."""
    source = temp / "cxbx_bound_tex"
    saved = []
    for path in sorted(source.glob("*.bmp")):
        if not re.fullmatch(r"f[0-9]{5,10}_d[0-9]{4,10}\.bmp", path.name):
            continue
        dest = outdir / "textures" / path.name
        try:
            dest.parent.mkdir(exist_ok=True)
            shutil.copy2(path, dest)
        except OSError as error:
            print(f"Could not retain {path.name} ({error})", file=sys.stderr)
            continue
        saved.append(dest.relative_to(outdir).as_posix())
    return saved


def digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def provenance(repo: Path, xbe: Path, exe: Path) -> dict[str, Any]:
    dll = exe.with_name("Cxbx.dll")
    result: dict[str, Any] = {
        "xbe": digest(xbe),
        "exe": digest(exe),
        "dll": digest(dll) if dll.is_file() else None,
        "host": hashlib.sha256(platform.node().encode()).hexdigest()[:16],
        "revision": None,
        "dirty": None,
    }
    try:

        def git(*args: str) -> str:
            return subprocess.check_output(
                ["git", *args],
                cwd=repo,
                timeout=5,
                stderr=subprocess.DEVNULL,
                text=True,
                errors="replace",
            ).strip()

        result["revision"] = git("rev-parse", "HEAD")
        result["dirty"] = bool(git("status", "--porcelain", "--untracked-files=no"))
    except OSError, subprocess.SubprocessError:
        pass
    return result


FRAME_TIME = re.compile(
    r"FRMPROF\| frame=([\d.]+)ms replay=([\d.]+)ms \(cpuDraw=([\d.]+)ms "
    r"apply=([\d.]+)ms\) other=(-?[\d.]+)ms"
)
BATCH_EXIT = re.compile(r"batch process exited with code (-?\d+)")


MAX_PAD_FRAMES = 1024  # HostInput::MaxInjectedGamepadFrames


def read_controller(path: Path) -> list[list[int]]:
    pad = tomllib.loads(path.read_text(encoding="utf-8-sig"))
    if set(pad) != {"poll_input"} or not isinstance(pad["poll_input"], list):
        raise ValueError(f"{path}: expected a poll_input recording")
    return pad["poll_input"]


def apply_controller(path: Path, env: dict[str, str], seconds: float) -> None:
    for key, value in env.items():
        if value and key.upper() in {
            "CXBX_INPUT_STATE",
            "CXBX_INPUT_STATE_SEQUENCE",
            "CXBX_INPUT_MASK_SEQUENCE",
            "CXBX_INPUT_SWAP_SEQUENCE",
            "CXBX_INPUT_POLL_SEQUENCE",
        }:
            raise ValueError(f"--controller conflicts with {key}")
    env["CXBX_INPUT_POLL_SEQUENCE"] = controller_sequence(
        read_controller(path), seconds, by_poll=True
    )


def controller_sequence(frames: list[list[int]], seconds: float, *, by_poll: bool = False) -> str:
    if not isinstance(frames, list) or not 1 <= len(frames) <= MAX_PAD_FRAMES:
        raise ValueError(f"input requires 1..{MAX_PAD_FRAMES} frames")
    previous = -1
    result = []
    for frame in frames:
        if (
            not isinstance(frame, list)
            or not 2 <= len(frame) <= 14
            or any(type(v) is not int for v in frame)
        ):
            raise ValueError("expected [position, buttons, up to 8 analog buttons and 4 axes]")
        position, buttons, *values = frame
        if by_poll and previous == -1 and position != 0:
            raise ValueError("poll input must start at zero")
        if (
            not previous < position <= 0xFFFFFFFF
            or (not by_poll and position >= seconds * 1000)
            or not 0 <= buttons <= 65535
        ):
            raise ValueError(
                "input positions must increase within range and buttons must fit 16 bits"
            )
        if any(not 0 <= v <= 255 for v in values[:8]) or any(
            not -32768 <= v <= 32767 for v in values[8:]
        ):
            raise ValueError("invalid input value")
        result.append(f"{position}@" + ",".join(map(str, frame[1:])))
        previous = position
    encoded = ";".join(result)
    if len(encoded) >= 16384:
        # The runtime zero-fills omitted trailing controls. Keep the original
        # encoding whenever it fits so old baseline comparisons remain valid.
        encoded = ";".join(re.sub(r"(?:,0)+$", "", item) for item in result)
    if len(encoded) >= 16384:
        raise ValueError("input sequence exceeds the runtime buffer")
    return encoded


def replay_issue(run: dict[str, Any]) -> str | None:
    """Verify both the poll schedule and the pad values delivered to the guest."""
    settings = run.get("settings", {})
    options = settings.get("options", {})
    swaps = options.get("CXBX_INPUT_SWAP_SEQUENCE")
    polls = options.get("CXBX_INPUT_POLL_SEQUENCE")
    if swaps and polls:
        return "ambiguous controller replay"
    replay = swaps or polls
    if not replay:
        return "missing controller sequence" if settings.get("verify_pad") else None
    expected_polls = []
    transitions: list[list[int]] = []
    log = run["log"]
    events = log.get("input_swaps", [])
    if swaps:
        if not settings.get("verify_pad") or not isinstance(events, list):
            return "incomplete swap replay"
        if len(events) > len(replay.split(";")):
            return "extra swap input events"
        if "swap_origin" in log:
            origin = log["swap_origin"]
            if type(origin) is not int or not 0 <= origin <= 0xFFFFFFFF:
                return "invalid swap origin"
    previous = -1
    for index, item in enumerate(replay.split(";")):
        position, _, values = item.partition("@")
        poll = int(position)
        if swaps:
            expected = f"expected controller state {index} at swap {poll}"
            if index >= len(events):
                return f"incomplete swap replay, {expected}"
            event = events[index]
            if (
                not isinstance(event, list)
                or len(event) != 3
                or any(type(v) is not int for v in event)
            ):
                return expected
            if event[:2] != [index, poll]:
                observed = f"observed state {event[0]} at swap {event[1]} on poll {event[2]}"
                prior = log.get("swap_previous", [])
                if (
                    isinstance(prior, list)
                    and len(prior) == len(events)
                    and type(prior[index]) is int
                ):
                    if 0 <= prior[index] < poll < event[1]:
                        observed += (
                            f" (no reads at swaps {prior[index] + 1} through {event[1] - 1})"
                        )
                return f"{expected}, {observed}"
            poll = event[2]
            if poll <= previous or (index == 0 and poll != 0):
                return "unordered swap replay"
            previous = poll
        else:
            expected_polls.append([index, poll])
        state = [int(value, 0) for value in values.split(",")]
        state += [0] * (13 - len(state))
        if not transitions or transitions[-1][1:] != state:
            transitions.append([poll, *state])
    if not swaps and log.get("input_polls") != expected_polls:
        return "incomplete controller replay"
    recorded = log.get("recorded_pad")
    overflow = log.get("pad_overflow")
    if polls and options.get("CXBX_INPUT_RELEASE_AFTER_POLL") == "1":
        release = log.get("input_release")
        if type(release) is not int or release != expected_polls[-1][1]:
            return "missing or mistimed controller handoff"
        if not settings.get("verify_pad") or not isinstance(recorded, list):
            return "missing controller states before handoff"
        previous = -1
        for state in recorded:
            if (
                not isinstance(state, list)
                or len(state) != 14
                or any(type(value) is not int for value in state)
                or state[0] <= previous
            ):
                return "invalid controller recording"
            previous = state[0]
        if log.get("live_pad_overflow") and len(recorded) == MAX_PAD_FRAMES:
            overflow = False
        recorded = [state for state in recorded if state[0] <= release]
    elif "input_release" in log:
        return "unexpected controller handoff"
    if settings.get("verify_pad") and (overflow or recorded != transitions):
        return "controller states differ from replay"
    return None


def summarize_log(
    logpath: Path, checkpoints: tuple[str, ...] = (), *, audio_start_ms: int | None = None
) -> dict[str, Any]:
    summary: dict[str, Any] = {
        "lines": 0,
        "exception_lines": 0,
        "fatal_lines": 0,
        "warning_lines": 0,
        "overlay_visible": False,
        "nv2a_crc": [],
        "nv2a_draws_per_frame": {},
        "batch_exit": None,
        "launch_error": None,
        "termination_lines": 0,
        "fatal_messages": [],
        "exception_codes": {},
        "checkpoints": [],
        "milestones": [],
        "frame_windows_ms": [],
        "guest_started": False,
        "input_active": False,
        "input_polls": [],
        "visual_sources": {},
        "native_d3d": False,
    }
    try:
        lines = logpath.open(encoding="utf-8", errors="replace")
    except OSError:
        return summary
    pending_fatal = False
    index = 0
    with lines:
        for line in lines:
            summary["lines"] += 1
            if pending_fatal and line.strip():
                summary["fatal_messages"][-1] = line.strip()[:512]
                pending_fatal = False
            if "Fatal Message" in line:
                detail = line.partition("Fatal Message")[2].removeprefix(" ->").strip()
                summary["fatal_messages"].append(detail[:512])
                pending_fatal = not detail
            if "Terminating Process" in line:
                summary["termination_lines"] += 1
            if match := BATCH_EXIT.search(line):
                summary["batch_exit"] = int(match[1]) & 0xFFFFFFFF
            if "Could not create guest process" in line:
                summary["launch_error"] = line.strip()[:512]
            if "Initial thread starting" in line:
                summary["guest_started"] = True
            if line.startswith("XT| "):
                if line.strip() == "XT| #capture ready":
                    summary["capture_ready"] = True
                if match := re.match(r"XT\| #probe (\w+)", line):
                    summary["probe_started"] = match[1]
                elif match := re.match(r"XT\| CHK\s+([\w.]+) .*\bPASS\s*$", line):
                    summary["last_passed_check"] = match[1]
            if (
                "timed input injection active" in line
                or "poll input injection active" in line
                or "swap input injection active" in line
            ):
                summary["input_active"] = True
            if origin := re.fullmatch(r"EmuXapi: swap input origin=(\d{1,10})", line.strip()):
                summary["swap_origin"] = int(origin[1]) if "swap_origin" not in summary else -1
            if event := re.match(
                r"EmuXapi: swap input frame=(\d{1,4}) swap=(\d{1,10}) poll=(\d{1,10}) ", line
            ):
                swaps = summary.setdefault("input_swaps", [])
                if len(swaps) <= MAX_PAD_FRAMES:
                    swaps.append(list(map(int, event.groups())))
                    if prior := re.search(r" previous=(\d{1,10})\s*$", line):
                        summary.setdefault("swap_previous", []).append(int(prior[1]))
            if event := re.search(r"EmuXapi: poll input frame=(\d+) poll=(\d+)", line):
                if len(summary["input_polls"]) <= MAX_PAD_FRAMES:
                    summary["input_polls"].append([int(event[1]), int(event[2])])
            if release := re.fullmatch(
                r"EmuXapi: poll input released after poll=(\d{1,10})", line.strip()
            ):
                summary["input_release"] = int(release[1]) if "input_release" not in summary else -1
            if line.startswith("EmuDSound: the host cannot play sound"):
                summary["silent_audio"] = line.strip()
            if line.startswith("VULKAN| progress "):
                present_progress.observe(summary, line)
                if audio_start_ms is not None and not summary["presents"].get("invalid"):
                    second = (summary["presents"]["last"] - audio_start_ms) // 1000
                    bins = summary.setdefault("audio_present_bins", [])
                    if second >= 0 and (not bins or second > bins[-1]):
                        bins.append(second)
            if line.startswith("VULKAN| visual frame="):
                capture = re.match(r"VULKAN\| visual frame=(\d+) source=(target|upload) ", line)
                if capture and len(summary["visual_sources"]) < 64:
                    summary["visual_sources"][capture[1]] = capture[2]
            if line.startswith("EmuXapi: recorded poll="):
                recorded = summary.setdefault("recorded_pad", [])
                match_pad = re.fullmatch(
                    r"EmuXapi: recorded poll=(\d{1,10}) state=(\d{1,5}(?:,-?\d{1,5}){12})",
                    line.strip(),
                )
                if (
                    match_pad
                    and len(recorded) < MAX_PAD_FRAMES
                    and (
                        int(match_pad[1]) > recorded[-1][0] if recorded else int(match_pad[1]) == 0
                    )
                ):
                    recorded.append([int(match_pad[1]), *map(int, match_pad[2].split(","))])
                else:
                    summary["pad_overflow"] = True
                    summary.pop("live_pad_overflow", None)
            if line.startswith("EmuXapi: recording overflow"):
                # The full recording is unusable, but a completed poll replay
                # can still be checked if only later live input filled the cap.
                frames = summary.get("recorded_pad", [])
                if (
                    not summary.get("pad_overflow")
                    and len(frames) == MAX_PAD_FRAMES
                    and "input_release" in summary
                    and frames[-1][0] >= summary["input_release"]
                ):
                    summary["live_pad_overflow"] = True
                summary["pad_overflow"] = True
            if "Skipped (native D3D submission)" in line:
                summary["native_d3d"] = True
            if index < len(checkpoints) and checkpoints[index] in line:
                summary["checkpoints"].append(checkpoints[index])
                summary["milestones"].append(
                    {"line": summary["lines"], "marker": checkpoints[index]}
                )
                index += 1
            if match := FRAME_TIME.search(line):
                try:
                    times = [float(v) for v in match.groups()]
                except ValueError:
                    continue
                if all(map(math.isfinite, times)) and times[0] > 0:
                    summary["frame_windows_ms"].append(
                        dict(
                            zip(
                                ("frame", "replay", "cpu_draw", "apply", "other"),
                                times,
                                strict=True,
                            )
                        )
                    )
            if "EXC| " in line or "Vectored exception" in line:
                summary["exception_lines"] += 1
                if match := re.search(r"(?:code=|exception \[)0x([a-fA-F0-9]{8})", line):
                    code = match[1].upper()
                    counts = summary["exception_codes"]
                    counts[code] = counts.get(code, 0) + 1
            if "Terminating Process" in line or "Fatal Message" in line:
                summary["fatal_lines"] += 1
            if "*Warning*" in line or "*WARNING*" in line:
                summary["warning_lines"] += 1
            if "NV2A overlay received visible pixels" in line:
                summary["overlay_visible"] = True
            if (match := NVCRC_RE.search(line)) is not None:
                summary["nv2a_crc"].append(
                    {
                        "frame": int(match.group(1)),
                        "address": f"0x{int(match.group(2), 16):08X}",
                        "width": int(match.group(3)),
                        "height": int(match.group(4)),
                        "crc32": f"0x{int(match.group(5), 16):08X}",
                    }
                )
            if (match := NVDRAW_RE.search(line)) is not None:
                frame = match.group(1)
                draw_count = int(match.group(2)) + 1
                summary["nv2a_draws_per_frame"][frame] = max(
                    summary["nv2a_draws_per_frame"].get(frame, 0), draw_count
                )
    return summary


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        prog="run_title", description="Boot an Xbox title in Cxbx and collect artifacts."
    )
    ap.add_argument(
        "target", help="an .xbe, a folder holding default.xbe, or a name under other/games/"
    )
    ap.add_argument("--seconds", type=float, default=30, help="run duration (default 30)")
    ap.add_argument(
        "--sample-timeout", action="store_true", help="sample a late guest before cleanup"
    )
    ap.add_argument(
        "--shots", type=int, default=3, help="window screenshots, evenly spread (0=none)"
    )
    ap.add_argument(
        "--until-visible",
        action="store_true",
        help="stop after a captured client frame has meaningful color variation",
    )
    ap.add_argument(
        "--visible-colors",
        type=int,
        default=32,
        metavar="N",
        help="sampled client colors required by --until-visible (default 32)",
    )
    ap.add_argument(
        "--compact-mmio", action="store_true", help="summarize repeated 32-bit MMIO comparisons"
    )
    ap.add_argument(
        "--trace-trigger",
        choices=sorted(trace_analysis.TRIGGERS),
        help="retain the first matching event with bounded context",
    )
    ap.add_argument("--profile", choices=sorted(PROFILES), default="default", help="env recipe")
    ap.add_argument(
        "--trace-preset",
        choices=sorted(trace_report.PRESETS),
        help="save events.evt and trace.html in the run directory",
    )
    ap.add_argument(
        "--host-channel",
        choices=trace_report.CHANNELS,
        action="append",
        default=[],
        help="capture a binary host channel (repeatable, combines with a preset)",
    )
    ap.add_argument(
        "--no-title-profile",
        action="store_true",
        help="skip the automatic per-title env layer (TITLE_PROFILES)",
    )
    ap.add_argument(
        "--no-symbols",
        action="store_true",
        help="skip writing the symbols.txt sidecar after the run",
    )
    ap.add_argument(
        "--env", action="append", default=[], metavar="K=V", help="extra env var (repeatable)"
    )
    ap.add_argument(
        "--dump-frames",
        action="store_true",
        help="enable the emulator's backbuffer BMP dumps and collect them (ground truth)",
    )
    ap.add_argument(
        "--capture-pushbuffer",
        type=int,
        default=None,
        metavar="FRAME",
        help="capture PFIFO commands/resources through FRAME to a replay bundle",
    )
    ap.add_argument(
        "--audio-levels",
        action="store_true",
        help="record the default audio endpoint's loopback and report its levels in the summary",
    )
    ap.add_argument(
        "--audio-wav",
        action="store_true",
        help="with --audio-levels, also keep the recording as audio.wav (large)",
    )
    ap.add_argument("--out", default=None, help="base output dir (default: tools/run)")
    ap.add_argument("--source-root", type=Path, help="checkout used to build the emulator")
    ap.add_argument("--audio-tones", type=Path, help="check ordered tones from probe TOML")
    ap.add_argument(
        "--audio-prime", action="store_true", help="coordinate isolated tone probe startup"
    )
    ap.add_argument("--audio-source", choices=("endpoint", "process"), default="endpoint")
    ap.add_argument("--audio-min-active-seconds", type=int)
    ap.add_argument("--audio-max-peak-db", type=float)
    ap.add_argument(
        "--audio-min-present-seconds",
        type=int,
        help="minimum full seconds with process audio and presentation progress",
    )
    ap.add_argument(
        "--audio-max-quiet-present-seconds",
        type=int,
        help="maximum consecutive quiet seconds during presentation after audio starts",
    )
    ap.add_argument("--audio-max-underruns", type=int, help="check complete host audio trace")
    ap.add_argument(
        "--frame-profile", action="store_true", help="measure Vulkan frames and write frames.html"
    )
    ap.add_argument(
        "--present-max-gap-seconds",
        type=float,
        help="check for presentation stalls and save the first stalled log tail",
    )
    ap.add_argument("--present-max-slowdown-percent", type=float)
    ap.add_argument("--scenario", default="", help="name of the scenario being measured")
    ap.add_argument("--record-pad", action="store_true", help="save port-zero transitions by poll")
    ap.add_argument("--controller", type=Path, help="replay and verify controller.toml by poll")
    ap.add_argument("--visual-tolerance", type=int, nargs=2, metavar=("DELTA", "PIXELS"))
    ap.add_argument(
        "--visual-frame",
        type=int,
        action="append",
        default=[],
        help="save a zero-based Vulkan present as a BMP (repeat in increasing order)",
    )
    ap.add_argument(
        "--crc-range",
        nargs=2,
        type=int,
        metavar=("FIRST", "LAST"),
        help="record NV2A CRCs and compare only this inclusive range of frames",
    )
    ap.add_argument(
        "--checkpoint", action="append", default=[], help="ordered literal log marker (repeatable)"
    )
    storage = ap.add_mutually_exclusive_group()
    storage.add_argument(
        "--isolated-data", action="store_true", help="use fresh temporary title saves and caches"
    )
    storage.add_argument(
        "--data-root", type=Path, help="reuse a dedicated writable directory for saves and caches"
    )
    ap.add_argument("--exe", default=None, help="cxbx.exe path (default: from tools/config.toml)")
    ap.add_argument(
        "--keep-temp", action="store_true", help="retain this run's private temporary directory"
    )
    args = ap.parse_args(argv)
    args.present = {
        key: value
        for key in ("max_gap_seconds", "max_slowdown_percent")
        if (value := getattr(args, "present_" + key)) is not None
    }
    if args.present:
        try:
            present_progress.validate(args.present)
        except ValueError as exc:
            ap.error(str(exc))
    audio_checks: dict[str, Any] = {
        key: value
        for key in (
            "min_active_seconds",
            "min_present_seconds",
            "max_quiet_present_seconds",
            "max_peak_db",
            "max_underruns",
        )
        if (value := getattr(args, "audio_" + key)) is not None
    }
    if args.audio_prime and not (
        args.audio_tones and args.audio_source == "process" and args.isolated_data
    ):
        die("--audio-prime needs process capture, --audio-tones and --isolated-data")
    try:
        if args.audio_tones:
            audio_checks["tones"], expected_tones = audio_regression.tones(args.audio_tones)
            args.expected_tones = expected_tones
        if audio_checks:
            audio_regression.validate(audio_checks)
    except (OSError, ValueError, TypeError) as exc:
        ap.error(str(exc))
    if "min_present_seconds" in audio_checks and args.audio_source != "process":
        ap.error("--audio-min-present-seconds requires --audio-source process")
    args.audio_checks = audio_checks
    if audio_checks.keys() - {"max_underruns"}:
        args.audio_levels = True
    if "max_underruns" in audio_checks:
        if args.trace_trigger:
            ap.error("underrun counts require a full trace")
        args.host_channel.append("audio")
    if any(
        entry.partition("=")[0].upper() in {"CXBX_VISUAL_FRAMES", "CXBX_RECORD_PAD"}
        for entry in args.env
    ):
        ap.error("use --visual-frame or --record-pad for managed captures")
    if args.visual_tolerance:
        if not args.visual_frame:
            ap.error("visual tolerance requires selected frames")
        try:
            visual_frames.validate_tolerance(args.visual_tolerance)
        except ValueError as exc:
            ap.error(str(exc))
    if args.visual_frame:
        try:
            visual_frames.validate(args.visual_frame)
        except ValueError as exc:
            ap.error(str(exc))
    if args.crc_range and (
        not 0 <= args.crc_range[0] <= args.crc_range[1] <= 0xFFFFFFFF
        or any(entry.partition("=")[0].upper() == "CXBX_NV2A_CRC" for entry in args.env)
    ):
        ap.error("use --crc-range FIRST LAST in ascending order without --env CXBX_NV2A_CRC")
    if (args.trace_preset or args.host_channel or args.trace_trigger) and any(
        entry.partition("=")[0].upper() == "CXBX_TRACE_EVT_FILE" for entry in args.env
    ):
        ap.error("managed tracing chooses its own CXBX_TRACE_EVT_FILE")
    if not math.isfinite(args.seconds) or args.seconds <= 0 or args.shots < 0:
        ap.error("require positive finite seconds and non-negative shots")
    with launch_directory("cxbx-title-", keep=args.keep_temp) as temp:
        if args.keep_temp:
            print(f"Retaining temporary output in {temp}")
        return run_title(args, temp)


def run_title(args: argparse.Namespace, temp: Path) -> int:

    repo = tool_config.repo_root()
    xbe = resolve_xbe(repo, args.target)

    exe = args.exe
    if not exe:
        try:
            cfg = tool_config.load_config(required=True)
            exe = tool_config.config_path_value(cfg, "emulator", "cxbx", "exe", required=True)
        except (FileNotFoundError, KeyError) as e:
            die(f"{e}\n(or pass --exe <path-to-cxbx.exe>)")
    exe = Path(exe)
    if not exe.is_file():
        die(f"emulator exe not found: {exe}")
    if args.data_root is not None:
        args.data_root = args.data_root.resolve()
        try:
            args.data_root.mkdir(exist_ok=True, parents=True)
        except OSError as error:
            die(f"could not prepare --data-root: {error}")

    helper = Path(__file__).resolve().parent / "capture_window.py"

    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    base = Path(args.out) if args.out else (repo / "tools" / "run")
    base.mkdir(parents=True, exist_ok=True)
    outdir = Path(tempfile.mkdtemp(prefix=f"{slugify(xbe.parent.name)}-{stamp}-", dir=base))
    shots_dir = outdir / "shots"
    frames_dir = outdir / "frames"
    shots_dir.mkdir(exist_ok=True)
    if args.dump_frames or args.visual_frame:
        frames_dir.mkdir(exist_ok=True)
    logpath = outdir / "run.log"

    env = dict(os.environ)
    # Never inherit a request to record player input or write renderer captures.
    env.pop("CXBX_RECORD_PAD", None)
    env.pop("CXBX_VISUAL_FRAMES", None)
    env.pop("CXBX_PRESENT_STATS", None)
    env.pop("CXBX_VK_PROFILE", None)
    env.update(PROFILES[args.profile])
    xbe_info = read_xbe_info(xbe)
    title_profile: dict[str, str] | None = None
    title_key = f"{xbe_info['title_id']:08x}"
    if args.no_title_profile:
        env["CXBX_NO_TITLE_PROFILE"] = "1"
    elif title_key in TITLE_PROFILES:
        title_profile = dict(TITLE_PROFILES[title_key])
        env.update(title_profile)
    env_overrides: dict[str, str] = {}
    for kv in args.env:
        if "=" not in kv:
            die(f"--env expects K=V, got {kv!r}")
        k, v = kv.split("=", 1)
        env[k] = v
        env_overrides[k] = v
    if args.controller:
        try:
            apply_controller(args.controller, env, args.seconds)
        except (OSError, ValueError) as error:
            die(str(error))
    if args.frame_profile:
        env["CXBX_VK_PROFILE"] = "1"
        env["CXBX_FRAME_PROFILE"] = "1"
    if args.visual_frame:
        env["CXBX_VISUAL_FRAMES"] = ",".join(map(str, args.visual_frame))
    if args.present or "min_present_seconds" in args.audio_checks:
        env["CXBX_PRESENT_STATS"] = "1"
    verify_pad = bool(env.get("CXBX_INPUT_POLL_SEQUENCE") or env.get("CXBX_INPUT_SWAP_SEQUENCE"))
    if args.record_pad or verify_pad:
        env["CXBX_RECORD_PAD"] = "1"
    if args.crc_range:
        env["CXBX_NV2A_CRC"] = "1"
    if args.compact_mmio:
        env["CXBX_COMPACT_MMIO"] = "1"
    trace_channels = set(args.host_channel)
    if args.trace_trigger:
        env["CXBX_TRACE_TRIGGER"] = args.trace_trigger
        trace_channels.add(trace_analysis.TRIGGERS[args.trace_trigger])
    if args.trace_preset:
        trace_channels.update(trace_report.PRESETS[args.trace_preset])
    trace_path = trace_report.configure(env, outdir, trace_channels) if trace_channels else None
    if args.dump_frames:
        env.setdefault("CXBX_D3D_DUMP_DRAWS", "0:1")
        env.setdefault("CXBX_D3D_DUMP_FRAMES", "1:100000")
        # The scanout BMP budget is consumed at present rate unless gated; scale
        # it with the session so the whole run is sampled, not just its first
        # second (a title's dark boot fade).
        env.setdefault("CXBX_NV2A_SCANOUT_LOG", str(int(args.seconds) + 16))
    capture_path: Path | None = None
    if args.capture_pushbuffer is not None:
        if args.capture_pushbuffer < 0:
            die("--capture-pushbuffer expects a non-negative frame index")
        capture_path = outdir / f"frame{args.capture_pushbuffer:05d}.nv2acap"
        env["CXBX_NV2A_CAPTURE"] = str(capture_path.resolve())
        env["CXBX_NV2A_CAPTURE_FRAME"] = str(args.capture_pushbuffer)

    guest_image = xbe.stem + ".exe"
    # Keep persistent title data at its usual location while isolating dumps.
    env["CXBX_TITLE_DATA_ROOT"] = str(
        temp if args.isolated_data else args.data_root or tempfile.gettempdir()
    )
    env["TEMP"] = env["TMP"] = str(temp)
    identity = provenance(args.source_root or repo, xbe, exe)
    options = {
        k: env[k]
        for k in (
            "CXBX_FS_SWAP",
            "CXBX_SURVIVE_BUGCHECK",
            "CXBX_NO_TITLE_PROFILE",
            "CXBX_HLE_SKIP",
            "CXBX_NV2A_GPU",
            "CXBX_NV2A_NO_STRIP_BATCH",
            "CXBX_NV2A_RASTER",
            "CXBX_FRAME_PROFILE",
            "CXBX_VK_PROFILE",
            "CXBX_KEYBOARD_PAD",
            "CXBX_APU_MUTE",
            "CXBX_AUDIO_STATS",
            "CXBX_INPUT_STATE",
            "CXBX_INPUT_STATE_SEQUENCE",
            "CXBX_INPUT_POLL_SEQUENCE",
            "CXBX_INPUT_RELEASE_AFTER_POLL",
            "CXBX_INPUT_SWAP_SEQUENCE",
            "CXBX_INPUT_MASK_SEQUENCE",
            "CXBX_KERNEL_SKIP_INIT",
            "CXBX_HLE_TRACE",
            "CXBX_FILEIO_TRACE",
            "CXBX_SYNC_TRACE",
            "CXBX_THREAD_SAMPLE_MS",
            "CXBX_TRACE",
            "CXBX_COMPACT_MMIO",
            "CXBX_TRACE_TRIGGER",
            "CXBX_NV2A_METHOD_STATS",
            "CXBX_NV2A_DRAW_TRACE",
            "CXBX_NV2A_CRC",
            "CXBX_NV2A_PERF",
            "CXBX_D3D_CALL_STATS",
            "CXBX_CRC_TRACE",
        )
        if k in env
    }

    tone_dirs = []
    if args.audio_prime:
        # The XDK probe can mount T: under the zero ID during early boot.
        # Only use this launch's private storage, never the user's saves.
        for key in {title_key, "00000000"}:
            storage = temp / "TDATA" / key
            storage.mkdir(parents=True, exist_ok=True)
            (storage / "tone.wait").touch()
            tone_dirs.append(storage)
    cmd = [str(exe), "--run", str(xbe), "--log", str(logpath)]
    print(f"run_title: {xbe.parent.name}")
    print(f"  exe      : {exe}")
    print(
        f"  profile  : {args.profile}  {PROFILES[args.profile] or '(none)'}"
        + ("  +dump-frames" if args.dump_frames else "")
    )
    if title_profile is not None:
        print(f"  title env: {title_profile}  (title id {title_key}; --no-title-profile disables)")
    print(f"  out dir  : {outdir}")
    print(f"  duration : {args.seconds:g}s, {args.shots} shot(s)\n")

    # Endpoint loopback may include other applications.
    recorder: audio_level.Recorder | audio_level.ProcessRecorder | None = None
    audio_start_ms: int | None = None
    audio_error: str | None = None
    if args.audio_levels and args.audio_source == "endpoint":
        recorder = audio_level.Recorder()
        try:
            recorder.start()
        except audio_level.AudioCaptureError as error:
            print(f"  audio    : not recorded ({error})")
            recorder, audio_error = None, str(error)

    started_at = datetime.now().astimezone().isoformat(timespec="seconds")
    started = time.monotonic()
    try:
        p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
    except BaseException:
        if recorder is not None:
            try:
                recorder.stop()
            except audio_level.AudioCaptureError:
                pass
        raise
    try:
        print(f"  launcher pid {p.pid}; locating guest child...")

        guest: int | None = None
        for _ in range(20):  # guest spawns after XBE->exe convert (~1-2s)
            if p.poll() is not None or time.monotonic() - started >= args.seconds:
                break
            guest = child_guest_pid(
                p.pid, guest_image, max(0.01, min(15, args.seconds - (time.monotonic() - started)))
            )
            if guest:
                break
            time.sleep(min(0.5, max(0, args.seconds - (time.monotonic() - started))))
        print(f"  guest pid    {guest if guest else '(not found -- window shots disabled)'}")
        if guest is None and p.poll() is not None:
            print("  WARNING: launcher exited before child discovery. Check run.log.")

        if args.audio_levels and args.audio_source == "process":
            # Target the process that owns the render stream. Capturing the
            # Python runner before the guest exists can return only silence.
            if guest is None or p.poll() is not None:
                audio_error = "no live guest found for process audio"
            else:
                recorder = audio_level.ProcessRecorder(
                    exe.resolve().parent.parent.parent / "tests/host/process_loopback.exe",
                    guest,
                    prime=args.audio_prime,
                )
                try:
                    recorder.start(
                        timeout=16 if args.audio_prime else audio_level.OPEN_TIMEOUT_SECONDS
                    )
                except audio_level.AudioCaptureError as error:
                    recorder, audio_error = None, str(error)
                else:
                    if args.present or "min_present_seconds" in args.audio_checks:
                        audio_start_ms = present_progress.tick_ms()
                    for storage in tone_dirs:
                        (storage / "tone.ready").touch()

        # Schedule shots evenly across the run; always sample near the end too.
        shot_times: list[float] = []
        if args.shots > 0:
            step = args.seconds / (args.shots + 1)
            shot_times = [step * (i + 1) for i in range(args.shots)]

        shots: list[dict[str, Any]] = []
        shots_taken, exited_early, stopped_on_visible = 0, False, False
        stall: dict[str, Any] | None = None
        threads: dict[str, Any] | None = None
        limit = args.present.get("max_gap_seconds")
        for i, when in enumerate([*shot_times, args.seconds]):
            while (remaining := when - (time.monotonic() - started)) > 0:
                monitor = bool(limit and stall is None)
                try:
                    p.wait(timeout=min(remaining, 0.5) if monitor else remaining)
                    break
                except subprocess.TimeoutExpired:
                    if monitor:
                        stall = present_progress.capture_stall(
                            logpath, present_progress.tick_ms(), limit
                        )
                        if stall:
                            threads = sample_hang(
                                outdir, p.pid, guest, guest_image, "present stall"
                            )
            if p.poll() is not None:
                exited_early = True
                print(f"  [{time.monotonic() - started:4.0f}s] guest exited (code {p.returncode}).")
                break
            if i < len(shot_times):
                png = shots_dir / f"shot{i + 1:03d}-t{int(when):03d}s.png"
                capture = capture_window(helper, guest, png)
                capture["at_seconds"] = round(time.monotonic() - started, 3)
                capture["path"] = str(png.relative_to(outdir))
                shots.append(capture)
                shots_taken += capture.get("saved", False)
                if capture.get("saved", False):
                    detail = (
                        f"{capture['source']} nonblack={capture['nonblack_fraction']:.3f} "
                        f"colors={capture['sampled_colors']}"
                    )
                else:
                    detail = capture["status"]
                print(f"  [{time.monotonic() - started:4.0f}s] shot -> {png.name}  ({detail})")
                if args.until_visible and capture_is_visible(capture, args.visible_colors):
                    if capture_path is not None and not nv2a_capture_complete(capture_path):
                        print(f"  [{time.monotonic() - started:4.0f}s] waiting for capture.")
                        continue
                    stopped_on_visible = True
                    print(
                        f"  [{time.monotonic() - started:4.0f}s] visible-frame threshold reached."
                    )
                    break

        alive = time.monotonic() - started
        counters: dict[str, int | float] | dict[str, str] | None = None
        if env.get("CXBX_VK_PROFILE") == "1" and guest and p.poll() is None:
            try:
                counters = process_profile.snapshot(guest)
            except OSError as exc:
                counters = {"error": str(exc)}
        missed_deadline = args.sample_timeout and not stopped_on_visible and p.poll() is None
        if missed_deadline and not threads:
            threads = sample_hang(outdir, p.pid, guest, guest_image, "deadline")
    finally:
        launcher_exit = p.poll()
        if launcher_exit is None:
            print(f"Stopping launcher {p.pid} and its guest job...")
            p.kill()
            p.wait(timeout=5)

    # A final progress report can arrive during sampling or launcher shutdown.
    # Take the end of the observation window after the job has been stopped.
    end_tick = present_progress.tick_ms() if args.present else None

    audio: dict[str, Any] = {"recorded": False, "error": audio_error}
    if recorder is not None:
        try:
            recording = recorder.stop()
        except audio_level.AudioCaptureError as error:
            audio["error"] = str(error)
        else:
            audio = {"recorded": True, "error": None, **recording.summary()}
            if "min_present_seconds" in args.audio_checks:
                audio["continuity"] = recording.continuity()
            if args.audio_tones:
                audio["tone_checks"] = audio_level.check_tones(recording, args.expected_tones)
            if args.audio_wav:
                try:
                    recording.write_wav(outdir / "audio.wav")
                    audio["wav"] = "audio.wav"
                except OSError as error:
                    audio["error"] = str(error)

    if isinstance(recorder, audio_level.ProcessRecorder) and recorder.diagnostic:
        audio["capture_diagnostic"] = recorder.diagnostic
    n_frames = collect_dumps(frames_dir, temp) if args.dump_frames else 0
    log_summary = summarize_log(logpath, tuple(args.checkpoint), audio_start_ms=audio_start_ms)
    if audio_start_ms is not None and audio.get("recorded"):
        audio["start_tick_ms"] = audio_start_ms
        audio.update(audio_regression.presentation_activity(audio, log_summary) or {})
        progress = log_summary.get("presents", {})
        onset = audio.get("continuity", {}).get("first_active_ms")
        if onset is not None and "first" in progress and not progress.get("invalid"):
            audio["onset_from_first_present_ms"] = audio_start_ms + onset - progress["first"]
    if args.audio_prime and not log_summary.get("capture_ready"):
        audio.update(
            recorded=False,
            error=audio.get("error") or "tone probe did not confirm capture readiness",
        )
    symbols_path: Path | None = None
    if not args.no_symbols:
        symbols_path = write_symbol_sidecar(outdir, xbe, logpath, repo)
    representative = select_representative_shot(shots)
    capture_summary: dict[str, Any] | None = None
    if capture_path is not None:
        capture_summary = {
            "path": str(capture_path.relative_to(outdir)),
            "saved": capture_path.is_file(),
            "complete": nv2a_capture_complete(capture_path),
            "bytes": capture_path.stat().st_size if capture_path.is_file() else 0,
            "target_frame": args.capture_pushbuffer,
        }
        if capture_summary["complete"]:
            try:
                replay = nv2a_capture.analyze_capture(capture_path)
                capture_summary.update(
                    {
                        "replay": replay["replay"],
                        "push_runs": replay["push_runs"],
                        "push_words": replay["push_words"],
                        "methods": replay["methods"],
                        "memory_bytes": replay["memory_bytes"],
                        "output_crc32": replay["output_crc32"],
                    }
                )
            except (OSError, nv2a_capture.CaptureError) as error:
                capture_summary["replay"] = "fail"
                capture_summary["replay_error"] = str(error)

    if log_summary["launch_error"]:
        outcome = "launch failed"
    elif guest is None:
        outcome = "guest process was not observed during child discovery"
    elif exited_early:
        outcome = f"guest exited on its own after {alive:.0f}s"
    elif stopped_on_visible:
        outcome = f"visible frame captured after {alive:.0f}s"
    else:
        outcome = (
            f"stopped after the {args.seconds:g}s timeout (guest was still running at the deadline)"
        )
    summary = {
        "schema_version": 1,
        "provenance": identity,
        "scenario": args.scenario,
        "settings": {
            "seconds": args.seconds,
            **({"present": args.present} if args.present else {}),
            "shots": args.shots,
            "isolated_data": args.isolated_data,
            **({"data_root": str(args.data_root)} if args.data_root is not None else {}),
            "until_visible": args.until_visible,
            "visible_colors": args.visible_colors,
            "checkpoints": args.checkpoint,
            **({"crc_range": args.crc_range} if args.crc_range else {}),
            **({"visual_frames": args.visual_frame} if args.visual_frame else {}),
            **({"visual_tolerance": args.visual_tolerance} if args.visual_tolerance else {}),
            **({"record_pad": True} if args.record_pad else {}),
            **({"verify_pad": True} if verify_pad else {}),
            "options": options,
            "no_title_profile": args.no_title_profile,
            "dump_frames": args.dump_frames,
            "capture_frame": args.capture_pushbuffer,
            "audio_levels": args.audio_levels,
            **({"audio_source": "process"} if args.audio_source == "process" else {}),
            **({"audio_prime": True} if args.audio_prime else {}),
            **({"audio_checks": args.audio_checks} if args.audio_checks else {}),
        },
        "launcher_exit": launcher_exit,
        "stop_reason": "exit"
        if launcher_exit is not None
        else "visible"
        if stopped_on_visible
        else "deadline",
        "title": xbe.parent.name,
        "title_id": f"{xbe_info['title_id']:08X}",
        "xbe": str(xbe),
        "emulator": str(exe),
        "profile": args.profile,
        "profile_environment": PROFILES[args.profile],
        "title_profile": title_profile,
        "environment_overrides": env_overrides,
        "started_at": started_at,
        "elapsed_seconds": round(alive, 3),
        **({"end_tick_ms": end_tick} if end_tick is not None else {}),
        "outcome": outcome,
        "guest_found": guest is not None,
        "guest_exited_early": exited_early,
        "stopped_on_visible": stopped_on_visible,
        "shots": shots,
        "representative_shot": representative["path"] if representative else None,
        "log": log_summary,
        "symbols": str(symbols_path) if symbols_path is not None else None,
        "collected_frames": n_frames,
        "pushbuffer_capture": capture_summary,
        "audio": audio,
    }
    if stall:
        summary["stall"] = stall
    if threads:
        summary["thread_sample"] = threads
    if counters is not None:
        summary["process_profile"] = counters
    if missed_deadline:
        summary["missed_deadline"] = True
    if env.get("CXBX_VK_PROFILE") == "1":
        try:
            summary["frame_profile"] = frame_profile.write(outdir, title_key)
            print(f"  frames   : {outdir / 'frames.html'}")
        except (ValueError, OSError) as exc:
            summary["frame_profile"] = {"error": str(exc)}
            print(f"  frames   : {exc}")
    recording_failed = False
    if args.controller and (issue := replay_issue(summary)):
        recording_failed = True
        summary["replay_error"] = issue
        print(f"  pad      : {issue}")
    if env.get("CXBX_D3D_DUMP_BOUND_TEXTURE"):
        summary["bound_textures"] = collect_bound_textures(outdir, temp)
        print(f"  bound textures saved in run directory: {len(summary['bound_textures'])}")
    if args.visual_frame:
        summary["visual_frames"] = visual_frames.collect(
            outdir, temp, args.visual_frame, log_summary["visual_sources"]
        )
        for reason in visual_frames.issues(summary):
            print(f"  visual   : {reason}")
    if args.record_pad:
        frames = log_summary.get("recorded_pad", [])
        try:
            if not frames or log_summary.get("pad_overflow"):
                raise ValueError("missing or incomplete recording")
            controller_sequence(frames, args.seconds, by_poll=True)
        except ValueError as exc:
            recording_failed = True
            summary["recording_error"] = str(exc)
            print(f"  pad      : {exc}")
        else:
            recording_path = outdir / "controller.toml"
            recording_path.write_text(f"poll_input = {json.dumps(frames)}\n", encoding="utf-8")
            print(f"  pad      : {recording_path}")
    if trace_path:
        trace = trace_report.collect(trace_path, trace_channels, env.get("CXBX_TRACE_TRIGGER"))
        trace["requested_channels"] = sorted(trace_channels)
        summary["trace"] = trace
        print(
            f"  trace    : {trace['status']}  {trace.get('events', 0)} events  "
            f"{trace.get('dropped', 0)} dropped  {trace.get('report', trace.get('error', ''))}"
        )
    missing, failures = audio_regression.check(summary)
    for reason in missing + failures:
        print(f"  audio    : {reason}")
    if log_summary["batch_exit"]:
        try:
            crash = trace_crashes.identify(outdir, summary, xbe)
            if crash:
                summary["crash"] = crash
                print(f"  fault    : {crash['code']}  {crash['location']} {crash['symbol'] or ''}")
        except OSError as error:
            print(f"  fault    : unavailable ({error})")
    summary_path = outdir / "summary.json"
    summary_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print("\nrun_title: done")
    print(f"  outcome  : {outcome}")
    print(f"  log      : {logpath}  ({log_summary['lines']} lines)")
    print(f"  summary  : {summary_path}")
    if representative:
        print(
            f"  best shot: {representative['path']}  "
            f"colors={representative['sampled_colors']} "
            f"nonblack={representative['nonblack_fraction']:.3f}"
        )
    if capture_summary is not None:
        status = "incomplete"
        if capture_summary["complete"]:
            status = f"complete, replay-{capture_summary.get('replay', 'not-run')}"
        print(f"  capture  : {capture_path}  ({status}, {capture_summary['bytes']} bytes)")
        if capture_summary["complete"]:
            print(f'             replay: python tools/nv2a_capture.py "{capture_path}"')
    if log_summary["launch_error"]:
        print(f"  launch   : {log_summary['launch_error']}")
    if log_summary["exception_lines"] or log_summary["fatal_lines"]:
        print(
            f"  markers  : {log_summary['exception_lines']} exception line(s), "
            f"{log_summary['fatal_lines']} fatal/terminate marker(s)"
        )
        print(f'             triage: cxbxdbg locate "{xbe}" --log "{logpath}"')
    if args.audio_levels:
        if audio["recorded"]:
            print(
                f"  audio    : peak {audio['peak_db']:.1f} dBFS, {audio['active_seconds']} of "
                f"{audio['duration_seconds']:.0f} s active, {audio['active_mean_rms_db']:.1f} dBFS "
                "mean when active"
            )
            if audio.get("present_seconds") is not None:
                print(f"  overlap  : {audio['present_seconds']} s active during presentation")
        else:
            print(f"  audio    : not recorded ({audio['error']})")
    print(f"  shots    : {shots_taken}/{len(shot_times)} saved in {shots_dir}")
    if args.dump_frames:
        print(f"  frames   : {n_frames} backbuffer BMP(s) in {frames_dir}")
    return 2 if recording_failed else 0


if __name__ == "__main__":
    sys.exit(main())
