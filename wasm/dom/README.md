# 9P DOM — reference implementation

The grammar in `harvey-display-vmm/sys/src/cmd/browser/DOM-PATH.md`,
implemented once so the paths can be exercised before the renderer is
wired to them.

Two programs:

- `domtest` — evaluate paths against a built-in page, print the result.
- `domserve` — serve that page as 9P2000 over TCP, so 9front can mount
  it and walk it with `ls`, `cat`, and writes.

The tree is **live**, and the behaviour is **Limbo**. The C server owns
the DOM, CSS and the 9P transport; `app/domapp.b` is the application: it
mounts the tree, blocks on an event, and writes the count and class back.

The tree starts as a built-in page; the button event
mutates the count node and bumps `gen`/`qid.vers`, and a reader that
comes back sees the new text. That is the point of a file tree: it is a
namespace the server can change under a client, not a document someone
parsed once.

## Build

```sh
./build.sh
```

Needs a C compiler. The 9P wire codec is libixp from `../9p/libixp`;
nothing else is linked.

## Try the grammar offline

```sh
build/dom/domtest 'body&'                 # the subtree as a context
build/dom/domtest 'body&/p'               # descendant <p>
build/dom/domtest 'body&/p[2]/text()'     # second match
build/dom/domtest 'body/div[@id="app"]/@class'
build/dom/domtest 'body/ul/li[2]/text()'
build/dom/domtest 'body&/h1/text()'       # one match collapses to a node
```

The page:

```
html
  head
    title "9P DOM"
  body
    h1 "Vaultfall"
    p id=intro class=lead "A party of three descends the vault."
    div id=app class=card
      p id=n class=count "0"
      button id=inc class=btn "increment"
    ul class=menu
      li "one"  li "two"  li "three"
```

## Serve and mount

```sh
build/dom/domserve 5642 v        # v: log event writes to stderr
```

On 9front (host is `10.0.2.2` under QEMU user networking):

```rc
mkdir -p /n/dom
srv -q -c tcp!10.0.2.2!5642 dom /n/dom

ls /n/dom
ls /n/dom/body
ls '/n/dom/body&'
cat '/n/dom/body&/p[2]/text()'
cat '/n/dom/body/div[@id="app"]/@class'
cat '/n/dom/body/div[@id="app"]/button/.uid'
```

Live mutation, same mount:

```
% cat '/n/dom/body/div[@id="app"]/p/text()'
0
% cat '/n/dom/body/div[@id="app"]/p/.gen'
1
% cat '/n/dom/body/div[@id="app"]/button/.gen'
1
% echo click > '/n/dom/body/div[@id="app"]/button/.event'
% cat '/n/dom/body/div[@id="app"]/p/text()'
1
% cat '/n/dom/body/div[@id="app"]/p/.gen'
2
% cat '/n/dom/body/div[@id="app"]/.gen'
2
% cat '/n/dom/body/div[@id="app"]/button/.gen'
1
% cat /n/dom/.gen
2
```

The uid is stable; the count and its ancestors moved; the button did
not.

`.gen` is a value, not a sleep: it always returns at once, so `cat`
terminates. A viewer that wants to park reads `.wait` instead — the
first read returns the current stamp, later reads at offset 0 return
when the subtree changes.

A parked read does not hold up the connection: the server answers it on
its own thread and replies later with that request's tag, which is what
9P tags are for. So the waiter and ordinary traffic share one mount:

```
% genwait /n/dom/body/.wait 2 &
% cat '/n/dom/body/h1/text()'      # same mount, returns at once
Vaultfall
% echo poke > '/n/dom/body/h1/text()'
% cat gw
/n/dom/body/.wait 2 after 0ms
/n/dom/body/.wait 3 after 1004ms
```

The same holds for `.event`: a parked read, another `cat`, and the write
that wakes it can all use one mount.

A flush cancels a parked request. The request is unlinked from the
connection's parked list, woken, and its thread exits without sending a
reply; the `Tflush` itself gets an `Rflush`. The one that unlinks wins,
so a flush that arrives after the reply finds nothing and is a no-op.
`app/flushtest.py` speaks 9P directly and proves it:

```
% python3 app/flushtest.py
first read: 2
parked: no reply (good)
flush: Rflush tag 12
no late reply (good)
woken read: 3
PASS
```

The direct client is needed because 9front's `devmnt` does not send a
`Tflush` here: a note posted to a process parked in a TCP mount read
interrupts a `qbread` sleep inside the kernel, `doread` loops, and no
error frame fires, so `mountio` never allocates the flush. `kill` on a
parked reader therefore stays pending until the next change or until
the channel closes (a request log shows two `Tread`s and no `Tflush`).
The server is ready for it; the caller is not. For a watcher you expect
to throw away, closing its connection still works.

Verified from the QEMU 9front guest:

```
% ls '/n/dom/body&'
'/n/dom/body&/00000000'
...
'/n/dom/body&/00000009'
% cat '/n/dom/body&/00000004/text()'
0
% cat '/n/dom/body&/00000004/.tag'
p
% cat '/n/dom/body/div[@id="app"]/@class'
card
```

And the write side:

```
% echo click > '/n/dom/body/div[@id="app"]/button/.event'
% cat '/n/dom/body/div[@id="app"]/button/.gen'
1
```

Server log:

```
event uid=0x108 click
```

## Computed style

The cascade runs on the server, once per change, and the result lives in
each node. A renderer reads `.style`; it does not parse CSS, match
selectors, or walk rules.

```
% cat '/n/dom/body/h1/.style'
display block
font-size 32
font-weight 700
font-style normal
line-height 40
color #222222
background transparent
text-align center
margin 0 0 16 0
padding 0 0 0 0
% cat '/n/dom/body/div[@id="app"]/.style' | grep background
background #f6f4ef
```

A click also toggles `hot` on `#app`, so the computed style changes in
place:

```
% cat '/n/dom/body/div[@id="app"]/@class'
card
% echo click > '/n/dom/body/div[@id="app"]/button/.event'
% cat '/n/dom/body/div[@id="app"]/@class'
card hot
% cat '/n/dom/body/div[@id="app"]/.style' | grep background
background #2d6a4f
```

The built-in sheet is tag, `.class`, `#id`, `#id.class`; specificity and
order; inheritance for color, font size/weight/style, line-height and
text-align. `dom_setattr` restyles; only nodes whose computed style
changed get a new `cssgen` and a touch.

## Authoring the page

The server loads a page and its sibling sheet:

```sh
build/dom/domserve 5642 app/page.html -v
```

- `app/page.html` is a small HTML subset: tags, attributes, text,
  comments. It is the DOM; the server serves it as the tree.
- `app/site.css` (same directory) is loaded into the page sheet.
- Without a page argument the built-in sample is used.
- A runtime write to `/n/dom/style/site.css` changes the live sheet,
  not the file on disk.

The page's ids and classes are the app's contract: `#app`, `#n`, `#inc`
are what the applet and the shell address.

## Sheets in the mount

The cascade input is files, not code:

```
/dom/style/default.css   built in, 0444
/dom/style/site.css      the page's sheet, writable
/dom/style/user.css      the reader's sheet, writable
```

Sheets apply in that order; within a sheet, specificity and source order.
Inline `@style` still wins. A write re-parses all sheets and restyles.

```
% echo 'h1 { font-size: 24px; color: #2d6a4f; }' > /n/dom/style/user.css
% cat '/n/dom/body/h1/.style' | grep font-size
font-size 24
% cat '/n/dom/body/h1/.style' | grep color
color #2d6a4f

% echo '#app { background: #ff0000; }' > /n/dom/style/site.css
% cat '/n/dom/body/div[@id="app"]/.style' | grep background
background #ff0000
% cat /n/dom/style/site.css
#app { background: #ff0000; }
```

`default.css` refuses writes (`read-only`); the built-in sheet is the
user-agent default. The reader's `user.css` is the last word.

## Writing the tree

`text()` and `@attr` are writable; a new attribute is created on first
write. `@style` is inline CSS with the highest specificity.

```
% echo 'Live title' > '/n/dom/body/h1/text()'
% echo 'font-size: 48; color: #2d6a4f' > '/n/dom/body/h1/@style'
% cat '/n/dom/body/h1/.style' | grep font-size
font-size 48
% cat '/n/dom/body/h1/.style' | grep color
color #2d6a4f

% echo 'card hot' > '/n/dom/body/div[@id="app"]/@class'
% cat '/n/dom/body/div[@id="app"]/.style' | grep background
background #2d6a4f
% echo 'card' > '/n/dom/body/div[@id="app"]/@class'
% cat '/n/dom/body/div[@id="app"]/.style' | grep background
background #f6f4ef
```

In the final model the app owns text/attribute writes and the renderer
writes `.event` only. The reference server leaves them open so the tree
can be driven from the shell; scope the mount (auth, per-process) before
exposing it.

## The application is Limbo

`domserve` is only the tree. The behavior is `app/domapp.b`: it dials the
server, mounts `/n/dom`, blocks on the button's `.event`, and writes
`text()` and `@class` back. The C server has no application logic now.

Build with the Inferno limbo:

```sh
cd app
LIMBO=/path/to/infernode-bin/limbo \
MODULE=/path/to/infernode-bin/module ./build.sh
```

Run it in a writable copy of the Inferno root, with `domserve` on
5642:

```sh
ROOT=/tmp/infernode
cp -a /path/to/infernode-bin/. "$ROOT"
chmod -R u+w "$ROOT"
cp app/domapp.dis "$ROOT/dis/"
"$ROOT/emu" -r "$ROOT" /dis/sh.dis -c '/dis/domapp.dis'
```

The applet dials `tcp!127.0.0.1!5642` and creates `/n/dom` itself, so it
needs no shell mount. Then from the 9front mount:

```
% echo click > '/n/dom/body/div[@id="app"]/button/.event'
% cat '/n/dom/body/div[@id="app"]/p[1]/text()'
1
% cat '/n/dom/body/div[@id="app"]/@class'
card hot
% cat '/n/dom/body/div[@id="app"]/.style' | grep background
background #2d6a4f
```

The applet owns the count and the class toggle; the server owns the
cascade, the generations and the tree.

The server is threaded: one reader per connection, a shared DOM behind
`domlock`, and a per-node event queue. A read of `.event` or `.wait`
that has no answer yet is handed to its own thread; the reader goes on
serving the same connection, and the reply is matched by tag. A write
from anywhere wakes the parked request. The event queue holds 32; a
writer blocks when it is full.

## A 9front renderer

`app/domcat.c` is a native Plan 9 client. It walks `body`, reads each
node's `.style`, and prints a page: `display: none` is skipped,
`padding-left`/`margin-left` indent, `margin-bottom` spaces, and
`text-align: center` centers. It has no CSS engine; the server already
computed the values.

Build and run on 9front. Binaries go in `/usr/scott/bin/amd64`, which
is bound into `/bin`; the objects go in a build directory and are
removed. `/tmp` is not used.

```rc
mkdir -p /usr/scott/build/dom /usr/scott/bin/amd64
cd /usr/scott/build/dom
6c /n/repo/harvey-wasm/wasm/dom/app/domcat.c
6l -o /usr/scott/bin/amd64/domcat domcat.6
domcat /n/dom
```

With the mount over the LAN:

```rc
mkdir -p /n/dom
srv -q -c tcp!192.168.2.2!5642 dom /n/dom
domcat /n/dom
```

If the host repository is exported (the `export9p` on 5640), compile
straight from it instead of copying the source:

```rc
srv -q -c tcp!192.168.2.2!5640 repo /n/repo
cd /usr/scott/build/dom
6c /n/repo/harvey-wasm/wasm/dom/app/domcat.c
6l -o /usr/scott/bin/amd64/domcat domcat.6
domcat /n/dom
```

Output:

```
                               Vaultfall

  A party of three descends the vault.
    4
    [increment]
    * one
    * two
    * three
```

## The pipeline adapter: domfs

`app/domfs.c` turns the mounted DOM into the stream a layout stage
wants. It walks `body` over 9P, reads `.tag`, `text()`, `.style`,
`@id` and `@class`, and serves a small tree of its own:

```
/mnt/dom/tree     B  |  T<text>          (what layoutfs already eats)
/mnt/dom/styled   one line per node, with the computed style
/mnt/dom/text     the text, indented by element depth
/mnt/dom/links    empty
/mnt/dom/gen      body's .gen, read through on every open
/mnt/dom/ctl      write anything to re-walk; "quit" stops the server
```

`domfs` has no CSS engine: the server already computed the values. It
does not keep them fresh either — the walk is a snapshot, `gen` tells
you it moved, and a write to `ctl` takes a new one. `echo quit >
/mnt/dom/ctl` stops the server; it is a normal 9P service, not a
daemon you have to find with `ps`.

A mount outlives the server. After `quit` (or a host restart), every
access through `/mnt/dom` fails with `i/o on hungup channel` until the
mount is replaced. That is the kernel talking to a closed channel, not a
new bug:

```rc
unmount /mnt/dom
domfs /n/dom /mnt/dom &
```

`9front-setup.rc` unmounts first, so re-running it is the recovery.

```
% domfs /n/dom /mnt/dom &
% cat /mnt/dom/tree
B
B
TVaultfall
B
TA party of three descends the vault.
B
B
T13
Tincrement
B
B
Tone
B
Ttwo
B
Tthree
% cat /mnt/dom/text
	Vaultfall
	A party of three descends the vault.
		13
		increment
		one
		two
		three
% cat /mnt/dom/gen
41
```

The `styled` line is the layout input the flat `B`/`T` table cannot
carry:

```
N <depth> <tag> <display> <align> <font-size> <weight> \
  <margin-top> <margin-right> <margin-bottom> <margin-left> \
  <padding-top> <padding-right> <padding-bottom> <padding-left> \
  <color> <background> <left> <id> <class> [text]
```

Colours and the background are 24-bit decimal, `-1` for transparent;
id and class are `-` when absent; text is the rest of the line and may
be empty. `left` is the accumulated `margin-left` + `padding-left` from
the root. `.style` prints `margin` and `padding` as four-number
shorthands, so `domfs` expands them with the CSS rule (one value all
sides, two vertical/horizontal, three top/horizontal/bottom). Example,
with `#app.hot` active:

```
N 0 body block left 16 400 0 0 0 0 0 0 0 0 2236962 16777215 0 - - 
N 1 h1 block center 32 700 0 0 16 0 0 0 0 0 2976335 -1 0 - - Vaultfall
N 1 div block left 16 400 0 0 0 0 8 8 8 8 2236962 2976335 0 app card hot 
N 2 button inline left 16 400 0 0 0 0 8 16 8 16 16777215 2236962 8 inc btn increment
```

Those two lines are why the layout stage can exist: `div#app` says
"8px of padding and a green background", `button` says "8px vertical,
16px horizontal" and carries both colours.

Note `h1` is `#2d6a4f` (2976335) because `site.css` says so, and
`div#app` carries the `#f6f4ef` background (16184559). Those are the
server's computed values, carried to the layout stage as data.

Two things about the walk are worth knowing:

- The server's directory listing already disambiguates duplicate tags
  (`li`, `li[2]`, `li[3]`), so `domfs` uses the entry name as the path
  step. Do not append `[n]` a second time.
- `dirread` hands back `Dir` structs whose `name` points into the read
  buffer. Copy the names before freeing it; keeping the `Dir` copy
  leaves dangling pointers that look like corrupted names.

`app/9front-setup.rc` brings all of it up from a cold 9front: mount the
repo and the DOM, build `domcat`, `genwait` and `domfs` into
`/usr/scott/bin/amd64` (on `/bin`), start `domfs` on `/mnt/dom`. The
`.6` objects live in `/usr/scott/build/dom` and are removed after
linking. Nothing lands in `/tmp`, so a `/tmp` cleanup can no longer take
the renderer with it:

```rc
mkdir -p /n/repo /n/dom
srv -q -c tcp!192.168.2.2!5640 repo /n/repo
srv -q -c tcp!192.168.2.2!5642 dom /n/dom
rc /n/repo/harvey-wasm/wasm/dom/app/9front-setup.rc
```

## The old world: the page's own JavaScript

The tree is an ABI, so a page written for a browser can stay a page: its
JavaScript runs on the server side as a client of the DOM, and every DOM
write becomes a 9P write. No FUSE, no mount shim — the host speaks 9P.

```
domserve 5643 app/script.html -v      # the page, script included
node old/run.js 127.0.0.1!5643        # its JavaScript, as an app
```

What the pieces are:

- `old/p9.js` — a 9P2000 client: version, attach, walk, open, create,
  read, write, clunk, and a directory read that decodes stat records.
  (`9pfuse` was tried and dropped: it cannot open with `O_TRUNC`, so a
  plain `writeFileSync` fails with `ERANGE`, and a converter should not
  need a mount to exist.)
- `old/dom.js` — the DOM shim. `getElementById` and `querySelector(All)`
  over tag/`.class`/`#id` use an index built by walking `body`; text,
  any attribute (`get/set/removeAttribute`), `className`, `classList`,
  `style` (a proxy that rewrites `@style`), `createElement`,
  `createTextNode`, `appendChild` (create or move), `insertBefore`,
  `removeChild`, `remove`, `innerHTML` and `addEventListener` map to
  tree operations. Reads come from a mirror, writes are queued and
  applied in order, so the page sees a synchronous DOM. A parked
  `body/.wait` re-reads the tree when anyone changes it, so the mirror
  follows writes from other clients.

  Elements are addressed by `#<uid>`, not by `tag[n]`: removing a
  sibling renumbers the names, the uids do not.
- `old/run.js` — reads `body/script/text()` from the tree, runs each
  script in a sandbox whose `document` is the shim, then keeps the
  parked `.event` reads alive. The script is a DOM node, not a file on
  the side: the server parses `<script>` as raw text (so `=>` is not a
  tag), CSS gives it `display: none`, and the host reads it back.
- `old/ctl.js` — read or write one file, for testing from this side.

The page (same ids as the Limbo demo) builds DOM as it runs:

```
<script>
var ul = document.querySelector('.menu');
var inc = document.getElementById('inc');
var n = document.getElementById('n');
var intro = document.getElementById('intro');

inc.addEventListener('click', function(){
	var k = (Number(n.textContent) || 0) + 1;   /* read the mirror */
	n.textContent = String(k);                  /* write text() */
	var li = document.createElement('li');
	li.textContent = 'item ' + k;
	ul.appendChild(li);                         /* create a node */
});

intro.addEventListener('clear', function(){
	var kids = ul.children;
	for (var i = kids.length - 1; i >= 0; i--)
		ul.removeChild(kids[i]);
});
</script>
```

Three clicks, then read it back:

```
% node old/ctl.js '127.0.0.1!5643' write body/div/button/.event click   (×3)
% node old/ctl.js '127.0.0.1!5643' read body/div/p/text()
3
% ls /n/jsdom/body/ul
/n/jsdom/body/ul/li
'/n/jsdom/body/ul/li[2]'  ...  '/n/jsdom/body/ul/li[6]'
% domcat /n/jsdom
    3
    [increment]
    * one
    * two
    * three
    * item 1
    * item 2
    * item 3
```

Files the page created, rendered by a native Plan 9 client. The count
is read back from the tree on every click, so another writer moves it:

```
% node old/ctl.js '127.0.0.1!5643' write body/div/p/text() 10
% node old/ctl.js '127.0.0.1!5643' write body/div/button/.event click
% node old/ctl.js '127.0.0.1!5643' read body/div/p/text()
11
```

And a `clear` event removes the six `li` nodes; the next click creates
a fresh one, named `li` again because the listing has no other.

Covered: simple selectors, text, any attribute, class, inline style,
click listeners, `createElement`/`createTextNode`, `appendChild`
(including moving an existing node), `insertBefore` (append position),
`removeChild`/`remove`, `innerHTML` (parsed on the server), `outerHTML`
(serialized from the mirror), `setTimeout`/`setInterval`, `console`,
live sync from other writers.

The two server-side control files that make it work are per node:

```
.html   write a fragment; the server clears the children and parses it
        with the same parser as the page, so uids and the cascade apply
.move   write a path (root-relative, e.g. body/#106) and the node is
        reparented there, appended after its new siblings
.new    write a tag; appends a child element with that tag (create on
        an existing name would open it, not make a second one)
```

`old/test.js` exercises attributes, `innerHTML`, move and remove;
`old/churn.js` creates and removes 600 nodes through a 512-slot pool
and checks that a removed node held by a fid is not reused and reads
`stale`.

## Network is a mount

`fetch` is not a global. Without `DOMWEB` the sandbox has none at all;
with it, `fetch(url)` is a read of a webfs(4) tree exported over 9P by
the *client* machine:

```rc
# on 9front
rc /n/repo/harvey-wasm/wasm/dom/app/9front-web.rc
# web: webfs at /mnt/web, exported on tcp!*!5647

# on the page host
DOMWEB=tcp!192.168.2.202!5647 \
DOMWEB_BASE=http://192.168.2.2:8000 \
node old/run.js 127.0.0.1!5643
```

Under it: `clone` gives a connection number, the URL goes to `ctl`,
`body` is the response, `contenttype`/`contentlength`/... are headers.
`old/web.js` is that client; `fetch` and a small async
`XMLHttpRequest` ride on it.

```
% node -e 'Web.open("tcp!192.168.2.202!5647","http://192.168.2.2:8000")...'
hello: 200 true "hello from the web\n"
json:  200 true {"count":3,"name":"vaultfall"} ct=application/json
404:   404 false body="<!DOCTYPE HTML>..."
```

The page uses it like a page:

```js
fetch('/hello.txt').then(function(r){ return r.text(); })
 .then(function(t){ remote.textContent = 'remote: ' + t.trim(); });
```

and `domcat /n/jsdom` on 9front renders `remote: hello from the web`.

What this buys: the request is made by the *client's* webfs, not the
host's network. The HTTP server saw it from 192.168.2.202, the 9front
box:

```
192.168.2.202 - - [07/Dec/2026 21:35:30] "GET /hello.txt HTTP/1.1" 200 -
```

What it costs: the page can reach exactly what the mounted webfs can,
which is the namespace rule everywhere else here. No CORS, no cookies
beyond webfs's own, no ambient host network.

Not covered: layout queries (`getBoundingClientRect`), forms, modules.

## The bytecode reader (Limbo)

The old-world page can also run inside Dis. QuickJS has no AST — it
parses straight to bytecode — so the conversion is: compile with
QuickJS, ship the blob, read it in Limbo.

```
page script ──► qjsbc ──► .bc blob ──► jsdump / jsvm (Limbo)
```

`js/qjsbc` compiles with `JS_EVAL_FLAG_COMPILE_ONLY` and writes
`JS_WriteObject(ctx, ..., JS_WRITE_OBJ_BYTECODE)`. The blob is
`BC_VERSION 5`: a version byte, a leb128 atom count and that many
strings, then one tagged value. Atoms are interned differently in a
bytecode blob (`first_atom = JS_ATOM_END`) than in a value blob
(`1`), which the reader infers from the root tag.

`js/jsread.m` / `js/jsread.b` is the reader, as a module: `read(blob)`
returns the value tree plus the atom state, and `resolve()` maps a
bytecode atom operand to its name. `jsdump` and `jsvm` both load it;
neither carries a decoder of its own. It covers every tag, not just the
ones a script's constant pool happens to use:

```
null, undefined, false/true, int32, float64, string,
object, array, bigint, template object, function bytecode, module,
typed array, array buffer, shared array buffer, date, boxed value,
object reference
```

Two encodings worth knowing: signed values are **zigzag** LEB128
(`(v>>1) ^ -(v&1)`), not sign-extended, and strings carry a wide bit
(`len<<1 | wide`), so UTF-16 units are decoded to UTF-8. Objects,
arrays, buffers and dates register themselves in a reference table
*before* their children, because a constant can contain itself.

The opcode table is generated from QuickJS itself, not guessed:
`js/qjstab.c` includes `quickjs.c` with `DUMP_BYTECODE` and prints
`opcode_info[]`; `js/genmeta.py` turns that plus `quickjs-atom.h` into
`jsmeta.m/.b`. That matters because final opcode ids at and above
`OP_TEMP_START` (182) are shifted in the description table by
`OP_TEMP_END - OP_TEMP_START` (19) — `short_opcode_info`'s rule, which
`jsmeta` now applies.

Verification, both directions:

```
% qjsdis prog1.js x.bc          # QuickJS's own dump
        check_define_var x,0
        check_define_var add,64
        define_var x,0
        fclosure8 0: [bytecode add]
        ...
% emu /dis/jsdump.dis prog1.bc
	   0  check_define_var     x 0
	   6  check_define_var     add 64
	  12  define_var           x 0
	  18  fclosure8            0
	...
```

`js/qjsfix` writes one blob per value kind (object, array, typed array,
buffer, SAB, date, bigint, boxed, a self-referential cycle, a double);
each one decodes and consumes exactly its bytes. The real page script
(`app/script.html`, 698 bytes) compiles to 1297 bytes with four
closures and disassembles through `fetch`, `then`, `addEventListener`
cleanly.

## The VM (Limbo)

`js/jsvm.b` runs the page's own JavaScript inside Dis. The whole
pipeline is the real one: QuickJS compiles, the Limbo reader decodes,
the VM executes, and the host side is a 9P mount.

```
% jsvm script2.bc tcp!127.0.0.1!5646 tcp!192.168.2.202!5647 http://192.168.2.2:8000
```

That runs `app/script.html`: it fetches `/hello.txt` through the
*client's* webfs, renders the answer into the page, and answers clicks
by creating `<li>` nodes and removing them again. From 9front:

```
% domcat /n/jsdom
                               Vaultfall
  The page's own JavaScript drives this one.
  remote: hello from the web
    3
    [increment]
    * one
    * two
    * three
    * item 1
    * item 2
    * item 3
```

What the VM has now:

- a stack machine over the decoded functions: frames, globals, locals,
  argument slots, closures, calls, `add`/`sub`/`mul`/`div`, strings;
- objects with properties, native document/element/classList/list
  objects, `get_field2`/`put_field`/`get_array_el`/`get_length`;
- the loop opcodes (`if_true8`/`if_false8`/`goto8`, `gte`, `dec_loc`),
  with signed branch offsets — reading them unsigned sent the loop past
  the end of the function;
- host natives: `document.getElementById`/`querySelector`/`createElement`,
  `appendChild`, `removeChild`, `addEventListener`, `classList`,
  `textContent`, `String`, `Number`, `print`, `console.log`,
  `setTimeout`, `fetch`;
- builtins: `Math` (`abs`, `floor`, `ceil`, `round`, `max`, `min`,
  `sqrt`, `pow`), `JSON.stringify`/`parse` (objects and arrays), and
  string methods (`charAt`, `indexOf`, `slice`, `substring`,
  `toUpperCase`, `toLowerCase`, `split`, `includes`, `startsWith`,
  `endsWith`, `repeat`, `concat`, `trim`);
- object and array literals (`object`, `define_field`, `array_from`)
  and the array methods `push`, `pop`, `join`, `indexOf`, `slice`,
  `forEach`, `map`, `filter`;
- comparisons (`lt`, `lte`, `gt`, `gte`, `eq`, `neq`, `strict_eq`,
  `strict_neq`, strings compared byte-wise) and `Object.keys`,
  `parseInt`/`parseFloat`;
- `Date`: `new Date(ms|string)` and `new Date()`, `Date.now`, `Date.parse`,
  `Date.UTC`, `getTime`/`valueOf`, `toISOString`/`toJSON`, and the UTC
  getters (`getFullYear`, `getMonth`, `getDate`, `getDay`, `getHours`,
  `getMinutes`, `getSeconds`, `getMilliseconds`), with civil-date math
  from days since the epoch;
- arrays: `sort` (default string order or a comparator), `reverse`,
  `concat`, `includes`; strings: `replace` (literal, first occurrence),
  `lastIndexOf`, `charCodeAt`, `padStart`, `padEnd`.
- promises reject: `.then(onf, onr)`, `.catch`, rejection propagating
  through a chain, and `fetch` rejecting when webfs cannot produce a
  body.

The DOM is a mount (`MCREATE` so create goes through), and the page's
network is a second mount: `fetch` is a webfs(4) transaction —
`clone`, write `url`, read `body` — on the client's namespace. That is
why the HTTP server sees the request from 9front, not the host.

One Plan 9 detail worth the new control file: `create` on a name that
already exists *opens* it, so appending a second `<li>` would never
reach the server as a create. Every node therefore has a write-only
`.new`: writing a tag appends a child element, and the client finds it
by listing. `.html` and `.move` complete the set.

### Concurrency

The VM is an event loop fed by procs, not a callback queue:

```
setTimeout(f, 30) ─► proc: sleep(30) ──────────► timerch ─┐
node/.event read  ─► proc: read blocks in 9P ──► evch ────┤
fetch(url)        ─► proc: webfs clone/ctl/body ► fetchch ─┤
                                                           ▼
                       alt { timerch, evch, fetchch } → dispatch
                       promise jobs drained between events
```

`fetch` is a proc too: it does its webfs transaction off the VM
thread and sends the completion on its own channel. A promise is a
value with a state and a list of continuations; settling it enqueues
jobs, and the loop drains those before waiting again. The JS side
stays single-threaded; the concurrency is the OS's.

Proof, with a 3-second endpoint and a 100 ms timer in the same
program (`js/slow.js`):

```
% jsvm slow.bc - tcp!192.168.2.202!5647 http://192.168.2.2:18999
timer first
fetch done: slow done          # 3.0 s total
```

The timer fires while the fetch is in flight, which is exactly what a
synchronous `webget` could not do. (`-` is the "no DOM" placeholder:
the shell drops an empty argument.)

## Testing against test262

`js/run262.py` runs real test262 files through the whole pipeline:
read the frontmatter, prepend `harness/assert.js`, compile with `qjsbc`,
run the blob under `jsvm`, and pass when the process exits 0 without a
`test:` abort.

```
% cd js && ./build.sh              # qjsbc + the .dis files
% python3 run262.py                # the default core directories
1327 tests from 19 directories

exec pass 781  fail 66  compile-fail 0
parse pass 480  fail 0   skip 0
```

The two phases stay apart on purpose. **exec** is the VM: 781 of the 847
executable tests pass, or 92%, up from 136 at the first run. **parse**
is the front end: all 480 `phase: parse` negative tests are rejected by
`qjsbc`, which is the correct result because QuickJS is the parser.
Folding them into one "pass" number would be flattering and meaningless.

The 480 parse tests were previously reported as "skipped" because this
harness had no negative-test support. They now run, and are labelled as
what they are: a check on the compiler front end, not on `jsvm`.

`onlyStrict` tests are wrapped in a strict directive before compiling
and running, so the legacy-octal and "function in if" syntax tests are
rejected at parse time and strict execution tests really run strict.

The whole checkout runs too:

```
% python3 run262.py --full --jobs 16 --timeout 8
53054 tests from 5 directories, 16 job(s)

exec  pass 37144  fail 10624
parse pass 4590  fail 5
skip  0
compile-fail 597  timeout 93  parse-fail 5  error 1
```

That is 37,144 of 47,768 executable tests (77.8%). The timeout policy is
one fixed rule baked into `run262.py`: 8 s per test, except the generated
RegExp stress suites (`property-escapes/generated`, `unicodeSets/generated`)
which get 45 s because their inputs take that long to build; `--timeout`
and `--heavy-timeout` override either value. The denominator grew
because nothing is skipped any more: `module`, `async` and `raw` tests
are compiled and run like the rest, so the features the VM does not
have are counted as failures instead of disappearing. The report has
**5,600-odd distinct reason strings**, and the largest buckets, measured:

```
expected TypeError not thrown   820     brand/type checks
expected Test262Error thrown    337
undefined has no properties     323     property access on a non-object
own property missing            191     intrinsic descriptors
expected SyntaxError            178     early errors the front end misses
expected RangeError thrown      173     mostly Temporal/DataView ranges
numeric mismatches              171     arithmetic/coercion details
SyntaxError: expected ';'       159     front-end/parser gaps
```

The remaining hard clusters are the ones that need data or whole
subsystems rather than a missing check: Temporal (mostly non-ISO
calendar arithmetic, ~2,300), `RegExp` property escapes and group nodes
(~450 + repetition over groups), dynamic `import()` (~574, needs a
runtime module loader inside the VM), class early-error tests that the
front end accepts, `Atomics` wait/notify agents (`$262.agent`), Intl
formatting data, and BigInt beyond 64 bits. BigInt is the 64-bit
signed `big` type of Limbo, so literals and results past 2^63 cannot be
represented.

The opcode column is the one that used to be invisible: `jsvm` reported
`js: opcode N` and the test died before its subject was reached. Those
gaps are down from 6,559 tests to 1,393, and what is left is `eval`
(needs a compiler inside the VM), `yield*`, `import`, and a handful of
ref/private-scope forms.

`--dirs a,b` narrows the run, `--limit N` stops early, `--jobs N` runs
in parallel, `--timeout S` bounds each test, `--verbose` prints each
failure, `--slow S` reports tests over S seconds, and `--json PATH`
writes the full failure list (default `/tmp/opencode/run262-last.json`).

The pipeline is built to keep a broken tool from looking like a passing
test:

- every worker gets its own source/blob paths and its own output file,
  so `--jobs` cannot cross-contaminate a run;
- a test's output goes to a file and only the last 64 KB is read, so a
  runaway `print` cannot exhaust this process;
- qjsbc and emu each have their own timeout, and a timeout, a signal, a
  missing blob, a `sh:` error, a `Broken:` marker or an emu pool
  exhaustion becomes a classified failure instead of an exit 0;
- a missing harness include is an error for that test, not a silent
  pass; includes are resolved from `harness/` and then from the test's
  own directory (for `_FIXTURE.js`);
- frontmatter lists are parsed both inline (`flags: [a, b]`) and as
  YAML blocks (`flags:` + `- module`), which matters for 181 tests;
- only the namespace line is accepted as stderr noise; anything else
  fails the test as a pipeline error;
- `jsvm -q` suppresses the top-level result value, so a test whose last
  statement is an assignment is not mistaken for program output.

The JSON report is the thing to read after a run: one entry per failure
with `category` (`runtime-fail`, `compile-fail`, `parse-fail`, `timeout`,
`error`) and the VM's own reason string.

It is not the official runner, and it skips nothing: module, async and
`raw` tests are compiled and run like the rest, so the missing features
show up in the failure count. There is no `$DONOTEVALUATE` pre-scan.

What the VM executes now: the whole expression and statement core,
`try`/`catch`/`finally` (with catch offsets on the value stack, as
QuickJS does), `throw`/`instanceof`, iteration via the iterator protocol
with `Symbol.iterator` and the well-known symbols, array and object
destructuring (including rest and defaults), generators (`yield`,
`.next()`, `.return()`), closures with shared variable cells, accessor
properties (`get`/`set`, `Object.defineProperty`), wrapper objects,
class declarations and expressions with methods, accessors, statics,
computed names, instance and static fields, private fields and private
methods (`#x`, brand checks, `#x in obj`), `extends`, `super()`,
`super.method()` in methods and static methods, `new.target`, and a
prototype chain; methods and class prototype `constructor` are
non-enumerable as the spec requires, and inherited accessors see the
original receiver, `Map`/`Set`/`WeakMap`/`WeakSet`, `Promise` with
executors and `all`/`race`/`allSettled`, `Reflect`, `Proxy` (get/set/
has/delete/ownKeys/apply/construct and `revocable`), `globalThis`,
`in`, `delete` (objects, arrays, functions, natives, globals and proxy
traps), `for...in` over arrays, strings, objects and prototype chains,
typed arrays (`Int8Array` through `BigUint64Array`) over
`ArrayBuffer`, `DataView` and `ArrayBuffer`, a Temporal subset (`PlainDate`,
`PlainTime`, `PlainDateTime`, `PlainYearMonth`, `PlainMonthDay`,
`ZonedDateTime`, `Duration`, `Instant`, `Now`, with ISO calendar and
UTC/fixed-offset time zones (instants are kept as epoch seconds plus
nanoseconds, so the full ±275,760-year range works), and a calendar layer: ISO, gregory,
japanese, roc, buddhist, ethiopic, ethioaa and the tabular islamic
calendars, with arithmetic years, `era`/`eraYear`, calendar
annotations in ISO strings and in `toString`, `withCalendar`, and
`calendar` in property bags. The Hebrew calendar uses the arithmetic
molad rules (including Adar I/`M05L`), and the Chinese and Dangi
calendars use embedded month tables (Chinese 1900–2098, Dangi
1900–2049) with leap-month codes, month lengths, and month arithmetic. Indian, coptic, ethiopic/ethioaa
and the tabular Islamic calendars are arithmetic; `persian` and
`islamic-umalqura` are accepted as identifiers but use approximate
month data. Duration arithmetic and difference in
every unit including `round`/`total`/`add`/`subtract`, `since`/`until`
on all types with largest/smallest unit and rounding mode,
`toZonedDateTime`, and the comparator functions with argument
coercion), a minimal `Intl` (the ten standard
constructors with locales, options, `resolvedOptions`, `supportedLocalesOf`,
`getCanonicalLocales`, `supportedValuesOf`, `Locale` parsing and basic
`DateTimeFormat`/`NumberFormat`/`ListFormat`/`PluralRules`/
`RelativeTimeFormat` behaviour), RegExp legacy accessors (`RegExp.$1`,
`input`, `lastMatch`, `leftContext`, …) with last-match state,
`SharedArrayBuffer` with an `Atomics`
object (synchronous add/sub/and/or/xor/exchange/compareExchange/load/
store/isLockFree; `wait` reports `not-equal`/`timed-out`), a small
RegExp engine (literals, `test`/`exec`, `String` `match`/`search`/
`replace`/`split`), accessor properties on the built-in prototypes
(`byteLength`, `description`, Temporal fields) with real descriptors,
`Symbol.prototype`, `with` statements (including
`Symbol.unscopables`), object/array spread, rest parameters, function
`apply` with an argument array, 64-bit `BigInt` with arithmetic and
`asIntN`/`asUintN`, iterator helpers (`Iterator.from`, `map`, `filter`,
`take`, `drop`, `flatMap`, `reduce`, `toArray`, `some`, `every`,
`find`), and the Object/Array/String/Number/Date/Math/JSON natives the
DOM page needs. Array methods work on array-likes (strings,
`arguments`, `{length, 0: ...}`), native methods carry `.name` and
`.length`, `Object.prototype.toString` reports the real tag, and
`async`/`await` (async functions compile to the same resumable frames
as generators, resumed from promise jobs; thenables are assimilated),
async generators (`next`/`return`/`throw` return promises, `yield*`
aside), `for await...of`, `Array.prototype` methods on array-likes and
boxed primitives with `(value, index, collection)` callbacks,
`$262` with `global`/`gc`/`detachArrayBuffer`, `escape`/`unescape`,
the `Symbol.match`/`replace`/`search`/`split` protocol on strings and
regexps, and `@@toStringTag` on the built-in namespaces,
`call`/`apply`/`bind` work on every function value, own-property
presence is by existence rather than by value (so `hasOwnProperty`,
`in` and `propertyIsEnumerable` agree for `undefined`-valued fields),
properties can be deleted from functions and plain objects, and
property descriptors are real: `defineProperty`/`defineProperties`
honour `writable`/`enumerable`/`configurable` (including inherited
descriptor fields, incompatible-redefinition TypeErrors and the
"absent attributes default to false" rule), `Object.create` makes
null-prototype objects and takes descriptors, `freeze`/`seal`/
`preventExtensions` set the attributes and are checked on assignment
(silent in sloppy code, TypeError in strict code), and built-in
properties are non-enumerable.

What is left is a long tail, not four boxes. The honest summary is in
the JSON report. `async`/`await`, async generators and `for await...of`
now run on the same resumable frames as generators, and `yield*`
delegation works in both sync and async generators, including
forwarding `return`/`throw` (`OP_yield_star`, `OP_async_yield_star` and
`OP_iterator_call`, with the array fast path using a real
iterator-next). Property descriptors are
enforced, including array element and `length` attributes, inherited
descriptor fields, `-0`/`+0` SameValue, and frozen/sealed array
elements. Brand checks exist for Dates and typed arrays (including
detached buffers). Module tests (`flags: [module]`) are staged under
their own basename with `_FIXTURE.js` files beside them, compiled with
`qjsbc -m` and a filesystem module loader, and run through the VM's
`VMOD` root: module early errors, export-only modules and much of
top-level await work, while self-importing modules still hit a loader
recursion and dynamic `import()` (`OP_import`) is unimplemented. Full
class/`super`/private-field semantics, cross-realm
`$262.createRealm`, the Persian and `islamic-umalqura` calendar month
data, real IANA time-zone/DST rules, and RegExp
lookahead/backreference/property escapes are still missing. The in-VM `eval`/`Function` compiler is a
working subset: expressions, statements, `var`/`let`/`const` (with TDZ
checks), functions, closures, loops, `switch`, `try`, and
direct/indirect eval with sloppy `this`, strict eval and
non-simple-parameter early errors. The eval/Function test directories
are at 692/856 (81%). Arrow functions, classes, generators, async
syntax, `with`, destructuring, and some exact
`Function.prototype.toString` source texts are still missing there.

The `tco-*` tests are expected to fail: QuickJS only emits the tail-call
opcode for a direct `return f()`, not for `return c ? f() : g()`, and
those tests recurse 100000 times through the conditional form.

Everything the tests do not touch — the DOM, fetch, timers — is
exercised by `app/` and the examples in `js/` instead.

## What the implementation settled

- **A set of one is a node.** `body&/h1` is the `h1`, so `text()` works
  without an index. A set of two stays a context.
- **Context listings are 0-based.** `ls` shows `00000000`; walking that
  name selects entry 0. Predicates are 1-based: `p[1]`, `p[2]`.
- **`&` is a suffix, not a separator.** The kernel splits
  `/n/dom/body&/p` into `body&` and `p`; `body&` is a context, `p` is a
  step into it.
- **Quoting is required.** `&` is background in rc, `[` is a glob, `()`
  is grouping. Single-quote any path with them.
- **Files are on the node.** `.uid`, `.tag`, `.gen`, `.wait`, `.style`,
  `.event`, `text()`, `@attr`; `..` goes to the parent; a context can
  only be stepped with element names, `*`, or a numeric index.
- **`#uid` is the stable name.** `body/#109/#271/text()` addresses the
  same element after its siblings move; `tag[n]` does not survive a
  removal. The step is the hex uid without the `0x` that `.uid` prints.
  Text steps still use names; references use uids.
- **Nodes are created and removed like files.** `Tcreate` with a plain
  name makes a child element (the fid becomes it), `Tremove` tombstones
  it and clunks the fid. Reserved names (`style`, `text()`) and the
  root are refused.
- **Generation is per node.** Each node carries `gen` (its own version)
  and `sgen` (the latest stamp in its subtree). A change stamps the node
  and its ancestors. A directory's `qid.vers` is `sgen`, a file's is
  `gen`, a context's is the max `sgen` of its members. `.gen` reads
  `sgen`, so a sibling does not move when another subtree changes.
- **The server is shared.** Threads, one per connection, with the DOM
  behind a mutex. The old fork-per-connection copied the tree and broke
  multi-client state; it is gone.
- **Events block, they do not poll.** A per-node queue; read blocks,
  write wakes, no generation bump until the app mutates.
- **Waiting is explicit, and does not stall the mount.** `.gen` is the
  stamp (`sgen`) and never blocks; `.wait` is the park — first read
  immediate, later reads at offset 0 wait for the next touch. The
  parked request runs on its own thread and replies by tag, so other
  requests on the same connection continue. `Tflush` cancels it: the
  request is unlinked and never answered, and the flush gets `Rflush`.
- **The application is Limbo.** The C side serves the tree and the
  cascade; `app/domapp.b` is the only thing that decides what a click
  means.
- **Writes are part of the tree.** `text()` and `@attr` accept writes;
  a missing `@name` is created on first write; `@style` is inline CSS
  applied after the sheet. `.event` stays the client's input channel.
- **CSS is server state.** Each node carries a `Css`: display, size,
  weight, style, line-height, colour, background, text-align, margins,
  padding. `.style` is the text form; `qid.vers` is the style
  generation. The renderer consumes it; it owns layout, not CSS.
- **Removed nodes are tombstones.** The uid is never reused; a fid that
  holds one reports `stale`. There is no 9P remove operation yet, so the
  path is not exercised.

## Limits

- One reader per event file; multiple readers split the queue. The
  queue holds 32 and a writer blocks when full. A client that dies
  leaves its parked event read behind for a moment, so an event written
  right after a restart can be handed to the dead reader and lost;
  restart the client a second time, or restart the server, if the first
  click after a restart does nothing.
- The applet takes its server and mountpoint as arguments
  (`domapp tcp!host!5642 /n/dom`); the defaults are loopback.
- `domcat` is text only: it wraps at 72 columns and ignores colour and
  font size beyond indentation. It is a renderer proof, not a browser.
  `domfs` is the input for a real layout/paint stage; nothing consumes
  `styled` yet.
- Sheets are in the mount; the default is built-in and read-only.
  The parser handles tag/`.class`/`#id`, px values, colours, display,
  alignment, margins and padding; no `em`/`%`, media queries, `@import`
  or `url()` (by design). Unknown properties are ignored.
- `.style` is text; a binary form can come later if parsing is hot.
- No 9P remove or wstat, so tombstones and `stale` are not reachable
  from a client yet; the app API (`dom_remove`) exists.
- A directory's `qid.vers` is `sgen`, but the server does not yet block
  on it; a renderer still polls or re-snapshots.
- No auth; `mount -c`, and any client with the mount can write text,
  attributes and events. Scope it before exposing it.
- `domfs` snapshots the tree; it does not yet park on `/n/dom` `.wait`
  to re-walk and bump `gen` itself. A viewer that wants change
  notification still writes `ctl` or polls `gen`.
- Removal tombstones first, then a reclamation pass frees the slot once
  no fid or parked read names the node; the pool is 512 slots and 32
  children per node. A connection that keeps a fid forever pins that
  tombstone, which is the correct behaviour but means a leaky client
  can still exhaust the pool.
- `.html` and `.move` are write-only control files. Moving is append
  only: there is no insert-at-position, and a moved node keeps its uid
  but its `tag[n]` name changes.

VM limits, separate from the DOM:

- Strings are Dis strings: UTF-8 but indexed and counted by code point.
  JavaScript counts UTF-16 units, so `.length` and `.charCodeAt` differ
  for astral characters (`"\u{1F600}".length` is 1 here, 2 in JS).
  Everything ASCII behaves identically.
- `eval` and `Function` are backed by an in-VM Limbo compiler
  (`js/jscomp.b`) that emits the VM's own bytecode. It covers the common
  statement/expression/function subset; it does not cover arrow
  functions, classes, generators, async syntax, `with`, destructuring
  or every early error.
- RegExp is a small engine over literals and `exec`; `with` is not
  implemented in interpreted source.
- `Intl` is structural and en-US oriented: there is no CLDR data, so
  non-English formatting, locale negotiation, real time zones, plural
  categories beyond English one/other, and most `Segmenter`/`DisplayNames`/
  `DurationFormat` behaviour are approximations.
- Temporal has the ISO, gregory, japanese, roc, buddhist, ethiopic,
  ethioaa, coptic, indian, tabular islamic, hebrew, chinese and dangi
  calendars. Named IANA time zones use the transition table in
  `/lib/tzdata`: `gen_tz.py` packs the host's compiled TZif database
  (553 zones, ~36,800 transitions) and `build.sh` installs it next to
  the `.dis` files, so offsets, DST gaps and overlaps, and
  zone-to-instant conversion are real. The Persian and
  `islamic-umalqura` month data are approximate, and
  `epochNanoseconds` at the extreme ±275,760-year boundary overflows
  Dis `big` (64-bit), so values there wrap.
- `\p{...}`/`\P{...}` property escapes use the range table in
  `/lib/regexprops`, generated by `gen_regexprops.py` from the code point
  lists in test262's generated property-escape tests (1,714 alias strings,
  80,858 ranges). Matching decodes UTF-8 code points for those classes and
  negates over the full range.
  The generated property tests in test262 build ~1.1M-code-point
  strings through 10,000-element arrays; on this interpreter a bare
  200,000-iteration arithmetic loop already costs 3 s, so those 400-odd
  tests exceed the 8 s budget while building their inputs. That is
  interpreter throughput, not the matcher: the same regexes return the
  right answers on short inputs. `run262.py` gives
  those generated suites a 45 s budget (the default for everything else
  is 8 s); with that budget they pass.
  Lone surrogates used to be destroyed on the way into a string: the Dis
  runtime decoded UTF-8 with `chartorune`, which rejects U+D800..U+DFFF,
  so `String.fromCodePoint(0xD800)` came back as three U+FFFD characters
  and the wide-property inputs were corrupted (the `Any` string was
  6,144 characters too long). `libinterp/string.c:runeat` now decodes
  WTF-8 surrogate sequences to their rune, so such strings round-trip
  (`length 1`, `charCodeAt(0) == 0xD800`) and `JSON.stringify` escapes
  them as `\ud800` while valid pairs stay intact.
- The RegExp engine handles literals, character classes, anchors,
  `.`, quantifiers and the `g`/`i`/`m`/`s` flags. Groups, alternation,
  look-around, back-references and Unicode property escapes are not
  supported.
- `Function` constructor is not supported (there is no compiler at
  runtime). Atomics are single-threaded: `wait` never blocks and
  `notify` returns 0, and typed arrays do not share an `ArrayBuffer`
  byte view.
- `BigInt` is 64-bit (`Limbo`'s `big`), not arbitrary precision. Small
  and 64-bit values are exact; a literal wider than 64 bits wraps.
- `DataView` and typed arrays keep their own element storage rather than
  aliasing an `ArrayBuffer` byte view; `buffer` is present but writes do
  not travel between views.
- `delete` on an array index leaves `undefined` in place rather than a
  hole, so `hasOwnProperty(i)` still reports true after the delete.
- Tail calls are only elided where QuickJS emits `tail_call` (a direct
  `return f()`); a conditional tail position still grows the VM stack.
- The prototype chain is one-directional through `Obj.proto` and is
  built by `new`/`class`; `Object.create` with an arbitrary prototype
  starts a fresh chain, and non-enumerable attributes are not tracked.
- `innerHTML` re-parses on the server, so the page's mirror is stale
  until the next `.wait`; the `innerHTML` *getter* serializes the
  mirror, not the server.
- Host build only: sockets and `fork`. The 9front port would use
  `announce`/`listen` or lib9p, and `u.h`/`libc.h` instead of POSIX.
- Context qids are a hash of the set; node qids are uids. Good enough
  for a client that uses them as cache keys, not for fsck.

## Next

1. `domshot`: layout and paint from `styled` to a PPM (memdraw, real
   fonts, the server's colours). It is also the missing half of
   `getBoundingClientRect`: boxes have to exist somewhere before the
   shim can answer a layout query.
2. Forms: `value` is an attribute already; the missing piece is a
   renderer that writes `input`/`change` events back to `.event`.
3. Streaming for `fetch`: `body` is read to EOF today, so a long poll
   holds the whole response; an incremental read (`.wait` on the body
   fid) would let a page consume as it arrives.
4. Move the server into the wasm/Limbo host so the webapp owns the DOM.
