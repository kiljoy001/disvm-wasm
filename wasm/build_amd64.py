#!/usr/bin/env python3
"""Build a native x86-64 (amd64) canonical 32-bit Dis runner.

This is the amd64 counterpart of wasm/run_arm64.py: purgatorio's include,
libinterp and emu/port are copied to the build tree with
emu/canonical-refs.patch applied, then combined with the freestanding
wasm/emu host layer (#D/draw/devbridge/wasmhost) and the native Linux host
calls in wasm/native/.  gen_thunks.py supplies the canonic 32-bit $Sys
builtin thunks, and the generated runner embeds the conformance modules.

Two 64-bit-host fixes are applied to the staged copies:
  * load.c canontod() uses 32-bit union words (unsigned long is 64-bit here)
  * dtoa.c uses 32-bit word types so its Bigint arithmetic works on amd64

    python3 wasm/build_amd64.py
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PURG = Path(os.environ.get("PURGATORIO", ROOT.parent / "purgatorio"))
OUT = Path(os.environ.get("WASM_AMD64_OUT", ROOT / "build/wasm-amd64"))
CC = os.environ.get("WASM_AMD64_CC") or os.environ.get("CC") or "gcc"

os.environ["WASM_PROFILE"] = "conformance"
os.environ["WASM_OUT"] = str(OUT)
os.environ.setdefault("PURGATORIO", str(PURG))
sys.path.insert(0, str(ROOT / "wasm"))
import build_wasm as bw


def stage_purga() -> Path:
    stage = OUT / "purga"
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
        raise SystemExit("canonical-refs.patch failed for amd64")
    return stage


def patch_u_and_libc() -> None:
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
    (OUT / "libc.c").write_text(c.replace(old, new, 1))


def prepare_runtime(stage: Path) -> None:
    gen = OUT / "gen"
    gen.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(ROOT / "arm64"))
    import gen_thunks
    gen_thunks.main([
        str(Path(gen_thunks.__file__)),
        str(stage / "libinterp/runt.h"),
        str(stage / "libinterp/sysmod.h"),
        str(gen),
    ])

    # Canonic runt.c: register the generated thunk table and make nil
    # strings/pointers in xprint use REFP (0/Refnil -> H).
    rtext = (stage / "libinterp/runt.c").read_text()
    old = 'builtinmod("$Sys", Sysmodtab, Sysmodlen);'
    new = ('{ extern Runtab SysmodtabCanon[];\n'
           '\t  builtinmod("$Sys", SysmodtabCanon, 0); }')
    if old not in rtext:
        raise SystemExit("canonical runt.c builtinmod not found")
    rtext = rtext.replace(old, new, 1)
    rtext = rtext.replace("ss = R2P(*(Ref32*)va);",
                          "ss = (String*)REFP(*(Ref32*)va);")
    rtext = rtext.replace("ptr = R2P(*(Ref32*)va);",
                          "ptr = (ulong*)REFP(*(Ref32*)va);")
    (gen / "runt.c").write_text(rtext)

    # 32-bit DEFF word order on a 64-bit host.
    ltext = (stage / "libinterp/load.c").read_text()
    old = "\tunion { double d; unsigned long ul[2]; } a;"
    new = "\tunion { double d; unsigned int ul[2]; } a;"
    if old not in ltext:
        raise SystemExit("canonical load.c canontod union not found")
    (OUT / "load.c").write_text(ltext.replace(old, new, 1))

    # Single cooperative interpreter thread, matching the wasm host, plus
    # the full entry-frame allocation fix found under ASan.
    dtext = (stage / "emu/port/dis.c").read_text()
    dtext = bw.setfunc(dtext, "acquire",
                       "\n\t/* one host thread: no VM handoff. */\n")
    dtext = bw.setfunc(dtext, "release",
                       "\n\t/* one host thread: VM stays here. */\n")
    dtext = bw.setfunc(dtext, "iyield",
                       "\n\t/* no other VM thread. */\n")
    old_idle = '''\t\tif(tready(nil) == 0) {
\t\t\texecatidle();
\t\t\tstrcpy(up->text, "idle");
\t\t\tSleep(&isched.irend, tready, 0);
\t\t\tstrcpy(up->text, "dis");
\t\t}'''
    new_idle = '''\t\tif(tready(nil) == 0) {
\t\t\t/* no runnable prog on a one-thread host: deadlock */
\t\t\texits("all processes are blocked (deadlock)");
\t\t}'''
    if old_idle not in dtext:
        raise SystemExit("canonical dis.c idle block not found")
    dtext = dtext.replace(old_idle, new_idle, 1)
    old = '''\tFrame f, *fp;
'''
    new = '''\tFrame *fp;
\tuchar *fbuf;
'''
    if old not in dtext:
        raise SystemExit("canonical dis.c schedmod frame not found")
    dtext = dtext.replace(old, new, 1)
    old = '''\tfp = &f;
\tR.s = &fp;
\tf.t = P2R(m->entryt);
\tnewstack(p, &f);
\tinitmem(m->entryt, p->R.FP);'''
    new = '''\tfbuf = mallocz(m->entryt->size, 0);
\tif(fbuf == nil)
\t\terror(exNomem);
\tfp = (Frame*)fbuf;
\tfp->t = P2R(m->entryt);
\tR.s = &fp;
\tnewstack(p, fp);
\tfree(fbuf);
\tinitmem(m->entryt, p->R.FP);'''
    if old not in dtext:
        raise SystemExit("canonical dis.c schedmod init not found")
    (OUT / "dis.c").write_text(dtext.replace(old, new, 1))

    # dtoa's Bigint words and signed shifts are 32-bit quantities.
    dtoa = bw.local_source(PURG / "libmath/dtoa.c").read_text()
    dtoa = dtoa.replace("unsigned  long", "unsigned int")
    dtoa = dtoa.replace("unsigned long", "unsigned int")
    dtoa = re.sub(r"\blong\b", "int", dtoa)
    (OUT / "dtoa64.c").write_text(dtoa)


def cflags() -> list[str]:
    return [
        "-m64", "-O1", "-g", "-ffunction-sections", "-fdata-sections",
        "-fno-builtin", "-fno-stack-protector", "-fno-tree-vectorize",
        "-fno-tree-slp-vectorize", "-fsigned-char", "-fcommon",
        "-U__linux__", "-DEMU", "-DROOT=\"/dis\"", "-DUSE_FPdbleword",
        "-DHAVE_REF32",
        "-I", str(OUT),
        "-I", str(ROOT / "wasm/emu"),
        "-I", str(OUT / "purga/include"),
        "-I", str(OUT / "purga/emu/port"),
        "-I", str(OUT / "purga/libinterp"),
        "-I", str(PURG / "include"),
        "-I", str(PURG / "lib9"),
        "-I", str(PURG / "libmath/fdlibm"),
    ]


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    stage = stage_purga()
    patch_u_and_libc()
    prepare_runtime(stage)
    bw.gen_modules()

    srcs: list[Path] = []
    for n in bw.LIBINTERP:
        if n == "math":
            continue
        if n == "runt":
            srcs.append(OUT / "gen/runt.c")
        elif n == "load":
            srcs.append(OUT / "load.c")
        else:
            srcs.append(stage / "libinterp" / f"{n}.c")
    for n in bw.EMUPORT:
        if n == "dis":
            srcs.append(OUT / "dis.c")
        else:
            srcs.append(stage / "emu/port" / f"{n}.c")
    for n in bw.LIB9:
        srcs.append(bw.local_source(PURG / "lib9" / f"{n}.c"))
    for n in ("g_fmt", "gfltconv"):
        srcs.append(bw.local_source(PURG / "libmath" / f"{n}.c"))
    srcs.append(OUT / "dtoa64.c")
    for n in ("draw", "devbridge", "devtab", "wasmhost", "stubs"):
        srcs.append(ROOT / "wasm/emu" / f"{n}.c")
    srcs += [
        OUT / "libc.c",
        ROOT / "wasm/native/host.c",
        ROOT / "wasm/native/stubs.c",
        ROOT / "wasm/native/main.c",
        OUT / "gen/thunks.c",
        OUT / "modules.c",
    ]

    objs = []
    failed = []
    flags = cflags()
    for i, src in enumerate(srcs):
        obj = OUT / f"{i:03d}-{src.stem}.o"
        r = subprocess.run([CC, *flags, "-c", str(src), "-o", str(obj)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            failed.append((src, "\n".join(r.stderr.splitlines()[:15])))
        else:
            objs.append(obj)
    if failed:
        for src, err in failed:
            print(f"### {src}", file=sys.stderr)
            print(err, file=sys.stderr)
        raise SystemExit(f"{len(failed)} source(s) failed")

    exe = OUT / "disvm-amd64"
    r = subprocess.run([
        CC, "-m64", "-Wl,--gc-sections", "-Wl,--allow-multiple-definition",
        "-o", str(exe), *map(str, objs),
    ], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr[:8000], file=sys.stderr)
        raise SystemExit("amd64 link failed")
    print(f"{exe}: {exe.stat().st_size} bytes")


if __name__ == "__main__":
    main()
