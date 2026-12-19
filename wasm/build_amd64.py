#!/usr/bin/env python3
"""Build a native x86-64 (amd64) canonical 32-bit Dis runner.

This is the amd64 counterpart of wasm/run_arm64.py: purgatorio's include,
libinterp and emu/port are copied to the build tree with
emu/canonical-refs.patch applied, then combined with the freestanding
wasm/emu host layer (#D/draw/devbridge/wasmhost) and the native Linux host
calls in wasm/native/.  gen_thunks.py supplies the canonic 32-bit $Sys and
$Math builtin thunks, using the committed 32-bit limbo tables
(emu/gen/sysmod.h and emu/gen/mathmod.h), and the generated runner embeds
the conformance modules.

The 64-bit-host fixes applied to the staged/local copies:
  * load.c: canonic Ref32 conversions + the hardened loader checks
  * xec.c: instruction budget, divide/nil guards (the canonical source
    predates the wasm-local guards)
  * dec.c: nil guard in DIND
  * dtoa.c/dofmt.c: 32-bit word types and unsigned negation for 64-bit hosts
  * dis.c: single-thread scheduler handoff and full entry-frame allocation
  * math.c: registers MathmodtabCanon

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


def patch_xec(stage: Path) -> None:
    text = (stage / "libinterp/xec.c").read_text()
    old = "#define Stmp\t*((WORD*)(R.FP+NREG*IBY2WD))\n"
    new = old + "extern int wasm_instruction_budget;\nextern int wasm_limit_hit;\n"
    if old not in text:
        raise SystemExit("canonical xec.c Stmp macro not found")
    text = text.replace(old, new, 1)
    old = "\t\toptab[op]();\n\t} while(--R.IC != 0);"
    new = (
        "\t\toptab[op]();\n"
        "\t\tif(wasm_instruction_budget >= 0 && --wasm_instruction_budget < 0) {\n"
        "\t\t\twasm_limit_hit = 1;\n"
        "\t\t\texits(\"instruction budget exceeded\");\n"
        "\t\t}\n\t} while(--R.IC != 0);"
    )
    if old not in text:
        raise SystemExit("canonical xec.c dispatch loop not found")
    text = text.replace(old, new, 1)
    replacements = {
        "OP(divb) { B(d) = B(m) / B(s); }":
            "OP(divb) { if(B(s) == 0) error(exZdiv); B(d) = B(m) / B(s); }",
        "OP(divw) { W(d) = W(m) / W(s); }":
            "OP(divw) { if(W(s) == 0 || (W(m) == (WORD)(-2147483647 - 1) && W(s) == -1)) error(exZdiv); W(d) = W(m) / W(s); }",
        "OP(divl) { V(d) = V(m) / V(s); }":
            "OP(divl) { if(V(s) == 0 || (V(m) == (LONG)0x8000000000000000ULL && V(s) == -1)) error(exZdiv); V(d) = V(m) / V(s); }",
        "OP(modb) { B(d) = B(m) % B(s); }":
            "OP(modb) { if(B(s) == 0) error(exZdiv); B(d) = B(m) % B(s); }",
        "OP(modw) { W(d) = W(m) % W(s); }":
            "OP(modw) { if(W(s) == 0 || (W(m) == (WORD)(-2147483647 - 1) && W(s) == -1)) error(exZdiv); W(d) = W(m) % W(s); }",
        "OP(modl) { V(d) = V(m) % V(s); }":
            "OP(modl) { if(V(s) == 0 || (V(m) == (LONG)0x8000000000000000ULL && V(s) == -1)) error(exZdiv); V(d) = V(m) % V(s); }",
        "\ts /= (LONG)W(s);":
            "\tif(W(s) == 0) error(exZdiv);\n\ts /= (LONG)W(s);",
        "\ts /= (LONG)y;":
            "\tif(y == 0) error(exZdiv);\n\ts /= (LONG)y;",
        "\tl = L(s);\n\tB(d) = *(BYTE*)l->data;":
            "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tB(d) = *(BYTE*)l->data;",
        "\tl = L(s);\n\tW(d) = *(WORD*)l->data;":
            "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tW(d) = *(WORD*)l->data;",
        "\tl = L(s);\n\tV(d) = *(LONG*)l->data;":
            "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tV(d) = *(LONG*)l->data;",
        "\tl = L(s);\n\tR.s = l->data;\n\tmovp();":
            "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tR.s = l->data;\n\tmovp();",
        "\tl = L(s);\n\tF(d) = *(REAL*)l->data;":
            "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tF(d) = *(REAL*)l->data;",
        "\tl = L(s);\n\tmemmove(R.d, l->data, W(m));":
            "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tmemmove(R.d, l->data, W(m));",
        "\tl = L(s);\n\tR.s = l->data;\n\tmovmp();":
            "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tR.s = l->data;\n\tmovmp();",
        "\tl = L(s);\n\tt = P2R(l->tail);":
            "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tt = P2R(l->tail);",
    }
    for old, new in replacements.items():
        if old not in text:
            raise SystemExit(f"canonical xec.c patch target missing: {old!r}")
        text = text.replace(old, new)
    (OUT / "xec.c").write_text(text)


def patch_dec(stage: Path) -> None:
    text = (stage / "libinterp/dec.c").read_text()
    old = '#define DIND(reg, xxx) (uchar*)((uchar*)R2P(*(Ref32*)(R.reg+R.PC->xxx.i.f))+R.PC->xxx.i.s)'
    new = '''#include "raise.h"
static uchar*
dind(uchar *base, Ref32 r, WORD off)
{
\tuchar *p;

\tUSED(base);
\tif(r == 0 || r == Refnil)
\t\terror(exNilref);
\tp = R2P(r);
\tif(p == H || p == nil)
\t\terror(exNilref);
\treturn p + off;
}
#define DIND(reg, xxx) dind(R.reg, *(Ref32*)(R.reg+R.PC->xxx.i.f), R.PC->xxx.i.s)'''
    if old not in text:
        raise SystemExit("canonical dec.c DIND macro not found")
    text = text.replace(old, new, 1)
    (OUT / "dec.c").write_text(text)


def patch_load(stage: Path) -> None:
    dst = bw.local_source(PURG / "libinterp/load.c")
    text = dst.read_text()
    repl = {
        "ip->d.imm = (WORD)&m->prog[ip->d.imm];":
            "ip->d.imm = P2R(&m->prog[ip->d.imm]);",
        "*(String**)si = s;": "*(Ref32*)si = P2R(s);",
        "A(si) = ary;": "*(Ref32*)si = P2R(ary);",
        "ary = A(si);": "ary = R2P(*(Ref32*)si);",
        "sizeof(String*)": "sizeof(Ref32)",
        "sizeof(Array*)": "sizeof(Ref32)",
    }
    for old, new in repl.items():
        if old not in text:
            raise SystemExit(f"hardened load.c canonical target missing: {old!r}")
        text = text.replace(old, new)
    old = "\tunion { double d; unsigned long ul[2]; } a;"
    new = "\tunion { double d; unsigned int ul[2]; } a;"
    if old not in text:
        raise SystemExit("hardened load.c canontod union not found")
    text = text.replace(old, new, 1)
    old = '''\tm->ref = 1;
\tm->path = s;
\tm->origmp = H;
\tm->name = strdup(s);
\tif(m->name == nil) {
\t\tfree(m);
\t\terror(exNomem);
\t}'''
    new = '''\tm->ref = 1;
\tm->path = strdup(s);
\tm->origmp = H;
\tm->name = strdup(s);
\tif(m->path == nil || m->name == nil) {
\t\tfree(m->path);
\t\tfree(m->name);
\t\tfree(m);
\t\terror(exNomem);
\t}'''
    if old not in text:
        raise SystemExit("hardened load.c newmod block not found")
    text = text.replace(old, new, 1)
    (OUT / "load.c").write_text(text)


def prepare_runtime(stage: Path) -> None:
    gen = OUT / "gen"
    gen.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(ROOT / "arm64"))
    import gen_thunks
    gen_thunks.main([
        str(Path(gen_thunks.__file__)),
        str(stage / "libinterp/runt.h"),
        str(ROOT / "emu/gen/sysmod.h"),
        str(gen),
        str(ROOT / "emu/gen/mathmod.h"),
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

    # math.c registers the canonic $Math thunk table.
    mtext = (stage / "libinterp/math.c").read_text()
    old = 'builtinmod("$Math", Mathmodtab, Mathmodlen);'
    new = ('{ extern Runtab MathmodtabCanon[];\n'
           '\t  builtinmod("$Math", MathmodtabCanon, 0); }')
    if old not in mtext:
        raise SystemExit("canonical math.c builtinmod not found")
    (OUT / "math.c").write_text(mtext.replace(old, new, 1))

    patch_xec(stage)
    patch_dec(stage)
    patch_load(stage)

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
        "-DHAVE_REF32", "-DWASM_MATH",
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
        if n == "runt":
            srcs.append(OUT / "gen/runt.c")
        elif n == "load":
            srcs.append(OUT / "load.c")
        elif n == "xec":
            srcs.append(OUT / "xec.c")
        elif n == "dec":
            srcs.append(OUT / "dec.c")
        elif n == "math":
            srcs.append(OUT / "math.c")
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
    for n in ("blas", "fdim", "gemm", "pow10"):
        srcs.append(PURG / "libmath" / f"{n}.c")
    for n in bw.FDLIBM:
        srcs.append(PURG / "libmath/fdlibm" / f"{n}.c")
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
