#!/usr/bin/env node
/*
 * Headless harness for modules that do not read input.
 *
 *   node util/wasm/run_node.js hello.dis 0
 *   node util/wasm/run_node.js contain.dis 1
 *
 * Event-reading applets need the browser/worker path (demo/test_demo.js).
 * If FRAME=/path is set, the first framebuffer is written as a PPM.
 */
'use strict';

const fs = require('fs');
const path = require('path');

const wasmPath = process.env.WASM || path.join(__dirname, '../../build/wasm-emu/disvm.wasm');
const bytes = fs.readFileSync(wasmPath);
let memory, frameWritten = false;

function u8(ptr, n) {
	return new Uint8Array(memory.buffer, ptr, n);
}

function frame(ptr, w, h, stride) {
	if (!process.env.FRAME || frameWritten)
		return;
	frameWritten = true;
	const px = u8(ptr, stride * h);
	const out = Buffer.alloc(w * h * 3);
	for (let y = 0; y < h; y++)
		for (let x = 0; x < w; x++) {
			const i = y * stride + x * 4, o = (y * w + x) * 3;
			out[o] = px[i];
			out[o+1] = px[i+1];
			out[o+2] = px[i+2];
		}
	fs.writeFileSync(process.env.FRAME, Buffer.concat([Buffer.from(`P6\n${w} ${h}\n255\n`), out]));
}

const imports = {
	env: {
		host_flush: frame,
		host_console: (p, n) => process.stdout.write(Buffer.from(u8(p, n))),
		host_event_read: () => { throw new Error('this module reads input; use the browser harness'); },
		host_millisec: () => Date.now() & 0x7fffffff,
		host_sleep: () => {},
		host_yield: () => {},
	},
};

WebAssembly.instantiate(bytes, imports).then(({ instance }) => {
	memory = instance.exports.memory;
	const ex = instance.exports;
	const names = [];
	for (let i = 0; i < ex.disvm_nmodules(); i++) {
		const p = ex.disvm_modname(i);
		let s = '';
		for (let q = p; u8(q, 1)[0]; q++)
			s += String.fromCharCode(u8(q, 1)[0]);
		names.push(s);
	}
	let which = 0;
	const want = process.argv[2];
	if (want !== undefined) {
		which = Number(want);
		if (Number.isNaN(which)) {
			which = names.indexOf(want);
			if (which < 0) {
				console.error('no module ' + want);
				process.exit(1);
			}
		}
	}
	const contained = process.argv[3] !== undefined ? Number(process.argv[3]) : 0;
	console.log('modules: ' + names.join(', '));
	console.log('running: ' + names[which] + ' (contained=' + contained + ')');
	const rc = ex.disvm_start(which, contained);
	let msg = '';
	for (let q = ex.disvm_exitmsg(); u8(q, 1)[0]; q++)
		msg += String.fromCharCode(u8(q, 1)[0]);
	console.log('exit: rc=' + rc + (msg ? ' ' + msg : ''));
}).catch(e => {
	console.error(e.message || e);
	process.exit(1);
});
