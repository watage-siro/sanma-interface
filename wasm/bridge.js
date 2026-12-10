// Emscripten --js-library bridge between the C++ game (running in
// a Web Worker) and the page.
//
// Communication channel for human actions: a SharedArrayBuffer
// created by the worker bootstrap (game-worker.js) and shared with
// the page, which writes the chosen action as UTF-8 JSON:
//   Int32[0]  flag: 0 = empty, 1 = action ready
//   Int32[1]  byte length of the action string
//   bytes 8.. action JSON (UTF-8)
// The worker blocks in Atomics.wait until the page sets the flag.

mergeInto(LibraryManager.library, {
  js_post_event: function (ptr, len) {
    self.postMessage({ type: 'event', game_id: self.__gameId,
                       data: UTF8ToString(ptr, len) });
  },

  js_post_request: function (ptr, len) {
    self.postMessage({ type: 'request', game_id: self.__gameId,
                       data: UTF8ToString(ptr, len) });
  },

  js_wait_action: function (outPtr, cap) {
    var sab = self.__commSab;
    var i32 = new Int32Array(sab);
    var u8 = new Uint8Array(sab);
    while (Atomics.load(i32, 0) === 0) {
      Atomics.wait(i32, 0, 0);
    }
    var len = Atomics.load(i32, 1);
    var n = Math.min(len, cap);
    for (var i = 0; i < n; i++) HEAPU8[outPtr + i] = u8[8 + i];
    Atomics.store(i32, 0, 0);
    return n;
  },
});
