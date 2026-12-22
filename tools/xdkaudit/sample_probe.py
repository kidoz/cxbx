#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Plan or create a self-checking scalar XDK probe from a sample's link configuration."""

import argparse
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import xdk_audit


def libraries(root: Path, sample: Path, config: str) -> list[str]:
    base = (root / "Samples/Xbox").resolve()
    project = (base / sample).resolve()
    if not project.is_relative_to(base) or project.suffix.lower() != ".vcproj":
        raise ValueError("provide a .vcproj inside Samples/Xbox")
    tree = ET.parse(project)
    choices = {node.get("Name"): node for node in tree.iter("Configuration")}
    if config not in choices:
        raise ValueError(f"unknown configuration, available: {list(choices)}")
    dependencies = []
    for tool in choices[config].iter("Tool"):
        if tool.get("Name") != "VCLinkerTool":
            continue
        for match in xdk_audit.LIBRARY_RE.finditer(tool.get("AdditionalDependencies", "")):
            name = match[1].lower()
            if name not in dependencies:
                dependencies.append(name)
    if not dependencies:
        raise ValueError("no linker libraries declared")
    return dependencies


def render(
    name: str, test_id: int, function: str, expected: int, libs: list[str]
) -> dict[str, str]:
    if not re.fullmatch("[a-z][a-z0-9_]{0,39}", name) or not re.fullmatch(
        "[A-Za-z_][A-Za-z0-9_]*", function
    ):
        raise ValueError("invalid probe or function name")
    if not 0xFFFF0000 <= test_id <= 0xFFFFFFFF or not 0 <= expected <= 0xFFFFFFFF:
        raise ValueError("use a 0xFFFFxxxx test ID and unsigned 32-bit expected value")
    return {
        "build.py": f"""import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
from xdk_build import BuildSpec, main

SPEC = BuildSpec(
    test_id="0x{test_id:08X}",
    libraries={tuple(libs)!r},
)

if __name__ == "__main__":
    sys.exit(main(__file__, SPEC))
""",
        "main.cpp": f'''#include "xdk_xtrace.h"

void __cdecl main()
{{
    xt_begin("{name}");
    xt_chk_u32("{name}.value", 0x{expected:08X}u, (DWORD){function}());
    xt_end_and_exit();
}}
''',
        "probe.toml": 'tags = ["xdk"]\n\n[env]\nCXBX_KERNEL_SKIP_INIT = "1"\nCXBX_FS_SWAP = "1"\n',
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("sample", type=Path, help="project relative to Samples/Xbox")
    ap.add_argument("--xdk-root")
    ap.add_argument("--configuration", default="Release|Xbox")
    ap.add_argument("--name", required=True)
    ap.add_argument("--function", required=True, help="no-argument XDK function returning a scalar")
    ap.add_argument("--expected", type=lambda s: int(s, 0), required=True)
    ap.add_argument("--test-id", type=lambda s: int(s, 0), required=True)
    ap.add_argument("--library", action="append", help="subset of sample dependencies (repeatable)")
    ap.add_argument(
        "--write", action="store_true", help="create a new probe, default only previews"
    )
    args = ap.parse_args()
    try:
        root = xdk_audit.resolve_xdk_root(args.xdk_root)
        available = libraries(root, args.sample, args.configuration)
        libs = [lib.lower() for lib in args.library] if args.library else available
        for lib in libs:
            if lib not in available or not (root / "xbox/lib" / lib).is_file():
                raise ValueError(f"missing or undeclared sample library {lib}")
        files = render(args.name, args.test_id, args.function, args.expected, libs)
        probes = xdk_audit.REPO_ROOT / "tests/suite/probes"
        dest = probes / args.name
        if dest.exists():
            raise ValueError("probe already exists")
        for script in probes.glob("*/build.py"):
            if f"0x{args.test_id:08x}" in script.read_text(encoding="utf-8").lower():
                raise ValueError(f"test ID already in use by {script.parent.name}")
        if args.write:
            dest.mkdir()
            for filename, text in files.items():
                (dest / filename).write_text(text, encoding="utf-8", newline="\n")
        print(
            json.dumps(
                {"written": args.write, "name": args.name, "available": available, "files": files},
                indent=2,
            )
        )
        return 0
    except (OSError, ValueError, ET.ParseError, xdk_audit.AuditError) as error:
        print(f"sample_probe: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
