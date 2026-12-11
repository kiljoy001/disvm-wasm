/*
 * The browser end of the backplane.
 *
 * This is firmware in the same sense as the demo: pixels in, raw events
 * out, no application logic.  The only difference is that the pixels
 * arrive over a socket instead of a SharedArrayBuffer, because the VM
 * now lives in the host process where Plan 9 can reach it.
 */
'use strict';

const canvas = document.getElementById('screen');
const ctx = canvas.getContext('2d');
const log = document.getElementById('log');
const FBW = 320, FBH = 180;
let sock;

function connect() {
	sock = new WebSocket((location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + '/ws');
	sock.binaryType = 'arraybuffer';

	sock.onmessage = (e) => {
		if (typeof e.data === 'string') {
			log.textContent += e.data;
			return;
		}
		const b = new Uint8Array(e.data);
		if (b.length < 4)
			return;
		const w = (b[0] << 8) | b[1];
		const h = (b[2] << 8) | b[3];
		const px = new Uint8ClampedArray(e.data, 4, w * h * 4);
		ctx.putImageData(new ImageData(px, w, h), 0, 0);
	};

	sock.onclose = () => {
		log.textContent += '[disconnected]\n';
		setTimeout(connect, 1000);
	};
	sock.onerror = () => {};
}

function push(type, a, b, c) {
	if (!sock || sock.readyState !== WebSocket.OPEN)
		return;
	sock.send(JSON.stringify({ t: type, x: a, y: b, b: c }));
}

function mouse(e) {
	const r = canvas.getBoundingClientRect();
	const x = Math.floor((e.clientX - r.left) * FBW / r.width);
	const y = Math.floor((e.clientY - r.top) * FBH / r.height);
	push(0, x, y, e.buttons);
}

function key(e, down) {
	const r = e.key.length === 1 ? e.key.codePointAt(0) : 0;
	if (sock && sock.readyState === WebSocket.OPEN)
		sock.send(JSON.stringify({ t: 1, r: r, d: down }));
}

canvas.addEventListener('mousedown', (e) => { canvas.focus(); mouse(e); });
canvas.addEventListener('mouseup', mouse);
canvas.addEventListener('mousemove', mouse);
canvas.addEventListener('keydown', (e) => { e.preventDefault(); key(e, 1); });
canvas.addEventListener('keyup', (e) => { e.preventDefault(); key(e, 0); });
canvas.addEventListener('contextmenu', (e) => e.preventDefault());

canvas.focus();
connect();
