// Game worker: hosts the WASM build of the sanmaAI engine + bots.
// Creates the SharedArrayBuffer used for human actions, loads the
// Emscripten module, and starts a hanchan on demand.
//
// Messages in : {type:'start', seed, seat}
// Messages out: {type:'ready', sab}
//               {type:'event',   data: '<mjai json line or json>'}
//               {type:'request', data: '<decision request json>'}

importScripts('game.js');

var sab = new SharedArrayBuffer(4096);
self.__commSab = sab;

var modulePromise = GameModule({});

self.addEventListener('message', function (e) {
  var d = e.data || {};
  if (d.type === 'start') {
    modulePromise.then(function (mod) {
      mod.ccall('start_game', null, ['number', 'number'],
                [d.seed | 0, d.seat | 0]);
    });
  }
});

modulePromise.then(function () {
  self.postMessage({ type: 'ready', sab: sab });
});
