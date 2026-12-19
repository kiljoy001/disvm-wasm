#!/usr/bin/env python3
"""Run the C DisVM wasm test suite: conformance, smoke, fuzzing and hosts.

    python3 wasm/run_tests.py
    python3 wasm/run_tests.py --fuzz-iterations 5000 --seed 12345
    python3 wasm/run_tests.py --skip-arm64 --skip-differential

The suite covers:
  * wasm32 conformance corpus and test-profile smoke
  * loader mutation fuzzing and execution-budget fuzzing
  * native i386 ASan+UBSan corpus and libFuzzer coverage-guided loader fuzz
  * native amd64 canonical-Ref32 core conformance
  * differential C wasm vs C# disvm-sharp corpus and random Limbo cases
  * 9P server codec tests and net-profile host/client integration
  * 64-bit ARM64 canonical host execution under QEMU (when Harvey/QEMU exist)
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


def step(label: str, cmd: list[str], env: dict[str, str] | None = None,
         tail: int = 0) -> int:
    print(f"\n== {label} ==")
    r = run(cmd, env)
    if r.stdout:
        lines = r.stdout.splitlines()
        if tail and len(lines) > tail:
            sys.stdout.write("\n".join(lines[-tail:]) + "\n")
        else:
            sys.stdout.write(r.stdout)
        if not r.stdout.endswith("\n"):
            sys.stdout.write("\n")
    if r.returncode != 0 and r.stderr:
        sys.stderr.write(r.stderr[-6000:])
    if r.returncode == 0:
        print(f"PASS {label}")
    else:
        print(f"FAIL {label}")
    return r.returncode


def main(argv: list[str]) -> int:
    iterations = 2000
    exec_iterations = 50
    exec_budget = 100000
    native_fuzz_runs = 1000
    diff_cases = 12
    seed = 0x5eed1234
    skip_exec = skip_native = skip_diff = skip_net = skip_arm64 = skip_amd64 = False
    args = list(argv)
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--fuzz-iterations":
            iterations = int(args[i + 1]); i += 2
        elif a == "--exec-iterations":
            exec_iterations = int(args[i + 1]); i += 2
        elif a == "--exec-budget":
            exec_budget = int(args[i + 1]); i += 2
        elif a == "--native-fuzz-runs":
            native_fuzz_runs = int(args[i + 1]); i += 2
        elif a == "--differential-cases":
            diff_cases = int(args[i + 1]); i += 2
        elif a == "--seed":
            seed = int(args[i + 1], 0); i += 2
        elif a == "--skip-exec":
            skip_exec = True; i += 1
        elif a == "--skip-native":
            skip_native = True; i += 1
        elif a == "--skip-differential":
            skip_diff = True; i += 1
        elif a == "--skip-network":
            skip_net = True; i += 1
        elif a == "--skip-arm64":
            skip_arm64 = True; i += 1
        elif a == "--skip-amd64":
            skip_amd64 = True; i += 1
        else:
            print(f"unknown option: {a}", file=sys.stderr)
            return 2

    # 1. wasm32 conformance corpus (builds conformance/disvm.wasm).
    rc = step("wasm conformance", [sys.executable, str(ROOT / "wasm/run_conformance.py")],
              tail=3)
    if rc:
        return rc

    # 2. test-profile smoke: hello and the containment boundary.
    print("\n== test profile smoke ==")
    r = run([sys.executable, str(ROOT / "wasm/build_wasm.py")],
            {"WASM_PROFILE": "test"})
    if r.returncode != 0:
        sys.stdout.write(r.stdout); sys.stderr.write(r.stderr)
        return r.returncode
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

    # 3. Loader mutation fuzzing (builds the fuzz profile).
    r = run([sys.executable, str(ROOT / "wasm/build_wasm.py")],
            {"WASM_PROFILE": "fuzz"})
    if r.returncode != 0:
        sys.stdout.write(r.stdout); sys.stderr.write(r.stderr)
        return r.returncode
    rc = step("loader fuzzing", [
        "node", str(ROOT / "wasm/fuzz_loader.js"),
        "--iterations", str(iterations),
        "--seed", str(seed),
        "--wasm", str(ROOT / "build/wasm-fuzz/disvm.wasm"),
    ], tail=2)
    if rc:
        return rc

    # 4. Execution fuzzing with instruction budget (conformance wasm).
    if not skip_exec:
        rc = step("execution fuzzing", [
            "node", str(ROOT / "wasm/fuzz_exec.js"),
            "--iterations", str(exec_iterations),
            "--seed", str(seed),
            "--budget", str(exec_budget),
            "--wasm", str(ROOT / "build/wasm-conformance/disvm.wasm"),
        ], tail=3)
        if rc:
            return rc

    # 5. Native ASan+UBSan corpus and libFuzzer coverage-guided loader fuzz.
    if not skip_native:
        rc = step("native sanitizer + libFuzzer", [
            sys.executable, str(ROOT / "wasm/run_native.py"),
            "--fuzz-runs", str(native_fuzz_runs),
        ], tail=5)
        if rc:
            return rc

    # 6. Differential C wasm vs C# disvm-sharp.
    if not skip_diff:
        rc = step("differential C# vs C", [
            sys.executable, str(ROOT / "wasm/run_differential.py"),
            "--random-cases", str(diff_cases),
            "--seed", str(seed),
        ], tail=6)
        if rc:
            return rc

    # 7. Integrated 9P codec + net-profile host/client test.
    if not skip_net:
        rc = step("network + 9P integration", [
            sys.executable, str(ROOT / "wasm/run_network.py"),
        ])
        if rc:
            return rc

    # 8. Native amd64 canonical 32-bit Dis core conformance.
    if not skip_amd64:
        rc = step("amd64 canonical host", [
            sys.executable, str(ROOT / "wasm/run_amd64.py"),
        ], tail=3)
        if rc:
            return rc

    # 9. 64-bit ARM64 canonical host under QEMU (optional external deps).
    if not skip_arm64:
        rc = step("ARM64 host (QEMU)", [
            sys.executable, str(ROOT / "wasm/run_arm64.py"),
        ])
        if rc:
            return rc

    print("\nall requested C DisVM test layers passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
