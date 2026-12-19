# C DisVM conformance corpus

This directory drives the wasm32 C Dis runner with a shared corpus from the
C# DisVM (`disvm-sharp`) and pure-Limbo scheduler/channel/GC programs.  It is
the C-side counterpart of `DisVM.Tests`' fixtures and scheduler tests.

## Run

```sh
python3 wasm/run_conformance.py
python3 wasm/run_conformance.py --no-build boundstest32 fmtverbs32
```

The first invocation builds `build/wasm-conformance/disvm.wasm` with
`WASM_PROFILE=conformance` and runs every module in `mods/`.  Each module's
stdout is compared byte-for-byte with `expected/<module>.out`; an optional
`expected/<module>.exit` file checks the VM exit message (default empty).

The conformance profile links the full `$Math`/fdlibm implementation in
addition to the small `$Sys` table, so `mathtest32`, `realtest32`,
`fmtargs32` and `fmtverbs32` exercise real formatting and math rather than
the stubs that keep the demo wasm small.

## Corpus

Copied 32-bit images from `disvm-sharp/DisVM.Tests/fixtures` (same expected
outputs):

| module | source | covers |
|---|---|---|
| `alttest32` | `sys/alttest32.dis` | `alt`, spawn and sleep |
| `boundstest32` | `sys/boundstest32.dis` | bounds, nil, divide-by-zero and negative-size exceptions |
| `exctest32` | `sys/exctest32.dis` | catch/continue raise handling |
| `fmtargs32` | `sys/fmtargs32.dis` | `print`/`sprint`/`fprint` argument layout and floats |
| `fmtverbs32` | `sys/fmtverbs32.dis` | `%d`, `%bd`, `%g`, `%f`, `%e`, `%q`, runes and widths |
| `fprinttest32` | `sys/fprinttest32.dis` | `fildes`/`fprint` on fd 2 |
| `hosttest32` | `sys/hosttest32.dis` | `utfbytes`, `tokenize`, `aprint`, `char2byte`, `byte2char`, `werrstr` |
| `mathtest32` | `sys/mathtest32.dis` | `$Math` loading and math builtins |
| `realtest32` | `sys/realtest32.dis` | real constants (`DEFF`) and `sqrt` |
| `systest32` | `sys/systest32.dis` | `sprint`, UTF-8 bytes, tokenize, pctl |
| `data-count-overflow-2` | `fuzz/` | malformed image fails as a controlled load panic |
| `deff-count-overflow` | `fuzz/` | malformed image fails as a controlled load panic |

`chartest32` is intentionally not in this corpus: it asserts `fildes(1).fd == 1`,
while Inferno's `fildes` (and purgatorio's C implementation) duplicates the
descriptor to the lowest free integer, as documented in `man/2/sys-dup`; the
C# `SysNative.Fildes` wrapper currently returns the original fd number.
`hosttest32` still covers `char2byte`/`byte2char`.

The pure-Limbo tests in `src/` are the shared `emu/hello/test14.b`,
`test15.b` and `test16.b` programs:

| module | source | covers |
|---|---|---|
| `channels.dis` | `src/channels.b` (test14) | buffered/unbuffered channels, spawn, strings |
| `gc.dis` | `src/gc.b` (test15) | GC under churn with live arrays and lists |
| `alt.dis` | `src/alt.b` (test16) | ready, blocked and wildcard alt arms |

Recompile the Limbo sources with `python3 wasm/build_conformance.py` (uses
purgatorio's 386 `limbo`).

## C runner fixes exercised here

Testing the corpus found and fixed several wasm-host bugs:

* `wasm/build_wasm.py` used the host-generated `libinterp/sysmod.h`; on a
  64-bit host its frame sizes and pointer maps do not match wasm32, corrupting
  every `$Sys` builtin except the variadic print path.  The build now uses the
  committed canonic 32-bit `emu/gen/sysmod.h`.
* The wasm profile linked dummy libm/`gfltconv` stubs, so `%g`/`%f`/`%e` and
  `$Math` were stubs.  It now links purgatorio's `gfltconv`/`g_fmt`/`dtoa` (and
  in the conformance profile, full `math.c` + fdlibm), and installs the
  formatters in `wasmhost.c`.
* WebAssembly has no SIGFPE/SIGSEGV handlers like the native emu host, so the
  local wasm-built copies of `xec.c` and `dec.c` now guard integer division
  traps, nil pointer/list dereferences and raise the same `zero divide` /
  `dereference of nil` exceptions.
* Malformed Dis images can no longer write or read out of bounds in the
  loader; the wasm-local `load.c` validates operand/disw bounds, data item
  offsets, counts and array sizes so the fuzz fixtures become controlled
  `loading ...` panics.
