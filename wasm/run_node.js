#!/usr/bin/env node
/*
 * Headless harness: run one embedded Dis module in the wasm runner.
 *
 *   node util/wasm/run_node.js [module-index] [contained]
 *
 * The bridge is synchronous here because Node can serve the 9P server
 * immediately; the browser needs the worker/SharedArrayBuffer version
 * for event reads, which is demo/worker.js.
 */
'use strict';

const fs = require('fs');
const path = require('path');
const createDom9P = require('./dom9p.js');

const wasmPath = process.env.WASM || path.join(__dirname, '../../build/wasm-emu/disvm.wasm');
const bytes = fs.readFileSync(wasmPath);

let server = createDom9P();
if (process.env.BUDGET !== undefined)
	server.setEventBudget(Number(process.env.BUDGET));
let responses = [];
let reqBytes = 0, respBytes = 0;

function copyIn(mem, ptr, n) {
	return new Uint8Array(mem.buffer, ptr, n);
}

function send(reply) {
	responses.push(reply);
	respBytes += reply.length;
}

const imports = {
	env: {
		host_millisec: () => Date.now() & 0x7fffffff,
		host_sleep: () => {},
		host_yield: () => {},
		host_log: (p, n) => process.stderr.write(Buffer.from(copyIn(memory, p, n))),
		host_console: (p, n) => process.stdout.write(Buffer.from(copyIn(memory, p, n))),
		host_9p_write: (p, n) => {
			const req = Uint8Array.from(copyIn(memory, p, n));
			reqBytes += n;
			server.handle(req, send);
			return n;
		},
		host_9p_read: (p, n) => {
			while (responses.length === 0)
				return -1;	/* no async event source in this harness */
			const r = responses[0];
			const take = Math.min(n, r.length);
			copyIn(memory, p, take).set(r.subarray(0, take));
			if (take === r.length)
				responses.shift();
			else
				responses[0] = r.subarray(take);
			return take;
		},
		host_9p_reset: () => { responses = []; },
	},
};

let memory;
WebAssembly.instantiate(bytes, imports).then(({ instance }) => {
	memory = instance.exports.memory;
	const ex = instance.exports;
	const n = ex.disvm_nmodules();
	const names = [];
	for (let i = 0; i < n; i++) {
		const p = ex.disvm_modname(i);
		const u = new Uint8Array(memory.buffer);
		let s = '';
		for (let q = p; u[q]; q++)
			s += String.fromCharCode(u[q]);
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
	const out = ex.disvm_exitmsg();
	let msg = '';
	const u = new Uint8Array(memory.buffer);
	for (let q = out; u[q]; q++)
		msg += String.fromCharCode(u[q]);
	console.log('exit: rc=' + rc + (msg ? ' ' + msg : ''));
	console.log('9P: ' + reqBytes + ' request bytes, ' + respBytes + ' response bytes');
	if (server.text !== undefined)
		console.log('dom text: ' + server.text);
}).catch(e => {
	console.error(e);
	process.exit(1);
});
