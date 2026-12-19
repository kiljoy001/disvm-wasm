#!/usr/bin/env python3
"""Run the C DisVM natively on x86-64 with 32-bit canonical references.

    python3 wasm/run_amd64.py
    python3 wasm/run_amd64.py --no-build alt.dis channels.dis

The runner is built by wasm/build_amd64.py from the canonical-refs patched
purgatorio sources plus the wasm host layer and gen_thunks.py.  The default
module set is the core conformance group that passes on the canonical amd64
host (including channels/alts, GC, scheduler, stack, printing/formatting and
the formatting-overflow regression).  Like the ARM64 canonical runner, it does
not yet cover the full corpus ($Math and some 64-bit-host loader/varargs
paths are still outside the canonical patch); these are documented gaps, not
silent skips: any selected module is checked byte-for-byte and must exit 0.
"""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODS = ROOT / "wasm/conformance/mods"
EXPECTED = ROOT / "wasm/conformance/expected"
OUT = ROOT / "build/wasm-amd64"
RUNNER = OUT / "disvm-amd64"

DEFAULT_MODULES = [
    "alt.dis",
    "bigprint.dis",
    "channels.dis",
    "exctest32.dis",
    "fmtverbs32.dis",
    "fuzz-fmt-overflow.dis",
    "gc.dis",
    "scheduler.dis",
    "stack.dis",
]


def parse_marker(stderr: str) -> tuple[int, str, int] | None:
    for line in reversed(stderr.splitlines()):
        if not line.startswith("EXIT rc="):
            continue
        try:
            rest = line[len("EXIT rc="):]
            rc_s, rest = rest.split(" msg=", 1)
            msg, limit_s = rest.split(" limit=", 1)
            return int(rc_s), msg, int(limit_s)
        except ValueError:
            return None
    return None


def main(argv: list[str]) -> int:
    args = list(argv)
    no_build = False
    chosen: list[str] = []
    i = 0
    while i < len(args):
        if args[i] == "--no-build":
            no_build = True; i += 1
        elif args[i].startswith("-"):
            print(f"unknown option: {args[i]}", file=sys.stderr)
            return 2
        else:
            chosen.append(args[i]); i += 1
    if not chosen:
        chosen = DEFAULT_MODULES
    if not no_build:
        r = subprocess.run([sys.executable, str(ROOT / "wasm/build_amd64.py")],
                           cwd=ROOT)
        if r.returncode != 0:
            return r.returncode
    if not RUNNER.exists():
        print(f"missing {RUNNER}", file=sys.stderr)
        return 1
    env = os.environ.copy()
    failures = 0
    for name in chosen:
        mod = Path(name)
        if not mod.is_absolute():
            mod = MODS / name if (MODS / name).exists() else ROOT / name
        if not mod.exists():
            print(f"FAIL amd64 {name}: missing module")
            failures += 1
            continue
        stem = mod.stem
        out_path = EXPECTED / f"{stem}.out"
        expected_out = out_path.read_bytes() if out_path.exists() else b""
        exit_path = EXPECTED / f"{stem}.exit"
        expected_exit = exit_path.read_text().rstrip("\n") if exit_path.exists() else ""
        try:
            r = subprocess.run([str(RUNNER), str(mod)], cwd=ROOT, env=env,
                               capture_output=True, timeout=15)
        except subprocess.TimeoutExpired:
            print(f"FAIL amd64 {mod.name}: timeout")
            failures += 1
            continue
        ok = True
        why = []
        if r.returncode != 0:
            ok = False
            why.append(f"runner exited {r.returncode}")
        if r.stdout != expected_out:
            ok = False
            why.append("stdout differs")
        meta = parse_marker(r.stderr.decode("utf-8", "replace"))
        if meta is None:
            ok = False
            why.append("missing EXIT line")
        else:
            rc, msg, _ = meta
            if rc != 0 or msg != expected_exit:
                ok = False
                why.append(f"exit rc={rc} msg={msg!r}, expected rc=0 "
                           f"msg={expected_exit!r}")
        if ok:
            print(f"PASS amd64 {mod.name}")
        else:
            print(f"FAIL amd64 {mod.name}: {'; '.join(why)}")
            if r.stderr:
                sys.stderr.write(r.stderr.decode("utf-8", "replace")[:2000])
            failures += 1
    print(f"{len(chosen) - failures}/{len(chosen)} amd64 modules passed")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
