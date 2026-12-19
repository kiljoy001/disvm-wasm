#!/usr/bin/env python3
"""Differential testing: C wasm DisVM vs the C# DisVM (disvm-sharp).

    python3 wasm/run_differential.py
    python3 wasm/run_differential.py --random-cases 40 --seed 1234 --strict

For every valid conformance module, both VMs run the same 32-bit .dis image
and stdout/exit are compared.  Malformed images are compared by accept/reject
classification.  A deterministic random Limbo generator also produces small
arithmetic/formatting modules and compares their output byte-for-byte.

Known C# divergences discovered by this harness are listed in KNOWN and
reported as such; --strict turns them into failures.  The seed corpus is
compiled with $PURGATORIO/Linux/386/bin/limbo and needs $DISVM_SHARP (default
../disvm-sharp) plus dotnet for the C# runner.
"""
from __future__ import annotations

import os
import random
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODS = ROOT / "wasm/conformance/mods"
EXPECTED = ROOT / "wasm/conformance/expected"
PURG = Path(os.environ.get("PURGATORIO", ROOT.parent / "purgatorio"))
LIMBO = os.environ.get("LIMBO", str(PURG / "Linux/386/bin/limbo"))
DISVM_SHARP = Path(os.environ.get("DISVM_SHARP", ROOT.parent / "disvm-sharp"))
BUILD = ROOT / "build/differential"
WASM = ROOT / "build/wasm-conformance/disvm.wasm"
C_RUNNER = ROOT / "wasm/fuzz_exec_runner.js"

# Differences that are host/profile limits or known bugs in the current C#
# implementation.  Anything not listed here fails the run.
KNOWN = {
    "alt.dis": "C#: LEA of an immediate keeps a reference to shared scratch "
               "(alt send reads 0 instead of 9)",
    "bootio.dis": "C# SysNative sandbox has no #D /boot namespace",
    "mathcheck.dis": "C# MathNative does not implement Modf",
    "fuzz-misaligned-ptr.dis": "C# loader accepts a misaligned pointer data item",
}


def build_csharp_runner() -> list[str]:
    if not DISVM_SHARP.is_dir():
        raise SystemExit(f"missing disvm-sharp checkout: {DISVM_SHARP}")
    if BUILD.exists():
        shutil.rmtree(BUILD, ignore_errors=True)
    srcdir = BUILD / "src"
    srcdir.mkdir(parents=True)
    shutil.copyfile(ROOT / "wasm/differential/Program.cs", srcdir / "Program.cs")
    (srcdir / "DifferentialRunner.csproj").write_text(f'''<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net10.0</TargetFramework>
    <ImplicitUsings>enable</ImplicitUsings>
    <Nullable>enable</Nullable>
  </PropertyGroup>
  <ItemGroup>
    <ProjectReference Include="{DISVM_SHARP / 'DisVM/DisVM.csproj'}" />
  </ItemGroup>
</Project>
''')
    r = subprocess.run(["dotnet", "build", "-c", "Release", "--nologo",
                        "-v", "q", str(srcdir / "DifferentialRunner.csproj")],
                       cwd=ROOT, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        raise SystemExit("dotnet build failed")
    return ["dotnet", str(srcdir / "bin/Release/net10.0/DifferentialRunner.dll")]


def run_csharp(runner: list[str], mod: Path, budget: str = "10000000") -> tuple[int, bytes, str]:
    r = subprocess.run([*runner, str(mod), budget], cwd=ROOT,
                       capture_output=True, timeout=30)
    return r.returncode, r.stdout, r.stderr.decode("utf-8", "replace").strip()


def run_c(runner: list[str], mod: Path, budget: str = "0",
          wasm: Path = WASM) -> tuple[int, bytes, str]:
    with tempfile.TemporaryDirectory(prefix="disvm-diff-c-") as td:
        exitfile = Path(td) / "exit.json"
        env = os.environ.copy()
        env.update({"WASM": str(wasm), "EXIT_OUT": str(exitfile), "SHOW_CONSOLE": "1"})
        r = subprocess.run(["node", str(C_RUNNER), str(mod), budget], cwd=ROOT,
                           env=env, capture_output=True, timeout=30)
        err = r.stderr.decode("utf-8", "replace").strip()
        meta = ""
        if exitfile.exists():
            meta = exitfile.read_text()
        return r.returncode, r.stdout, err + (" " + meta if meta else "")


def cs_kind(stderr: str) -> str:
    first = stderr.splitlines()[0] if stderr else ""
    if first.startswith("EXIT "):
        return "ran"
    if first.startswith("LOADFAIL "):
        return "rejected"
    if first.startswith("THROW "):
        return "threw"
    return "other"


def c_kind(rc: int, stdout: bytes, err: str) -> str:
    if rc != 0:
        return "crash"
    if '"status":"rejected"' in err:
        return "rejected"
    # The blob runner reports load panics on stderr/stdout as "disvm: panic:
    # loading blob"; conformance embedded runs report "loading \"/boot/...\"".
    if b"disvm: panic: loading" in stdout or "disvm: panic: loading" in err:
        return "rejected"
    return "ran"


def compare_corpus(runner: list[str], strict: bool) -> int:
    failures = 0
    checked = 0
    for mod in sorted(MODS.glob("*.dis")):
        name = mod.name
        out_path = EXPECTED / f"{mod.stem}.out"
        exp = out_path.read_bytes() if out_path.exists() else b""
        budget = "10000000"
        if mod.stem == "infinite":
            budget = "10000"
        elif mod.stem.startswith("data-count") or mod.stem.startswith("deff-count") \
                or mod.stem.startswith("fuzz-"):
            budget = "100000"
        crc, cout, cerr = run_c(runner, mod, "0" if mod.stem != "infinite" else "10000")
        ck = c_kind(crc, cout, cerr)
        src, csout, cserr = run_csharp(runner, mod, budget)
        sk = cs_kind(cserr)
        if mod.stem == "infinite":
            both_limited = ("instruction budget exceeded" in cout.decode("utf-8", "replace")
                            or "instruction budget exceeded" in cerr)
            if sk == "threw" and "instruction budget exceeded" in cserr and both_limited:
                print(f"PASS diff {name} (both limit)")
                checked += 1
                continue
        if ck == "rejected" or sk == "rejected":
            if ck == "rejected" and sk == "rejected":
                print(f"PASS diff {name} (both reject malformed image)")
                checked += 1
                continue
            if name in KNOWN:
                print(f"KNOWN diff {name}: {KNOWN[name]}")
                checked += 1
                if strict:
                    failures += 1
                continue
            print(f"FAIL diff {name}: C={ck}, C#={sk}")
            failures += 1
            continue
        # Both ran (or C# threw during execution).
        if name in ("bootio.dis", "mathcheck.dis") and (csout != exp or sk != "ran"):
            if name in KNOWN:
                print(f"KNOWN diff {name}: {KNOWN[name]}")
                checked += 1
                if strict:
                    failures += 1
                continue
        if name == "alt.dis" and csout != exp:
            if name in KNOWN:
                print(f"KNOWN diff {name}: {KNOWN[name]}")
                checked += 1
                if strict:
                    failures += 1
                continue
        if name in ("fuzz-misaligned-ptr.dis",):
            if name in KNOWN:
                print(f"KNOWN diff {name}: {KNOWN[name]}")
                checked += 1
                if strict:
                    failures += 1
                continue
        if sk == "ran" and csout == exp and ck == "ran" and cout == exp:
            print(f"PASS diff {name}")
            checked += 1
            continue
        if sk == "threw" and name in KNOWN:
            print(f"KNOWN diff {name}: {KNOWN[name]}")
            checked += 1
            if strict:
                failures += 1
            continue
        print(f"FAIL diff {name}: C rc={crc} len={len(cout)} C# {sk} len={len(csout)} "
              f"exp={len(exp)}")
        if csout != exp:
            print(f"  C# err: {cserr.splitlines()[0] if cserr else ''}")
        if cout != exp:
            print(f"  C err: {cerr[:200]}")
        failures += 1
    print(f"{checked} differential corpus cases compared, {failures} unexpected failure(s)")
    return 1 if failures else 0


def limbo_source(rng: random.Random, idx: int) -> str:
    vals = [rng.randint(-50000, 50000) for _ in range(6)]
    # include edges without triggering compile-time constant range errors
    vals[0] = rng.choice([-2147483647, -1, 0, 1, 2147483647, vals[0]])
    lines = [
        "implement DiffCase;",
        'include "sys.m";',
        "\tsys: Sys;",
        'include "draw.m";',
        "DiffCase: module { init: fn(nil: ref Draw->Context, nil: list of string); };",
        "init(nil: ref Draw->Context, nil: list of string)",
        "{",
        "\tsys = load Sys Sys->PATH;",
        f"\ta := {vals[0]};",
        f"\tb := {vals[1]} + (16r{(rng.getrandbits(16)):x});",
        f"\tc := {vals[2]} - (16r{(rng.getrandbits(16)):x});",
        "\td := (a & 127) + 1;",
        "\te := (b & 127) - 64;",
        "\tif(e == 0)",
        "\t\te = 3;",
    ]
    ops = [
        "a+b", "a-b", "a*c", "b-e", "(a & c)", "(b | e)", "(a ^ b)",
        "(c << 3)", "(c >> 2)", "(a / d)", "(b / e)", "(c % d)", "(a % e)",
    ]
    for expr in rng.sample(ops, 5):
        lines.append(f'\tsys->print("{idx} %d\\n", {expr});')
    lines += [
        '\tsys->print("%x %o %5d %-5d %05d %d\\n", a, b, c, c, a, b);',
        '\tif(a < b) sys->print("lt\\n"); else sys->print("ge\\n");',
        '\tsys->print("s %d %d\\n", len("hello"), len("a\\tb"));',
        "}",
    ]
    return "\n".join(lines) + "\n"


def random_differential(runner: list[str], cases: int, seed: int,
                        strict: bool) -> int:
    if cases <= 0:
        return 0
    if not Path(LIMBO).exists():
        print(f"SKIP random differential: missing limbo at {LIMBO}")
        return 0
    rng = random.Random(seed)
    failures = 0
    with tempfile.TemporaryDirectory(prefix="disvm-diff-rand-") as td:
        td = Path(td)
        for i in range(cases):
            src = td / f"diffcase{i}.b"
            dis = td / f"diffcase{i}.dis"
            src.write_text(limbo_source(rng, i))
            r = subprocess.run([LIMBO, "-I", str(PURG / "module"), "-o", str(dis),
                                str(src)], cwd=td, capture_output=True, text=True)
            if r.returncode != 0:
                print(f"FAIL random {i}: limbo compile failed")
                print(r.stderr[:1000])
                failures += 1
                continue
            crc, cout, cerr = run_c(runner, dis, "0")
            srcs, csout, cserr = run_csharp(runner, dis, "10000000")
            c_normal = (crc == 0 and '"status":"ran","rc":0' in cerr
                        and '"msg":""' in cerr and b"disvm: panic" not in cout)
            cs_normal = (cserr.splitlines()[:1] == ["EXIT rc=0 msg="]
                         and csout == cout)
            if c_normal and cs_normal:
                print(f"PASS random {i}")
                continue
            print(f"FAIL random {i} (seed={seed}): C rc={crc} len={len(cout)} "
                  f"C# {cs_kind(cserr)} len={len(csout)}")
            if cout != csout:
                print("  C out:", cout[:400])
                print("  C# out:", csout[:400])
            print("  C# err:", cserr[:300])
            faildir = ROOT / "build/differential-failures"
            faildir.mkdir(parents=True, exist_ok=True)
            saved = faildir / f"diffcase{i}-seed{seed}.b"
            saved.write_text(src.read_text())
            print("  source saved in", saved.relative_to(ROOT))
            failures += 1
    print(f"{cases} random differential cases, {failures} failure(s)")
    return 1 if failures else 0


def main(argv: list[str]) -> int:
    args = list(argv)
    cases = 12
    seed = 0xC0FFEE
    strict = False
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--random-cases":
            cases = int(args[i + 1]); i += 2
        elif a == "--seed":
            seed = int(args[i + 1], 0); i += 2
        elif a == "--strict":
            strict = True; i += 1
        elif a.startswith("-"):
            print(f"unknown option: {a}", file=sys.stderr); return 2
        else:
            print(f"unexpected argument: {a}", file=sys.stderr); return 2
    # Ensure the conformance wasm exists for the C side.
    if not WASM.exists():
        r = subprocess.run([sys.executable, str(ROOT / "wasm/run_conformance.py")],
                           cwd=ROOT)
        if r.returncode != 0:
            return r.returncode
    runner = build_csharp_runner()
    rc = compare_corpus(runner, strict)
    if rc:
        return rc
    return random_differential(runner, cases, seed, strict)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
