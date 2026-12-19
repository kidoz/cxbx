"""Build d3d_registered_high with the Xbox XDK toolchain."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
from xdk_build import BuildSpec, main

SPEC = BuildSpec(
    test_id="0xFFFF005A",
    libraries=("xapilib.lib", "d3d8.lib", "xgraphics.lib", "xboxkrnl.lib"),
)

if __name__ == "__main__":
    sys.exit(main(__file__, SPEC))
