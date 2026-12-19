#!/usr/bin/env node
/*
 * Execute one mutated .dis image in the conformance wasm under a budget.
 * Writes {status, rc, msg, limit} to EXIT_OUT; a wasm trap exits nonzero.
 */
'use strict';

const fs = require('fs');

if (!process.env.WASM || process.argv[2] === undefined) {
	console.error('usage: WASM=... node wasm/fuzz_exec_runner.js input.dis [budget]');
	process.exit(1);
}
const input = fs.readFileSync(process.argv[2]);
const budget = Number(process.argv[3] || 0);
const exitOut = process.env.EXIT_OUT;
const bytes = fs.readFileSync(process.env.WASM);
let memory;

function u8(ptr, n) {
	return new Uint8Array(memory.buffer, ptr, n);
}
function cstr(ptr) {
	let s = '';
	for (let p = ptr; p < memory.buffer.byteLength; p++) {
		const c = u8(p, 1)[0];
		if (!c) break;
		s += String.fromCharCode(c);
		if (s.length > 256) break;
	}
	return s;
}
function finish(obj) {
	if (exitOut)
		fs.writeFileSync(exitOut, JSON.stringify(obj));
}

const imports = {
	env: {
		host_flush: () => {},
		host_console: (p, n) => {
			if (process.env.SHOW_CONSOLE === '1')
				process.stdout.write(Buffer.from(u8(p, n)));
		},
		host_event_read: () => 0,
		host_millisec: () => 0,
		host_sleep: () => {},
		host_yield: () => {},
	},
};

WebAssembly.instantiate(bytes, imports).then(({ instance }) => {
	memory = instance.exports.memory;
	const ex = instance.exports;
	const buf = ex.disvm_fuzz_buffer();
	const cap = ex.disvm_fuzz_capacity();
	if (input.length > cap) {
		finish({ status: 'oversize', rc: -2, msg: 'input too large' });
		return;
	}
	u8(buf, input.length).set(input);
	const parsed = ex.disvm_fuzz_parse(input.length);
	if (parsed !== 0) {
		finish({ status: 'rejected', rc: parsed, msg: cstr(ex.disvm_fuzz_error()) });
		return;
	}
	if (budget > 0 && ex.disvm_set_instruction_budget)
		ex.disvm_set_instruction_budget(budget);
	const rc = ex.disvm_start_blob(input.length);
	finish({
		status: 'ran',
		rc,
		msg: cstr(ex.disvm_exitmsg()),
		limit: ex.disvm_limit_hit ? ex.disvm_limit_hit() : 0,
	});
}).catch(e => {
	console.error(e.stack || e.message || e);
	process.exit(1);
});
