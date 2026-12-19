#!/usr/bin/env python3
"""Build the C DisVM natively (i386 Linux) with ASan, UBSan and libFuzzer.

The sources are the same libinterp / emu/port / lib9 / libmath tree and the
same local hardening patches as wasm/build_wasm.py.  The freestanding
wasm/emu host layer is reused with a Linux libc shim: u.h gets a jmp_buf big
enough for glibc, libc.c's sbrk() becomes a lazy mmap arena, and the browser
imports are implemented in wasm/native/host.c.

Outputs:

    build/wasm-native/disvm-native          ASan+UBSan conformance runner
    build/wasm-native/disvm-native-fuzzer   libFuzzer+ASan+UBSan loader fuzzer

    python3 wasm/build_native.py
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PURG = Path(os.environ.get("PURGATORIO", ROOT.parent / "purgatorio"))
OUT = Path(os.environ.get("WASM_NATIVE_OUT", ROOT / "build/wasm-native"))
CC_RUNNER = (os.environ.get("WASM_NATIVE_CC") or
             os.environ.get("WASM_NATIVE_CC_RUNNER") or
             shutil.which("gcc") or "gcc")
CC_FUZZER = (os.environ.get("WASM_NATIVE_CC") or
             os.environ.get("WASM_NATIVE_CC_FUZZER") or
             shutil.which("clang-23") or "clang")

# build_wasm reads these at import time.
os.environ["WASM_PROFILE"] = "conformance"
os.environ["WASM_OUT"] = str(OUT)
os.environ.setdefault("PURGATORIO", str(PURG))
sys.path.insert(0, str(ROOT / "wasm"))
import build_wasm as bw


def patch_headers() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    u = (ROOT / "wasm/emu/u.h").read_text()
    old = "typedef unsigned int\tjmp_buf[16];"
    new = "typedef unsigned int\tjmp_buf[64];"
    if old not in u:
        raise SystemExit("wasm/emu/u.h jmp_buf declaration not found")
    (OUT / "u.h").write_text(u.replace(old, new, 1))

    c = (ROOT / "wasm/emu/libc.c").read_text()
    old = '''void*
sbrk(ulong n)
{
\tulong pages, old;

\tif(n == 0)
\t\treturn (void*)((ulong)__builtin_wasm_memory_size(0) * 65536);
\tpages = (n + 65535) / 65536;
\told = __builtin_wasm_memory_grow(0, pages);
\tif(old == (ulong)-1)
\t\treturn (void*)-1;
\treturn (void*)(old * 65536);
}'''
    new = '''extern void\t*mmap(void*, ulong, int, int, int, long);
static uchar\t*nheap;
static ulong\tnheapused;
#define NHEAP (256UL*1024*1024)
void*
sbrk(ulong n)
{
\tulong old;

\tif(nheap == nil){
\t\tnheap = mmap(nil, NHEAP, 3, 2|0x20, -1, 0);
\t\tif(nheap == (void*)-1 || nheap == nil)
\t\t\treturn (void*)-1;
\t}
\tif(n == 0)
\t\treturn nheap + nheapused;
\tif(n > NHEAP - nheapused)
\t\treturn (void*)-1;
\told = nheapused;
\tnheapused += n;
\treturn nheap + old;
}'''
    if old not in c:
        raise SystemExit("wasm/emu/libc.c sbrk not found")
    c = c.replace(old, new, 1)
    old = '''uintptr
getcallerpc(void *v)
{
\tUSED(v);
\treturn 0;
}'''
    new = '''uintptr
getcallerpc(void *v)
{
\tUSED(v);
\treturn (uintptr)__builtin_return_address(0);
}'''
    if old not in c:
        raise SystemExit("wasm/emu/libc.c getcallerpc not found")
    c = c.replace(old, new, 1)
    (OUT / "libc.c").write_text(c)


def cflags(cc: str) -> list[str]:
    vec = (["-fno-tree-vectorize", "-fno-tree-slp-vectorize"]
           if "clang" not in Path(cc).name else
           ["-fno-vectorize", "-fno-slp-vectorize"])
    return [
        "-m32", "-O1", "-g", "-ffunction-sections", "-fdata-sections",
        "-fno-builtin", "-fno-stack-protector", *vec,
        "-fsigned-char", "-fcommon", "-U__linux__",
        "-DEMU", "-DROOT=\"/dis\"", "-DUSE_FPdbleword",
        "-DWASM_MATH", "-DWASM_FUZZ",
        "-I", str(OUT),
        "-I", str(ROOT / "wasm/emu"),
        "-I", str(PURG / "libinterp"),
        "-I", str(PURG / "include"),
        "-I", str(PURG / "emu/port"),
        "-I", str(PURG / "lib9"),
        "-I", str(PURG / "libmath/fdlibm"),
    ]


def source_list() -> list[Path]:
    srcs = []
    for src in bw.sources():
        if src.parent == ROOT / "wasm/emu" and src.name in ("libc.c", "rt.c", "tag.S"):
            continue
        srcs.append(bw.local_source(src))
    srcs.extend([
        OUT / "libc.c",
        ROOT / "wasm/native/host.c",
        ROOT / "wasm/native/stubs.c",
    ])
    return srcs


def compile_one(args: tuple[str, Path, Path, list[str]]) -> tuple[Path, str | None]:
    cc, src, obj, extra = args
    r = subprocess.run([cc, *extra, "-c", str(src), "-o", str(obj)],
                       capture_output=True, text=True)
    if r.returncode != 0:
        return src, "\n".join(r.stderr.splitlines()[:12])
    return src, None


def build_variant(name: str, cc: str, extra_src: Path, link_sanitize: str,
                  compile_sanitize: list[str]) -> Path:
    objdir = OUT / f"obj-{name}"
    if objdir.exists():
        shutil.rmtree(objdir, ignore_errors=True)
    objdir.mkdir(parents=True, exist_ok=True)
    srcs = source_list() + [extra_src]
    flags = [*cflags(cc), *compile_sanitize]
    jobs = []
    for i, src in enumerate(srcs):
        obj = objdir / f"{i:03d}-{src.stem}.o"
        jobs.append((cc, src, obj, flags))
    objs = []
    failed = []
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        for (_, src, obj, _), (_, err) in zip(jobs, pool.map(compile_one, jobs)):
            if err:
                failed.append((src, err))
            else:
                objs.append(obj)
    if failed:
        for src, err in failed:
            print(f"### {src}", file=sys.stderr)
            print(err, file=sys.stderr)
        raise SystemExit(f"{len(failed)} source(s) failed for {name}")
    exe = OUT / ("disvm-native-fuzzer" if name == "fuzzer" else "disvm-native")
    link = [cc, "-m32", link_sanitize,
            "-Wl,--gc-sections", "-Wl,--allow-multiple-definition",
            "-o", str(exe), *map(str, objs)]
    r = subprocess.run(link, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr[:8000], file=sys.stderr)
        raise SystemExit(f"link failed for {name}")
    print(f"{exe}: {exe.stat().st_size} bytes")
    return exe


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    bw.gen_sysmod()
    patch_headers()
    build_variant("runner", CC_RUNNER, ROOT / "wasm/native/main.c",
                  "-fsanitize=address,undefined",
                  ["-fsanitize=address,undefined"])
    # libFuzzer runtime ships with clang; ASan only here (clang-23's
    # undefined-behavior instrumentation miscompiles a fastcc null check in
    # purgatorio's alloc.c on i386).  The runner above covers UBSan.
    build_variant("fuzzer", CC_FUZZER, ROOT / "wasm/native/fuzz_loader.c",
                  "-fsanitize=fuzzer,address",
                  ["-fsanitize=fuzzer-no-link,address"])


if __name__ == "__main__":
    main()
