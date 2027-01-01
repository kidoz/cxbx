"""Shared XDK compiler, linker, asset and XBE pipeline for suite build.py scripts."""

import argparse
import math
import os
import shutil
import struct
import subprocess
import sys
import wave
from dataclasses import dataclass
from pathlib import Path

from tool_config import config_path_value, load_config


@dataclass(frozen=True)
class BuildSpec:
    test_id: str
    libraries: tuple[str, ...]
    compiler_flags: tuple[str, ...] = ("/O2", "/DNDEBUG", "/ML")
    common_include: bool = True
    image_map: bool = True
    incremental: bool = False
    shader: bool = False
    sound_banks: bool = False
    sound_tone_hz: int = 0
    sound_tone_frames: int = 256
    video: bool = False
    makespace: bool = False
    state_shader: bool = False
    library_version: str = ""


def run(command: list[str], directory: Path) -> None:
    subprocess.run(
        command,
        cwd=directory,
        check=True,
        timeout=120,
        creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0,
    )


def c_array(path: Path, name: str) -> str:
    data = path.read_bytes()
    lines = [f"static const unsigned char {name}[] = {{"]
    for offset in range(0, len(data), 16):
        lines.append(
            "    " + ", ".join(f"0x{value:02X}" for value in data[offset : offset + 16]) + ","
        )
    return "\n".join([*lines, "};", ""])


def build(
    source: Path,
    output: Path,
    xdk: Path,
    spec: BuildSpec,
    cpp_makespace: bool,
    *,
    xdk_tools: Path | None = None,
) -> None:
    tools = (xdk_tools or xdk) / "xbox/bin"
    vc = tools / "vc71"
    if not (vc / "CL.Exe").is_file():
        vc = tools / "vc7"
    for tool in (vc / "CL.Exe", vc / "Link.Exe", tools / "imagebld.exe"):
        if not tool.is_file():
            raise FileNotFoundError(f"Missing XDK tool: {tool}")
    output.mkdir(parents=True, exist_ok=True)
    for enabled, symbol, shader, header in (
        (spec.shader, "g_CpuBridgeShader", "shader.vsh", "cpu_bridge.h"),
        (spec.state_shader, "g_StateShader", "state.vsh", "state_shader.h"),
    ):
        if enabled:
            run(
                [
                    str(tools / "xsasm.exe"),
                    "/nologo",
                    "/h",
                    "/hname",
                    symbol,
                    str(source / shader),
                    str(output / header),
                ],
                source,
            )
    if spec.sound_banks:
        if not 0 <= spec.sound_tone_hz < 11025:
            raise ValueError("sound_tone_hz must be zero or below the Nyquist rate")
        if spec.sound_tone_frames <= 0:
            raise ValueError("sound_tone_frames must be positive")
        samples = (
            bytes(spec.sound_tone_frames * 2)
            if spec.sound_tone_hz == 0
            else b"".join(
                struct.pack(
                    "<h",
                    round(12000 * math.sin(2 * math.pi * spec.sound_tone_hz * index / 22050)),
                )
                for index in range(spec.sound_tone_frames)
            )
        )
        with wave.open(str(output / "probe.wav"), "wb") as wav:
            wav.setparams((1, 2, 22050, spec.sound_tone_frames, "NONE", "not compressed"))
            wav.writeframes(samples)
        project = output / "probe.xap"
        project.write_text(
            (source / "probe.xap")
            .read_text(encoding="ascii")
            .replace(r"File = bin\probe.wav;", "File = probe.wav;"),
            encoding="ascii",
            newline="\n",
        )
        run([str(tools / "xactbld.exe"), "/L", str(project), str(output)], output)
        banks = "#pragma once\n\n" + c_array(output / "probe.xsb", "g_ProbeSoundBank")
        banks += "\n" + c_array(output / "probe.xwb", "g_ProbeWaveBank")
        (output / "probe_banks.h").write_text(banks, encoding="ascii", newline="\n")
    includes = [f"/I{xdk / 'xbox/include'}"]
    if spec.common_include:
        includes.append(f"/I{source.parents[1] / 'common'}")
    if spec.shader or spec.state_shader or spec.sound_banks:
        includes.append(f"/I{output}")
    defines = ["/DCXBX_MAKESPACE_CPP"] if spec.makespace and cpp_makespace else []
    run(
        [
            str(vc / "CL.Exe"),
            "/nologo",
            "/c",
            "/Gy",
            "/D_XBOX",
            "/W3",
            *spec.compiler_flags,
            *defines,
            *includes,
            f"/Fo{output / 'main.obj'}",
            str(source / "main.cpp"),
        ],
        source,
    )
    name = source.name
    executable = output / f"{name}.exe"
    map_path = output / f"{name}.map"
    run(
        [
            str(vc / "Link.Exe"),
            "/nologo",
            "/MACHINE:I386",
            "/FIXED:NO",
            "/SUBSYSTEM:XBOX",
            *([] if spec.incremental else ["/INCREMENTAL:NO"]),
            f"/LIBPATH:{xdk / 'xbox/lib'}",
            f"/OUT:{executable}",
            f"/MAP:{map_path}",
            str(output / "main.obj"),
            *spec.libraries,
        ],
        source,
    )
    run(
        [
            str(tools / "imagebld.exe"),
            "/NOLIBWARN",
            "/DONTMOUNTUD",
            "/STACK:0x10000",
            f"/TESTNAME:{name}",
            f"/TESTID:{spec.test_id}",
            f"/IN:{executable}",
            *([f"/MAP:{map_path}"] if spec.image_map else []),
            f"/OUT:{output / 'default.xbe'}",
        ],
        source,
    )
    if spec.video:
        media = output / "Media/Videos"
        media.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(
            xdk / "Samples/Xbox/Video/SimpleXMV/Media/Videos/test.xmv", media / "Test.xmv"
        )
    print(f"OK: {output / 'default.xbe'}")


def main(script: str, spec: BuildSpec) -> int:
    source = Path(script).resolve().parent
    parser = argparse.ArgumentParser(description=f"Build {source.name} with an Xbox XDK toolchain.")
    parser.add_argument(
        "--xdk", type=Path, help="XDK root; otherwise CXBX_XDK_ROOT, CXBX_XDK, or xdkaudit.xdk_root"
    )
    parser.add_argument(
        "--xdk-tools", type=Path, help="separate XDK root for host tools (defaults to --xdk)"
    )
    parser.add_argument("--output-dir", type=Path, default=source / "bin")
    if spec.makespace:
        parser.add_argument(
            "--cpp-makespace",
            action=argparse.BooleanOptionalAction,
            default=True,
            help="use the XDK 4627 D3D C++ MakeSpace export (default: enabled)",
        )
    args = parser.parse_args()
    try:
        xdk = args.xdk
        if xdk is None:
            value = os.environ.get("CXBX_XDK_ROOT") or os.environ.get("CXBX_XDK")
            xdk = (
                Path(value)
                if value
                else config_path_value(load_config(required=False), "xdkaudit", "xdk_root")
            )
        # A mixed-version gate can select older headers and libraries while
        # retaining the default SDK's compiler and image builder.
        tools = args.xdk_tools
        if args.xdk is None and spec.library_version:
            override = os.environ.get(f"CXBX_XDK_{spec.library_version}")
            if override:
                tools = tools or xdk
                xdk = Path(override)
        if xdk is None:
            raise ValueError("Pass --xdk or set CXBX_XDK_ROOT to the required Xbox XDK root.")
        build(
            source,
            args.output_dir.resolve(),
            xdk.expanduser().resolve(),
            spec,
            args.cpp_makespace if spec.makespace else False,
            xdk_tools=tools.expanduser().resolve() if tools else None,
        )
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"Build failed: {error}", file=sys.stderr)
        return 1
    return 0
