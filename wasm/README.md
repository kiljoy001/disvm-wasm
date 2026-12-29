# The Dis runner on wasm32: boot firmware and #D

This is the C Dis runner in the browser, with the JavaScript reduced to boot
firmware.  The VM, the namespace, the layout, the widgets, the hit-testing and
the `/ui` binds are all on the kernel side, in `#D`.  There is no JavaScript
application layer, no DOM tree, no XPath, no 9P server in JavaScript, no
Blazor, no Fog, no .NET, no wasm-bindgen, no Emscripten glue, no npm, no
bundler and no minification.

## Firmware doctrine

JavaScript cannot reach zero in a browser: `WebAssembly.instantiate` and the
canvas are JS-gated.  So the JS is treated as boot firmware, on the same terms
as a mask ROM:

* **Fixed at runtime release.**  There is one file, `demo/firmware.js`, and it
  is the same code for every applet.  Application authors do not write it and
  do not edit it.  The applet is a Dis module; the page does not know what the
  applet means.
* **No decisions.**  It creates a canvas, copies RGBA pixels from the wasm
  framebuffer to it, and forwards raw pointer/key events into a shared ring.
  It has no widget names, no paths, no event semantics and no layout.
* **The audit boundary is the import list.**  The wasm may import exactly six
  functions.  The build fails if the link grows a seventh.

Final firmware size: **112 lines, 3,474 bytes** (target: at most ~150 lines,
printable on one pair of screens).  `demo/test_demo.js` is a test driver and
`demo/serve.py` is a local header server; neither is loaded by the page.

### Imports (the whole foreign surface)

| import | signature | why |
|---|---|---|
| `host_flush` | `void (void *fb, int w, int h, int stride)` | copy the C framebuffer to the canvas |
| `host_console` | `void (void *p, long n)` | applet/C diagnostics to the page log |
| `host_event_read` | `int (void *ev4)` | block until one raw event; writes `{type,a,b,c}` |
| `host_millisec` | `long (void)` | emu's millisecond clock |
| `host_sleep` | `void (int ms)` | emu's sleep hook (firmware may no-op it) |
| `host_yield` | `void (void)` | emu's yield hook |

Raw event encoding: type 0 is mouse `{0, x, y, buttons}`; type 1 is key
`{1, rune, down, 0}`.  The C side decides what a click means.

### Exports (the whole inward surface)

`memory`, `disvm_start(module_index, contained)`, `disvm_nmodules()`,
`disvm_modname(i)`, `disvm_exitmsg()`.  No input exports: input goes through
the ring, because the VM is allowed to block.

## What is portable

wasm32 is ILP32, so the Dis word size and pointer size agree with the
committed canonic 32-bit builtin table `emu/gen/sysmod.h`.  The
`CANONICAL`/`Ref32` conversion from the ARM64 tree is not used: there is no
thunk table and no generated `runt.h`.

The build also does not link the whole VM.  `build_wasm.py` has four profiles:

* `demo` (default): only `wasm/modules/domcount_ui.dis` is embedded.
  `$Sys` contains only `open`, `read`, `write`, `sprint` and `print`.
* `test`: embeds `wasm/testmods/hello.dis` and `contain.dis`, and adds
  `bind` so the containment test can attempt a bind.  This is a separate
  artifact, not the demo.
* `conformance`: embeds `wasm/conformance/mods/*.dis`, a wider `$Sys` table
  and the full `$Math`/fdlibm implementation for the cross-VM conformance
  corpus in [`conformance/README.md`](conformance/README.md).
* `fuzz`: exports the loader-only `disvm_fuzz_*` API for the mutation fuzzer
  in `wasm/fuzz_loader.js`.

`--gc-sections` drops everything the selected modules cannot reach.  The
import audit is the guard against silently linking a missing C function: if a
source file is dropped and a call becomes an import outside the six above, the
build fails.

## #D: the canvas device

`#D` owns the framebuffer (`draw.c`) and the device tree (`devbridge.c`).  The
outer namespace sees:

```
/draw/screen        RGBA pixels, read-only
/draw/kbd           queued key runes, read-only
/draw/count/text    the count widget's text, read/write
/draw/inc/event     blocking clicks on the drawn button, read-only
/ui                 empty mount points for the applet
/dev/cons           applet console
/boot/<module>.dis  embedded modules
```

The layout is a 320x180 framebuffer, a 5x7 font, a count area and one
rectangular button.  `draw.c` renders the widgets and flushes with
`host_flush`.  `devbridge.c` routes a raw mouse event to hit-testing: a press
inside the button arms it, a release inside completes a click and wakes a
blocked read of `/draw/inc/event`.  The applet never sees a coordinate.

The bind manifest is the only place the two names meet:

```c
{ "/draw/count", "/ui/count" }
{ "/draw/inc",   "/ui/inc"   }
```

## Containment

The applet runs in a second `Pgrp` with a fresh `#D` attach.  The outer layer
opens `/draw/count` and `/draw/inc` while it owns the outer namespace, then
mounts those channels onto the applet's empty `/ui/count` and `/ui/inc`.  The
applet's root has no `/draw` entry at all: `childof(Qroot, "draw")` is a
different answer for the applet's pgrp.  The mount is the capability.

The test applet proves the boundary:

```
contain: raw /draw refused: file does not exist
contain: raw #D/draw refused: file does not exist
contain: old XPath refused: file does not exist
contain: traversal refused: file does not exist
contain: raw bind refused: file does not exist
contain: bound /ui/count/text ok
```

There are no XPaths in the demo applet, the served tree or the firmware.  The
containment test deliberately names one old path to prove it is refused.  The
stock original (`domcount32.dis`, `domcount.b`) remains untouched in the
Online_Resume tree; it is neither copied nor linked here.

## Build and run

```
python3 wasm/build_modules.py                 # 386 Limbo -> modules/, testmods/
python3 wasm/build_wasm.py                    # demo wasm
WASM_PROFILE=test python3 wasm/build_wasm.py  # hello + containment wasm
WASM=build/wasm-test/disvm.wasm node wasm/run_node.js hello.dis 0
WASM=build/wasm-test/disvm.wasm node wasm/run_node.js contain.dis 1
python3 wasm/run_conformance.py               # C VM conformance corpus
python3 wasm/run_tests.py                     # all test layers below
node wasm/fuzz_loader.js --iterations 10000   # loader fuzzing only
node wasm/fuzz_exec.js --iterations 200 --budget 100000  # execution fuzzing
python3 wasm/run_native.py                    # native ASan/UBSan + libFuzzer
python3 wasm/run_differential.py              # C wasm vs C# disvm-sharp
python3 wasm/run_network.py                   # 9P codec + net host/client
python3 wasm/run_amd64.py                     # native amd64 canonical conformance
python3 wasm/run_arm64.py                     # ARM64 canonical QEMU test
node wasm/demo/test_demo.js                   # real headless Chromium clicks
```

The browser page is a canvas and a log; `demo/serve.py` exists only to provide
the COOP/COEP headers that `SharedArrayBuffer` needs.  The firmware uses
`Atomics.wait` in the worker, so the VM can park on an event read while the
page stays live.

## The net profile: mount the device

The same runner has a network profile.  `WASM_PROFILE=net python3
wasm/build_wasm.py` links the 9P export tree and the socket transport;
`node wasm/net/host.js` serves the canvas over WebSocket and the namespace
over TCP, so a Plan 9 machine can `srv -c tcp!host!5641 app /n/app` and read
`/n/app/count/text` or write `/n/app/inc/event` to click the drawn button.
The six-import audit is unchanged.  See [`net/README.md`](net/README.md).

## Toolchain invocation

The compiler is `clang-23` (the default `/usr/local/bin/clang` is a build
without the wasm target), the linker is `wasm-ld`, and the import audit uses
`wasm-objdump` from wabt.  The 32-bit Limbo used by `build_modules.py` is
purgatorio's `Linux/386/bin/limbo`.

Every compile flag is there for a reason:

| flag | why |
|---|---|
| `--target=wasm32` | the ILP32 Dis ABI |
| `-ffreestanding -fno-builtin` | no host libc, no compiler-invented calls |
| `-fno-stack-protector` | no host `__stack_chk_fail` |
| `-fno-vectorize -fno-slp-vectorize` | no SIMD dependency |
| `-fsigned-char` | Plan 9 `char` semantics |
| `-ffunction-sections -fdata-sections` | let `--gc-sections` drop unreachable code |
| `-Oz` | size, not JS minification |
| `-DEMU -DROOT="/dis" -DUSE_FPdbleword` | the Inferno emu build |
| `-fwasm-exceptions -mllvm -wasm-enable-sjlj` | real `setjmp`/`longjmp` through the wasm SjLj ABI |

The link is `--no-entry --allow-undefined --allow-multiple-definition
--gc-sections --strip-all --export-memory` plus the four explicit exports.
`--allow-undefined` is only safe because the build then reads the wasm import
section and fails if the set is not the six functions above.

## Budgets and final numbers

| item | final |
|---|---|
| firmware.js | 112 lines / 3,474 bytes |
| demo wasm | 142,446 bytes |
| test wasm | 144,062 bytes |
| conformance wasm | 213,738 bytes |
| fuzz wasm | 163,902 bytes |
| #D (`devbridge.c`) | 563 lines |
| draw (`draw.c` + `draw.h`) | 193 + 27 lines |
| entry/binds (`wasmhost.c`) | 358 lines |
| device table (`devtab.c`) | 24 lines |
| freestanding libc (`libc.c`) | 708 lines |
| emu host stubs (`stubs.c`) | 354 lines |
| SjLj runtime (`rt.c` + `tag.S`) | 66 + 7 lines |
| demo applet (`domcount_ui.dis`) | 646 bytes |
| containment test (`contain.dis`) | 1,222 bytes |
| stock original (`domcount32.dis`) | 539 bytes, in Online_Resume, not linked |

The firmware is under its 150-line budget.  The C numbers are reported in
full rather than hidden: the libc and emu stubs are the bulk, not the UI.

## Linked-source audit

Every file passed to the linker, with its reason.  `--gc-sections` then drops
unreachable functions.

### libinterp (13)

| file | why |
|---|---|
| `alt.c` | alt opcode / channel wait lists used by the interpreter dispatch |
| `conv.c` | conversions and `Dconv` for `fmtinstall('D')` |
| `dec.c` | the D00-style `optab` handlers for opcodes outside the fast switch |
| `gc.c` | garbage collector |
| `heap.c` | heap and type allocation |
| `link.c` | module linking and builtin lookup |
| `load.c` | module load/start path |
| `raise.c` | the VM's exception message constants |
| `readmod.c` | Dis module reader |
| `runt.c` | `$Sys` runtime, `xprint`/`Sys_sprint` |
| `stack.c` | frames and stacks |
| `string.c` | String and array conversions |
| `xec.c` | bytecode interpreter |

### emu/port (16)

| file | why |
|---|---|
| `alloc.c` | pool allocator |
| `chan.c` | channels and namespace path resolution |
| `dev.c` | device dispatch, walk, dirread, stat helpers |
| `dis.c` | VM scheduler and program lifecycle (single-thread handoff removed) |
| `env.c` | `Osenv` |
| `error.c` | `error`/`nexterror` |
| `errstr.c` | kernel error strings |
| `exception.c` | Limbo exception unwinding |
| `exptab.c` | exception tables |
| `inferno.c` | `$Sys` builtin wrappers |
| `lock.c` | locks and qlocks |
| `print.c` | `_fmtlock`/`_efgfmt` hooks for lib9 fmt |
| `proc.c` | `Proc`, `newproc`, `Sleep`/`Wakeup` |
| `pgrp.c` | `Pgrp`, mount heads and bind tables |
| `qio.c` | block queues used by `chan`/`dev` |
| `sysfile.c` | open/read/write/bind/mount syscalls |

### lib9 (25)

| file | why |
|---|---|
| `cleanname.c` | path cleaning in `namec` |
| `convD2M.c` | `Dir` to stat bytes; module `fstat` and `#D` stat |
| `convM2D.c` | stat bytes to `Dir`; device wstat path |
| `dofmt.c` | format engine |
| `errfmt.c` | `%r` error string |
| `fltfmt.c` | `%f` format handler |
| `fmt.c` | `fmtinstall` and dispatch |
| `fmtfd.c` | fd flush used by `fprint` |
| `fmtprint.c` | `fmtprint`/`fmtvprint` |
| `fmtquote.c` | `%q` quoting (`quotefmtinstall`) |
| `fmtrune.c` | `%C` rune output |
| `fmtstr.c` | string-buffer flush |
| `fmtvprint.c` | `fmtvprint` |
| `fprint.c` | C diagnostics |
| `print.c` | C `print` |
| `rune.c` | `runetochar`/UTF-8 |
| `runetype.c` | Unicode rune tables for quoting/`%C` |
| `snprint.c` | `snprint` |
| `sprint.c` | `sprint` |
| `utflen.c` | UTF length used by `errfmt` |
| `utfnlen.c` | UTF length used by the quote formatter |
| `utfrune.c` | rune search used by the quote/type paths |
| `vfprint.c` | `fprint` worker |
| `vseprint.c` | format-to-buffer |
| `vsnprint.c` | format-to-buffer |

### libmath (3, or all of libmath/fdlibm in conformance)

| file | why |
|---|---|
| `dtoa.c` | floating-point digit generation for `%g`/`%f`/`%e` |
| `g_fmt.c` | general double formatting |
| `gfltconv.c` | lib9 `%g`/`%G`/`%e`/`%f` formatter handler |
| `fdlibm/*.c` + `math.c` + `blas`/`fdim`/`gemm`/`pow10` | conformance profile only: full `$Math` and math builtins |

`build_wasm.py` compiles local patched copies of `dis.c`, `xec.c`, `dec.c`,
`load.c`, `runt.c` and `dtoa.c` into the output directory; the patches remove
wasm's single-thread handoff, guard integer-divide and nil-dereference traps,
bound the module reader against malformed images, and resolve the `strtod`
signature conflict with the freestanding libc.

### host (7 + tag)

| file | why |
|---|---|
| `draw.c` | framebuffer, 5x7 font, count widget, button, hit-test rectangle |
| `devbridge.c` | `#D` tree, file I/O, event routing, blocking click read |
| `devtab.c` | the one device table entry |
| `wasmhost.c` | entry, outer/applet namespaces, `/ui` binds, exports |
| `stubs.c` | emu host API for one cooperative thread; no POSIX |
| `libc.c` | freestanding memory/string/clock/`sbrk`/setjmp support |
| `rt.c` | WebAssembly SjLj runtime (`__wasm_setjmp` et al.) |
| `tag.S` | the `__c_longjmp` exception tag |
| `modules/*.dis` | the applet(s) for the selected profile |

The stock original remains in the Online_Resume tree and is not passed to this
linker.  The only applets embedded here are `modules/domcount_ui.dis` (demo),
`testmods/{hello,contain}.dis` (the separate test profile) and the
`conformance/mods/*.dis` corpus (the conformance profile).

## Verification

Headless test build:

```
hello from Dis on Harvey
contain: raw /draw refused: file does not exist
contain: raw #D/draw refused: file does not exist
contain: old XPath refused: file does not exist
contain: traversal refused: file does not exist
contain: raw bind refused: file does not exist
contain: bound /ui/count/text ok
```

The conformance corpus (`python3 wasm/run_conformance.py`) runs the shared
C#/Limbo fixtures plus malformed-image seeds.  `python3 wasm/run_tests.py`
runs that corpus, the test-profile smoke tests, loader and execution fuzzing,
the native i386 ASan+UBSan corpus and libFuzzer coverage-guided loader fuzzer,
differential C-wasm-vs-C# tests (including generated Limbo arithmetic cases),
the 9P codec and net-profile host/client integration, and the 64-bit ARM64
canonical host under QEMU when the optional Harvey/QEMU tools exist.  See
[`conformance/README.md`](conformance/README.md) and the scripts under
`wasm/native/` and `wasm/differential/`.

The native sanitizer build reuses the same freestanding wasm host sources and
local purgatorio hardening patches via `wasm/build_native.py`:
`wasm/emu/libc.c` gets a lazy `mmap` arena for its pool `sbrk()` and a larger
glibc-compatible `jmp_buf`, and `wasm/native/host.c` implements the six host
imports.  `wasm/native/main.c` runs conformance modules; `wasm/native/fuzz_loader.c`
is the libFuzzer entry point for the same `disvm_fuzz_parse` surface.

Headless Chromium, real CDP mouse events on the drawn button:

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

The screenshot taken by `SHOT=... test_demo.js` shows the count drawn as `2`,
the `+` button, and the applet's `count 0/1/2` log lines.

Build-time import audit:

```
imports: host_console, host_event_read, host_flush, host_millisec, host_sleep, host_yield
```

## Known gaps

* One VM thread.  `kproc` panics rather than pretending.  A Dis program that
  blocks with the VM lock released (a pipe whose writer is another Prog) needs
  a second thread and is outside this demo.
* The WebAssembly SjLj lowering does not preserve a C local modified between
  `setjmp` and `longjmp` unless the local lives in memory.  Purgatorio's
  `namec` relies on that for an error raised inside a device `open`; the demo
  avoids such an error path, but another applet could meet this compiler
  limitation.
* `SharedArrayBuffer` needs cross-origin isolation.  `demo/serve.py` supplies
  the COOP/COEP headers; a bare `file://` page does not.
* Keyboard events are forwarded and queued on `/draw/kbd`, but the counter
  applet does not consume them.  The file exists to keep the device model
  honest, not to add an unused feature to the applet.

## A whole application: `WASM_PROFILE=app`

`app` runs a full program, such as Vaultfall, on the page's own thread. No
worker, shared memory or COOP/COEP headers are needed.

* `apphost.js` is the page's side. The page puts files in with `file()`, names
  the module, arguments and screen with `begin()`, then `run()`s it.
* `emu/app_sched.c` parks a Prog that sleeps or reads input that has not come,
  and `disvm_step` returns to the page with how long to wait. Only
  `/dev/mouse` and `Sys->sleep` wait; there are still no pipes or network.
* `emu/devapp.c` is the file tree: `/dev/draw`, `/dev/mouse`, `/dev/cons`,
  `/dev/null`, `/dev/random`, and files that may be created and written.
* `emu/draw9.c` draws. It takes every draw9 message but polygons (`p`, `P`),
  compressed writes (`Y`) and reads (`r`).
* Modules must be compiled by the 32-bit limbo.
* `array[n] of int` is cleared, as in DisVM and infernode.

```sh
WASM_PROFILE=app python3 wasm/build_wasm.py
node wasm/run_app.mjs root /dis/prog.dis args   # root: the files it sees
python3 wasm/run_draw9.py 200                   # pixels against draw9-sharp
```
