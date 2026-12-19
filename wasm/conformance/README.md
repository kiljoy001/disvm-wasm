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
| `fuzz-data-item` | loader fuzzer regression | bad data offset rejected |
| `fuzz-type-map` | loader fuzzer regression | malformed pointer map rejected |
| `fuzz-misaligned-ptr` | loader fuzzer regression | misaligned pointer write rejected |
| `fuzz-import-count` | loader fuzzer regression | negative import count rejected |
| `fuzz-fmt-overflow` | execution fuzzer regression | huge `%f` output exercises the resized `gfltconv` buffer |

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
| `scheduler.dis` | `src/scheduler.b` | 32 spawned workers, blocked sends, arrays and GC |
| `bigprint.dis` | `src/bigprint.b` | `print`/`sprint` through the >1KiB `bigxprint` path |
| `stack.dis` | `src/stack.b` | 2000-deep recursion and stack extension |
| `mathcheck.dis` | `src/mathcheck.b` | `$Math` trig, exp/log, power, rounding, vectors |
| `bootio.dis` | `src/bootio.b` | `#D` `/boot` open, `fstat`, `read`, `dirread` |
| `infinite.dis` | `src/infinite.b` | instruction-budget limit (`.budget` 10000) |

Recompile the Limbo sources with `python3 wasm/build_conformance.py` (uses
purgatorio's 386 `limbo`).

## Fuzzing

```sh
node wasm/fuzz_loader.js --iterations 10000 --seed 12345
node wasm/fuzz_exec.js --iterations 200 --seed 12345 --budget 100000
python3 wasm/run_native.py --fuzz-runs 2000
python3 wasm/run_tests.py --fuzz-iterations 5000
```

`fuzz_loader.js` builds the fuzz profile (`build/wasm-fuzz/disvm.wasm`) and
calls the exported `disvm_fuzz_parse` on structure-aware mutations of every
valid conformance seed plus random inputs.  `fuzz_exec.js` mutates numeric
data payloads of valid modules and executes every accepted image under an
instruction budget (`infinite.dis`'s `.budget` file is 10000) and a per-input
timeout, saving reproducers under `build/wasm-fuzz/`; `run_module.js` supports
the `.budget` file in `run_conformance.py`.  `fuzz_loader.js` validates the
unmodified seeds first and tracks accepted/rejected counts.  The native
sanitizer build (`wasm/run_native.py`, built by `wasm/build_native.py`) runs
all 26 modules under i386 ASan+UBSan and fuzzes the same loader surface with
clang's libFuzzer + SanitizerCoverage; the native loader fuzzer needs the same
repeated-parse reuse as the wasm fuzzer.

## Native sanitizer, differential, ARM64 and network layers

```sh
python3 wasm/run_native.py                     # ASan/UBSan corpus + libFuzzer
python3 wasm/run_differential.py               # C wasm vs C# disvm-sharp
python3 wasm/run_network.py                    # 9P codec + net host/client
python3 wasm/run_amd64.py                      # canonical amd64 native core run
python3 wasm/run_arm64.py                      # canonical ARM64 QEMU execution
```

`run_differential.py` compares the 26 corpus images (stdout/exit, malformed
images by accept/reject classification) and a deterministic generator of
random Limbo arithmetic/formatting modules against the C# DisVM in
`../disvm-sharp`.  Known C# host/feature gaps (and two actual C# bugs found by
the comparison) are listed in `KNOWN` and reported explicitly; `--strict`
makes them failures:

* `alt.dis`: C# `LEA` of an immediate keeps a pointer to shared scratch, so
  an alt send arm transmits 0 instead of 9.
* `fuzz-misaligned-ptr.dis`: the C# loader accepts a misaligned pointer data
  item that the C loader rejects.
* `bootio.dis`: C#'s `SysNative` sandbox has no `#D` `/boot`.
* `mathcheck.dis`: C#'s `MathNative` lacks `Modf`.

`run_network.py` compiles `wasm/9p/test_p9.c` (wire codec, cross-connection
tag mux, queued click, flush) natively with ASan+UBSan, then starts the net
profile (`WASM_PROFILE=net`, `build/wasm-net/disvm.wasm`) behind
`wasm/net/host.js` on ephemeral HTTP/9P ports and drives it with
`wasm/net/test_client.js` (version/attach/walk/open/read/write, parked read,
write-to-click, `/screen` bytes).

`run_amd64.py` builds a native x86-64 runner with the same
`emu/canonical-refs.patch` source stage plus `wasm/emu` host layer and
`gen_thunks.py`, fixing 64-bit `canontod`, `dtoa` word types and the
single-thread scheduler path for the host.  It verifies the core conformance
group that passes on the canonical amd64 host: `alt`, `bigprint`, `channels`,
`exctest32`, `fmtverbs32`, `fuzz-fmt-overflow`, `gc`, `scheduler` and `stack`.
The full corpus is not yet green there ($Math and a few 64-bit-host
varargs/loader paths remain canonical-runner gaps); see `wasm/run_amd64.py`.

`run_arm64.py` copies purgatorio's include/libinterp/emu/port, applies
`emu/canonical-refs.patch`, builds with `ARM64_EMU_CANONICAL=1`, embeds the
runner and selected `.dis` module in a Harvey/ARM64 init via
`util/arm64/mkrun.py`, and checks its serial transcript under
`qemu-system-aarch64`.  The generated Harvey userland header and kernel build
cache live under `build/arm64-qemu`, so later runs only rebuild `boot.c` and
the init image.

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
  loader; the wasm-local `load.c` validates operand/disw bounds, type-map
  sizes and trailing bits, heap ids, link/import/handler counts, pointer-write
  alignment, scalar writes over pointer slots, data item offsets and array
  sizes so malformed images become controlled `loading ...` panics.
  `fuzz_loader.js` keeps mutating valid seeds to keep this boundary honest.
* Execution and sanitizer testing found more width/undefined-behaviour bugs:
  `gfltconv.c`'s 64-byte `out[]` overflowed on long `%f` output (512 bytes
  now), `schedmod` passed a bare 16-byte `Frame` to `newstack`, which copies
  `entryt->size` bytes (now allocates and zeroes a full entry frame), and
  signed-left-shift UB in `load.c`, `dtoa.c`'s `Storeinc`, `dofmt.c` integer
  negation and libixp `convert.c` unpacking was made unsigned.
