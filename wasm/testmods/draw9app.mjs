// The C engine's pixels for run_draw9.py, through replay.dis and /dev/draw.
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { createApp } from '../apphost.js';

const [wasmPath, replay, ...files] = process.argv.slice(2);
const wasm = await WebAssembly.compile(fs.readFileSync(wasmPath));
for (const f of files) {
	let px = new Uint8Array(1024 * 600 * 4), said = '';
	const app = await createApp(wasm, {
		draw: p => { px = p.slice(); },
		console: s => { said += s; },
		exit: why => { said += why; },
	});
	app.file('/dis/replay.dis', fs.readFileSync(replay));
	app.file('/stream', fs.readFileSync(f));
	app.begin(['/dis/replay.dis', '/stream'], 1024, 600);
	while (app.step(1000) !== -2)
		;
	console.log(path.basename(f), createHash('sha256').update(px).digest('hex'), said ? 1 : 0);
}
