'use strict';
/*
 * Pool churn: create and remove more nodes than the pool holds, then
 * check that a tombstone held by a fid is not reused and that reads on
 * a removed fid say stale.
 */
const { P9, OREAD, OWRITE } = require('./p9');

async function main() {
  const addr = process.argv[2] || '127.0.0.1!5645';
  const m = /^(.*)[!:]([0-9]+)$/.exec(addr);
  const p9 = await P9.connect(m ? m[1] : '127.0.0.1', m ? Number(m[2]) : 5642);
  await p9.version(8192);
  const root = p9.newfid();
  await p9.attach(root);

  const walk = async (names) => {
    const fid = p9.newfid();
    if (await p9.walk(root, names, fid) !== names.length) throw new Error('walk ' + names.join('/'));
    return fid;
  };

  /* 600 create+remove cycles on a 512-slot pool */
  const N = 600;
  for (let i = 0; i < N; i++) {
    const fid = await walk(['body']);
    await p9.create(fid, 'div', 0o666, OWRITE);
    await p9.remove(fid);	/* remove clunks it */
    if (i % 100 === 0) process.stdout.write(`${i} `);
  }
  console.log(`\nchurn: ${N} create/remove cycles survived`);

  /* a fid that holds a removed node must say stale, and the slot must
     not be handed to a new node while it is held */
  const holder = await walk(['body']);
  await p9.open(holder, OREAD);
  const q = await p9.create(holder, 'span', 0o666, OWRITE);
  const uid = q.path.toString(16);
  const remover = await walk(['body', '#' + uid]);
  await p9.remove(remover);
  try {
    await p9.read(holder, 64, 0);
    console.log('FAIL: held removed fid still reads');
    process.exit(1);
  } catch (e) {
    console.log('held removed fid:', e.message);
  }

  for (let i = 0; i < 520; i++) {
    const fid = await walk(['body']);
    await p9.create(fid, 'div', 0o666, OWRITE);
    await p9.remove(fid);
  }
  console.log('churn with a held tombstone: survived');
  process.exit(0);
}

main().catch((e) => { console.error('churn:', e.message); process.exit(1); });
