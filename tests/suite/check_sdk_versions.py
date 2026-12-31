"""Compile SDK layout checks and run XAPI probes against each selected XDK."""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib


LAYOUTS = """\
#include <stddef.h>
#include <xtl.h>
#include <winsockx.h>
#define CHECK(name, value) typedef char check_##name[(value) ? 1 : -1]
CHECK(net, sizeof(XNetStartupParams) == NETSIZE);
CHECK(sock, offsetof(XNetStartupParams, cfgSockMaxSockets) == 6);
CHECK(send, offsetof(XNetStartupParams, cfgSockDefaultSendBufsizeInK) == 8);
CHECK(xid, sizeof(XINPUT_RUMBLE) == 4);
CHECK(feedback, sizeof(XINPUT_FEEDBACK) == 70);
CHECK(fixup, sizeof(D3DFixup) == 24);
CHECK(fixup_next, offsetof(D3DFixup, Next) == 16);
CHECK(allocation, offsetof(D3DPushBuffer, AllocationSize) == 16);
CHECK(push, sizeof(D3DPushBuffer) == PUSHSIZE);
"""

BUILDS = {3729, 3823, 3911, 4361, 4627, 5344, 5558, 5659, 5788, 5849, 5933}


def check(exe: Path, tools: Path, build: int, sdk: Path, root: Path) -> None:
    if build not in BUILDS:
        raise ValueError(f"No layout expectations for build {build}")
    source = root / "layouts.cpp"
    source.write_text(LAYOUTS, encoding="ascii")
    compiler = tools / "xbox/bin/vc71/CL.Exe"
    if not compiler.is_file():
        compiler = tools / "xbox/bin/vc7/CL.Exe"
    subprocess.run(
        [
            compiler, "/nologo", "/Zs", "/ML", "/D_XBOX",
            f"/DNETSIZE={11 if build <= 3911 else 12}",
            f"/DPUSHSIZE={20 if build <= 5344 else 24}",
            f"/I{sdk / 'xbox/include'}", source,
        ],
        check=True,
    )
    trace = run_probe(exe, tools, build, sdk, root, "xapi_video_config", 5)
    hz = 3375000 if build <= 3911 else 733333333
    if f"EV   timer_hz={hz}" not in trace.splitlines():
        raise RuntimeError(f"Unexpected timer frequency for {build}\n{trace}")
    if build in {5344, 5788} and "EV   timer_hooks counter=1 frequency=1" not in trace.splitlines():
        raise RuntimeError(f"Missing XAPI timer hooks for {build}\n{trace}")
    checks = 5
    if build in {5344, 5788}:
        run_probe(exe, tools, build, sdk, root, "xinput_state", 34)
        checks += 34
    if build == 5788:
        run_probe(exe, tools, build, sdk, root, "xapi_storage", 24)
        run_probe(exe, tools, build, sdk, root, "ds_voice_properties", 164)
        checks += 24 + 164
    print(f"{build} layouts, XAPILIB dispatch and {checks} guest checks passed")


def run_probe(exe: Path, tools: Path, build: int, sdk: Path, root: Path, name: str, checks: int) -> str:
    probe = Path(__file__).parent / "probes" / name
    output = root / name
    subprocess.run(
        [
            sys.executable, probe / "build.py", "--xdk", sdk, "--xdk-tools", tools,
            "--output-dir", output,
        ],
        check=True,
    )
    log = output / "run.log"
    settings = tomllib.loads((probe / "probe.toml").read_text(encoding="utf-8"))
    env = dict(os.environ, CXBX_TITLE_DATA_ROOT=str(output))
    env.update(settings.get("env", {}))
    subprocess.run(
        [exe, "--run", output / "default.xbe", "--log", log],
        env=env, timeout=25, check=True,
    )
    trace = (output / f"{name}.trace").read_text(encoding="ascii")
    if f"#result {name} verdict=PASS checks={checks} fail=0" not in trace.splitlines():
        raise RuntimeError(f"Unexpected result for {build} {name}\n{trace}")
    prefix = f"Locating HLE Information for XAPILIB 1.0.{build}...Found"
    if prefix not in log.read_text(errors="replace"):
        raise RuntimeError(f"Could not verify the linked XAPILIB version for {build} {name}")
    return trace


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--xdk-tools", type=Path, required=True)
    parser.add_argument("--sdk", nargs=2, action="append", required=True, metavar=("BUILD", "ROOT"))
    args = parser.parse_args()
    for build, sdk in args.sdk:
        with tempfile.TemporaryDirectory() as temp:
            check(args.exe.resolve(), args.xdk_tools.resolve(), int(build), Path(sdk).resolve(), Path(temp))


if __name__ == "__main__":
    main()
