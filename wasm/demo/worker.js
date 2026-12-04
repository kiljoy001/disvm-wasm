/*
 * The worker: the wasm runner and its host imports.
 *
 * host_9p_write posts the T-message into the shared buffer and lets the
 * page serve it.  host_9p_read blocks with Atomics.wait until an
 * R-message is there.  That blocking is the point: the Dis VM parks,
 * the browser does not.
 */
'use strict';

let mem, ctl, data, started = false;
let respOff = 0, respLen = 0;

function bytes(ptr, n) {
	return new Uint8Array(mem.buffer, ptr, n);
}
function post(type, extra) {
	self.postMessage(Object.assign({ type }, extra || {}));
}

const imports = {
	env: {
		host_millisec: () => Date.now() & 0x7fffffff,
		host_sleep: () => {},
		host_yield: () => {},
		host_console: (p, n) => {
			post('console', { text: new TextDecoder().decode(bytes(p, n).slice()) });
		},
		host_9p_write: (p, n) => {
			data.set(bytes(p, n), 0);
			Atomics.store(ctl, 1, n);
			Atomics.store(ctl, 0, 1);
			Atomics.notify(ctl, 0);
			post('serve');
			return n;
		},
		host_9p_read: (p, n) => {
			while (respLen === 0) {
				if (Atomics.load(ctl, 0) === 2) {
					respLen = Atomics.load(ctl, 2);
					respOff = 0;
				} else
					Atomics.wait(ctl, 0, 1);
			}
			const take = Math.min(n, respLen - respOff);
			bytes(p, take).set(data.subarray(32768 + respOff, 32768 + respOff + take));
			respOff += take;
			if (respOff >= respLen) {
				respLen = 0;
				Atomics.store(ctl, 0, 0);
				Atomics.notify(ctl, 0);
			}
			return take;
		},
		host_9p_reset: () => {
			Atomics.store(ctl, 0, 0);
		},
	},
};

async function start(msg) {
	ctl = msg.ctl;
	data = msg.data;
	const wasm = await fetch('disvm.wasm').then(r => r.arrayBuffer());
	const { instance } = await WebAssembly.instantiate(wasm, imports);
	mem = instance.exports.memory;
	const ex = instance.exports;

	let idx = -1;
	for (let i = 0; i < ex.disvm_nmodules(); i++) {
		const p = ex.disvm_modname(i);
		let s = '';
		for (let q = p; new Uint8Array(mem.buffer)[q]; q++)
			s += String.fromCharCode(new Uint8Array(mem.buffer)[q]);
		if (s === msg.module)
			idx = i;
	}
	if (idx < 0) {
		post('status', { text: 'module not found' });
		return;
	}
	post('status', { text: 'loaded ' + msg.module });
	ex.disvm_start(idx, msg.contained ? 1 : 0);
	post('done');
}

self.onmessage = (e) => {
	if (e.data.type === 'init' && !started) {
		started = true;
		start(e.data);
	}
};
