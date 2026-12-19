#!/usr/bin/env python3
"""Run the conformance corpus natively under ASan+UBSan and fuzz the loader.

    python3 wasm/run_native.py
    python3 wasm/run_native.py --no-build --fuzz-runs 2000
    python3 wasm/run_native.py --skip-fuzz alt.dis

The native runner is built by wasm/build_native.py (i386 Linux: gcc ASan+UBSan
for the runner, clang libFuzzer+ASan for the coverage-guided loader fuzzer).
Every module's stdout, exit message and instruction budget are checked exactly
as run_conformance.py does for the wasm32 runner.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODS = ROOT / "wasm/conformance/mods"
EXPECTED = ROOT / "wasm/conformance/expected"
OUT = ROOT / "build/wasm-native"
RUNNER = OUT / "disvm-native"
FUZZER = OUT / "disvm-native-fuzzer"


def build() -> int:
    r = subprocess.run([sys.executable, str(ROOT / "wasm/build_native.py")],
                       cwd=ROOT)
    return r.returncode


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


def run_corpus(chosen: set[str]) -> int:
    mods = sorted(MODS.glob("*.dis"))
    if chosen:
        mods = [m for m in mods if m.stem in chosen or m.name in chosen]
    if not mods:
        print("no conformance modules selected", file=sys.stderr)
        return 1
    env = os.environ.copy()
    env.update({
        "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1",
        "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1",
    })
    failures = 0
    for mod in mods:
        out_path = EXPECTED / f"{mod.stem}.out"
        expected_out = out_path.read_bytes() if out_path.exists() else b""
        exit_path = EXPECTED / f"{mod.stem}.exit"
        expected_exit = exit_path.read_text().rstrip("\n") if exit_path.exists() else ""
        budget_path = EXPECTED / f"{mod.stem}.budget"
        budget = budget_path.read_text().strip() if budget_path.exists() else "0"
        cmd = [str(RUNNER), str(mod)]
        if budget != "0":
            cmd.append(budget)
        try:
            r = subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True,
                               timeout=20)
        except subprocess.TimeoutExpired:
            print(f"FAIL native {mod.name}: timeout")
            failures += 1
            continue
        ok = True
        why = []
        if r.returncode != 0:
            ok = False
            why.append(f"runner exited {r.returncode}: "
                       f"{r.stderr.decode('utf-8', 'replace').splitlines()[:1]}")
        if r.stdout != expected_out:
            ok = False
            why.append("stdout differs")
        meta = parse_marker(r.stderr.decode("utf-8", "replace"))
        if meta is None:
            ok = False
            why.append("missing EXIT line")
        else:
            rc, msg, _limit = meta
            if rc != 0 or msg != expected_exit:
                ok = False
                why.append(f"exit rc={rc} msg={msg!r}, expected rc=0 "
                           f"msg={expected_exit!r}")
        if ok:
            print(f"PASS native {mod.name}")
        else:
            print(f"FAIL native {mod.name}: {'; '.join(why)}")
            if r.stderr:
                sys.stderr.write(r.stderr.decode("utf-8", "replace")[:2000])
            failures += 1
    print(f"{len(mods) - failures}/{len(mods)} native modules passed")
    return 1 if failures else 0


def run_fuzzer(runs: int) -> int:
    if not FUZZER.exists():
        print(f"missing {FUZZER}", file=sys.stderr)
        return 1
    env = os.environ.copy()
    env.update({
        "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1",
    })
    with tempfile.TemporaryDirectory(prefix="disvm-native-fuzz-") as td:
        corpus = Path(td) / "corpus"
        corpus.mkdir()
        for p in sorted(MODS.glob("*.dis")):
            shutil.copyfile(p, corpus / p.name)
        artifacts = OUT / "artifacts"
        artifacts.mkdir(parents=True, exist_ok=True)
        cmd = [
            str(FUZZER),
            f"-runs={runs}",
            "-max_len=65536",
            "-timeout=2",
            "-rss_limit_mb=1024",
            f"-artifact_prefix={artifacts}/",
            str(corpus),
        ]
        r = subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True,
                           text=True, timeout=max(60, runs))
        tail = "\n".join(r.stdout.splitlines()[-8:])
        if r.returncode != 0:
            print(f"FAIL native loader fuzzer: exit {r.returncode}")
            print(tail)
            if r.stderr:
                sys.stderr.write(r.stderr[:4000])
            return 1
        done = [l for l in r.stdout.splitlines() if l.startswith("Done ")]
        print(f"PASS native loader fuzzer: {done[-1] if done else f'{runs} runs'}")
    return 0


def main(argv: list[str]) -> int:
    args = list(argv)
    no_build = False
    skip_fuzz = False
    fuzz_runs = 500
    chosen: set[str] = set()
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--no-build":
            no_build = True
            i += 1
        elif a == "--skip-fuzz":
            skip_fuzz = True
            i += 1
        elif a == "--fuzz-runs":
            fuzz_runs = int(args[i + 1])
            i += 2
        elif a.startswith("-"):
            print(f"unknown option: {a}", file=sys.stderr)
            return 2
        else:
            chosen.add(a)
            i += 1
    if not no_build:
        rc = build()
        if rc != 0:
            return rc
    rc = run_corpus(chosen)
    if rc != 0:
        return rc
    if not skip_fuzz and fuzz_runs > 0:
        rc = run_fuzzer(fuzz_runs)
    return rc


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
