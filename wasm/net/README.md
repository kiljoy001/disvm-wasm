# The backplane: a web application Plan 9 can mount

The app in the browser is not a page. It is a Dis VM with a drawn UI
(`#D`), and `#D` is a device. This profile gives that device a TCP
side, so the same namespace the applet names with `open`/`read`/`write`
is a namespace a Plan 9 machine can `mount`.

```
   browser ──websocket──┐
                        ├── host (node) ──9P/TCP── Plan 9
   canvas / raw events  │      │
                        │      └── wasm: DisVM + #D + 9P export
                        └── bytes only; the host never parses 9P
```

![the canvas after Plan 9 wrote 42](screenshot.png)

One wasm instance serves both ends. The browser sees pixels; Plan 9
sees files; both are talking to the same widgets and the same state.

## The namespace

```
/count/text	the number the widget shows, read/write
/inc/event	read blocks for a click, write is a click
/screen		320x180 RGBA framebuffer, 230400 bytes, read-only
```

`/count/text` is the widget's text, not the applet's variable.  The
counter applet keeps its own count and writes the text on each click, so
writing 42 there shows 42 until the next click overwrites it.  A file
that is the applet's state, not a widget's label, would read back the
value it was given.

`/inc/event` is the interesting one. A `read` parks in the server's
pending table, exactly as a read of `#D`'s `/draw/inc/event` blocks in
the VM. A `write` of anything to it is one click: the applet's wait
returns, the counter increments, and one waiting 9P reader gets
`click\n`. There is no event type and no payload. A click is a write.

## Build and run

```sh
WASM_PROFILE=net python3 wasm/build_wasm.py
PORT=8767 P9PORT=5641 node wasm/net/host.js
```

```
backplane: canvas  http://0.0.0.0:8767/
backplane: 9P      tcp!0.0.0.0!5641
```

`P9PORT` defaults to 5640, the 9P port.  The transcript below uses 5641
because this host already runs an `export9p` on 5640.

The wasm keeps the same six imports as the demo. Nothing was added to
the foreign surface: 9P arrives through exported calls made from inside
`host_event_read`, which is the one place the VM is already parked.

## From Plan 9

```rc
mkdir -p /n/app
srv -q -c tcp!10.0.2.2!5641 app /n/app

cat /n/app/count/text
echo click > /n/app/inc/event
cat /n/app/count/text
```

`srv` dials, posts `/srv/app` and mounts it. `-c` skips authentication;
this service has none.

Verified in the QEMU 9front guest (host is `10.0.2.2`):

```
% cat /n/app/count/text
0
% echo click > /n/app/inc/event
% cat /n/app/count/text
1
% ls -l /n/app
d-r-xr-xr-x M 59 none none      0 Jan  1  1970 /n/app/count
d-r-xr-xr-x M 59 none none      0 Jan  1  1970 /n/app/inc
--r--r--r-- M 59 none none 230400 Jan  1  1970 /n/app/screen
```

The framebuffer is really the framebuffer:

```
% cat /n/app/screen | wc -c
 230400
% dd -bs 16 -count 1 < /n/app/screen | xd -c
0000000  f6 f4 ef ff f6 f4 ef ff f6 f4 ef ff f6 f4 ef ff
```

`f6 f4 ef ff` is the background colour `#f6f4ef` with alpha 255.

## The other direction

A click in the browser is readable by a blocked Plan 9 process:

```rc
# in one window
cat /n/app/inc/event > /tmp/ev &

# click the drawn button in the browser, then
cat /tmp/ev
click
```

Verified: the browser click took the count from 0 to 1, and the parked
`cat` returned `click\n` with the count at 1.

## How the host moves bytes

The host does not parse 9P and does not know what a click means.

* **Input** is the existing raw-event ring in a `SharedArrayBuffer`.
  The browser fills it, the VM reads it.
* **9P in** is one lock-free ring per connection: the host appends
  bytes, the worker copies whole messages into wasm scratch and calls
  `p9_net_feed`.
* **9P out** is the worker's reply copied to a `Buffer` and posted to
  the host, which writes it to the socket.

The worker is parked in `Atomics.wait` inside `host_event_read`. A wake
makes it service the 9P rings, then return to waiting. A 9P write that
becomes a click sets a flag; `host_event_read` returns 0, `uiwait` sees
the flag and returns as if the mouse had been clicked.

`p9_net_step` serves exactly one message per call, and the reply buffer
holds one message, so the host drains after every step. Pipelined reads
of `/screen` are what found that.

## What this is not

* **Not authenticated.** `srv -c` and `mount -c` skip auth because the
  service has none. To cross the internet, put it behind a tunnel
  (`ssh -L`, a TLS terminator, or 9front's `tlsclient`) or add a real
  auth/AFID exchange. Do not expose 5641 as-is.
* **One VM thread.** 9P is served while the applet is in its event
  wait. An applet that computes for a long time would starve its
  clients; the right fix is the kernel/proc split in `wasm/kernel`.
* **Small:** 8192-byte messages, 8 connections, no create/remove/
  wstat, no directory writes.
* The screen is raw RGBA, not PNG. Turning it into an image belongs on
  the client (or in a later `/screen.png` file).

## Files

```
wasm/9p/export.c	the tree over #D's widgets
wasm/9p/net.c		connections, rings, the click bridge
wasm/9p/export.h
wasm/net/host.js	node: http, websocket, 9P, worker + SAB
wasm/net/page.html	canvas and log
wasm/net/browser.js	frames in, raw events out
wasm/net/test_client.js	a 9P client (version/attach/walk/open/read/write)
wasm/net/test_browser.js	a real Chromium click, checked against the log
```

Small changes to shared code: `p9_wake` is public, button writes call a
hook, `Tread` honours the request count, directories are readable, and
libixp's allocator pair is `ixp_emalloc`/`ixp_efree` so the VM's own
`free` is not shadowed.

## Tests

```sh
node wasm/net/test_client.js 127.0.0.1 5641
node wasm/net/test_browser.js
```

`test_client` prints the count, parks a read, completes it with a
write, sets 42 and reads back the first screen pixel. `test_browser`
clicks the drawn button in headless Chromium and waits for the applet's
log line to change.
