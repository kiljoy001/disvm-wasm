#!/usr/bin/env python3
"""Build the P0 wasm kernel and proc modules.

    python3 wasm/kernel/build.py
"""
from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = ROOT / "build/wasm-kernel"
CC = shutil.which("clang-23") or "clang"
LD = shutil.which("wasm-ld") or "wasm-ld"

CFLAGS = [
	"--target=wasm32",
	"-ffreestanding", "-fno-builtin", "-fno-stack-protector",
	"-fno-vectorize", "-fno-slp-vectorize", "-fsigned-char",
	"-ffunction-sections", "-fdata-sections",
	"-Oz",
	"-I", str(HERE),
]

KERNEL_IMPORTS = {"host_console", "host_now", "host_panic"}
PROC_IMPORTS = {"host_syscall", "host_yield", "host_exit", "memory"}


def run(cmd: list[str], what: str) -> None:
	r = subprocess.run(cmd, capture_output=True, text=True)
	if r.returncode != 0:
		print(f"### {what}", file=sys.stderr)
		print(r.stderr, file=sys.stderr)
		raise SystemExit(1)


def compile_c(src: Path, obj: Path) -> None:
	run([CC, *CFLAGS, "-c", str(src), "-o", str(obj)], f"compile {src.name}")


def link(obj: Path, out: Path, args: list[str], what: str) -> None:
	run([LD, "--no-entry", "--allow-undefined", "--gc-sections",
	     "--strip-all", *args, str(obj), "-o", str(out)], what)


def imports(wasm: Path) -> set[str]:
	tool = shutil.which("wasm-objdump")
	if tool is None:
		raise SystemExit("wasm-objdump (wabt) is required")
	x = subprocess.run([tool, "-x", str(wasm)],
	                   capture_output=True, text=True).stdout
	found = set()
	for line in x.splitlines():
		if "<- env." in line:
			found.add(line.rsplit("env.", 1)[1].strip())
	return found


def audit(wasm: Path, allowed: set[str]) -> None:
	got = imports(wasm)
	extra = got - allowed
	if extra:
		raise SystemExit(f"{wasm.name}: unexpected imports: " +
		                 ", ".join(sorted(extra)))
	print(f"{wasm.name}: imports " + ", ".join(sorted(got)))


def main() -> None:
	OUT.mkdir(parents=True, exist_ok=True)

	kernel_o = OUT / "kernel.o"
	proc_o = OUT / "proc.o"
	compile_c(HERE / "kernel.c", kernel_o)
	compile_c(HERE / "proc.c", proc_o)

	kernel = OUT / "kernel.wasm"
	link(kernel_o, kernel, [
		"--export-memory",
		"--export=kernel_init",
		"--export=kernel_addproc",
		"--export=kernel_nproc",
		"--export=kernel_state",
		"--export=kernel_exitcode",
		"--export=kernel_tick",
		"--export=kernel_syscall",
		"--export=kernel_buf",
		"--initial-memory=1048576",
		"--max-memory=16777216",
	], "link kernel.wasm")
	audit(kernel, KERNEL_IMPORTS)

	proc = OUT / "proc.wasm"
	link(proc_o, proc, [
		"--import-memory",
		"--export=proc_main",
		"--initial-memory=1048576",
		"--max-memory=16777216",
	], "link proc.wasm")
	audit(proc, PROC_IMPORTS)

	for w in (kernel, proc):
		print(f"{w.name}: {w.stat().st_size} bytes")


if __name__ == "__main__":
	main()
