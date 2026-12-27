"""Run renderer regressions with a matching Khronos validation layer.

This renderer-only host variant does not establish guest ABI/TLS correctness.
Use --executable for the canonical Meson i686 renderer test. Build products and logs are retained.
"""

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

SCENARIOS = (
    "vertex",
    "index",
    "backbuffer",
    "target",
    "target_write",
    "combiner",
    "combiner_logic",
    "bump",
    "fog",
    "depth",
    "stencil",
    "cube",
    "shadow",
    "volume",
    "sampling",
    "descriptors",
    "texture_benchmark",
    "raster",
    "state_block",
    "lifetime",
    "present",
    "overlay",
    "cpu_fallback",
)
FLAGS = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0


def run_validation(layer: Path, output: Path, executable: Path | None = None) -> int:
    root = Path(__file__).resolve().parents[2]
    if not (layer / "VkLayer_khronos_validation.json").is_file():
        raise ValueError(
            "Layer directory must contain the matching Khronos validation manifest and DLL."
        )
    output.mkdir(parents=True, exist_ok=True)
    if executable is None:
        build = output / "build"
        executable = build / "renderer_test.exe"
        subprocess.run(
            [
                "meson",
                "setup",
                "--reconfigure",
                str(build),
                "-Dbuild_vulkan_validation=true",
            ],
            cwd=root,
            env=dict(os.environ, CC="clang", CXX="clang++"),
            check=True,
            timeout=120,
            creationflags=FLAGS,
        )
        subprocess.run(
            ["meson", "compile", "-C", str(build), "renderer_test"],
            cwd=root,
            check=True,
            timeout=120,
            creationflags=FLAGS,
        )
    else:
        executable = executable.resolve(strict=True)
    environment = dict(
        os.environ, CXBX_TEST_VULKAN="1", VK_LAYER_PATH=str(layer), VK_LAYER_VALIDATE_SYNC="1"
    )
    environment.pop("VK_LAYER_ENABLES", None)
    failures = 0
    for scenario in SCENARIOS:
        log = output / f"{scenario}.log"
        try:
            with log.open("w", encoding="utf-8") as stream:
                result = subprocess.run(
                    [str(executable), scenario],
                    cwd=root,
                    env=dict(environment, CXBX_VK_PROFILE="1")
                    if scenario == "present"
                    else environment,
                    stdout=stream,
                    stderr=subprocess.STDOUT,
                    timeout=30,
                    creationflags=FLAGS,
                )
            passed = (
                result.returncode == 0
                and "VULKAN| Khronos validation active"
                in log.read_text(encoding="utf-8", errors="replace")
            )
        except subprocess.TimeoutExpired:
            passed = False
        if passed:
            print(f"PASS: {scenario} (validation active)")
        else:
            failures += 1
            print(f"FAIL: {scenario} (see {log})")
    print(f"Artifacts: {output}")
    return 1 if failures else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--layer-directory", type=Path, required=True)
    parser.add_argument("--output-directory", type=Path)
    parser.add_argument(
        "--executable", type=Path, help="Prebuilt renderer test matching the layer architecture"
    )
    args = parser.parse_args()
    try:
        output = args.output_directory or Path(tempfile.mkdtemp(prefix="cxbx-vulkan-validation-"))
        return run_validation(args.layer_directory.resolve(), output.resolve(), args.executable)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"Vulkan validation failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
