#!/usr/bin/env python3
"""Run the C DisVM wasm test suite: conformance, profile smoke and fuzzing.

    python3 wasm/run_tests.py
    python3 wasm/run_tests.py --fuzz-iterations 5000 --seed 12345
"""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "wasm"))


def run(cmd: list[str], env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.run(cmd, cwd=ROOT, env=e, capture_output=True, text=True)


def main(argv: list[str]) -> int:
    iterations = 2000
    seed = 0x5eed1234
    args = list(argv)
    i = 0
    while i < len(args):
        if args[i] == "--fuzz-iterations":
            iterations = int(args[i + 1]); i += 2
        elif args[i] == "--seed":
            seed = int(args[i + 1], 0); i += 2
        else:
            print(f"unknown option: {args[i]}", file=sys.stderr)
            return 2

    r = run([sys.executable, str(ROOT / "wasm/run_conformance.py")])
    if r.returncode != 0:
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        return r.returncode
    sys.stdout.write("\n".join(r.stdout.splitlines()[-4:]) + "\n")

    # Existing test-profile smoke: hello and the containment boundary.
    r = run([sys.executable, str(ROOT / "wasm/build_wasm.py")], {"WASM_PROFILE": "test"})
    if r.returncode != 0:
        sys.stdout.write(r.stdout); sys.stderr.write(r.stderr); return r.returncode
    checks = [
        (["hello.dis", "0"], ["hello from Dis on Harvey", "exit: rc=0"]),
        (["contain.dis", "1"], [
            "contain: raw /draw refused: file does not exist",
            "contain: raw #D/draw refused: file does not exist",
            "contain: old XPath refused: file does not exist",
            "contain: traversal refused: file does not exist",
            "contain: raw bind refused: file does not exist",
            "contain: bound /ui/count/text ok",
            "exit: rc=0",
        ]),
    ]
    env = {"WASM": str(ROOT / "build/wasm-test/disvm.wasm")}
    for mod, expected in checks:
        r = run(["node", str(ROOT / "wasm/run_node.js"), *mod], env)
        if r.returncode != 0 or any(line not in r.stdout for line in expected):
            print(f"FAIL test profile {mod[0]}")
            sys.stdout.write(r.stdout); sys.stderr.write(r.stderr)
            return 1
        print(f"PASS test profile {mod[0]}")

    # Loader fuzzing (structure-aware mutations of the conformance corpus).
    r = run([sys.executable, str(ROOT / "wasm/build_wasm.py")], {"WASM_PROFILE": "fuzz"})
    if r.returncode != 0:
        sys.stdout.write(r.stdout); sys.stderr.write(r.stderr); return r.returncode
    r = run([
        "node", str(ROOT / "wasm/fuzz_loader.js"),
        "--iterations", str(iterations),
        "--seed", str(seed),
        "--wasm", str(ROOT / "build/wasm-fuzz/disvm.wasm"),
    ])
    sys.stdout.write(r.stdout)
    if r.returncode != 0:
        sys.stderr.write(r.stderr)
        return r.returncode
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
