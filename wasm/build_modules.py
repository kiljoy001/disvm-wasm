#!/usr/bin/env python3
"""Compile the Limbo applets in util/wasm/appl to 32-bit Dis.

The 32-bit Limbo is purgatorio's Linux/386 binary: a 386 compiler emits
canonical 32-bit Dis, which is what a wasm32 host runs unchanged.

    LIMBO=/path/to/limbo python3 util/wasm/build_modules.py
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PURG = Path(os.environ.get("PURGATORIO", ROOT.parent / "purgatorio"))
LIMBO = os.environ.get("LIMBO", str(PURG / "Linux/386/bin/limbo"))
APPL = ROOT / "util/wasm/appl"
DEMO = ROOT / "util/wasm/modules"
TEST = ROOT / "util/wasm/testmods"


def main():
    if not Path(LIMBO).exists():
        raise SystemExit(f"missing 32-bit limbo: {LIMBO}")
    DEMO.mkdir(parents=True, exist_ok=True)
    TEST.mkdir(parents=True, exist_ok=True)
    rc = 0
    for src in sorted(APPL.glob("*.b")):
        out = DEMO if src.stem == "domcount_ui" else TEST
        dst = out / (src.stem + ".dis")
        r = subprocess.run([LIMBO, "-I", str(PURG / "module"),
                            "-o", str(dst), str(src)])
        if r.returncode != 0:
            rc = 1
        else:
            print(f"{src.name} -> {dst.name} ({dst.stat().st_size} bytes)")
    sys.exit(rc)


if __name__ == "__main__":
    main()
