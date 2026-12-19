#!/usr/bin/env python3
"""Build the Dis runner for WebAssembly (wasm32).

The source list is the same one arm64/build_emu.py uses: purgatorio's
libinterp, the non-OS parts of purgatorio/emu/port, and a host layer.
wasm32 is a 32-bit host, so the interpreter needs no canonical-reference
conversion: the 32-bit ABI and the shipped libinterp/sysmod.h are used as
they are.

The host layer lives in wasm/emu.  There is no POSIX libc: libc.c
implements the small surface emu needs, the pool allocator gets its arena
from sbrk over wasm memory, and devbridge.c replaces devharvey.c (#U)
with #D, the 9P bridge to the JavaScript side.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PURG = Path(os.environ.get("PURGATORIO", ROOT.parent / "purgatorio"))
PROFILE = os.environ.get("WASM_PROFILE", "demo")
MODDIR = Path(os.environ.get(
	"WASM_MODULES",
	str(ROOT / {"test": "wasm/testmods", "net": "wasm/modules",
	    "conformance": "wasm/conformance/mods"}
	    .get(PROFILE, "wasm/modules"))))
OUT = Path(os.environ.get(
	"WASM_OUT",
	str(ROOT / {"test": "build/wasm-test", "net": "build/wasm-net",
	    "conformance": "build/wasm-conformance"}
	    .get(PROFILE, "build/wasm-emu"))))
CC = os.environ.get("WASM_CC") or shutil.which("clang-23") or "clang"
LD = os.environ.get("WASM_LD") or shutil.which("wasm-ld") or "wasm-ld"

LIBINTERP = """
alt conv dec gc heap link load raise readmod runt stack string
xec
""".split()
if PROFILE == "conformance":
	LIBINTERP.append("math")

EMUPORT = """
alloc chan dev dis env error errstr exception exptab inferno lock print
proc pgrp qio sysfile
""".split()

# The browser host (#D), the machine glue and the freestanding C library.
HOST = ["draw", "devbridge", "devtab", "wasmhost", "stubs", "libc", "rt"]

# The 9P server: libixp's wire codec plus the export tree and transport.
P9 = ["p9", "net", "export"]
P9LIB = ["message", "convert"]

# purgatorio's own fmt/conv implementation: portable, no host calls.
LIB9 = """
cleanname convD2M convM2D dofmt errfmt fltfmt fmt fmtfd fmtprint fmtquote
fmtrune fmtstr fmtvprint fprint print rune runetype snprint sprint utflen
utfnlen utfrune vfprint vseprint vsnprint
""".split()

# purgatorio's float formatter is always linked; the conformance profile also
# links the full Math module and fdlibm implementation.
FDLIBM = sorted(p.stem for p in (PURG / "libmath/fdlibm").glob("*.c")) \
    if PROFILE == "conformance" else []
LIBMATH = ["dtoa", "g_fmt", "gfltconv"]
if PROFILE == "conformance":
	LIBMATH += ["blas", "fdim", "gemm", "pow10"]

# The $Sys builtins the demo applet actually links.  runt.c is copied
# next to a sysmod.h containing only these, so gc-sections can drop the
# rest of inferno.c and every builtin the applet does not call.
SYSBUILTINS = {"open", "read", "write", "sprint", "print"}
if PROFILE == "test":
	SYSBUILTINS.add("bind")
elif PROFILE == "conformance":
	SYSBUILTINS.update({"bind", "sleep", "werrstr", "fprint", "fildes",
	    "aprint", "tokenize", "utfbytes", "char2byte", "byte2char",
	    "millisec", "pctl"})
IMPORTS = {"host_flush", "host_console", "host_event_read",
	   "host_millisec", "host_sleep", "host_yield"}


def cflags() -> list[str]:
    return [
        "--target=wasm32",
        "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
        "-fno-vectorize", "-fno-slp-vectorize", "-fsigned-char",
        "-ffunction-sections", "-fdata-sections",
        "-Oz",
        "-DEMU", "-DROOT=\"/dis\"", "-DUSE_FPdbleword",
        *(["-DWASM_NET", "-I", str(ROOT / "wasm/9p")]
          if PROFILE == "net" else []),
        *(["-DWASM_MATH"] if PROFILE == "conformance" else []),
        # Real C error jumps: LLVM lowers setjmp/longjmp to the
        # WebAssembly exception-handling instructions and calls the
        # runtime in rt.c (tag.S defines the __c_longjmp tag).
        "-fwasm-exceptions", "-mllvm", "-wasm-enable-sjlj",
        "-I", str(ROOT / "wasm/emu"),
        "-I", str(PURG / "libinterp"),
        "-I", str(PURG / "include"),
        "-I", str(PURG / "emu/port"),
        "-I", str(PURG / "lib9"),
        "-I", str(PURG / "libmath/fdlibm"),
    ]


def setfunc(text: str, name: str, body: str) -> str:
    """Replace the body of a top-level `void name(void)` function."""
    start = text.index("\n" + name + "(void)\n{") + 1
    brace = text.index("{", start)
    end = text.index("\n}\n", brace) + 1
    return text[:brace] + "{" + body + "}" + text[end+1:]


def gen_sysmod() -> None:
    """OUT/sysmod.h: a $Sys table with only SYSBUILTINS, and runt.c beside it."""
    # The committed table is the canonic 32-bit layout; purgatorio's generated
    # libinterp/sysmod.h depends on whichever limbo last rebuilt it (and on a
    # 64-bit host its frame sizes and pointer maps no longer match wasm32).
    src = ROOT / "emu/gen/sysmod.h"
    lines = src.read_text().splitlines()
    out = [lines[0], "Runtab Sysmodtab[]={"]
    for line in lines[2:]:
        if not line.lstrip().startswith('"'):
            continue
        name = line.split('"', 2)[1]
        if name in SYSBUILTINS:
            out.append(line)
    out += ["\t0", "};", "#define Sysmodlen\t0"]
    (OUT / "sysmod.h").write_text("\n".join(out) + "\n")
    (OUT / "runt.c").write_text((PURG / "libinterp/runt.c").read_text())


def local_source(src: Path) -> Path:
    """A local copy of host-specific runtime files patched for wasm."""
    if src == PURG / "libinterp/runt.c":
        return OUT / "runt.c"
    if src == PURG / "libmath/dtoa.c":
        dst = OUT / "dtoa.c"
        text = src.read_text()
        # libc.c supplies the small strtod used by fltfmt.c; dtoa's full
        # strtod has a const-qualified signature and is not needed here.
        old = "strtod(const char *s00, char **se)"
        if old not in text:
            raise SystemExit("dtoa.c strtod definition not found")
        text = text.replace(old, "dtoa_strtod(const char *s00, char **se)", 1)
        dst.write_text(text)
        return dst
    if src == PURG / "libinterp/load.c":
        dst = OUT / "load.c"
        text = src.read_text()
        # wasm traps are not recoverable: bound the module reader so a
        # malformed image becomes a load error instead of an out-of-bounds
        # memory access (the native host turns those into a panic/signal).
        old = 'static int\noperand(uchar **p)\n{\n\tint c;\n\tuchar *cp;\n\n\tcp = *p;\n\tc = cp[0];\n\tswitch(c & 0xC0) {\n\tcase 0x00:\n\t\t*p = cp+1;\n\t\treturn c;\n\tcase 0x40:\n\t\t*p = cp+1;\n\t\treturn c|~0x7F;\n\tcase 0x80:\n\t\t*p = cp+2;\n\t\tif(c & 0x20)\n\t\t\tc |= ~0x3F;\n\t\telse\n\t\t\tc &= 0x3F;\n\t\treturn (c<<8)|cp[1];\t\t\n\tcase 0xC0:\n\t\t*p = cp+4;\n\t\tif(c & 0x20)\n\t\t\tc |= ~0x3F;\n\t\telse\n\t\t\tc &= 0x3F;\n\t\treturn (c<<24)|(cp[1]<<16)|(cp[2]<<8)|cp[3];\t\t\n\t}\n\treturn 0;\t\n}\n\nstatic ulong\ndisw(uchar **p)\n{\n\tulong v;\n\tuchar *c;\n\n\tc = *p;\n\tv  = c[0] << 24;\n\tv |= c[1] << 16;\n\tv |= c[2] << 8;\n\tv |= c[3];\n\t*p = c + 4;\n\treturn v;\n}'
        new = '''static uchar *parsestart, *parseend;\n\nstatic void\nneedbytes(uchar *p, int n)\n{\n\tif(p < parsestart || n < 0 || (ulong)(parseend - p) < (ulong)n)\n\t\terror("bad Dis module");\n}\n\nstatic int\noperand(uchar **p)\n{\n\tint c;\n\tuchar *cp;\n\n\tcp = *p;\n\tneedbytes(cp, 1);\n\tc = cp[0];\n\tswitch(c & 0xC0) {\n\tcase 0x00:\n\t\t*p = cp+1;\n\t\treturn c;\n\tcase 0x40:\n\t\t*p = cp+1;\n\t\treturn c|~0x7F;\n\tcase 0x80:\n\t\tneedbytes(cp, 2);\n\t\t*p = cp+2;\n\t\tif(c & 0x20)\n\t\t\tc |= ~0x3F;\n\t\telse\n\t\t\tc &= 0x3F;\n\t\treturn (c<<8)|cp[1];\n\tcase 0xC0:\n\t\tneedbytes(cp, 4);\n\t\t*p = cp+4;\n\t\tif(c & 0x20)\n\t\t\tc |= ~0x3F;\n\t\telse\n\t\t\tc &= 0x3F;\n\t\treturn (c<<24)|(cp[1]<<16)|(cp[2]<<8)|cp[3];\n\t}\n\treturn 0;\n}\n\nstatic ulong\ndisw(uchar **p)\n{\n\tulong v;\n\tuchar *c;\n\n\tc = *p;\n\tneedbytes(c, 4);\n\tv  = c[0] << 24;\n\tv |= c[1] << 16;\n\tv |= c[2] << 8;\n\tv |= c[3];\n\t*p = c + 4;\n\treturn v;\n}'''
        if old not in text:
            raise SystemExit("load.c operand block not found")
        text = text.replace(old, new, 1)
        old = '\tistream = code;\n\tisp = &istream;\n'
        new = '\tistream = code;\n\tisp = &istream;\n\tparsestart = code;\n\tparseend = code + length;\n'
        if old not in text:
            raise SystemExit("load.c istream init not found")
        text = text.replace(old, new, 1)
        old = '\tif(isize < 0 || dsize < 0 || hsize < 0 || lsize < 0) {'
        new = ('\tif(isize < 0 || isize > 4*1024*1024 || dsize < 0 || dsize > 8*1024*1024 ||\n'
               '\t   hsize < 0 || hsize > 128*1024 || lsize < 0 || lsize > 128*1024) {')
        if old not in text:
            raise SystemExit("load.c size check not found")
        text = text.replace(old, new, 1)
        start = text.index("\taddr = m->origmp;\n")
        end = text.index("\tmod = istream;\n", start)
        new_loop = '''\taddr = m->origmp;
\tdasp = 0;
\tfor(;;){
\t\tif(istream >= parseend) {
\t\t\tkwerrstr("truncated Dis module");
\t\t\tgoto bad;
\t\t}
\t\tsm = *istream++;
\t\tif(sm == 0)
\t\t\tbreak;
\t\tif(m->origmp == H) {
\t\t\tkwerrstr("data without mp");
\t\t\tgoto bad;
\t\t}
\t\tn = DLEN(sm);
\t\tif(n == 0)
\t\t\tn = operand(isp);
\t\tv = operand(isp);
\t\tif(n < 0 || v < 0 || v > dsize) {
\t\t\tkwerrstr("bad data item");
\t\t\tgoto bad;
\t\t}
\t\tsi = addr + v;
\t\tswitch(DTYPE(sm)) {
\t\tdefault:
\t\t\tkwerrstr("bad data item");
\t\t\tgoto bad;
\t\tcase DEFS:
\t\t\tif(v > dsize - (int)sizeof(String*) || n > parseend - istream) {
\t\t\t\tkwerrstr("bad data item");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\ts = c2string((char*)istream, n);
\t\t\tistream += n;
\t\t\t*(String**)si = s;
\t\t\tbreak;
\t\tcase DEFB:
\t\t\tif(n > dsize - v || n > parseend - istream) {
\t\t\t\tkwerrstr("bad data item");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tfor(i = 0; i < n; i++)
\t\t\t\t*si++ = *istream++;
\t\t\tbreak;
\t\tcase DEFW:
\t\t\tif(n > (dsize - v)/(int)sizeof(WORD) || (ulong)n > (ulong)(parseend - istream)/4) {
\t\t\t\tkwerrstr("bad data item");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tfor(i = 0; i < n; i++) {
\t\t\t\t*(WORD*)si = disw(isp);
\t\t\t\tsi += sizeof(WORD);
\t\t\t}
\t\t\tbreak;
\t\tcase DEFL:
\t\t\tif(n > (dsize - v)/(int)sizeof(LONG) || (ulong)n > (ulong)(parseend - istream)/8) {
\t\t\t\tkwerrstr("bad data item");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tfor(i = 0; i < n; i++) {
\t\t\t\thi = disw(isp);
\t\t\t\tlo = disw(isp);
\t\t\t\t*(LONG*)si = (LONG)hi << 32 | (LONG)(ulong)lo;
\t\t\t\tsi += sizeof(LONG);
\t\t\t}
\t\t\tbreak;
\t\tcase DEFF:
\t\t\tif(n > (dsize - v)/(int)sizeof(REAL) || (ulong)n > (ulong)(parseend - istream)/8) {
\t\t\t\tkwerrstr("bad data item");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tfor(i = 0; i < n; i++) {
\t\t\t\tul[0] = disw(isp);
\t\t\t\tul[1] = disw(isp);
\t\t\t\t*(REAL*)si = canontod(ul);
\t\t\t\tsi += sizeof(REAL);
\t\t\t}
\t\t\tbreak;
\t\tcase DEFA:			/* Array */
\t\t\tif(v > dsize - (int)sizeof(Array*)) {
\t\t\t\tkwerrstr("bad data item");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tv = disw(isp);
\t\t\tif(v < 0 || v >= m->ntype) {
\t\t\t\tkwerrstr("bad array type");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tpt = m->type[v];
\t\t\tv = disw(isp);
\t\t\tif(pt == nil || pt->size < 0 || v < 0 ||
\t\t\t   (vlong)pt->size*(vlong)v > 8*1024*1024) {
\t\t\t\tkwerrstr("bad array length");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\th = nheap(sizeof(Array)+(pt->size*v));
\t\t\th->t = &Tarray;
\t\t\th->t->ref++;
\t\t\tary = H2D(Array*, h);
\t\t\tary->t = pt;
\t\t\tary->len = v;
\t\t\tary->root = H;
\t\t\tary->data = (uchar*)ary+sizeof(Array);
\t\t\tmemset((void*)ary->data, 0, pt->size*v);
\t\t\tinitarray(pt, ary);
\t\t\tA(si) = ary;
\t\t\tbreak;
\t\tcase DIND:			/* Set index */
\t\t\tif(v > dsize - (int)sizeof(Array*)) {
\t\t\t\tkwerrstr("bad data item");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tary = A(si);
\t\t\tif(ary == H || D2H(ary)->t != &Tarray) {
\t\t\t\tkwerrstr("ind not array");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tv = disw(isp);
\t\t\tif(v > ary->len || v < 0 || dasp >= DADEPTH) {
\t\t\t\tkwerrstr("array init range");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\tdastack[dasp++] = addr;
\t\t\taddr = ary->data+v*ary->t->size;
\t\t\tbreak;
\t\tcase DAPOP:
\t\t\tif(dasp == 0) {
\t\t\t\tkwerrstr("pop range");
\t\t\t\tgoto bad;
\t\t\t}
\t\t\taddr = dastack[--dasp];
\t\t\tbreak;
\t\t}
\t}
'''
        text = text[:start] + new_loop + text[end:]
        dst.write_text(text)
        return dst
    if src == PURG / "libinterp/dec.c":
        dst = OUT / "dec.c"
        text = src.read_text()
        old_include = '#include "interp.h"\n'
        new_include = '#include "interp.h"\n#include "raise.h"\n'
        if old_include not in text:
            raise SystemExit("dec.c include not found")
        text = text.replace(old_include, new_include, 1)
        old = "#define DIND(reg, xxx) (uchar*)((*(ulong*)(R.reg+R.PC->xxx.i.f))+R.PC->xxx.i.s)"
        new = ("static uchar*\ndind(uchar *base, WORD ptr, WORD off)\n"
               "{\n\tif(ptr == (WORD)-1)\n\t\terror(exNilref);\n"
               "\treturn (uchar*)((ulong)ptr + off);\n}\n"
               "#define DIND(reg, xxx) dind(R.reg, (WORD)(*(ulong*)(R.reg+R.PC->xxx.i.f)), R.PC->xxx.i.s)")
        if old not in text:
            raise SystemExit("dec.c DIND macro not found")
        text = text.replace(old, new, 1)
        dst.write_text(text)
        return dst
    if src == PURG / "libinterp/xec.c":
        dst = OUT / "xec.c"
        text = src.read_text()
        # wasm has no SIGFPE handler: guard the integer divide traps and
        # raise the same exception the native emu host raises.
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
            "\tl = L(s);\n\tR.s = &l->tail;":
                "\tl = L(s);\n\tif(l == H) error(exNilref);\n\tR.s = &l->tail;",
        }
        for old, new in replacements.items():
            if old not in text:
                raise SystemExit(f"xec.c patch target not found: {old!r}")
            text = text.replace(old, new)
        dst.write_text(text)
        return dst
    if src == PURG / "emu/port/dis.c":
        dst = OUT / "dis.c"
        text = src.read_text()
        text = setfunc(text, "acquire",
                       "\n\t/* wasm host: one interpreter thread, so there is\n"
                       "\t * nobody to wait for and nobody to hand the VM to. */\n")
        text = setfunc(text, "release",
                       "\n\t/* see acquire: the VM stays on this thread. */\n")
        text = setfunc(text, "iyield",
                       "\n\t/* no other VM thread to yield to. */\n")
        dst.write_text(text)
        return dst
    return src


def gen_modules() -> Path:
    """Write OUT/modules.c from wasm/modules/*.dis."""
    mods = sorted(MODDIR.glob("*.dis"))
    out = OUT / "modules.c"
    with out.open("w") as f:
        f.write("/* generated by build_wasm.py */\n#include <u.h>\n")
        f.write("typedef struct Embedded Embedded;\n")
        f.write("struct Embedded { char *name; uchar *data; int len; };\n")
        for i, m in enumerate(mods):
            data = m.read_bytes()
            f.write(f"static uchar mod{i}[] = {{")
            for j, b in enumerate(data):
                if j % 16 == 0:
                    f.write("\n")
                f.write(f"{b},")
            f.write("\n};\n")
        f.write("Embedded embedded[] = {\n")
        for i, m in enumerate(mods):
            f.write(f'\t{{ "{m.name}", mod{i}, sizeof mod{i} }},\n')
        f.write("};\n")
        f.write("int nembedded = sizeof embedded / sizeof embedded[0];\n")
    return out


def sources() -> list[Path]:
    files = []
    for name in LIBINTERP:
        files.append(PURG / "libinterp" / f"{name}.c")
    for name in EMUPORT:
        files.append(PURG / "emu/port" / f"{name}.c")
    for name in LIB9:
        files.append(PURG / "lib9" / f"{name}.c")
    for name in FDLIBM:
        files.append(PURG / "libmath/fdlibm" / f"{name}.c")
    for name in LIBMATH:
        files.append(PURG / "libmath" / f"{name}.c")
    for name in HOST:
        files.append(ROOT / "wasm/emu" / f"{name}.c")
    if PROFILE == "net":
        for name in P9:
            files.append(ROOT / "wasm/9p" / f"{name}.c")
        for name in P9LIB:
            files.append(ROOT / "wasm/9p/libixp" / f"{name}.c")
    files.append(ROOT / "wasm/emu/tag.S")
    files.append(gen_modules())
    missing = [f for f in files if not f.exists()]
    if missing:
        raise SystemExit("missing sources: " + ", ".join(map(str, missing)))
    return files


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    gen_sysmod()
    objs = []
    failed = []
    for src in sources():
        if src.parent == PURG / "libinterp":
            tag = "il"
        elif src.parent == PURG / "emu/port":
            tag = "em"
        elif src.parent == PURG / "lib9":
            tag = "l9"
        elif src.parent == PURG / "libmath/fdlibm":
            tag = "fd"
        else:
            tag = "ws"
        obj = OUT / (tag + "_" + src.stem + ".o")
        extra = []
        if PROFILE == "net" and src.parent in (ROOT / "wasm/9p",
                                               ROOT / "wasm/9p/libixp"):
            extra = ["-I", str(ROOT / "wasm/9p"),
                     "-I", str(ROOT / "wasm/9p/libixp"),
                     "-I", str(ROOT / "wasm/9p/compat")]
            if src.name == "p9.c":
                extra.append("-DP9_WASM")
        src = local_source(src)
        r = subprocess.run([CC, *cflags(), *extra, "-c", str(src), "-o", str(obj)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            failed.append((src, r.stderr))
        else:
            objs.append(obj)
    if failed:
        for src, err in failed:
            print(f"### {src}", file=sys.stderr)
            print("\n".join(err.splitlines()[:12]), file=sys.stderr)
        raise SystemExit(f"{len(failed)} source(s) failed")

    wasm = OUT / "disvm.wasm"
    r = subprocess.run([
        LD, "--no-entry", "--allow-undefined",
        "--allow-multiple-definition", "--gc-sections", "--strip-all",
        "--export-memory",
        "--export=disvm_start", "--export=disvm_nmodules",
        "--export=disvm_modname", "--export=disvm_exitmsg",
        *(["--export=p9_net_init", "--export=p9_net_conn",
           "--export=p9_net_scratch", "--export=p9_net_feed",
           "--export=p9_net_step", "--export=p9_net_out",
           "--export=p9_net_close", "--export=p9_net_clickpending"]
          if PROFILE == "net" else []),
        "--initial-memory=33554432", "--max-memory=268435456",
        *map(str, objs), "-o", str(wasm),
    ], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr, file=sys.stderr)
        raise SystemExit("link failed")

    audit_imports(wasm)
    print(f"disvm [{PROFILE}]: {wasm} ({wasm.stat().st_size} bytes)")


def audit_imports(wasm: Path) -> None:
    """Fail if the link accidentally imports anything outside IMPORTS."""
    tool = shutil.which("wasm-objdump")
    if tool is None:
        raise SystemExit("wasm-objdump (wabt) is required for the import audit")
    out = subprocess.run([tool, "-x", str(wasm)], capture_output=True, text=True).stdout
    found = set()
    for line in out.splitlines():
        if "<- env." in line:
            found.add(line.rsplit("env.", 1)[1].strip())
    extra = found - IMPORTS
    if extra:
        raise SystemExit("unexpected wasm imports: " + ", ".join(sorted(extra)))
    print("imports: " + ", ".join(sorted(found)))


if __name__ == "__main__":
    main()
