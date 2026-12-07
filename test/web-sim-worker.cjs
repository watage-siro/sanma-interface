// Simulates the browser worker environment in a Node worker_thread
// so the REAL web/game-worker.js + web/game.js (ENVIRONMENT=worker
// build) can be driven end-to-end by test_hanchan.cjs:
//
//   HANCHAN_WORKER=web-sim-worker.cjs node test/test_hanchan.cjs
//
// Only the DOM side of index.html remains untested by this harness.
'use strict';
const { parentPort } = require('node:worker_threads');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

global.self = global;
global.postMessage = (msg) => parentPort.postMessage(msg);
global.addEventListener = (type, fn) => {
  if (type === 'message') parentPort.on('message', (data) => fn({ data }));
};
global.location = { href: 'file://' + path.join(__dirname, '..', 'web', 'game-worker.js') };
// Node's fetch cannot read file:// URLs; serve the .wasm from disk
// (a browser worker fetches it over HTTP instead).
global.fetch = async (url) => {
  const p = path.join(__dirname, '..', 'web', path.basename(String(url)));
  const data = fs.readFileSync(p);
  return new Response(data, {
    headers: { 'Content-Type': 'application/wasm' },
  });
};
global.importScripts = (f) => {
  const p = path.join(__dirname, '..', 'web', f);
  vm.runInThisContext(fs.readFileSync(p, 'utf8'), { filename: f });
};

global.importScripts('game-worker.js');
