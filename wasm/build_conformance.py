#!/usr/bin/env python3
"""Recompile the Limbo sources for the C DisVM conformance corpus."""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PURG = Path(os.environ.get("PURGATORIO", ROOT.parent / "purgatorio"))
LIMBO = os.environ.get("LIMBO", str(PURG / "Linux/386/bin/limbo"))
SRC = ROOT / "wasm/conformance/src"
MODS = ROOT / "wasm/conformance/mods"


def main() -> int:
    if not Path(LIMBO).exists():
        raise SystemExit(f"missing 32-bit limbo: {LIMBO}")
    MODS.mkdir(parents=True, exist_ok=True)
    rc = 0
    for src in sorted(SRC.glob("*.b")):
        dst = MODS / (src.stem + ".dis")
        r = subprocess.run([LIMBO, "-I", str(PURG / "module"),
                            "-o", str(dst.relative_to(ROOT)),
                            str(src.relative_to(ROOT))], cwd=ROOT)
        if r.returncode != 0:
            rc = 1
        else:
            print(f"{src.name} -> {dst.name} ({dst.stat().st_size} bytes)")
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
