#!/usr/bin/env python3
"""Build and run the C DisVM conformance corpus on the wasm32 runner.

    python3 wasm/run_conformance.py
    python3 wasm/run_conformance.py --no-build [module ...]

Each module in wasm/conformance/mods is run in the conformance wasm build;
its stdout is compared byte-for-byte with wasm/conformance/expected/<name>.out.
An optional .exit file names the expected VM exit message (empty by default).
"""
from __future__ import annotations

import difflib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODS = ROOT / "wasm/conformance/mods"
EXPECTED = ROOT / "wasm/conformance/expected"
WASM = ROOT / "build/wasm-conformance/disvm.wasm"
RUNNER = ROOT / "wasm/conformance/run_module.js"


def build() -> None:
    env = os.environ.copy()
    env["WASM_PROFILE"] = "conformance"
    subprocess.run([sys.executable, str(ROOT / "wasm/build_wasm.py")],
                   cwd=ROOT, env=env, check=True)


def main(argv: list[str]) -> int:
    args = list(argv)
    if "--no-build" in args:
        args.remove("--no-build")
    else:
        build()

    wanted = set(args)
    mods = sorted(MODS.glob("*.dis"))
    if wanted:
        mods = [m for m in mods if m.stem in wanted or m.name in wanted]
    if not mods:
        print("no conformance modules selected", file=sys.stderr)
        return 1

    failures = 0
    for mod in mods:
        out_path = EXPECTED / f"{mod.stem}.out"
        if not out_path.exists():
            print(f"FAIL {mod.name}: missing {out_path.relative_to(ROOT)}")
            failures += 1
            continue
        exit_path = EXPECTED / f"{mod.stem}.exit"
        expected_exit = exit_path.read_text().rstrip("\n") if exit_path.exists() else ""
        budget_path = EXPECTED / f"{mod.stem}.budget"
        budget = budget_path.read_text().strip() if budget_path.exists() else "0"

        with tempfile.TemporaryDirectory() as td:
            exit_json = Path(td) / "exit.json"
            env = os.environ.copy()
            env.update({
                "WASM": str(WASM),
                "EXIT_OUT": str(exit_json),
            })
            proc = subprocess.run(
                ["node", str(RUNNER), mod.name, "0", budget],
                cwd=ROOT, env=env, capture_output=True)
            meta = json.loads(exit_json.read_text()) if exit_json.exists() else None

        if proc.returncode != 0:
            print(f"FAIL {mod.name}: runner exited {proc.returncode}")
            if proc.stderr:
                print(proc.stderr.decode("utf-8", "replace").rstrip())
            failures += 1
            continue

        expected_out = out_path.read_bytes()
        if proc.stdout != expected_out:
            print(f"FAIL {mod.name}: output differs")
            diff = difflib.unified_diff(
                expected_out.decode("utf-8", "replace").splitlines(keepends=True),
                proc.stdout.decode("utf-8", "replace").splitlines(keepends=True),
                fromfile=str(out_path.relative_to(ROOT)),
                tofile=f"{mod.name} actual")
            sys.stdout.writelines(diff)
            failures += 1
            continue

        if meta is None:
            print(f"FAIL {mod.name}: runner did not write exit metadata")
            failures += 1
            continue
        if meta.get("rc") != 0 or meta.get("msg", "") != expected_exit:
            print(f"FAIL {mod.name}: exit rc={meta.get('rc')} msg={meta.get('msg')!r}, "
                  f"expected rc=0 msg={expected_exit!r}")
            failures += 1
            continue
        print(f"PASS {mod.name}")

    print(f"{len(mods) - failures}/{len(mods)} conformance modules passed")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
