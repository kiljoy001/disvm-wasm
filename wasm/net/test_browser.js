#!/usr/bin/env node
/*
 * Click the drawn button in a real headless Chromium and confirm the
 * applet saw it.  The wasm runs in the host process, so this browser is
 * just one client of the same namespace a Plan 9 mount uses.
 *
 *   node wasm/net/test_browser.js [http://127.0.0.1:8767/]
 *   SHOT=/tmp/x.png node wasm/net/test_browser.js
 */
'use strict';

const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const os = require('os');

const url = process.argv[2] || 'http://127.0.0.1:8767/';
const chrome = process.env.CHROME ||
	path.join(os.homedir(),
		'.cache/ms-playwright/chromium_headless_shell-1243/chrome-headless-shell-linux64/chrome-headless-shell');
const debug = 9224;
const sleep = (ms) => new Promise(r => setTimeout(r, ms));

async function waitFor(fn, ms) {
	const end = Date.now() + ms;
	while (Date.now() < end) {
		try { const v = await fn(); if (v) return v; } catch (e) {}
		await sleep(100);
	}
	throw new Error('timeout');
}

async function main() {
	const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'backplane-chrome-'));
	const browser = spawn(chrome, [
		'--headless=new', '--no-sandbox', '--disable-gpu',
		'--remote-debugging-port=' + debug,
		'--user-data-dir=' + profile,
		'about:blank',
	], { stdio: ['ignore', 'ignore', 'pipe'] });

	try {
		await waitFor(async () => (await fetch(`http://127.0.0.1:${debug}/json/version`)).ok, 8000);
		const tab = await (await fetch(`http://127.0.0.1:${debug}/json/new?${encodeURIComponent(url)}`,
			{ method: 'PUT' })).json();
		const ws = new WebSocket(tab.webSocketDebuggerUrl);
		const pending = new Map();
		let id = 0;
		ws.onmessage = (e) => {
			const m = JSON.parse(e.data);
			if (m.id && pending.has(m.id)) {
				const { resolve, reject } = pending.get(m.id);
				pending.delete(m.id);
				m.error ? reject(new Error(JSON.stringify(m.error))) : resolve(m.result);
			}
		};
		await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
		const send = (method, params) => new Promise((resolve, reject) => {
			const n = ++id;
			pending.set(n, { resolve, reject });
			ws.send(JSON.stringify({ id: n, method, params: params || {} }));
		});
		const evaluate = async (expr) => {
			const r = await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true });
			return r.result.value;
		};

		await send('Runtime.enable');
		await send('Page.enable');
		await waitFor(async () => (await evaluate("document.getElementById('log').textContent")).includes('count'), 15000);

		const lines = async () => (await evaluate("document.getElementById('log').textContent"))
			.split('\n').filter(Boolean);
		const count = async () => {
			const l = await lines();
			const n = l.reverse().find(s => s.startsWith('count '));
			return n ? n.slice(6) : '';
		};
		const before = await count();
		console.log('count: ' + before);

		if (process.env.NOCLICK) {
			if (process.env.SHOT) {
				const s0 = await send('Page.captureScreenshot', { format: 'png' });
				fs.writeFileSync(process.env.SHOT, Buffer.from(s0.data, 'base64'));
			}
			ws.close();
			return;
		}

		const r = await evaluate("(()=>{const b=document.getElementById('screen').getBoundingClientRect();return {x:b.left,y:b.top,w:b.width,h:b.height}})()");
		const bx = r.x + 244 * r.w / 320;
		const by = r.y + 90 * r.h / 180;

		await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: bx, y: by, button: 'left', buttons: 1, clickCount: 1 });
		await sleep(80);
		await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: bx, y: by, button: 'left', buttons: 0, clickCount: 1 });
		await waitFor(async () => (await count()) !== before, 5000);
		console.log('after click:  ' + await count());

		if (process.env.SHOT) {
			const shot = await send('Page.captureScreenshot', { format: 'png' });
			fs.writeFileSync(process.env.SHOT, Buffer.from(shot.data, 'base64'));
		}
		ws.close();
	} finally {
		browser.kill('SIGKILL');
	}
}

main().catch(e => { console.error(e.stack || e); process.exit(1); });
