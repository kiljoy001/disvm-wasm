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
	str(ROOT / {"test": "wasm/testmods", "net": "wasm/modules"}
	    .get(PROFILE, "wasm/modules"))))
OUT = Path(os.environ.get(
	"WASM_OUT",
	str(ROOT / {"test": "build/wasm-test", "net": "build/wasm-net"}
	    .get(PROFILE, "build/wasm-emu"))))
CC = os.environ.get("WASM_CC") or shutil.which("clang-23") or "clang"
LD = os.environ.get("WASM_LD") or shutil.which("wasm-ld") or "wasm-ld"

LIBINTERP = """
alt conv dec gc heap link load raise readmod runt stack string
xec
""".split()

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

# The $Sys builtins the demo applet actually links.  runt.c is copied
# next to a sysmod.h containing only these, so gc-sections can drop the
# rest of inferno.c and every builtin the applet does not call.
SYSBUILTINS = {"open", "read", "write", "sprint", "print"}
if PROFILE == "test":
	SYSBUILTINS.add("bind")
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
        # Real C error jumps: LLVM lowers setjmp/longjmp to the
        # WebAssembly exception-handling instructions and calls the
        # runtime in rt.c (tag.S defines the __c_longjmp tag).
        "-fwasm-exceptions", "-mllvm", "-wasm-enable-sjlj",
        "-I", str(ROOT / "wasm/emu"),
        "-I", str(PURG / "libinterp"),
        "-I", str(PURG / "include"),
        "-I", str(PURG / "emu/port"),
        "-I", str(PURG / "lib9"),
    ]


def setfunc(text: str, name: str, body: str) -> str:
    """Replace the body of a top-level `void name(void)` function."""
    start = text.index("\n" + name + "(void)\n{") + 1
    brace = text.index("{", start)
    end = text.index("\n}\n", brace) + 1
    return text[:brace] + "{" + body + "}" + text[end+1:]


def gen_sysmod() -> None:
    """OUT/sysmod.h: a $Sys table with only SYSBUILTINS, and runt.c beside it."""
    src = PURG / "libinterp/sysmod.h"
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
    """A local copy of dis.c with the VM handoff removed for wasm."""
    if src == PURG / "libinterp/runt.c":
        return OUT / "runt.c"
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
