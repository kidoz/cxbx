#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Estimate cross-section direct CALL and JMP sites in a linked XBE.

Static sites are leads. Indirect calls, compiler folding, data in executable
sections and nonstandard function alignment limit the estimate. Use --located
to include known targets even without padding or alignment. --kernel alone
lists static import ordinals without needing a disassembler.
"""

import argparse
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from xbe_metadata import Image

INT3 = 0xCC
BRANCH = ("call", "jmp")


class Xbe(Image):
    def __init__(self, path: Path) -> None:
        super().__init__(path)
        self.data = self.mapped()
        self.sections = {s.name: (s.address, s.address + s.length) for s in self.regions}

    def va(self, off: int) -> int:
        return self.base + off

    def off(self, va: int) -> int:
        return va - self.base


def scan_calls(
    xbe: Xbe, target: tuple[int, int], exclude: tuple[int, int], known: set[int] | None = None
) -> list[tuple[int, int, str]]:
    """Every (caller_va, target_va) where code outside `exclude` branches into
    `target`. Linear disassembly of an entire image mis-decodes some data, so a hit
    is only trusted when the target lands on a plausible function start -- i.e. the
    target is known, follows int3 padding or is 16-byte aligned."""
    from capstone import CS_ARCH_X86, CS_MODE_32, Cs

    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.skipdata = True
    lo, hi = target
    ex_lo, ex_hi = exclude
    hits: list[tuple[int, int, str]] = []

    for section in xbe.regions:
        if not section.executable:
            continue
        name, s_lo, s_hi = section.name, section.address, section.address + section.length
        if s_lo >= ex_lo and s_hi <= ex_hi:
            continue  # inside the library itself: not a caller
        blob = xbe.data[xbe.off(s_lo) : xbe.off(s_hi)]
        for ins in md.disasm(blob, s_lo):
            if ins.mnemonic not in BRANCH:
                continue
            op = ins.op_str.strip()
            if not op.startswith("0x"):
                continue
            try:
                tgt = int(op, 16)
            except ValueError:
                continue
            if not (lo <= tgt < hi):
                continue
            o = xbe.off(tgt)
            plausible = (tgt % 16 == 0) or (o > 0 and xbe.data[o - 1] == INT3)
            if plausible or (known is not None and tgt in known):
                hits.append((ins.address, tgt, name))
    return hits


def main() -> int:
    ap = argparse.ArgumentParser(description="Which library APIs does a title call?")
    ap.add_argument("xbe")
    ap.add_argument(
        "--section",
        action="append",
        default=[],
        help="library code section (default: every RWX/R-X library section)",
    )
    ap.add_argument(
        "--located",
        help="file of 0x-addresses already covered by an OOVPA table; reports the uncovered gap",
    )
    ap.add_argument(
        "--kernel",
        action="store_true",
        help="list kernel imports only, or combine with --section for disassembly",
    )
    args = ap.parse_args()

    try:
        xbe = Xbe(Path(args.xbe))
        if args.kernel:
            ordinals = xbe.imports()
            if ordinals is None:
                ap.error("kernel import table could not be located")
            print("Kernel imports:", *ordinals)
            if not args.section and not args.located:
                return 0
    except (OSError, ValueError) as e:
        ap.error(str(e))
    print(f"{Path(args.xbe).parent.name}  base=0x{xbe.base:08X}")

    # Default to the XDK library sections (the game's own code lives in .text).
    LIBS = ["D3D", "DSOUND", "XGRPH", "XONLINE", "XNET", "XMV", "XACTENG", "XPP", "D3DX"]
    sections = args.section or [s for s in LIBS if s in xbe.sections]

    located = set()
    if args.located:
        for tok in Path(args.located).read_text().split():
            try:
                located.add(int(tok, 16))
            except ValueError:
                pass

    for sec in sections:
        if sec not in xbe.sections:
            continue
        lo, hi = xbe.sections[sec]
        try:
            hits = scan_calls(xbe, (lo, hi), (lo, hi), located)
        except ImportError:
            ap.error("disassembly requires optional capstone. Use --kernel alone for imports")
        targets = Counter(t for _c, t, _s in hits)
        callers_by_sec = Counter(s for _c, _t, s in hits)

        print(f"\n=== section {sec}  0x{lo:08X}..0x{hi:08X}")
        print(
            f"    {len(targets)} distinct entry points called from outside, {len(hits)} call sites"
        )
        print(f"    callers: {dict(callers_by_sec)}")

        if located:
            covered = [t for t in targets if t in located]
            missing = [t for t in targets if t not in located]
            print(f"    COVERED by the OOVPA table : {len(covered)}")
            print(f"    NOT COVERED (candidate)   : {len(missing)}")
            if missing:
                print("    uncovered entry points, by call count:")
                for t in sorted(missing, key=lambda t: -targets[t]):
                    print(f"       0x{t:08X}  called {targets[t]:4d}x")
        else:
            print("    entry points by call count:")
            for t, n in targets.most_common(40):
                print(f"       0x{t:08X}  called {n:4d}x")

    return 0


if __name__ == "__main__":
    sys.exit(main())
