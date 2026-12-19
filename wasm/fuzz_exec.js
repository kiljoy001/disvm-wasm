#!/usr/bin/env node
/*
 * Execution fuzzer for the C DisVM wasm runner.
 *
 * Mutates valid conformance modules (biased to bytecode bytes), parses them,
 * and executes accepted mutations under an instruction budget and per-input
 * timeout.  Any wasm trap, crash, timeout or malformed result is saved as a
 * reproducer and fails the run.
 *
 *   node wasm/fuzz_exec.js --iterations 200 --seed 12345 --budget 200000
 */
'use strict';

const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawnSync } = require('child_process');

const ROOT = path.resolve(__dirname, '..');
const OPTS = {
	iterations: 200,
	seed: 0x5eed1234,
	budget: 200000,
	timeout: 2000,
	wasm: process.env.WASM || path.join(ROOT, 'build/wasm-conformance/disvm.wasm'),
	seeds: process.env.SEEDS || path.join(ROOT, 'wasm/conformance/mods'),
	out: process.env.FUZZ_OUT || path.join(ROOT, 'build/wasm-fuzz'),
};
const args = process.argv.slice(2);
for (let i = 0; i < args.length; i++) {
	if (args[i] === '--iterations') OPTS.iterations = Number(args[++i]);
	else if (args[i] === '--seed') OPTS.seed = Number(args[++i]) >>> 0;
	else if (args[i] === '--budget') OPTS.budget = Number(args[++i]);
	else if (args[i] === '--timeout') OPTS.timeout = Number(args[++i]);
	else if (args[i] === '--wasm') OPTS.wasm = args[++i];
	else { console.error('unknown option: ' + args[i]); process.exit(2); }
}

let rng = OPTS.seed >>> 0;
function rnd() {
	rng ^= rng << 13; rng ^= rng >>> 17; rng ^= rng << 5;
	return rng >>> 0;
}
function rndInt(n) { return n <= 0 ? 0 : rnd() % n; }
function pick(a) { return a[rndInt(a.length)]; }

/* Parse the Dis container enough to find code and data payload ranges. */
function moduleRanges(b) {
	let pos = 0;
	const need = (n) => { if (pos + n > b.length) throw Error('eof'); };
	const op = () => {
		need(1);
		const cp = pos, c = b[cp];
		if ((c & 0xc0) === 0) { pos += 1; return c; }
		if ((c & 0xc0) === 0x40) { pos += 1; return c | ~0x7f; }
		if ((c & 0xc0) === 0x80) { need(2); let v = ((c & 0x3f) << 8) | b[cp + 1]; pos += 2; return c & 0x20 ? v | ~0x3fff : v; }
		need(4);
		let v = ((c & 0x3f) << 24) | (b[cp + 1] << 16) | (b[cp + 2] << 8) | b[cp + 3];
		pos += 4;
		return c & 0x20 ? v | ~0x3fffffff : v;
	};
	const disw = () => {
		need(4);
		const v = b.readUInt32BE(pos);
		pos += 4;
		return v;
	};
	try {
		op(); // magic
		op(); op(); const isize = op();
		const dsize = op(); const hsize = op(); op(); op(); op();
		const codeStart = pos;
		for (let i = 0; i < isize; i++) {
			need(2);
			pos += 2;
			const add = b[pos - 1];
			if ((add & 0xc0) !== 0) op();
			const src = (add >> 3) & 7, dst = add & 7;
			if (src <= 2) op(); else if (src === 4 || src === 5) { op(); op(); }
			if (dst <= 2) op(); else if (dst === 4 || dst === 5) { op(); op(); }
		}
		const codeEnd = pos;
		for (let i = 0; i < hsize; i++) {
			op(); op(); const tnp = op();
			if (tnp < 0 || pos + tnp > b.length) throw Error('type map');
			pos += tnp;
		}
		const dataStart = pos;
		const payloads = [];
		for (;;) {
			need(1);
			const sm = b[pos++];
			if (sm === 0) break;
			const typ = sm >> 4;
			let n = sm & 15;
			if (n === 0) n = op();
			op(); // target offset
			if (n < 0) throw Error('count');
			const p0 = pos;
			let len = 0;
			if (typ === 3 || typ === 1) len = n;
			else if (typ === 2) len = 4 * n;
			else if (typ === 4 || typ === 8) len = 8 * n;
			else if (typ === 5) { disw(); disw(); len = 0; }
			else if (typ === 6) { disw(); len = 0; }
			else if (typ === 7) len = 0;
			else throw Error('record');
			if (p0 + len > b.length) throw Error('payload');
			if (len > 0 && (typ === 4 || typ === 8))
				payloads.push([p0, p0 + len]);
			pos = p0 + len;
		}
		return { codeStart, codeEnd, dataStart, dataEnd: pos, dsize, payloads };
	} catch (e) {
		return null;
	}
}

const EDGES = [0, 1, 0x7fffffff, 0x80000000, 0xffffffff];

function mutate(seedBytes) {
	let b = Buffer.from(seedBytes);
	const r = moduleRanges(seedBytes);
	const n = 1 + rndInt(4);
	for (let k = 0; k < n; k++) {
		if (!r || r.payloads.length === 0) continue;
		const [lo, hi] = pick(r.payloads);
		if (hi <= lo) continue;
		const at = lo + rndInt(hi - lo);
		const kind = rndInt(5);
		if (kind === 0) b[at] ^= 1 << rndInt(8);
		else if (kind === 1) b[at] = rnd() & 0xff;
		else if (kind === 2 && at + 4 <= hi) b.writeUInt32BE(EDGES[rndInt(EDGES.length)], at);
		else if (kind === 3 && at + 2 <= hi) b.writeUInt16BE(rnd() & 0xffff, at);
		else b[at] = (b[at] + 1 + rndInt(255)) & 0xff;
	}
	return b;
}

function main() {
	const expectedDir = path.join(ROOT, 'wasm/conformance/expected');
	const seeds = fs.readdirSync(OPTS.seeds).filter(f => f.endsWith('.dis')).sort()
		.filter(f => !fs.existsSync(path.join(expectedDir, f.replace(/\.dis$/, '.exit'))))
		.map(f => fs.readFileSync(path.join(OPTS.seeds, f)))
		.filter(b => { const r = moduleRanges(b); return r && r.payloads.length > 0; });
	if (!seeds.length) { console.error('no valid seeds'); process.exit(1); }
	fs.mkdirSync(OPTS.out, { recursive: true });
	const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'disvm-execfuzz-'));
	const input = path.join(tmp, 'input.dis');
	const exitFile = path.join(tmp, 'exit.json');
	const runner = path.join(ROOT, 'wasm/fuzz_exec_runner.js');
	let ran = 0, rejected = 0, limited = 0;

	for (let i = 0; i < OPTS.iterations; i++) {
		const data = mutate(pick(seeds));
		fs.writeFileSync(input, data);
		if (fs.existsSync(exitFile)) fs.unlinkSync(exitFile);
		const env = Object.assign({}, process.env, {
			WASM: OPTS.wasm,
			EXIT_OUT: exitFile,
		});
		const r = spawnSync('node', [runner, input, String(OPTS.budget)], {
			env, encoding: 'utf8', timeout: OPTS.timeout, maxBuffer: 1024 * 1024,
		});
		let failure = null;
		let meta = null;
		if (r.error && r.error.code === 'ETIMEDOUT')
			failure = 'timeout after ' + OPTS.timeout + 'ms';
		else if (r.status !== 0)
			failure = 'runner exit ' + r.status + ': ' + (r.stderr || '').trim().split('\n')[0];
		else if (!fs.existsSync(exitFile))
			failure = 'missing exit metadata';
		else {
			try { meta = JSON.parse(fs.readFileSync(exitFile, 'utf8')); }
			catch (e) { failure = 'bad metadata: ' + e.message; }
		}
		if (!failure && meta.status === 'rejected') rejected++;
		else if (!failure && meta.status === 'ran') {
			ran++;
			if (meta.msg === 'instruction budget exceeded') limited++;
			if (meta.rc !== 0) failure = 'unexpected start rc=' + meta.rc;
		} else if (!failure) failure = 'unexpected status ' + JSON.stringify(meta);

		if (failure) {
			const file = path.join(OPTS.out, `exec-crash-${OPTS.seed}-${i}.dis`);
			fs.writeFileSync(file, data);
			console.error(`EXEC CRASH iter=${i} seed=${OPTS.seed} ${failure} file=${file}`);
			try { fs.rmSync(tmp, { recursive: true, force: true }); } catch (e) {}
			process.exit(1);
		}
		if ((i + 1) % 50 === 0)
			process.stdout.write(`. ${i + 1} ran=${ran} rejected=${rejected} limited=${limited}\n`);
	}
	fs.rmSync(tmp, { recursive: true, force: true });
	console.log(`exec fuzz ok: iterations=${OPTS.iterations} ran=${ran} rejected=${rejected} limited=${limited} seed=${OPTS.seed}`);
}

try { main(); } catch (e) { console.error(e.stack || e); process.exit(1); }
