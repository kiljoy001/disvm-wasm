/*
 * Kernel worker: loads kernel.wasm, owns the proc table and the run
 * token, and implements the SAB transport.
 *
 * The kernel never reads a proc's linear memory.  It reads the proc's
 * shm SAB into its own buffer and acts on that.
 *
 * A proc that holds the token and neither yields nor traps within
 * QUANTUM_MS is declared dead and the page is asked to terminate its
 * worker.  That is the only preemption available: a wasm worker cannot
 * be interrupted from another worker.
 */
'use strict';

const isNode = typeof process !== 'undefined' &&
	process.versions && process.versions.node;
let send, onmsg;
if (isNode) {
	const { parentPort } = require('worker_threads');
	send = (m) => parentPort.postMessage(m);
	onmsg = (f) => parentPort.on('message', f);
} else {
	send = (m) => self.postMessage(m);
	onmsg = (f) => { self.onmessage = (e) => f(e.data); };
}

const KOP_EXIT = 2, KOP_YIELD = 3;
const Pdead = 3;
const QUANTUM_MS = 3000;

let kex, kmem;
const procs = new Map();
const pendingReady = new Set();
const deadIds = new Set();
let ctl = null;
let expected = 1;
let started = false;
let ended = false;
let runTimer = null;
let runId = -1;

async function bytesAt(path) {
	if (isNode)
		return require('fs').readFileSync(path);
	const r = await fetch(path);
	return r.arrayBuffer();
}

function mem8(ptr, len) {
	return new Uint8Array(kmem.buffer, ptr, len);
}

function clearRun() {
	if (runTimer !== null) {
		clearTimeout(runTimer);
		runTimer = null;
	}
	runId = -1;
}

function allDead() {
	if (procs.size === 0)
		return true;
	for (const p of procs.values())
		if (kex.kernel_state(p.id) !== Pdead)
			return false;
	return true;
}

function schedule() {
	if (!started || ended || ctl === null)
		return;
	if (Atomics.load(ctl, 1) !== 0)
		return;
	const id = kex.kernel_tick();
	if (id < 0) {
		clearRun();
		Atomics.store(ctl, 0, 0);
		if (allDead()) {
			ended = true;
			send({ type: 'done' });
		}
		return;
	}
	clearRun();
	Atomics.store(ctl, 0, id + 1);
	Atomics.notify(ctl, 0, procs.size);
	runId = id;
	runTimer = setTimeout(() => expire(id), QUANTUM_MS);
}

function expire(id) {
	if (runId !== id || ended)
		return;
	send({ type: 'kill', id, why: 'quantum expired' });
	markDead(id, 'quantum expired');
}

function markDead(id, why) {
	const p = procs.get(id);
	if (p)
		p.ready = true;
	if (kex) {
		if (kex.kernel_state(id) !== Pdead)
			kex.kernel_syscall(id, KOP_EXIT, -1);
		if (why && why !== 'exited' && why !== 'killed')
			send({ type: 'console', text: `kernel: proc ${id} ${why}\n` });
	}
	clearRun();
	if (ctl !== null)
		Atomics.store(ctl, 1, 0);
	schedule();
}

function adopt(m) {
	if (ctl === null)
		ctl = new Int32Array(m.ctl);
	const p = {
		id: m.id,
		ctl: new Int32Array(m.ctl),
		res: m.res,
		shm: m.shm,
		port: m.port,
		ready: false,
	};
	if (kex.kernel_addproc(m.id) < 0) {
		deadIds.add(m.id);
		send({ type: 'kill', id: m.id, why: 'proc table full' });
		startIfReady();
		return;
	}
	procs.set(m.id, p);
	if (pendingReady.delete(m.id))
		p.ready = true;
	if (isNode)
		p.port.on('message', (m) => handleProc(p, m));
	else
		p.port.onmessage = (e) => handleProc(p, e.data);
	if (deadIds.has(m.id)) {
		p.ready = true;
		markDead(m.id, null);
	}
}

function startIfReady() {
	if (started)
		return;
	if (procs.size + deadIds.size < expected)
		return;
	for (const p of procs.values())
		if (!p.ready)
			return;
	started = true;
	schedule();
}

async function handleParent(m) {
	if (m.type === 'start') {
		expected = m.expected === undefined ? 1 : m.expected;
		if (m.ctl)
			ctl = new Int32Array(m.ctl);
		else
			ctl = new Int32Array(new SharedArrayBuffer(8));
		const bytes = await bytesAt(m.kernelPath);
		const { instance } = await WebAssembly.instantiate(bytes, { env: {
			host_console: (ptr, len) => {
				try {
					const text = new TextDecoder().decode(mem8(ptr, len));
					send({ type: 'console', text });
				} catch (e) {
					send({ type: 'panic',
						text: `console ${ptr} ${len}: ${e}` });
				}
			},
			host_now: () => Date.now() & 0x7fffffff,
			host_panic: (ptr, len) => {
				send({ type: 'panic',
					text: new TextDecoder().decode(mem8(ptr, len)) });
			},
		} });
		kex = instance.exports;
		kmem = kex.memory;
		kex.kernel_init();
		send({ type: 'started' });
		startIfReady();
		return;
	}

	if (!kex)
		return;

	if (m.type === 'adopt') {
		adopt(m);
		return;
	}

	if (m.type === 'died') {
		if (!procs.has(m.id))
			deadIds.add(m.id);
		markDead(m.id, m.why || null);
		return;
	}
}

/*
 * Only ready/syscall/yield/exit arrive on a proc port, and the id is
 * taken from the adopted port, not from the message: a proc cannot act
 * for another proc.
 */
function handleProc(p, m) {
	if (m.id !== p.id)
		return;
	if (m.type === 'ready') {
		p.ready = true;
		startIfReady();
		return;
	}
	if (m.type !== 'syscall' && m.type !== 'yield' && m.type !== 'exit')
		return;

	clearRun();
	if (kex.kernel_state(p.id) === Pdead) {
		Atomics.store(ctl, 1, 0);
		schedule();
		return;
	}

	if (m.type === 'syscall') {
		const len = Math.min(m.len || 0, 65536);
		const ptr = kex.kernel_buf();
		if (len > 0)
			mem8(ptr, len).set(new Uint8Array(p.shm, 0, len));
		const result = kex.kernel_syscall(p.id, m.op, len);
		const r = new Int32Array(p.res);
		Atomics.store(r, 0, m.seq);
		Atomics.store(r, 1, 0);
		Atomics.store(r, 2, result);
		Atomics.store(r, 3, len);
		Atomics.store(ctl, 1, 0);
		Atomics.notify(r, 0);
		schedule();
		return;
	}

	if (m.type === 'yield') {
		kex.kernel_syscall(p.id, KOP_YIELD, 0);
		Atomics.store(ctl, 1, 0);
		schedule();
		return;
	}

	if (m.type === 'exit') {
		const code = m.code || 0;
		kex.kernel_syscall(p.id, KOP_EXIT, code);
		Atomics.store(ctl, 1, 0);
		send({ type: 'exitcode', id: p.id, code });
		send({ type: 'kill', id: p.id, why: 'exited' });
		schedule();
		return;
	}
}

onmsg(handleParent);
