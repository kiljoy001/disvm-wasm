/*
 * Boot firmware.  This file is the only JavaScript in the system:
 * canvas pixels out, raw mouse/key events in.  It has no application
 * logic, no DOM tree, no XPath, no layout, no hit-testing and no
 * 9P.  The kernel side owns all of that in #D.
 */
'use strict';

const FBW = 320, FBH = 180, RING = 64;
const isWorker = typeof document === 'undefined';

if (isWorker)
	workerMain();
else
	pageMain();

function pageMain() {
	const canvas = document.getElementById('screen');
	const ctx = canvas.getContext('2d');
	const ctl = new Int32Array(new SharedArrayBuffer(8));
	const ev = new Int32Array(new SharedArrayBuffer(RING * 4 * 4));
	const log = document.getElementById('log');
	const worker = new Worker('firmware.js');

	worker.onmessage = (e) => {
		const m = e.data;
		if (m.type === 'frame') {
			ctx.putImageData(new ImageData(new Uint8ClampedArray(m.px), m.w, m.h), 0, 0);
		} else if (m.type === 'log') {
			log.textContent += m.text;
		}
	};
	worker.postMessage({ ctl, ev, module: 'domcount_ui.dis' });

	function push(type, a, b, c) {
		const w = Atomics.load(ctl, 0);
		if (w - Atomics.load(ctl, 1) >= RING)
			return;
		const o = (w % RING) * 4;
		ev[o] = type; ev[o+1] = a; ev[o+2] = b; ev[o+3] = c;
		Atomics.store(ctl, 0, w + 1);
		Atomics.notify(ctl, 0);
	}
	function mouse(e) {
		const r = canvas.getBoundingClientRect();
		const x = Math.floor((e.clientX - r.left) * FBW / r.width);
		const y = Math.floor((e.clientY - r.top) * FBH / r.height);
		push(0, x, y, e.buttons);
	}
	function key(e, down) {
		const r = e.key.length === 1 ? e.key.codePointAt(0) : 0;
		push(1, r, down, 0);
	}

	canvas.addEventListener('mousedown', mouse);
	canvas.addEventListener('mouseup', mouse);
	canvas.addEventListener('mousemove', mouse);
	canvas.addEventListener('keydown', (e) => key(e, 1));
	canvas.addEventListener('keyup', (e) => key(e, 0));
	canvas.tabIndex = 0;
	canvas.focus();
}

async function workerMain() {
	let mem, ctl, ev;
	self.onmessage = async (e) => {
		if (mem)
			return;
		ctl = e.data.ctl;
		ev = e.data.ev;
		const imports = { env: {
			host_flush: (p, w, h, stride) => {
				const px = new Uint8ClampedArray(mem.buffer, p, stride * h).slice();
				self.postMessage({ type: 'frame', px, w, h }, [px.buffer]);
			},
			host_console: (p, n) => {
				const text = new TextDecoder().decode(new Uint8Array(mem.buffer, p, n));
				self.postMessage({ type: 'log', text });
			},
			host_event_read: (p) => {
				let r = Atomics.load(ctl, 1);
				while (r === Atomics.load(ctl, 0))
					Atomics.wait(ctl, 0, Atomics.load(ctl, 0));
				const o = (r % RING) * 4;
				new Int32Array(mem.buffer, p, 4).set([ev[o], ev[o+1], ev[o+2], ev[o+3]]);
				Atomics.store(ctl, 1, r + 1);
				return 1;
			},
			host_millisec: () => Date.now() & 0x7fffffff,
			host_sleep: () => {},
			host_yield: () => {},
		}};
		const wasm = await fetch('disvm.wasm').then(r => r.arrayBuffer());
		const { instance } = await WebAssembly.instantiate(wasm, imports);
		mem = instance.exports.memory;
		const ex = instance.exports;
		let idx = -1;
		for (let i = 0; i < ex.disvm_nmodules(); i++) {
			let p = ex.disvm_modname(i), s = '';
			while (new Uint8Array(mem.buffer)[p])
				s += String.fromCharCode(new Uint8Array(mem.buffer)[p++]);
			if (s === e.data.module)
				idx = i;
		}
		if (idx < 0) {
			self.postMessage({ type: 'log', text: 'module not found\n' });
			return;
		}
		ex.disvm_start(idx, 1);
		self.postMessage({ type: 'log', text: 'applet exited\n' });
	};
}
