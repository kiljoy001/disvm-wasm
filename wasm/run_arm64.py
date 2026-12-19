#!/usr/bin/env python3
"""Run the C DisVM on the 64-bit ARM64 host under QEMU.

    python3 wasm/run_arm64.py [--module alt.dis ...] [--no-build]

The ARM64 runner is built with ARM64_EMU_CANONICAL=1 from a staged copy of
purgatorio with emu/canonical-refs.patch applied, so unmodified 32-bit Dis
modules run on the 64-bit host with Ref32 references above the old 32-bit
range.  A small Harvey/ARM64 init (util/arm64/mkrun.py) embeds the runner and
the selected modules in the boot ramfs; the kernel image is cached under
build/arm64-qemu and only boot.c's embedded init ELF is rebuilt on later runs.

The Harvey tree, its ARM64 libc and QEMU are optional external tools; if they
are not present the command reports SKIP instead of failing.
"""
from __future__ import annotations

import hashlib
import os
import select
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PURG = Path(os.environ.get("PURGATORIO", ROOT.parent / "purgatorio"))
HARVEY = Path(os.environ.get("HARVEY", ROOT.parent / "harvey"))
LIMBO = os.environ.get("LIMBO", str(PURG / "Linux/386/bin/limbo"))
QA = ROOT / "build/arm64-qemu"
BROOT = ROOT / "build/arm64-emu-canonical"
BINARY = BROOT / "disvm"
USERLAND_H = QA / "userland.h"
USERLAND_IMG = QA / "userland.img"
USERPROBE_H = QA / "userprobe.h"


def need_tools() -> str | None:
    if not Path(LIMBO).exists():
        return f"missing 32-bit limbo: {LIMBO}"
    if not (PURG / "libinterp/runt.c").exists():
        return f"missing purgatorio checkout: {PURG}"
    if not (HARVEY / "util/arm64/build_kernel.py").exists() or \
       not (HARVEY / "build/arm64-libc/libc.a").exists():
        return f"missing Harvey ARM64 tree/libc: {HARVEY}"
    if not shutil.which("qemu-system-aarch64"):
        return "missing qemu-system-aarch64"
    return None


def stage_canonical_source() -> Path:
    stage = BROOT / "purga"
    if stage.exists():
        shutil.rmtree(stage, ignore_errors=True)
    (stage / "emu").mkdir(parents=True)
    shutil.copytree(PURG / "include", stage / "include")
    shutil.copytree(PURG / "libinterp", stage / "libinterp")
    shutil.copytree(PURG / "emu/port", stage / "emu/port")
    patch = ROOT / "emu/canonical-refs.patch"
    r = subprocess.run(["patch", "-p1", "-i", str(patch)], cwd=stage,
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        raise SystemExit("canonical-refs.patch failed to apply")
    return stage


def build_arm64(no_build: bool) -> int:
    if no_build and BINARY.exists():
        return 0
    stage = stage_canonical_source()
    env = os.environ.copy()
    env.update({
        "PURGATORIO": str(stage),
        "ARM64_EMU_CANONICAL": "1",
        "ARM64_EMU_OUT": str(BROOT),
        "HARVEY": str(HARVEY),
    })
    r = subprocess.run([sys.executable, str(ROOT / "arm64/build_emu.py")],
                       cwd=ROOT, env=env, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        print("FAIL ARM64 canonical disvm build")
        return 1
    print(r.stdout.strip().splitlines()[-1])
    return 0


def ensure_userland() -> int:
    QA.mkdir(parents=True, exist_ok=True)
    if not USERLAND_H.exists() or not USERLAND_IMG.exists():
        r = subprocess.run([
            sys.executable, str(HARVEY / "util/arm64/build_userland.py"),
            "--output", str(USERLAND_H), "--archive", str(USERLAND_IMG),
        ], cwd=HARVEY, capture_output=True, text=True)
        if r.returncode != 0:
            sys.stdout.write(r.stdout[-4000:])
            sys.stderr.write(r.stderr[-4000:])
            print("FAIL building Harvey ARM64 userland header")
            return 1
    if not USERPROBE_H.exists():
        r = subprocess.run([
            sys.executable, str(HARVEY / "util/arm64/build_user_probe.py"),
            "--output", str(USERPROBE_H),
        ], cwd=HARVEY, capture_output=True, text=True)
        if r.returncode != 0:
            sys.stdout.write(r.stdout[-4000:])
            sys.stderr.write(r.stderr[-4000:])
            print("FAIL building Harvey ARM64 userprobe header")
            return 1
    return 0


def make_runner_image(module: str, mods_dir: Path, runner: Path) -> int:
    if mods_dir.exists():
        shutil.rmtree(mods_dir, ignore_errors=True)
    mods_dir.mkdir(parents=True)
    src = ROOT / "wasm/conformance/mods" / module
    if not src.exists():
        print(f"FAIL missing conformance module: {module}")
        return 1
    shutil.copyfile(src, mods_dir / module)
    r = subprocess.run([
        sys.executable, str(HARVEY / "util/arm64/mkrun.py"), str(BINARY),
        "--tree", f"{mods_dir}:/mods", "--suffix", ".dis",
        "--output", str(runner), "--", f"/mods/{module}",
    ], cwd=HARVEY, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stdout.write(r.stdout[-2000:])
        sys.stderr.write(r.stderr[-4000:])
        print(f"FAIL mkrun for {module}")
        return 1
    return 0


def substitute_userland(runner: Path, kernel_dir: Path) -> int:
    kernel_dir.mkdir(parents=True, exist_ok=True)
    elf = runner.read_bytes()
    tag = hashlib.sha256(elf).hexdigest()
    tagfile = kernel_dir / "init.sha256"
    out_h = kernel_dir / "userland.h"
    if out_h.exists() and tagfile.exists() and tagfile.read_text().strip() == tag:
        return 0
    lines = [f"static const u8 arm64initelf[{len(elf)}] = {{\n"]
    for off in range(0, len(elf), 16):
        lines.append("\t" + ", ".join(f"0x{b:02x}" for b in elf[off:off+16]) + ",\n")
    lines.append("};\n")
    emitted = "".join(lines)
    tmp = out_h.with_suffix(".tmp")
    with USERLAND_H.open() as fin, tmp.open("w") as fout:
        replaced = False
        while True:
            line = fin.readline()
            if not line:
                break
            if not replaced and line.startswith("static const u8 arm64initelf["):
                fout.write(emitted)
                replaced = True
                while True:
                    l2 = fin.readline()
                    if not l2:
                        break
                    if l2.strip() == ";":
                        break
                continue
            fout.write(line)
    if not replaced:
        print("FAIL could not find arm64initelf in userland.h")
        return 1
    tmp.replace(out_h)
    shutil.copyfile(USERPROBE_H, kernel_dir / "userprobe.h")
    tagfile.write_text(tag + "\n")
    # Force boot.c to pick up the new generated header.
    (kernel_dir / "sys_src_9_aarch64_boot.c.o").unlink(missing_ok=True)
    return 0


def build_kernel(kernel_dir: Path) -> int:
    kernel_dir.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update({"ARM64_KERNEL_OUT": str(kernel_dir),
                "ARM64_REUSE_USERLAND": "1"})
    r = subprocess.run([sys.executable,
                        str(HARVEY / "util/arm64/build_kernel.py")],
                       cwd=HARVEY, env=env, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stdout.write(r.stdout[-4000:])
        sys.stderr.write(r.stderr[-4000:])
        print("FAIL Harvey ARM64 kernel build")
        return 1
    return 0


def run_qemu(image: Path, expected: list[str], timeout: float = 90.0) -> tuple[int, str]:
    cmd = ["qemu-system-aarch64", "-machine", "virt", "-cpu", "cortex-a57",
           "-m", "512M", "-smp", "1", "-nographic", "-monitor", "none",
           "-kernel", str(image)]
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    out = bytearray()
    start = time.monotonic()
    marker = expected[-1] if expected else "[init] PID 1 exited cleanly"
    try:
        while time.monotonic() - start < timeout:
            if p.poll() is not None:
                break
            r, _, _ = select.select([p.stdout], [], [], 0.2)
            if not r:
                continue
            chunk = os.read(p.stdout.fileno(), 4096)
            if not chunk:
                break
            out.extend(chunk)
            text = out.decode("utf-8", "replace")
            if marker in text:
                time.sleep(0.2)
                break
            if "[init] PID 1 exited cleanly" in text:
                break
    finally:
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
        if p.stdout:
            try:
                out.extend(p.stdout.read())
            except OSError:
                pass
    text = out.decode("utf-8", "replace")
    if "disvm: panic" in text or "ARM64 exception" in text:
        return 1, text
    if any(line not in text for line in expected):
        return 1, text
    return 0, text


def main(argv: list[str]) -> int:
    args = list(argv)
    modules: list[str] = []
    no_build = False
    i = 0
    while i < len(args):
        if args[i] == "--no-build":
            no_build = True; i += 1
        elif args[i] == "--module":
            modules.append(args[i + 1]); i += 2
        elif args[i].startswith("-"):
            print(f"unknown option: {args[i]}", file=sys.stderr)
            return 2
        else:
            modules.append(args[i]); i += 1
    if not modules:
        modules = ["alt.dis"]
    missing = need_tools()
    if missing:
        print(f"SKIP ARM64 host test: {missing}")
        return 0
    if build_arm64(no_build) != 0:
        return 1
    if ensure_userland() != 0:
        return 1
    kernel_dir = QA / "kernel"
    for module in modules:
        mods_dir = QA / "mods"
        runner = QA / "runner.elf"
        if make_runner_image(module, mods_dir, runner) != 0:
            return 1
        if substitute_userland(runner, kernel_dir) != 0:
            return 1
        if build_kernel(kernel_dir) != 0:
            return 1
        exp_path = ROOT / "wasm/conformance/expected" / (
            module[:-4] + ".out" if module.endswith(".dis") else module + ".out")
        expected = [l for l in exp_path.read_text().splitlines() if l] \
            if exp_path.exists() else []
        rc, text = run_qemu(kernel_dir / "harvey.img", expected,
                            timeout=90.0)
        if rc != 0:
            print(f"FAIL ARM64 QEMU {module}")
            print(text[-6000:])
            return 1
        print(f"PASS ARM64 QEMU {module} ({len(expected)} expected lines)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
