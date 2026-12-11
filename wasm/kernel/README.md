# wasm kernel: instance-per-proc

The browser build is moving from one wasm instance with one DisVM to a
kernel instance plus one wasm instance per DisVM process.

```
page firmware (main thread)
  canvas / log / raw input
        │
kernel worker: kernel.wasm
  proc table, run tokens, syscalls, namespace (next)
        │ per-proc control + response + payload SABs
  ├── proc worker 0: proc.wasm ── DisVM + applet
  ├── proc worker 1: proc.wasm ── DisVM + applet
  └── proc worker N
```

The wasm instance is the address space. The engine's bounds checks and
separate linear memories are the MMU; imported functions are the trap
gate; the shared payload buffer is `copyin`/`copyout`; the kernel hands
out a run token and a proc only executes while it holds one.

A proc's linear memory is private to its worker. The kernel never gets a
pointer into it: arguments and results cross through `shm`, a per-proc
`SharedArrayBuffer`, and the kernel copies them into its own buffer.

This is P0: kernel, proc ABI, worker glue, and both a Node and a
headless-browser test.  The DisVM is not linked into `proc.wasm` yet;
the proc is a small C program that exercises the token scheduler and
syscall path.

## SAB layout

Per proc, three buffers:

| buffer | type | words | purpose |
|---|---|---|---|
| `ctl` | one per kernel | `i32[2]` | `[0]` token holder + 1 (0 none), `[1]` kernel-pending |
| `res` | per proc | `i32[4]` | `[0]` seq, `[1]` status, `[2]` result, `[3]` length |
| `shm` | per proc | bytes | syscall payload, `copyin`/`copyout` window |

The proc releases the token, writes the payload to `shm`, posts the
request, and waits for `res[0]` to reach its sequence number.  It then
waits for the token again.  A blocked proc simply never receives the
token.

The token is `id + 1` so that 0 can mean "no proc is running"; proc 0
must not inherit an empty token.

## Syscalls (P0)

`KOP_PRINT`, `KOP_EXIT`, `KOP_YIELD`, `KOP_TIME`.

## Build and test

```
python3 wasm/kernel/build.py
node wasm/kernel/test_node.js                 # two procs, token order
node wasm/kernel/test_browser.js              # same under headless Chromium
```

Live page:

```
python3 wasm/kernel/serve.py 8766
open http://127.0.0.1:8766/wasm/kernel/demo/index.html
```

Expected P0 output is strict alternation:

```
proc 0: hello
proc 1: hello
proc 0: hello
proc 1: hello
proc 0: hello
proc 1: hello
done
```

## Next

1. Link the DisVM into `proc.wasm`, replacing the test `proc_main`; route
   `$Sys` through the kernel instead of the proc's own `sysfile.c`.
2. Move `#D`/`#c` into `kernel.wasm`, one window and one console per proc.
3. Wrap the token scheduler in the Harvey port-layer structures (`Proc`,
   `Pgrp`, `Chan`, `Dev`, `Qio`).
4. Add `#p`, `#s`, `#M` and the 9P routing that factotum needs.
