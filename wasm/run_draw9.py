#!/usr/bin/env python3
"""The C draw9 engine against draw9-sharp's, pixel for pixel.

	run_draw9.py [count] [stream ...]

Random streams (draw9_random.py) and any recorded ones named, such as those
Vaultfall writes with -still=file.  Needs dotnet, node, the 32-bit limbo and
draw9-sharp beside this tree.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "wasm"))
from draw9_random import stream  # noqa: E402

PURG = ROOT.parent / "purgatorio"
MODS = ROOT / "wasm/testmods"


def main() -> int:
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        files = []
        for i in range(count):
            files.append(t / f"random{i}")
            files[-1].write_bytes(stream(i))
        files = [str(f) for f in files] + sys.argv[2:]
        subprocess.run([PURG / "Linux/386/bin/limbo", "-I", PURG / "module",
                        "-o", t / "replay.dis", MODS / "replay.b"], check=True)
        ref = subprocess.run(["dotnet", "run", MODS / "draw9ref.cs", "--", *files],
                             check=True, capture_output=True, text=True).stdout.splitlines()
        got = subprocess.run(["node", MODS / "draw9app.mjs", ROOT / "build/wasm-app/disvm.wasm",
                              t / "replay.dis", *files],
                             check=True, capture_output=True, text=True).stdout.splitlines()
    bad = [a.split()[0] for a, b in zip(ref, got) if a != b]
    for name in bad:
        print("differs:", name)
    print(f"{len(files) - len(bad)}/{len(files)} streams give the same pixels")
    return 1 if bad or len(ref) != len(files) or len(got) != len(files) else 0


if __name__ == "__main__":
    raise SystemExit(main())
