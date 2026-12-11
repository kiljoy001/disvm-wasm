'use strict';
/*
 * Read or write one file in the DOM, for testing from this side.
 *
 *	node old/ctl.js [host!port] read   body/div/p/text()
 *	node old/ctl.js [host!port] write  body/div/button/.event click
 *	node old/ctl.js [host!port] ls     body/ul
 *	node old/ctl.js [host!port] remove body/ul/li[2]
 */

const { P9, OREAD, OWRITE } = require('./p9');

async function main() {
  let args = process.argv.slice(2);
  let addr = '127.0.0.1!5642';
  if (args[0] && /[!:][0-9]+$/.test(args[0])) addr = args.shift();
  const [op, path, ...rest] = args;
  if (!op || !path) {
    console.error('usage: ctl.js [host!port] read|write path [data]');
    process.exit(2);
  }
  let host = addr, port = 5642;
  const m = /^(.*)[!:]([0-9]+)$/.exec(addr);
  if (m) { host = m[1]; port = Number(m[2]); }

  const p9 = await P9.connect(host, port);
  await p9.version(8192);
  const root = p9.newfid();
  await p9.attach(root);

  let fid = p9.newfid();
  const parts = path.split('/').filter(Boolean);
  const n = await p9.walk(root, parts, fid);
  if (n !== parts.length && op === 'write' && parts.length > 1) {
    /* create a missing attribute on the parent */
    await p9.clunk(fid);
    fid = p9.newfid();
    if (await p9.walk(root, parts.slice(0, -1), fid) !== parts.length - 1) {
      console.error(`no such node: ${path}`);
      process.exit(1);
    }
    await p9.create(fid, parts[parts.length - 1], 0o666, OWRITE);
    await p9.write(fid, Buffer.from(rest.join(' '), 'utf8'), 0);
    await p9.clunk(fid);
    process.exit(0);
  }
  if (n !== parts.length) {
    console.error(`no such node: ${path}`);
    process.exit(1);
  }

  if (op === 'read') {
    await p9.open(fid, OREAD);
    let off = 0;
    const chunks = [];
    for (;;) {
      const d = await p9.read(fid, 8192, off);
      if (!d.length) break;
      chunks.push(d);
      off += d.length;
    }
    process.stdout.write(Buffer.concat(chunks));
  } else if (op === 'write') {
    await p9.open(fid, OWRITE);
    await p9.write(fid, Buffer.from(rest.join(' '), 'utf8'), 0);
  } else if (op === 'ls') {
    await p9.open(fid, OREAD);
    for (const e of await p9.readdir(fid)) console.log(e.name);
  } else if (op === 'remove') {
    await p9.remove(fid);	/* remove clunks the fid */
    process.exit(0);
  } else {
    console.error('op must be read, write, ls or remove');
    process.exit(2);
  }
  await p9.clunk(fid);
  process.exit(0);
}

main().catch((e) => { console.error('ctl:', e.message); process.exit(1); });
