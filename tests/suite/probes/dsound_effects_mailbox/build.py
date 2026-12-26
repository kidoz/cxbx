"""Build dsound_effects_mailbox and stage its XDK DSP image."""

import argparse
import os
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
from tool_config import config_path_value, load_config
from xdk_build import BuildSpec, build

SPEC = BuildSpec(
    test_id="0xFFFF0052",
    libraries=("xapilib.lib", "dsound.lib", "xboxkrnl.lib"),
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xdk", type=Path)
    parser.add_argument("--xdk-tools", type=Path)
    parser.add_argument("--output-dir", type=Path, default=Path(__file__).resolve().parent / "bin")
    args = parser.parse_args()

    configured = os.environ.get("CXBX_XDK_ROOT") or os.environ.get("CXBX_XDK")
    xdk = args.xdk or (Path(configured) if configured else None)
    if xdk is None:
        root = config_path_value(load_config(required=False), "xdkaudit", "xdk_root")
        xdk = Path(root) if root else None
    if xdk is None:
        raise ValueError("Pass --xdk or set CXBX_XDK_ROOT to the required Xbox XDK root.")
    xdk = xdk.expanduser().resolve()
    output = args.output_dir.resolve()
    tools = args.xdk_tools.expanduser().resolve() if args.xdk_tools else None
    build(Path(__file__).resolve().parent, output, xdk, SPEC, False, xdk_tools=tools)

    destination = output / "Media" / "dsstdfx.bin"
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(
        xdk / "Samples" / "Xbox" / "Sound" / "BackgroundMusic" / "Media" / "dsstdfx.bin",
        destination,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
