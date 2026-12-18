"""Build d3d_registered_texture with the Xbox XDK toolchain."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
from xdk_build import BuildSpec, main

# xgraphics.lib supplies XGSetTextureHeader, the official way to build a
# texture header outside D3DDevice::Create* for Register.
SPEC = BuildSpec(
    test_id="0xFFFF0018",
    libraries=("xapilib.lib", "d3d8.lib", "xgraphics.lib", "xboxkrnl.lib"),
    image_map=False,
)

if __name__ == "__main__":
    sys.exit(main(__file__, SPEC))
