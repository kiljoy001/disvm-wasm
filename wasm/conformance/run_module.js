#!/usr/bin/env node
/*
 * Quiet single-module runner for the C DisVM conformance suite.
 *
 *   WASM=build/wasm-conformance/disvm.wasm EXIT_OUT=/tmp/exit.json \
 *     node wasm/conformance/run_module.js boundstest32.dis 0
 *
 * The application's console output is written verbatim to stdout; the VM
 * exit code and exit message are written as JSON to EXIT_OUT when set.
 */
'use strict';

const fs = require('fs');

if (!process.env.WASM) {
	console.error('WASM is required');
	process.exit(1);
}
const bytes = fs.readFileSync(process.env.WASM);
let memory;

function u8(ptr, n) {
	return new Uint8Array(memory.buffer, ptr, n);
}

function cstr(ptr) {
	let s = '';
	for (let p = ptr; u8(p, 1)[0]; p++)
		s += String.fromCharCode(u8(p, 1)[0]);
	return s;
}

const imports = {
	env: {
		host_flush: () => {},
		host_console: (p, n) => {
			if (!process.env.FUZZ_QUIET)
				process.stdout.write(Buffer.from(u8(p, n)));
		},
		host_event_read: () => { throw new Error('module reads input; not supported here'); },
		host_millisec: () => 0,
		host_sleep: () => {},
		host_yield: () => {},
	},
};

WebAssembly.instantiate(bytes, imports).then(({ instance }) => {
	memory = instance.exports.memory;
	const ex = instance.exports;
	const names = [];
	for (let i = 0; i < ex.disvm_nmodules(); i++)
		names.push(cstr(ex.disvm_modname(i)));
	const want = process.argv[2];
	let which = 0;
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
	const budget = Number(process.argv[4] || process.env.BUDGET || 0);
	if (budget > 0 && ex.disvm_set_instruction_budget)
		ex.disvm_set_instruction_budget(budget);
	const rc = ex.disvm_start(which, contained);
	const msg = cstr(ex.disvm_exitmsg());
	if (process.env.EXIT_OUT)
		fs.writeFileSync(process.env.EXIT_OUT, JSON.stringify({ rc, msg }));
}).catch(e => {
	console.error(e.stack || e.message || e);
	process.exit(1);
});
