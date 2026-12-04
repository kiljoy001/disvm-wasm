#!/usr/bin/env node
/*
 * Scripted browser check for the canvas demo.
 *
 * Starts serve.py, launches headless Chromium, clicks the drawn button
 * with real CDP mouse events, and reads the applet's console lines.
 */
'use strict';

const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const os = require('os');

const root = path.resolve(__dirname, '../../..');
const chrome = process.env.CHROME ||
	path.join(os.homedir(), '.cache/ms-playwright/chromium_headless_shell-1243/chrome-headless-shell-linux64/chrome-headless-shell');
const port = 8791, debug = 9223;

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
	const server = spawn('python3', [path.join(__dirname, 'serve.py'), String(port)], {
		env: Object.assign({}, process.env, { QUIET: '1' }),
		stdio: ['ignore', 'pipe', 'pipe'],
	});
	const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'disvm-chrome-'));
	const browser = spawn(chrome, [
		'--headless=new', '--no-sandbox', '--disable-gpu',
		'--remote-debugging-port=' + debug,
		'--user-data-dir=' + profile,
		'about:blank',
	], { stdio: ['ignore', 'ignore', 'pipe'] });

	try {
		await waitFor(async () => (await fetch(`http://127.0.0.1:${debug}/json/version`)).ok, 8000);
		await waitFor(async () => (await fetch(`http://127.0.0.1:${port}/`)).ok, 8000);
		const tab = await (await fetch(`http://127.0.0.1:${debug}/json/new?http://127.0.0.1:${port}/`, { method: 'PUT' })).json();
		const ws = new WebSocket(tab.webSocketDebuggerUrl);
		const pending = new Map();
		let id = 0;
		const errors = [];
		ws.onmessage = (e) => {
			const m = JSON.parse(e.data);
			if (m.id && pending.has(m.id)) {
				const { resolve, reject } = pending.get(m.id);
				pending.delete(m.id);
				m.error ? reject(new Error(JSON.stringify(m.error))) : resolve(m.result);
			} else if (m.method === 'Runtime.exceptionThrown') {
				errors.push(m.params.exceptionDetails.text || 'exception');
			} else if (m.method === 'Runtime.consoleAPICalled' && m.params.type === 'error') {
				errors.push(m.params.args.map(a => a.value).join(' '));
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
		await waitFor(async () => (await evaluate("document.getElementById('log').textContent")).includes('count 0'), 15000);

		const lines = async () => (await evaluate("document.getElementById('log').textContent"))
			.split('\n').filter(Boolean);
		const count = async () => {
			const l = await lines();
			const n = l.reverse().find(s => s.startsWith('count '));
			return n ? n.slice(6) : '';
		};
		const rect = await evaluate("(()=>{const r=document.getElementById('screen').getBoundingClientRect();return {x:r.left,y:r.top,w:r.width,h:r.height}})()");
		const bx = rect.x + (208 + 36) * rect.w / 320;
		const by = rect.y + (60 + 30) * rect.h / 180;

		console.log('initial count: ' + await count());

		for (let i = 0; i < 2; i++) {
			await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: bx, y: by, button: 'left', buttons: 1, clickCount: 1 });
			await sleep(60);
			await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: bx, y: by, button: 'left', buttons: 0, clickCount: 1 });
			await waitFor(async () => (await count()) === String(i + 1), 5000);
			console.log('after click:   ' + await count());
		}

		const status = (await lines()).slice(-1)[0];
		console.log('status:        ' + status);
		if (process.env.SHOT) {
			const shot = await send('Page.captureScreenshot', { format: 'png' });
			fs.writeFileSync(process.env.SHOT, Buffer.from(shot.data, 'base64'));
		}
		if (errors.length)
			console.log('console errors: ' + errors.join(' | '));

		const applet = fs.readFileSync(path.join(root, 'util/wasm/appl/domcount_ui.b'), 'utf8');
		const firmware = fs.readFileSync(path.join(__dirname, 'firmware.js'), 'utf8');
		console.log('applet names /dom: ' + /\/dom\//.test(applet));
		console.log('firmware names /dom: ' + /\/dom\//.test(firmware));
		console.log('applet names html/body: ' + /html\/body/.test(applet));
		console.log('firmware names html/body: ' + /html\/body/.test(firmware));

		ws.close();
	} finally {
		browser.kill('SIGKILL');
		server.kill('SIGTERM');
	}
}

main().catch(e => { console.error(e); process.exit(1); });
