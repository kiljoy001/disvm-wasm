#!/usr/bin/env node
/*
 * P0 proof and break tests.
 *
 * Each proc has a private linear memory and a per-proc shm SAB.  The
 * kernel copies payloads in and out; it has no pointer to either proc
 * memory.  The tests also run a hang, a trap, a bad pointer, an exit
 * code and a 64 KiB print to make sure one broken proc cannot take the
 * kernel down with it.
 */
'use strict';

const { Worker, MessageChannel } = require('worker_threads');
const path = require('path');

const HERE = __dirname;
const ROOT = path.resolve(HERE, '../..');
const KERNEL_WASM = path.join(ROOT, 'build/wasm-kernel/kernel.wasm');
const PROC_WASM = path.join(ROOT, 'build/wasm-kernel/proc.wasm');

async function run(modes) {
	const ctl = new Int32Array(new SharedArrayBuffer(8));
	const kernel = new Worker(path.join(HERE, 'kernel_worker.js'));
	const workers = new Map();
	const dead = new Set();
	const exits = new Map();
	const text = [];
	let onStarted, onDone, onFail;
	const startedP = new Promise((r) => { onStarted = r; });
	const doneP = new Promise((r) => { onDone = r; });
	const failP = new Promise((_, r) => { onFail = r; });
	let finished = false;

	const timer = setTimeout(() => {
		if (!finished)
			onFail(new Error('timeout'));
	}, 15000);

	function died(id, why) {
		if (dead.has(id))
			return;
		dead.add(id);
		kernel.postMessage({ type: 'died', id, why });
	}

	kernel.on('message', (m) => {
		if (m.type === 'started')
			onStarted();
		else if (m.type === 'console')
			text.push(m.text);
		else if (m.type === 'panic')
			onFail(new Error('kernel panic: ' + m.text));
		else if (m.type === 'exitcode')
			exits.set(m.id, m.code);
		else if (m.type === 'kill') {
			const w = workers.get(m.id);
			if (w) {
				w.terminate();
				workers.delete(m.id);
			}
			died(m.id, m.why || 'killed');
		} else if (m.type === 'done') {
			finished = true;
			onDone();
		}
	});
	kernel.on('error', (e) => onFail(new Error('kernel: ' + e.message)));
	kernel.postMessage({
		type: 'start', expected: modes.length, ctl: ctl.buffer,
		kernelPath: KERNEL_WASM,
	});

	await startedP;

	for (let id = 0; id < modes.length; id++) {
		const res = new SharedArrayBuffer(16);
		const shm = new SharedArrayBuffer(65536);
		const { port1, port2 } = new MessageChannel();
		kernel.postMessage({
			type: 'adopt', id, ctl: ctl.buffer, res, shm, port: port1,
		}, [port1]);

		const w = new Worker(path.join(HERE, 'proc_worker.js'));
		workers.set(id, w);
		w.on('error', (e) => died(id, 'worker error: ' + e.message));
		w.on('exit', () => died(id, 'worker exited'));
		w.postMessage({
			type: 'start', id, mode: modes[id], ctl: ctl.buffer,
			res, shm, wasmPath: PROC_WASM, port: port2,
		}, [port2]);
	}

	try {
		await Promise.race([doneP, failP]);
	} finally {
		clearTimeout(timer);
		for (const w of workers.values())
			await w.terminate();
		await kernel.terminate();
	}
	return { out: text.join(''), exits };
}

function count(out, who) {
	return (out.match(new RegExp(`proc ${who}: hello`, 'g')) || []).length;
}

function check(name, ok, detail) {
	if (!ok) {
		console.error(`FAIL ${name}: ${detail}`);
		process.exitCode = 1;
	} else {
		console.log(`ok   ${name}`);
	}
}

async function units() {
	const fs = require('fs');
	const bytes = fs.readFileSync(KERNEL_WASM);
	const { instance } = await WebAssembly.instantiate(bytes, { env: {
		host_console: () => {},
		host_now: () => 0,
	} });
	const k = instance.exports;
	k.kernel_init();
	check('kernel_tick on empty', k.kernel_tick() === -1, 'not -1');
	check('reject negative id', k.kernel_addproc(-1) === -1, 'accepted -1');
	check('reject id 99', k.kernel_addproc(99) === -1, 'accepted 99');
	check('accept id 0', k.kernel_addproc(0) === 0, 'refused 0');
}

async function main() {
	await units();
	if (process.env.SCENARIO === 'hang') {
		const r = await run([1, 0]);
		console.log(r.out);
		return;
	}
	const normal = await run([0, 0]);
	if (process.env.VERBOSE)
		console.log(normal.out);
	check('two procs print', count(normal.out, 0) === 3 &&
		count(normal.out, 1) === 3,
		`proc 0=${count(normal.out, 0)} proc 1=${count(normal.out, 1)}`);
	const lines = normal.out.trim().split('\n')
		.filter((s) => /^proc [0-9]: hello$/.test(s));
	check('strict alternation',
		lines.length === 6 && lines.every((s, i) => s.startsWith(`proc ${i % 2}:`)),
		JSON.stringify(lines));

	const hang = await run([1, 0]);
	if (process.env.VERBOSE)
		console.log(hang.out);
	check('hang is killed', /kernel: proc 0 quantum expired/.test(hang.out),
		hang.out.slice(-120));
	check('peer survives hang', count(hang.out, 1) === 3,
		`proc 1=${count(hang.out, 1)}`);

	const trap = await run([2, 0]);
	if (process.env.VERBOSE)
		console.log(trap.out);
	check('trap is contained', /kernel: proc 0/.test(trap.out),
		trap.out.slice(-120));
	check('peer survives trap', count(trap.out, 1) === 3,
		`proc 1=${count(trap.out, 1)}`);

	const badptr = await run([7, 0]);
	if (process.env.VERBOSE)
		console.log(badptr.out);
	check('bad pointer is contained', /kernel: proc 0/.test(badptr.out),
		badptr.out.slice(-120));
	check('peer survives bad pointer', count(badptr.out, 1) === 3 &&
		!/proc 1 quantum expired/.test(badptr.out),
		`proc 1=${count(badptr.out, 1)}`);

	const ex = await run([4, 0]);
	check('exit code recorded', ex.exits.get(0) === 42,
		`got ${ex.exits.get(0)}`);
	check('peer survives exit', count(ex.out, 1) === 3,
		`proc 1=${count(ex.out, 1)}`);

	const none = await run([]);
	check('no procs means done', none.out === '', JSON.stringify(none.out));

	const many = await run(new Array(9).fill(0));
	if (process.env.VERBOSE)
		console.log(many.out);
	const printed = (many.out.match(/proc [0-9]: hello/g) || []).length;
	check('ninth proc is refused', !/proc 8: hello/.test(many.out) &&
		printed === 24, `printed ${printed}`);
	check('eight procs survive', printed === 24, `printed ${printed}`);

	const flood = await run([5, 0]);
	check('syscall flood does not starve peer', count(flood.out, 1) === 3,
		`proc 1=${count(flood.out, 1)}`);

	const zero = await run([6, 0]);
	check('zero-length print survives', count(zero.out, 1) === 3,
		`proc 1=${count(zero.out, 1)}`);

	const big = await run([3, 0]);
	check('64 KiB print survives', big.out.includes('A'.repeat(1000)),
		`length ${big.out.length}`);
	check('peer survives big print', count(big.out, 1) === 3,
		`proc 1=${count(big.out, 1)}`);

	if (process.exitCode)
		console.error('break tests failed');
	else
		console.log('all break tests passed');
}

main().catch((e) => { console.error(e); process.exit(1); });
