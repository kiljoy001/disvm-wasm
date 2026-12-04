/*
 * The page's half of the bridge: the DOM 9P server, the worker, and
 * the shared request/response ring.
 *
 * The worker runs the wasm interpreter and blocks in Atomics.wait when
 * the applet reads an event file.  The page stays live, so the button
 * and the DOM server keep working while the VM is parked.
 */
'use strict';

const REQ_OFF = 0, REQ_CAP = 8192;
const RESP_OFF = 32768, RESP_CAP = 65536;
const ctl = new Int32Array(new SharedArrayBuffer(64));
const data = new Uint8Array(new SharedArrayBuffer(RESP_OFF + RESP_CAP));

const server = createDom9P();
const countEl = document.getElementById('count');
const statusEl = document.getElementById('status');
const logEl = document.getElementById('log');
let requests = 0;

function showText() {
	countEl.textContent = server.text;
}
function status(s) {
	statusEl.textContent = s;
}
function log(s) {
	logEl.textContent += s + '\n';
}

const worker = new Worker('worker.js');
worker.postMessage({ type: 'init', ctl, data, module: 'domcount_ui.dis', contained: 1 });

worker.onmessage = (e) => {
	const m = e.data;
	if (m.type === 'serve') {
		if (Atomics.load(ctl, 0) !== 1)
			return;
		const n = Atomics.load(ctl, 1);
		const req = data.slice(REQ_OFF, REQ_OFF + n);
		requests++;
		if (requests === 1)
			status('applet running');
		server.handle(req, send);
		showText();
	} else if (m.type === 'console') {
		log(m.text);
	} else if (m.type === 'status') {
		status(m.text);
	} else if (m.type === 'done') {
		status('applet exited');
	}
};

function send(reply) {
	data.set(reply, RESP_OFF);
	Atomics.store(ctl, 2, reply.length);
	Atomics.store(ctl, 0, 2);
	Atomics.notify(ctl, 0);
}

document.getElementById('inc').addEventListener('click', () => {
	server.click();
	showText();
});

/* a small hook for a scripted browser check; not used by the page */
window.__dis = {
	count: () => server.text,
	click: () => { server.click(); showText(); },
	status: () => statusEl.textContent,
	requests: () => requests,
};
