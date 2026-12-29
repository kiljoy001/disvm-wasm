# disvm-wasm

Plan 9 hosting Inferno: a Harvey-shaped C DisVM runner with a wasm32 browser
host, Limbo applets instead of JavaScript, and JavaScript reduced to fixed boot
firmware.  The applet never sees the page, the layout or an XPath; the kernel
side owns the drawn UI and binds only semantic files into the applet's
namespace.

This repository was extracted from Harvey branch `disvm-threads` when the
wasm runner became its own project.  The per-path history is preserved.  The
detailed wasm architecture, source-file audit and budgets are in
[`wasm/README.md`](wasm/README.md).

## Layout

```
wasm/          wasm32 host, build scripts, Limbo applets, browser firmware, demo
emu/           the original ARM64/Harvey DisVM host and its test corpus
arm64/         the ARM64 build entry (build_emu.py) and its generators
```

`wasm/` is the primary target and the one verified here.  `emu/` and `arm64/`
are the original C runner, retained because the wasm port grew out of it and
its source history is part of the project.

## Dependencies

The wasm build needs a built copy of
[purgatorio](https://github.com/kiljoy001/purgatorio), an Inferno tree, beside
this one.  The Dis interpreter is compiled from its source, and its own build
makes the headers and the 32-bit Limbo compiler used here.  On Linux, with a C
compiler that can build 32-bit programs (`gcc-multilib` on Debian and Ubuntu):

```sh
git clone https://github.com/kiljoy001/purgatorio ../purgatorio
cd ../purgatorio
sed -i "s#^ROOT=.*#ROOT=$PWD#; s#^CONF=emu\$#CONF=emu-g#" mkconfig makemk.sh
sh makemk.sh
export PATH=$PWD/Linux/386/bin:$PATH
mk mkdirs
mk install
```

`CONF=emu-g` leaves out the X11 display, which is not needed here.  The tree is
`../purgatorio`, as resolved by `wasm/build_wasm.py` and `wasm/build_modules.py`; override with
`PURGATORIO=/path/to/purgatorio`.  There is no submodule and no vendored copy.
The 32-bit Limbo used for applets is `$PURGATORIO/Linux/386/bin/limbo`.

The wasm build needs no Harvey source, headers or libc.  It is
`clang-23 --target=wasm32` plus `wasm-ld`, with the six firmware imports audited
at link time.

The optional ARM64 host keeps its original Harvey dependency, not copied here:

```
HARVEY=/path/to/harvey
  $HARVEY/aarch64/include
  $HARVEY/sys/include
  $HARVEY/build/arm64-libc/libc.a
```

`arm64/build_emu.py` resolves `HARVEY` from the environment, defaulting to
`../harvey`.  The wasm build does not use any of it.

## Build

```sh
python3 wasm/build_modules.py                  # 32-bit Limbo -> wasm/modules, wasm/testmods
python3 wasm/build_wasm.py                     # demo wasm: only domcount_ui.dis
WASM_PROFILE=test python3 wasm/build_wasm.py   # test wasm: hello + containment
python3 wasm/run_conformance.py                # C VM conformance corpus on wasm32
python3 wasm/run_tests.py                      # all layers below
node wasm/fuzz_loader.js --iterations 10000    # loader fuzzing only
node wasm/fuzz_exec.js --iterations 200 --budget 100000  # execution fuzzing
python3 wasm/run_native.py                     # i386 ASan+UBSan + libFuzzer
python3 wasm/run_differential.py               # C wasm vs C# disvm-sharp
python3 wasm/run_network.py                    # 9P codec + net host/client
python3 wasm/run_amd64.py                      # native amd64 canonical conformance
python3 wasm/run_arm64.py                      # ARM64 canonical QEMU test
node wasm/demo/test_demo.js                    # real headless Chromium clicks
```

The exact compiler invocation is listed flag-by-flag in
[`wasm/README.md`](wasm/README.md).  In short:

```sh
clang-23 --target=wasm32 -ffreestanding -fno-builtin -fno-stack-protector \
  -fno-vectorize -fno-slp-vectorize -fsigned-char \
  -ffunction-sections -fdata-sections -Oz \
  -DEMU -DROOT="/dis" -DUSE_FPdbleword \
  -fwasm-exceptions -mllvm -wasm-enable-sjlj \
  -I wasm/emu -I ../purgatorio/libinterp -I ../purgatorio/include \
  -I ../purgatorio/emu/port -I ../purgatorio/lib9
wasm-ld --no-entry --allow-undefined --allow-multiple-definition \
  --gc-sections --strip-all --export-memory \
  --export=disvm_start --export=disvm_nmodules \
  --export=disvm_modname --export=disvm_exitmsg \
  --initial-memory=33554432 --max-memory=268435456 ...
```

The import audit uses `wasm-objdump` from wabt.  A seventh import fails the
build.

The optional ARM64 build:

```sh
HARVEY=/path/to/harvey PURGATORIO=/path/to/purgatorio python3 arm64/build_emu.py
```

`wasm/run_arm64.py` stages a copy of purgatorio with
`emu/canonical-refs.patch`, builds the canonic 32-bit Dis runner for ARM64,
boots a Harvey ARM64 init embedding the runner and a conformance module under
QEMU, and checks the serial output.  `wasm/run_tests.py`
runs it when the Harvey tree, ARM64 libc and `qemu-system-aarch64` are present
and reports `SKIP` otherwise.

## Firmware doctrine and budgets

JavaScript is boot firmware: fixed at runtime release, identical for every
applet, never written by application authors.  It creates a canvas, copies
RGBA pixels from the wasm framebuffer, and forwards raw pointer/key events.
It makes no layout, hit-testing, path or event-semantics decisions.

The whole foreign surface is six imports:

```
host_flush, host_console, host_event_read,
host_millisec, host_sleep, host_yield
```

and five exports: `memory`, `disvm_start`, `disvm_nmodules`, `disvm_modname`,
`disvm_exitmsg`.

Final wasm budgets from the extraction:

| item | final |
|---|---|
| firmware | **112 lines / 3,474 bytes** (budget ~150 lines) |
| demo wasm | **142,446 bytes** |
| test wasm | **144,062 bytes** |
| #D (`wasm/emu/devbridge.c`) | **563 lines** |
| drawn UI (`wasm/emu/draw.c` + `.h`) | **193 + 27 lines** |
| entry/binds (`wasm/emu/wasmhost.c`) | **358 lines** |
| freestanding libc | 708 lines |
| emu host stubs | 354 lines |

The demo build embeds only `domcount_ui.dis` and excludes `bind`; the test
profile adds `hello.dis`, `contain.dis` and `bind` for the containment proof.
The conformance profile adds the full `$Math` implementation and the shared
C#/Limbo fixture corpus; see [`wasm/conformance/README.md`](wasm/conformance/README.md).
Every linked source file is listed with its reason in
[`wasm/README.md`](wasm/README.md).

## Verification

```
initial count: 0
after click:   1
after click:   2
status:        count 2
applet names /dom: false
firmware names /dom: false
applet names html/body: false
firmware names html/body: false
```

Containment:

```
contain: raw /draw refused: file does not exist
contain: raw #D/draw refused: file does not exist
contain: old XPath refused: file does not exist
contain: traversal refused: file does not exist
contain: raw bind refused: file does not exist
contain: bound /ui/count/text ok
```

## Provenance

Extracted from Harvey branch `disvm-threads` at these mission commits:

* wasm project: `1b66bdfa2` (the final wasm mission commit on that branch)
* ARM64 DisVM host and build entry: `8b22e6dbe` (their last change on that
  branch)

Method: `git subtree split` per path set, then a path-prefix rewrite of each
split history to `wasm/`, `emu/` and `arm64/`, merged into `main`.  No history
in the Harvey repository was rewritten.  The branch and worktree remain in
Harvey; this repository is the extraction.  Harvey records it in `AGENTS.md`
at commit `3ae4f74a8`.

The stock original `domcount32.dis`/`domcount.b` remain in the Online_Resume
tree and are not copied or linked here.  The demo applet and the firmware
contain no XPath; the containment test deliberately names one old path to
prove it is refused.

## Credit and licence

The Dis virtual machine, Limbo and the emu kernel this runs on are
[Inferno](https://github.com/inferno-os/inferno-os)'s, first written at Bell
Labs and carried on by Vita Nuova.  This project ports them to WebAssembly and
bare ARM64.

MIT; see [`LICENSE`](LICENSE).  [`NOTICE`](NOTICE) holds Inferno's own
copyright and licence, which goes with copies of this source and of the
`disvm.wasm` it builds.
