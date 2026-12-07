// Node worker_threads host for the ENVIRONMENT=node build.
// Mirrors web/game-worker.js: creates the action SharedArrayBuffer,
// shims the web-worker globals the JS bridge expects, loads the
// Emscripten module, and starts a hanchan on {type:'start'}.
'use strict';
const { parentPort } = require('node:worker_threads');

global.self = global;
global.postMessage = (msg) => parentPort.postMessage(msg);

const sab = new SharedArrayBuffer(4096);
global.__commSab = sab;

const GameModule = require('./game-node.js');
const modulePromise = GameModule({});

parentPort.on('message', (d) => {
  if (d && d.type === 'start') {
    modulePromise.then((mod) => {
      mod.ccall('start_game', null, ['number', 'number'],
                [d.seed | 0, d.seat | 0]);
    });
  }
});

modulePromise.then(() => {
  parentPort.postMessage({ type: 'ready', sab });
});
