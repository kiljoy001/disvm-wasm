#!/usr/bin/env node
/*
 * Scripted browser check for the demo.
 *
 * Starts serve.py, launches the parked headless Chromium, drives it
 * over CDP, prints the count before and after real button clicks, and
 * checks that the adapted applet has no page paths in it.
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

function sleep(ms) { return new Promise(r => setTimeout(r, ms)); }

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
		await waitFor(async () => evaluate('window.__dis && window.__dis.requests() > 0'), 15000);
		await sleep(300);

		const initial = await evaluate('window.__dis.count()');
		console.log('initial count: ' + initial);

		await send('Runtime.evaluate', { expression: "document.getElementById('inc').click()" });
		await sleep(300);
		const after1 = await evaluate('window.__dis.count()');
		console.log('after click:   ' + after1);

		await send('Runtime.evaluate', { expression: "document.getElementById('inc').click()" });
		await sleep(300);
		const after2 = await evaluate('window.__dis.count()');
		console.log('after click:   ' + after2);

		const status = await evaluate('window.__dis.status()');
		console.log('status:        ' + status);
		if (errors.length)
			console.log('console errors: ' + errors.join(' | '));

		const applet = fs.readFileSync(path.join(root, 'util/wasm/appl/domcount_ui.b'), 'utf8');
		console.log('applet names /dom: ' + /\/dom\//.test(applet));
		const dis = fs.readFileSync(path.join(root, 'util/wasm/modules/domcount_ui.dis'));
		console.log('binary has /dom/: ' + dis.includes(Buffer.from('/dom/')));

		if (initial !== '0' || after1 !== '1' || after2 !== '2')
			process.exitCode = 1;
		ws.close();
	} finally {
		browser.kill('SIGKILL');
		server.kill('SIGTERM');
	}
}

main().catch(e => { console.error(e); process.exit(1); });
