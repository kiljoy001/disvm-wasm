#!/usr/bin/env node
/*
 * Run a program under the application profile, without a browser:
 *	run_app.mjs root /dis/prog.dis [args ...]
 * root holds the files the program sees.  Exits 0 when the program ends.
 */
import fs from 'node:fs';
import path from 'node:path';
import { createApp } from './apphost.js';

const here = import.meta.dirname;
const [root, ...args] = process.argv.slice(2);
const wasm = fs.readFileSync(process.env.WASM || path.join(here, '../build/wasm-app/disvm.wasm'));
let why = null;
const app = await createApp(wasm, {
	console: s => process.stdout.write(s),
	kept: process.env.KEEP ? (n, d) => fs.writeFileSync(path.join(process.env.KEEP, path.basename(n)), d) : undefined,
	exit: w => { why = w; },
});
for (const e of fs.readdirSync(root, { recursive: true, withFileTypes: true }))
	if (e.isFile() || e.isSymbolicLink()) {
		const f = path.join(e.parentPath, e.name);
		app.file('/' + path.relative(root, f), fs.readFileSync(f));
	}
app.begin(args, 1024, 600);
for (;;) {
	const r = app.step(1000);
	if (r === -2)
		break;
	if (r === -1) {
		console.error('waiting for input');
		process.exit(3);
	}
	if (r > 0)
		await new Promise(f => setTimeout(f, r));
}
if (why) {
	console.error('exit: ' + why);
	process.exit(1);
}
