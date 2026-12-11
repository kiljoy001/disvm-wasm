#!/usr/bin/env node
/*
 * The backplane host.
 *
 * One wasm instance runs the DisVM and the exported namespace.  The
 * browser is a canvas fed by WebSocket; Plan 9 is a client of the same
 * namespace over TCP.  Neither is privileged: both write the same
 * click file and read the same count.
 *
 *	http://host:8767/		the canvas
 *	tcp!host!5640			the 9P service
 *
 *   mount -c tcp!host!5640 /n/app
 *   cat /n/app/count/text
 *   echo click > /n/app/inc/event
 *
 * The host never parses 9P.  It moves bytes through a shared ring and
 * the wasm side does the protocol, so the web page and the mount speak
 * to the same device code.
 */
'use strict';

const { Worker, isMainThread, parentPort, workerData } = require('worker_threads');
const http = require('http');
const net = require('net');
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const HTTP_PORT = Number(process.env.PORT || 8767);
const P9_PORT = Number(process.env.P9PORT || 5640);
const WASM = process.env.WASM || path.join(__dirname, '../../build/wasm-net/disvm.wasm');
const PAGE = path.join(__dirname, 'page.html');

/* ---- shared layout ------------------------------------------------- */

const CTL_W = 16;		/* i32: [0] evw [1] evr [2] wake */
const EV_OFF = 64;		/* bytes */
const RING = 64;		/* events */
const EV_BYTES = RING * 4 * 4;
const CONN_OFF = EV_OFF + EV_BYTES;
const CONN_STRIDE = 12 + 65536;	/* head, tail, state, bytes */
const CONN_MAX = 8;
const SAB_BYTES = CONN_OFF + CONN_MAX * CONN_STRIDE;

const EV_IOFF = EV_OFF / 4;
const CONN_IOFF = CONN_OFF / 4;
const STRIDE_I = CONN_STRIDE / 4;
const RING_BYTES = 65536;

if (isMainThread)
	main();
else
	workerMain();

/* ======================= worker ======================= */

function workerMain() {
	const sab = workerData.sab;
	const ctl = new Int32Array(sab, 0, CTL_W);
	const ev = new Int32Array(sab, EV_OFF, RING * 4);
	const i32 = new Int32Array(sab);
	let mem, ex;
	const reg = new Set();

	const wake = () => { Atomics.add(ctl, 2, 1); Atomics.notify(ctl, 2); };
	const evHas = () => Atomics.load(ctl, 0) !== Atomics.load(ctl, 1);

	function evTake(p) {
		const r = Atomics.load(ctl, 1);
		const o = (r % RING) * 4;
		const d = new Int32Array(mem.buffer, p, 4);
		d[0] = ev[o]; d[1] = ev[o+1]; d[2] = ev[o+2]; d[3] = ev[o+3];
		Atomics.store(ctl, 1, r + 1);
		return 1;
	}

	function peekLen(base, off) {
		const b = new Uint8Array(sab);
		let len = 0;
		for (let k = 0; k < 4; k++)
			len |= b[base + 12 + ((off + k) % RING_BYTES)] << (8*k);
		return len >>> 0;
	}

	function copyFrame(base, off, dst, n) {
		const src = new Uint8Array(sab);
		const a = base + 12 + off;
		const first = Math.min(n, RING_BYTES - off);
		dst.set(src.subarray(a, a + first), 0);
		if (first < n)
			dst.set(src.subarray(base + 12, base + 12 + (n - first)), first);
	}

	function flushOut() {
		for (let id = 0; id < CONN_MAX; id++) {
			for (;;) {
				const n = ex.p9_net_out(id, 8192);
				if (n <= 0)
					break;
				const p = ex.p9_net_scratch();
				const b = Buffer.from(new Uint8Array(mem.buffer, p, n));
				parentPort.postMessage({ t: '9p', id, b });
			}
		}
	}

	function service() {
		for (let id = 0; id < CONN_MAX; id++) {
			const base = CONN_OFF + id * CONN_STRIDE;
			const w = base / 4;
			const state = Atomics.load(i32, w + 2);
			if (state === 2) {
				ex.p9_net_close(id);
				reg.delete(id);
				Atomics.store(i32, w + 2, 0);
				continue;
			}
			if (state !== 1)
				continue;
			if (!reg.has(id)) {
				if (ex.p9_net_conn(id) < 0)
					continue;
				reg.add(id);
			}
			for (;;) {
				const head = Atomics.load(i32, w);
				const tail = Atomics.load(i32, w + 1);
				if (head - tail < 4)
					break;
				const len = peekLen(base, tail % RING_BYTES);
				if (len < 7 || len > 8192) {
					ex.p9_net_close(id);
					reg.delete(id);
					Atomics.store(i32, w + 2, 2);
					break;
				}
				const frame = len;
				if (head - tail < frame)
					break;
				const p = ex.p9_net_scratch();
				copyFrame(base, tail % RING_BYTES, new Uint8Array(mem.buffer, p, frame), frame);
				if (ex.p9_net_feed(id, frame) < 0) {
					Atomics.store(i32, w + 2, 2);
					break;
				}
				Atomics.store(i32, w + 1, tail + frame);
			}
		}
		let did = false;
		while (ex.p9_net_step()) {
			did = true;
			flushOut();	/* one reply at a time; out holds one message */
		}
		flushOut();
		return did;
	}

	function hostEventRead(p) {
		for (;;) {
			flushOut();
			if (ex.p9_net_clickpending())
				return 0;	/* let uiwait take the synthetic click */
			if (evHas())
				return evTake(p);
			const did = service();
			if (did)
				continue;
			const w = Atomics.load(ctl, 2);
			Atomics.wait(ctl, 2, w);
		}
	}

	const imports = { env: {
		host_flush: (p, w, h, stride) => {
			const px = new Uint8Array(mem.buffer, p, stride * h).slice();
			parentPort.postMessage({ t: 'frame', px, w, h }, [px.buffer]);
		},
		host_console: (p, n) => {
			const text = Buffer.from(new Uint8Array(mem.buffer, p, n)).toString('utf8');
			parentPort.postMessage({ t: 'log', text });
		},
		host_event_read: hostEventRead,
		host_millisec: () => Date.now() & 0x7fffffff,
		host_sleep: () => {},
		host_yield: () => {},
	}};

	(async () => {
		const bytes = fs.readFileSync(WASM);
		const { instance } = await WebAssembly.instantiate(bytes, imports);
		mem = instance.exports.memory;
		ex = instance.exports;
		ex.p9_net_init();
		parentPort.postMessage({ t: 'ready' });
		let idx = -1;
		for (let i = 0; i < ex.disvm_nmodules(); i++) {
			let p = ex.disvm_modname(i), s = '';
			while (u8(p))
				s += String.fromCharCode(u8(p++));
			if (s === (process.env.MODULE || 'domcount_ui.dis'))
				idx = i;
		}
		if (idx < 0) {
			parentPort.postMessage({ t: 'log', text: 'module not found\n' });
			return;
		}
		const rc = ex.disvm_start(idx, 1);
		parentPort.postMessage({ t: 'log', text: 'applet exited ' + rc + '\n' });
	})().catch(e => parentPort.postMessage({ t: 'log', text: String(e.stack || e) }));

	function u8(p) { return new Uint8Array(mem.buffer)[p]; }
}

/* ======================= main ======================= */

function main() {
	const sab = new SharedArrayBuffer(SAB_BYTES);
	const ctl = new Int32Array(sab, 0, CTL_W);
	const i32 = new Int32Array(sab);
	const worker = new Worker(__filename, { workerData: { sab } });
	const clients = new Set();
	const slots = new Array(CONN_MAX).fill(null);
	let ready = false;
	let lastFrame = null, logbuf = '';

	const wake = () => { Atomics.add(ctl, 2, 1); Atomics.notify(ctl, 2); };

	function evPush(type, a, b, c) {
		const w = Atomics.load(ctl, 0);
		if (w - Atomics.load(ctl, 1) >= RING)
			return;
		const o = EV_IOFF + (w % RING) * 4;
		i32[o] = type; i32[o+1] = a; i32[o+2] = b; i32[o+3] = c;
		Atomics.store(ctl, 0, w + 1);
		wake();
	}

	worker.on('message', (m) => {
		switch (m.t) {
		case 'ready':
			ready = true;
			console.log('backplane: wasm ready');
			break;
		case 'frame':
			lastFrame = frameMessage(m.px, m.w, m.h);
			broadcast(lastFrame);
			break;
		case 'log':
			logbuf = (logbuf + m.text).slice(-8192);
			broadcast(textMessage(m.text));
			process.stdout.write(m.text);
			break;
		case '9p': {
			const s = slots[m.id];
			if (s)
				s.write(m.b);
			break;
		}
		}
	});

	/* ---- websocket, hand-rolled so the host stays dependency-free ---- */

	function frameMessage(px, w, h) {
		const head = Buffer.alloc(4);
		head.writeUInt16BE(w, 0);
		head.writeUInt16BE(h, 2);
		return wsFrame(0x2, Buffer.concat([head, Buffer.from(px.buffer, px.byteOffset, px.byteLength)]));
	}
	function textMessage(s) { return wsFrame(0x1, Buffer.from(s, 'utf8')); }

	function wsFrame(op, payload) {
		const n = payload.length;
		let hdr;
		if (n < 126)
			hdr = Buffer.from([0x80 | op, n]);
		else if (n < 65536) {
			hdr = Buffer.alloc(4);
			hdr[0] = 0x80 | op; hdr[1] = 126; hdr.writeUInt16BE(n, 2);
		} else {
			hdr = Buffer.alloc(10);
			hdr[0] = 0x80 | op; hdr[1] = 127; hdr.writeBigUInt64BE(BigInt(n), 2);
		}
		return Buffer.concat([hdr, payload]);
	}

	function broadcast(buf) {
		for (const s of clients) {
			if (s.destroyed)
				clients.delete(s);
			else
				s.write(buf);
		}
	}

	const server = http.createServer((req, res) => {
		const u = req.url.split('?')[0];
		if (u === '/' || u === '/page.html') {
			res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
			fs.createReadStream(PAGE).pipe(res);
		} else if (u === '/browser.js') {
			res.writeHead(200, { 'content-type': 'text/javascript; charset=utf-8' });
			fs.createReadStream(path.join(__dirname, 'browser.js')).pipe(res);
		} else if (u === '/status') {
			res.writeHead(200, { 'content-type': 'application/json' });
			res.end(JSON.stringify({ ready, clients: clients.size, mounts: slots.filter(Boolean).length }));
		} else {
			res.writeHead(404); res.end('not found\n');
		}
	});

	server.on('upgrade', (req, sock) => {
		if (req.url.split('?')[0] !== '/ws') { sock.destroy(); return; }
		const key = req.headers['sec-websocket-key'];
		if (!key) { sock.destroy(); return; }
		const accept = crypto.createHash('sha1')
			.update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11')
			.digest('base64');
		sock.write('HTTP/1.1 101 Switching Protocols\r\n' +
			'Upgrade: websocket\r\nConnection: Upgrade\r\n' +
			'Sec-WebSocket-Accept: ' + accept + '\r\n\r\n');
		sock.setNoDelay(true);
		clients.add(sock);
		if (lastFrame)
			sock.write(lastFrame);
		if (logbuf)
			sock.write(textMessage(logbuf));
		let buf = Buffer.alloc(0);

		sock.on('data', (d) => {
			buf = Buffer.concat([buf, d]);
			for (;;) {
				if (buf.length < 2) return;
				const op = buf[0] & 0x0f, masked = buf[1] & 0x80;
				let len = buf[1] & 0x7f, off = 2;
				if (len === 126) {
					if (buf.length < 4) return;
					len = buf.readUInt16BE(2); off = 4;
				} else if (len === 127) {
					if (buf.length < 10) return;
					len = Number(buf.readBigUInt64BE(2)); off = 10;
				}
				const need = off + (masked ? 4 : 0) + len;
				if (buf.length < need) return;
				let payload = buf.subarray(off + (masked ? 4 : 0), need);
				if (masked) {
					const mask = buf.subarray(off, off + 4);
					payload = Buffer.from(payload);
					for (let i = 0; i < payload.length; i++)
						payload[i] ^= mask[i & 3];
				}
				buf = buf.subarray(need);
				if (op === 0x8) { sock.destroy(); return; }
				if (op === 0x9) { sock.write(wsFrame(0xa, payload)); continue; }
				if (op !== 0x1) continue;
				try {
					const m = JSON.parse(payload.toString('utf8'));
					if (m.t === 0) evPush(0, m.x|0, m.y|0, m.b|0);
					else if (m.t === 1) evPush(1, m.r|0, m.d|0, 0);
				} catch (e) {}
			}
		});
		sock.on('close', () => clients.delete(sock));
		sock.on('error', () => clients.delete(sock));
	});

	/* ---- 9P over TCP ---- */

	function freeSlot() {
		for (let i = 0; i < CONN_MAX; i++)
			if (slots[i] === null && Atomics.load(i32, CONN_IOFF + i * STRIDE_I + 2) === 0)
				return i;
		return -1;
	}

	const p9 = net.createServer((sock) => {
		const id = freeSlot();
		if (id < 0) {
			sock.end('no free 9P slot\n');
			return;
		}
		slots[id] = sock;
		const w = CONN_IOFF + id * STRIDE_I;
		Atomics.store(i32, w, 0);	/* head */
		Atomics.store(i32, w + 1, 0);	/* tail */
		Atomics.store(i32, w + 2, 1);	/* open */
		wake();
		sock.setNoDelay(true);

		sock.on('data', (d) => {
			const base = CONN_OFF + id * CONN_STRIDE;
			const head = Atomics.load(i32, w);
			const tail = Atomics.load(i32, w + 1);
			if (head - tail + d.length > RING_BYTES) {
				sock.destroy();
				return;
			}
			let off = head % RING_BYTES;
			const first = Math.min(d.length, RING_BYTES - off);
			const mem = new Uint8Array(sab);
			mem.set(d.subarray(0, first), base + 12 + off);
			if (first < d.length)
				mem.set(d.subarray(first), base + 12);
			Atomics.store(i32, w, head + d.length);
			wake();
		});
		sock.on('close', () => {
			Atomics.store(i32, w + 2, 2);
			wake();
			slots[id] = null;
		});
		sock.on('error', () => {});
	});

	p9.listen(P9_PORT, '0.0.0.0');
	server.listen(HTTP_PORT, '0.0.0.0');
	console.log('backplane: canvas  http://0.0.0.0:' + HTTP_PORT + '/');
	console.log('backplane: 9P      tcp!' + '0.0.0.0!' + P9_PORT);
	console.log('backplane: mount -c tcp!<host>!' + P9_PORT + ' /n/app');

	process.on('SIGINT', () => { worker.terminate(); process.exit(0); });
}
