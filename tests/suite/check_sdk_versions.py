"""Check SDK layouts and run xapi_video_config against each selected XDK."""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile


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

BUILDS = {3911, 4361, 4627, 5344, 5558, 5659, 5788, 5849, 5933}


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
            f"/DNETSIZE={11 if build == 3911 else 12}",
            f"/DPUSHSIZE={20 if build <= 5344 else 24}",
            f"/I{sdk / 'xbox/include'}", source,
        ],
        check=True,
    )
    probe = Path(__file__).parent / "probes/xapi_video_config/build.py"
    subprocess.run(
        [
            sys.executable, probe, "--xdk", sdk, "--xdk-tools", tools,
            "--output-dir", root,
        ],
        check=True,
    )
    log = root / "run.log"
    env = dict(os.environ, CXBX_TITLE_DATA_ROOT=str(root), CXBX_KERNEL_SKIP_INIT="1", CXBX_FS_SWAP="1")
    subprocess.run(
        [exe, "--run", root / "default.xbe", "--log", log],
        env=env, timeout=25, check=True,
    )
    trace = (root / "xapi_video_config.trace").read_text(encoding="ascii")
    if "#result xapi_video_config verdict=PASS checks=3 fail=0" not in trace.splitlines():
        raise RuntimeError(f"Unexpected result for {build}\n{trace}")
    # A guest can return the correct result without a matching XAPI table.
    prefix = f"Locating HLE Information for XAPILIB 1.0.{build}..."
    match = next((line for line in log.read_text(errors="replace").splitlines() if prefix in line), None)
    if not match:
        raise RuntimeError(f"Could not verify the linked XAPILIB version for {build}")
    print(f"{build} layouts and guest checks passed, XAPILIB table {match.split(prefix)[1]}")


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
