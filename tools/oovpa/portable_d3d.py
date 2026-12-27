# SPDX-License-Identifier: MIT
"""Export the supported subset of the existing XDK tables without Win32 pointers."""

import sys
from pathlib import Path

from scan_oovpa import parse_signatures, parse_table

RETAIL = {
    "IDirect3D8_CreateDevice",
    "MakeSpace",
    "GetTile",
    "SetTileNoWait",
    "IsBusy",
    "BlockUntilIdle",
    "D3DCommonSetMultiSampleModeAndScale",
    "GetViewportOffsetAndScale",
    "CreatePixelShader",
    "SetPixelShader",
    "DeletePixelShader",
    "SetRenderState_Simple",
    "SetRenderState_PSTextureModes",
}


def main(output: Path, inputs: list[Path]) -> None:
    signatures = parse_signatures(inputs)
    lines = []
    legacy = signatures["IDirect3DDevice8_MakeSpace_1_0_4627"]["pairs"]
    values = ", ".join(f"{{{offset}, {value}}}" for offset, value in legacy)
    lines.append(f'{{"D3D8", 4627, Method::MakeSpace, "MakeSpace", {{{values}}}}},')
    for library in ("D3D8", "D3D8D", "D3D8I"):
        seen = set()
        for name, function, all_matches in parse_table(inputs, library + "_1_0_5849"):
            method = function.removeprefix("XTL::Emu").removeprefix("IDirect3DDevice8_")
            if library == "D3D8" and (
                method not in RETAIL or name == "IDirect3D8_CreateDeviceX_1_0_4627"
            ):
                continue
            signature = signatures[name]
            if signature["xrefcount"] or all_matches or method in seen:
                raise ValueError(f"Unsupported dispatch rule for {name}")
            seen.add(method)
            pairs = signature["pairs"]
            if not 6 <= len(pairs) <= 32:
                raise ValueError(f"Unexpected signature length for {name}")
            values = ", ".join(f"{{{offset}, {value}}}" for offset, value in pairs)
            lines.append(f'{{"{library}", 5849, Method::{method}, "{method}", {{{values}}}}},')
        if library == "D3D8" and seen != RETAIL:
            raise ValueError(f"Missing retail dispatch rules {RETAIL - seen}")
    output.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main(Path(sys.argv[1]), [Path(arg) for arg in sys.argv[2:]])
