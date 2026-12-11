#!/usr/bin/env node
/*
 * Headless browser check for the kernel/proc prototype.
 *
 * Starts serve.py, loads demo/index.html in headless Chromium, and
 * reads the page log until both procs have printed and exited.
 */
'use strict';

const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const os = require('os');

const HERE = __dirname;
const chrome = process.env.CHROME ||
	path.join(os.homedir(), '.cache/ms-playwright/chromium_headless_shell-1243/chrome-headless-shell-linux64/chrome-headless-shell');
const port = 8792, debug = 9224;

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function waitFor(fn, ms) {
	const end = Date.now() + ms;
	while (Date.now() < end) {
		try {
			const v = await fn();
			if (v) return v;
		} catch (e) {}
		await sleep(100);
	}
	throw new Error('timeout');
}

async function main() {
	const server = spawn('python3', [path.join(HERE, 'serve.py'), String(port)], {
		env: Object.assign({}, process.env, { QUIET: '1' }),
		stdio: ['ignore', 'pipe', 'pipe'],
	});
	const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'wasm-kernel-'));
	const browser = spawn(chrome, [
		'--headless=new', '--no-sandbox', '--disable-gpu',
		'--remote-debugging-port=' + debug,
		'--user-data-dir=' + profile,
		'about:blank',
	], { stdio: ['ignore', 'ignore', 'pipe'] });

	try {
		await waitFor(async () =>
			(await fetch(`http://127.0.0.1:${debug}/json/version`)).ok, 8000);
		await waitFor(async () =>
			(await fetch(`http://127.0.0.1:${port}/`)).ok, 8000);
		const url = `http://127.0.0.1:${port}/wasm/kernel/demo/index.html`;
		const tab = await (await fetch(
			`http://127.0.0.1:${debug}/json/new?${url}`,
			{ method: 'PUT' })).json();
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
			}
		};
		await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
		const send = (method, params) => new Promise((resolve, reject) => {
			const n = ++id;
			pending.set(n, { resolve, reject });
			ws.send(JSON.stringify({ id: n, method, params: params || {} }));
		});
		const evaluate = async (expr) => {
			const r = await send('Runtime.evaluate', {
				expression: expr, returnByValue: true, awaitPromise: true });
			return r.result.value;
		};

		await send('Runtime.enable');
		await send('Page.enable');
		ws.addEventListener('message', (e) => {
			const m = JSON.parse(e.data);
			if (m.method === 'Runtime.consoleAPICalled')
				console.log('console:', m.params.args.map(a => a.value).join(' '));
			if (m.method === 'Runtime.exceptionThrown')
				console.log('exception:', JSON.stringify(m.params.exceptionDetails));
		});
		try {
			await waitFor(async () =>
				(await evaluate("document.getElementById('log').textContent")).includes('done'), 15000);
		} catch (e) {
			console.log('log so far:',
				await evaluate("document.getElementById('log').textContent"));
			console.log('errors:', errors.join(' | '));
			throw e;
		}

		const out = await evaluate("document.getElementById('log').textContent");
		console.log(out);
		const n0 = (out.match(/proc 0: hello/g) || []).length;
		const n1 = (out.match(/proc 1: hello/g) || []).length;
		if (errors.length)
			console.log('console errors: ' + errors.join(' | '));
		if (n0 !== 3 || n1 !== 3)
			throw new Error(`bad counts: proc 0=${n0}, proc 1=${n1}`);
		console.log(`browser ok: proc 0=${n0}, proc 1=${n1}`);
		ws.close();
	} finally {
		browser.kill('SIGKILL');
		server.kill('SIGTERM');
	}
}

main().catch((e) => { console.error(e); process.exit(1); });
