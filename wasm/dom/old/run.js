'use strict';
/*
 * Run a page's scripts against the DOM over 9P - the old world as a
 * client of the new one.
 *
 *	node old/run.js [host!port]
 *
 * Reads `body/script/text()` from the live tree, evaluates each in a
 * sandbox whose `document` writes through to the DOM server, then keeps
 * the process alive dispatching `.event` reads to listeners.
 *
 * The scripts come from the tree, not from a local file: the server is
 * the page's source of truth.
 */

const vm = require('vm');
const { Dom } = require('./dom');

async function main() {
  const addr = process.argv[2] || '127.0.0.1!5642';
  const dom = await Dom.open(addr);
  await dom.build();

  const scripts = dom.all.filter((e) => e.tagName === 'SCRIPT');
  const sandbox = {
    console,
    document: dom.document,
    setTimeout, clearTimeout, setInterval, clearInterval,
    // a page's `window` is its global
  };

  /*
   * Network access is a mount, not a global. Without DOMWEB there is no
   * fetch at all; with it, fetch is a read of the client's webfs.
   */
  if (process.env.DOMWEB) {
    const { Web, makeXHR } = require('./web');
    const web = await Web.open(process.env.DOMWEB, process.env.DOMWEB_BASE);
    sandbox.fetch = (url, opts) => web.request(url, opts);
    sandbox.XMLHttpRequest = makeXHR(web);
    console.log(`dom9: web ${process.env.DOMWEB}` +
      (process.env.DOMWEB_BASE ? ` base ${process.env.DOMWEB_BASE}` : ''));
  }
  sandbox.window = sandbox;
  sandbox.globalThis = sandbox;
  vm.createContext(sandbox);

  for (const s of scripts) {
    const code = s.textContent;
    if (!code.trim()) continue;
    try {
      vm.runInContext(code, sandbox, { filename: 'dom:script' });
    } catch (e) {
      console.error('dom9: script:', e.stack || e.message);
    }
  }

  await dom.flush();
  dom.startSync();
  console.log(`dom9: ${addr}: ${dom.all.length} nodes, ${scripts.length} script(s)`);

  /* the event pumps are parked reads on the socket; keep the loop alive */
  setInterval(() => {}, 1 << 30);
}

main().catch((e) => {
  console.error('dom9:', e.stack || e.message);
  process.exit(1);
});
