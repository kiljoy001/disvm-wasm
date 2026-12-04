# The Dis runner on wasm32

This is the C Dis runner built for the browser: purgatorio's interpreter and
Inferno's own namespace, compiled to wasm32 and hosted by a page whose DOM is a
9P server.  There is no .NET, no Blazor, no Fog, and no second interpreter.
The running code is the same source list as `util/arm64/build_emu.py`.

    util/wasm/build_wasm.py     build build/wasm-emu/disvm.wasm
    util/wasm/run_node.js       headless module runner
    util/wasm/demo/             the page, the worker glue, the scripted check

## What is portable, and what is not

wasm32 is an ILP32 host, so the Dis word size, pointer size and the shipped
32-bit `libinterp/sysmod.h` already agree.  The canonical-reference conversion
that `util/arm64/emu/CANONICAL` describes is therefore not used here: there is
no `Ref32`, no thunk table and no generated `runt.h`.

Unchanged, compiled on wasm32:

* 17 `libinterp/*.c` files (alt conv dec gc geom heap link load loader math
  raise readmod runt stack string validstk xec).
* 27 `emu/port/*.c` files (alloc cache chan dev devmnt devsrv devpipe devdup
  dial discall dis env error errstr exception exptab exportfs inferno latin1
  lock print proc pgrp qio random sysfile uqid).
* purgatorio's portable `lib9` formatter and 9P marshalling (dofmt, fmt,
  convD2M/M2D/M2S/S2M, ...), plus 14 fdlibm files for the math builtins.

Not portable as-is, and replaced by `util/wasm/emu`:

| ARM64 host | wasm host |
|---|---|
| `asm-arm64.S` (`tramp`, `FPsave`/`FPrestore`, `getcallerpc`, `FPinit`) | no FPU/PC registers: FP save is a no-op, `getcallerpc` is 0; `setjmp`/`longjmp` come from the wasm SjLj runtime (`rt.c`, `tag.S`) |
| Harvey libc (`build/arm64-libc/libc.a`) | `libc.c`: memory/string/rune, `sbrk` over `memory.grow`, clock imports, Plan 9 error string |
| `devharvey.c` (#U, the Harvey process file system) | `devbridge.c` (#D): embedded modules, console, and the 9P transport |
| `stubs.c` (rfork/semaphore VM threads) | `stubs.c` for one cooperative interpreter thread |
| `emu/port/dis.c` `release`/`acquire` | the same file with those two handoffs made no-ops in the build copy |
| `emu/port/print.c` vs `lib9/print.c` | both are compiled; object names carry a source-tree prefix |

The one source edit is in `build_wasm.py`: it writes `build/wasm-emu/dis.c`
with `acquire`, `release` and `iyield` emptied.  A second VM thread cannot be
created on this host, so handing the interpreter to one would be a lie.

## Seam 1: setjmp/longjmp without registers

Inferno's error path is `waserror()` -> `ossetjmp()` and `nexterror()` ->
`oslongjmp()`.  wasm has no register file or return-address instruction to
save, so a C `setjmp` cannot be written the usual way.

The build uses LLVM's WebAssembly SjLj support:

    -fwasm-exceptions -mllvm -wasm-enable-sjlj

LLVM rewrites a function that calls `setjmp` and can longjmp into a
`try_table`/catch with the `__c_longjmp` tag.  `rt.c` is the ABI runtime
(`__wasm_setjmp`, `__wasm_setjmp_test`, `__wasm_longjmp`) and `tag.S` defines
the tag.  This is the WebAssembly tool-conventions ABI, the same one wasi-libc
implements, not a JavaScript longjmp.  It is demonstrated by the VM's own
error paths: a failed open is caught and reported by the applet's Limbo
`exception` machinery rather than aborting the module.

Tested in Node 25 and the Chromium headless shell in this environment.  A
browser without wasm exception-handling cannot run the module; that is a hard
requirement, not a graceful degradation.

## Seam 2: parking the VM, not the browser

The interpreter is cooperative.  A `Sys->read` of the event file becomes a 9P
`Tread` through `devmnt` and a write to `#D/transport`.  That write only posts
the request into a `SharedArrayBuffer` and returns.  The following read blocks
in `Atomics.wait`:

    worker: host_9p_write -> SAB, postMessage('serve'), return
            host_9p_read  -> Atomics.wait until the page writes an R-message

    page:   on 'serve'    -> read the T-message, run the /dom 9P server,
                             write the R-message into the SAB, Atomics.notify

So a read of `button[1]/event` parks the wasm worker indefinitely while the
page stays live: the button still receives clicks, and a click completes the
waiting `Tread`.  The click does not interrupt the interpreter; it satisfies
the host read it was already in.

`SharedArrayBuffer` needs cross-origin isolation.  `demo/serve.py` serves the
page with:

    Cross-Origin-Opener-Policy: same-origin
    Cross-Origin-Embedder-Policy: require-corp

JSPI-style suspension is not used.  It is not broadly shipped, and this design
works today in a worker without it.  The price is the COOP/COEP requirement
for the local demo server; a plain `file://` open will not have SAB.

## #D: the browser bridge device

`devbridge.c` is the only new device.  Its tree is:

    /boot/<module>.dis     embedded in the wasm image
    /dev/cons              writable console
    /transport             the 9P byte stream (outer namespace only)
    /dom                   mount point for the JS server
    /ui, /ui/count, /ui/inc  empty mount points for the applet

`/transport` is a raw 9P2000 byte stream.  A write hands a T-message to the
page; a read returns the R-message.  `devmnt` mounts it at `/dom`, so the DOM
tree is an ordinary 9P mount owned by Inferno's namespace code.  The wire is
9P2000 only; there is no 9P2000.u and no 9P2000.L.

The JavaScript server (`dom9p.js`) implements Tversion, Tattach, Twalk, Topen,
Tread, Twrite, Tstat, Tclunk and Tflush over this tree:

    html/body/div[1]/span[1]/text
    html/body/div[1]/button[1]/text
    html/body/div[1]/button[1]/event

A read of `event` is held (the `Tread` reply is deferred) until `click()` is
called; then it answers `click\n`.  That is what makes the event file a real
blocking file instead of a poll.  Qid, qid.path, stat records and the
directory walk are all encoded by the server; the client side is the stock
`convM2S`/`convS2M`.

## /ui: the bind contract and containment

The page-structure knowledge lives in one table in `wasmhost.c`:

    { "/dom/html/body/div[1]/span[1]",  "/ui/count" }
    { "/dom/html/body/div[1]/button[1]", "/ui/inc" }

The outer namespace mounts the JS 9P server at `/dom` and opens those two
channels.  The applet gets a *second* `Pgrp` whose root is a fresh `#D`
attach.  The outer layer switches into that `Pgrp`, mounts the two channels
with `cmount(src, dst, MREPL, nil)` onto `/ui/count` and `/ui/inc`, and leaves
it there.  The applet's root has:

    /ui/count   -> mounted span[1] directory
    /ui/inc     -> mounted button[1] directory
    /boot/...   -> its module
    /dev/cons   -> console
    /dom        -> an empty directory, no mount

Containment is the mount table, not a check the applet can bypass:

* `/dom/html/...` does not resolve in the applet's `Pgrp`.
* `#D/dom/html/...` attaches a *new* `#D` root, which also has no `/dom`
  mount.
* `/ui/count/../../dom/...` resolves `..` in the applet's namespace.
* `#D/transport` is not in the applet's walkable tree: `dwalk` refuses the
  name unless `up->env->pgrp == wasm_outerpgrp` (and `dopen` checks again), so
  an applet cannot dial the DOM server itself and mount it.
* `Sys->bind` has no source path to bind.

The `contain.b` test prints exactly those failures; see the verification
below.  The adapted `appl/domcount_ui.b` names only `/ui/count/text` and
`/ui/inc/event`.  The original `modules/domcount32.dis` still runs in the
outer namespace and is the control.

## Building and verification

Toolchain used here: `/usr/bin/clang-23` (has the wasm32 target), `wasm-ld`,
Node 25, and the headless Chromium in `~/.cache/ms-playwright`.  The default
`/usr/local/bin/clang` is a build without wasm; the script names `clang-23`.

    python3 util/wasm/build_modules.py     # 386 Limbo -> util/wasm/modules/*.dis
    python3 util/wasm/build_wasm.py        # -> build/wasm-emu/disvm.wasm
    node util/wasm/run_node.js hello.dis 0
    BUDGET=3 node util/wasm/run_node.js domcount32.dis 0
    BUDGET=4 node util/wasm/run_node.js domcount_ui.dis 1
    node util/wasm/run_node.js contain.dis 1
    node util/wasm/demo/test_demo.js

Observed:

    hello from Dis on Harvey

    stock domcount (outer namespace, 3 synthetic clicks): dom text: 3
    adapted domcount (/ui, 4 synthetic clicks):           dom text: 4

    contain: raw /dom refused: '/dom/html' does not exist
    contain: raw #D refused: '#D/dom/html' does not exist
    contain: traversal refused: '/ui/count/../../dom/html' does not exist
    contain: transport refused: file does not exist
    contain: raw bind refused: '#D/dom/html' does not exist
    contain: bound /ui/count/text ok

    initial count: 0
    after click:   1
    after click:   2
    status:        applet running
    applet names /dom: false
    binary has /dom/: false

Sizes (this tree):

    disvm.wasm            315,013 bytes   (-Oz, --gc-sections, --strip-debug)
    domcount32.dis            539 bytes   stock, unchanged
    domcount_ui.dis           491 bytes   /ui only
    hello.dis                 172 bytes
    dom9p.js                  292 lines  (~200 non-comment/blank)
    demo.js + worker.js       166 lines

## Known gaps

* One VM thread.  `kproc` panics rather than pretending.  A Dis program that
  blocks with the VM lock released (a pipe read whose writer is another Prog)
  needs a second thread and is not supported by this host.
* No Draw, no network device, no crypto: the ARM64 stubs for those are carried
  over, and the math builtins use the fdlibm subset above.
* The demo is a local artifact.  `demo/serve.py` exists only to provide the
  COOP/COEP headers that SharedArrayBuffer requires.
* The WebAssembly SjLj lowering does not preserve a C local modified between
  `setjmp` and `longjmp` unless the local lives in memory.  Purgatorio's
  `namec` relies on that for an error raised *inside* a device `open`; #D
  therefore denies the transport at walk time, not open time.  The demo raises
  no error from a successful walk, but another applet could meet this compiler
  limitation on a device-open error.
