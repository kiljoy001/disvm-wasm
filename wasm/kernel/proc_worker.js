/*
 * Proc worker: one wasm instance, one private linear memory, one
 * MessagePort back to the kernel.  Inputs and outputs cross in shm;
 * the kernel never sees this memory.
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

const KOP_PRINT = 1, KOP_EXIT = 2, KOP_YIELD = 3;

let id, mode, ctl, res, shm, memory, ex, port;
let seq = 0;

function mem8() {
	return new Uint8Array(memory.buffer);
}

function waitToken() {
	while (Atomics.load(ctl, 0) !== id + 1)
		Atomics.wait(ctl, 0, Atomics.load(ctl, 0));
}

function release() {
	Atomics.store(ctl, 1, 1);
	Atomics.store(ctl, 0, 0);
	Atomics.notify(ctl, 0);
}

function host_syscall(op, a0, a1, a2, a3) {
	let len = 0;
	if (op === KOP_PRINT)
		len = Math.min(a1 >>> 0, shm.byteLength);
	const out = new Uint8Array(shm);
	if (len > 0) {
		try {
			out.set(new Uint8Array(memory.buffer, a0 >>> 0, len), 0);
		} catch (e) {
			send({ type: 'error', text: `copy ${a0} ${len} mem ${memory.buffer.byteLength}: ${e}` });
			throw e;
		}
	}

	seq++;
	const myseq = seq;
	release();
	port.postMessage({ type: 'syscall', id, seq: myseq, op, len });

	while (Atomics.load(new Int32Array(res), 0) !== myseq)
		Atomics.wait(new Int32Array(res), 0,
			Atomics.load(new Int32Array(res), 0));

	const r = new Int32Array(res);
	const status = Atomics.load(r, 1);
	const result = Atomics.load(r, 2);
	waitToken();
	return status < 0 ? status : result;
}

function host_yield() {
	release();
	port.postMessage({ type: 'yield', id });
	waitToken();
}

function host_exit(code) {
	release();
	port.postMessage({ type: 'exit', id, code });
	for (;;)
		Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0);
}

async function bytesAt(path) {
	if (isNode)
		return require('fs').readFileSync(path);
	const r = await fetch(path);
	return r.arrayBuffer();
}

onmsg(async (m) => {
	if (m.type !== 'start')
		return;
	id = m.id;
	mode = m.mode || 0;
	ctl = new Int32Array(m.ctl);
	res = m.res;
	shm = m.shm;
	port = m.port;

	/* The proc's memory is private to this worker. */
	memory = new WebAssembly.Memory({ initial: 32, maximum: 256 });

	const bytes = await bytesAt(m.wasmPath);
	const { instance } = await WebAssembly.instantiate(bytes, { env: {
		memory,
		host_syscall,
		host_yield,
		host_exit,
	} });
	ex = instance.exports;

	port.postMessage({ type: 'ready', id });
	waitToken();
	ex.proc_main(id | (mode << 8));
	host_exit(0);
});
