'use strict';
/* exercise attributes, innerHTML, move and remove through the shim */
const { Dom } = require('./dom');

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

(async () => {
  const dom = await Dom.open(process.argv[2] || '127.0.0.1!5644');
  await dom.build();
  dom.startSync();
  const d = dom.document;

  const h1 = d.querySelector('h1');
  h1.setAttribute('data-note', 'hello');
  await dom.flush();
  console.log('attr from server:', await dom.readText([...h1.ref, '@data-note']));
  console.log('attr from mirror:', JSON.stringify(h1.getAttribute('data-note')));

  const ul = d.querySelector('.menu');
  ul.innerHTML = '<li class="x">alpha</li><li>beta</li>';
  await dom.flush();
  await sleep(400);
  console.log('ul children after innerHTML:', ul.children.map((e) => e.textContent).join(' | '));
  console.log('innerHTML:', ul.innerHTML);

  const div = d.getElementById('app');
  const second = ul.children[1];
  div.appendChild(second);		/* a live node: .move */
  await dom.flush();
  await sleep(300);
  console.log('div children:', div.children.map((e) => e.tagName).join(','));

  h1.removeAttribute('data-note');
  await dom.flush();
  console.log('attr gone:', h1.getAttribute('data-note'));

  second.remove();
  await dom.flush();
  await sleep(300);
  console.log('div children after remove:', div.children.map((e) => e.tagName).join(','));

  process.exit(0);
})().catch((e) => { console.error('test:', e.stack || e.message); process.exit(1); });
