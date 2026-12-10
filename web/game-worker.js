// Game worker: hosts the WASM build of the sanmaAI engine + bots.
// Creates the SharedArrayBuffer used for human actions, loads the
// Emscripten module, and starts a hanchan on demand.
//
// Messages in : {type:'start', seed, seat, game_id}
// Messages out: {type:'ready', sab}
//               {type:'load_failed'}
//               {type:'event',   game_id, data: '<mjai json line or json>'}
//               {type:'request', game_id, data: '<decision request json>'}

importScripts('game.js');

var sab = new SharedArrayBuffer(4096);
self.__commSab = sab;

var initializing = true;
var loadFailed = false;
function reportLoadFailure() {
  if (initializing && !loadFailed) {
    loadFailed = true;
    self.postMessage({ type: 'load_failed' });
  }
}

var modulePromise = Promise.resolve()
  .then(() => GameModule({ onAbort: reportLoadFailure }))
  .then(function (mod) {
    if (loadFailed) return;
    initializing = false;
    self.postMessage({ type: 'ready', sab: sab });
    return mod;
  }, reportLoadFailure);

self.addEventListener('message', function (e) {
  var d = e.data || {};
  if (d.type === 'start') {
    modulePromise.then(function (mod) {
      if (!mod) return;
      // The engine calls the JS bridge synchronously during this game.
      self.__gameId = d.game_id;
      mod.ccall('start_game', null, ['number', 'number'],
                [d.seed | 0, d.seat | 0]);
    });
  }
});
