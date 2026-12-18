"""Build d3d_draw_vb with the Xbox XDK toolchain."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
from xdk_build import BuildSpec, main

# xgraphics.lib supplies XGSetVertexBufferHeader, the official way to build a
# vertex buffer header outside D3DDevice::CreateVertexBuffer for Register.
SPEC = BuildSpec(
    test_id="0xFFFF0053",
    libraries=("xapilib.lib", "d3d8.lib", "xgraphics.lib", "xboxkrnl.lib"),
    image_map=False,
)

if __name__ == "__main__":
    sys.exit(main(__file__, SPEC))
