#!/usr/bin/env node
/*
 * Structure-aware loader fuzzing for the wasm32 C DisVM.
 *
 *   node wasm/fuzz_loader.js [iterations] [seed]
 *
 * Mutates valid .dis seeds from wasm/conformance/mods (plus random inputs)
 * and calls the wasm-local parsemod through disvm_fuzz_parse().  Any trap
 * or unexpected return is reported with a saved reproducer.
 */
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = path.resolve(__dirname, '..');
const WASM = process.env.WASM || path.join(ROOT, 'build/wasm-fuzz/disvm.wasm');
const SEED_DIR = process.env.SEEDS || path.join(ROOT, 'wasm/conformance/mods');
const OUT_DIR = process.env.FUZZ_OUT || path.join(ROOT, 'build/wasm-fuzz');

function parseArgs() {
	const a = process.argv.slice(2);
	let iterations = 2000;
	let seed = 0x5eed1234;
	const rest = [];
	for (let i = 0; i < a.length; i++) {
		if (a[i] === '--iterations' || a[i] === '-n') iterations = Number(a[++i]);
		else if (a[i] === '--seed' || a[i] === '-s') seed = Number(a[++i]) >>> 0;
		else if (a[i] === '--wasm') return { wasm: a[++i], iterations, seed };
		else rest.push(a[i]);
	}
	if (rest.length > 0) iterations = Number(rest[0]);
	if (rest.length > 1) seed = Number(rest[1]) >>> 0;
	return {
		wasm: WASM,
		iterations: Number.isFinite(iterations) ? iterations : 2000,
		seed: Number.isFinite(seed) ? seed >>> 0 : 0x5eed1234,
	};
}

const opts = parseArgs();
let rngState = opts.seed >>> 0;
function rnd() {
	// xorshift32
	rngState ^= rngState << 13;
	rngState ^= rngState >>> 17;
	rngState ^= rngState << 5;
	return rngState >>> 0;
}
function rndInt(n) {
	return n <= 0 ? 0 : rnd() % n;
}
function pick(a) {
	return a[rndInt(a.length)];
}

const EDGES = [0, 1, 0x7fffffff, 0x80000000, 0xffffffff, 0x0000ffff, 0xffff0000];

function mutate(base) {
	if (base.length === 0) {
		const out = Buffer.alloc(rndInt(256));
		for (let i = 0; i < out.length; i++) out[i] = rnd() & 0xff;
		return out;
	}
	let b = Buffer.from(base);
	const ops = 1 + rndInt(6);
	for (let k = 0; k < ops; k++) {
		const typ = rndInt(10);
		if (typ === 0) { // bit flip
			const i = rndInt(b.length);
			b[i] ^= 1 << rndInt(8);
		} else if (typ === 1) { // byte overwrite
			b[rndInt(b.length)] = rnd() & 0xff;
		} else if (typ === 2) { // 4-byte BE edge word
			if (b.length >= 4) {
				const i = rndInt(b.length - 3);
				b.writeUInt32BE(EDGES[rndInt(EDGES.length)] >>> 0, i);
			} else {
				b[rndInt(b.length)] = rnd() & 0xff;
			}
		} else if (typ === 3) { // truncate
			b = b.subarray(0, rndInt(b.length + 1));
		} else if (typ === 4) { // append random bytes
			const n = 1 + rndInt(32);
			const ext = Buffer.alloc(n);
			for (let i = 0; i < n; i++) ext[i] = rnd() & 0xff;
			b = Buffer.concat([b, ext]);
		} else if (typ === 5) { // zero a range
			const i = rndInt(b.length);
			const n = Math.min(b.length - i, 1 + rndInt(16));
			b.fill(0, i, i + n);
		} else if (typ === 6) { // insert random bytes
			const at = rndInt(b.length + 1);
			const n = 1 + rndInt(16);
			const ins = Buffer.alloc(n);
			for (let i = 0; i < n; i++) ins[i] = rnd() & 0xff;
			b = Buffer.concat([b.subarray(0, at), ins, b.subarray(at)]);
		} else if (typ === 7) { // duplicate a chunk
			const i = rndInt(b.length);
			const n = Math.min(b.length - i, 1 + rndInt(32));
			b = Buffer.concat([b, b.subarray(i, i + n)]);
		} else if (typ === 8) { // replace range with edge bytes
			const i = rndInt(b.length);
			const n = Math.min(b.length - i, 1 + rndInt(8));
			for (let j = 0; j < n; j++) b[i + j] = rnd() & 0xff;
		} else { // random whole buffer occasionally
			const n = rndInt(Math.min(b.length + 32, 512));
			const r = Buffer.alloc(n);
			for (let i = 0; i < n; i++) r[i] = rnd() & 0xff;
			b = r;
		}
	}
	return b;
}

function cstr(memory, ptr) {
	let s = '';
	for (let p = ptr; p < memory.buffer.byteLength; p++) {
		const c = new Uint8Array(memory.buffer, p, 1)[0];
		if (!c) break;
		s += String.fromCharCode(c);
		if (s.length > 256) break;
	}
	return s;
}

async function main() {
	const seeds = fs.readdirSync(SEED_DIR).filter((f) => f.endsWith('.dis')).sort()
		.map((f) => ({ name: f, data: fs.readFileSync(path.join(SEED_DIR, f)) }));
	if (seeds.length === 0) {
		console.error('no .dis seeds in ' + SEED_DIR);
		process.exit(1);
	}
	const bytes = fs.readFileSync(opts.wasm);
	let memory;
	const imports = {
		env: {
			host_flush: () => {},
			host_console: () => {},
			host_event_read: () => 0,
			host_millisec: () => 0,
			host_sleep: () => {},
			host_yield: () => {},
		},
	};
	let instance;
	try {
		instance = (await WebAssembly.instantiate(bytes, imports)).instance;
	} catch (e) {
		console.error('instantiate failed: ' + (e.stack || e));
		process.exit(1);
	}
	const ex = instance.exports;
	memory = ex.memory;
	const buf = ex.disvm_fuzz_buffer();
	const cap = ex.disvm_fuzz_capacity();

	function saveCrash(input, why, i) {
		fs.mkdirSync(OUT_DIR, { recursive: true });
		const file = path.join(OUT_DIR, `crash-${opts.seed}-${i}.dis`);
		fs.writeFileSync(file, input);
		console.error(`CRASH iter=${i} seed=${opts.seed} status=${why} len=${input.length} file=${file}`);
	}

	// First verify all unmodified seeds go through the parser cleanly.
	let valid = 0, rejected = 0;
	for (const s of seeds) {
		new Uint8Array(memory.buffer, buf, s.data.length).set(s.data);
		let rc;
		try {
			rc = ex.disvm_fuzz_parse(s.data.length);
		} catch (e) {
			saveCrash(s.data, 'seed trap: ' + (e.message || e), -1);
			process.exit(1);
		}
		const outPath = path.join(ROOT, 'wasm/conformance/expected',
			s.name.replace(/\.dis$/, '.out'));
		const isMalformed = fs.existsSync(outPath) &&
			fs.readFileSync(outPath, 'utf8').startsWith('disvm: panic: loading');
		if (isMalformed && rc === 0) {
			console.error(`seed ${s.name} unexpectedly accepted`);
			process.exit(1);
		}
		if (!isMalformed && rc !== 0) {
			saveCrash(s.data, `seed rejected: ${cstr(memory, ex.disvm_fuzz_error())}`, -1);
			process.exit(1);
		}
		if (rc === 0) valid++;
		else rejected++;
	}
	console.log(`seeds: ${seeds.length} (${valid} valid, ${rejected} rejected)`);

	let accepted = 0, rejectedCount = 0;
	for (let i = 0; i < opts.iterations; i++) {
		let input;
		if ((i & 31) === 0) {
			const n = rndInt(1024);
			input = Buffer.alloc(n);
			for (let j = 0; j < n; j++) input[j] = rnd() & 0xff;
		} else {
			const s = pick(seeds);
			input = mutate(s.data);
		}
		if (input.length > cap) input = input.subarray(0, cap);
		new Uint8Array(memory.buffer, buf, input.length).set(input);
		memory = ex.memory;
		let rc;
		try {
			rc = ex.disvm_fuzz_parse(input.length);
		} catch (e) {
			saveCrash(input, 'trap: ' + (e.message || e), i);
			process.exit(1);
		}
		if (rc === 0) accepted++;
		else if (rc === 1 || rc === -1) rejectedCount++;
		else {
			saveCrash(input, `bad rc=${rc}`, i);
			process.exit(1);
		}
		if ((i + 1) % 500 === 0)
			process.stdout.write(`. ${i + 1} accepted=${accepted} rejected=${rejectedCount}\n`);
	}
	console.log(`fuzz ok: iterations=${opts.iterations} accepted=${accepted} rejected=${rejectedCount} seed=${opts.seed} memory=${memory.buffer.byteLength}`);
}

main().catch((e) => {
	console.error(e.stack || e);
	process.exit(1);
});
