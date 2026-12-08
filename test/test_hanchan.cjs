// End-to-end test: drive one full hanchan with an auto-policy in
// the human seat and verify the game completes cleanly.
//
//   node test/test_hanchan.cjs [seed] [seat] [timeoutSec]
//
// The policy only picks actions from the options the HumanPlayer
// offers, so a clean run (violations=0, fallbacks=0, end_game seen)
// proves the whole stack: engine <-> HumanPlayer <-> SAB bridge
// <-> (this stands in for the browser UI).
'use strict';
const { Worker } = require('node:worker_threads');
const path = require('node:path');

const seed = parseInt(process.argv[2] || '42', 10);
const seat = parseInt(process.argv[3] || '0', 10);
const timeoutSec = parseInt(process.argv[4] || '600', 10);

// Deterministic PRNG so the test is reproducible.
function mulberry32(a) {
  return function () {
    a |= 0; a = (a + 0x6d2b79f5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
const rnd = mulberry32(seed * 1000 + 7);

const workerFile = process.env.HANCHAN_WORKER || 'game-node-worker.cjs';
const worker = new Worker(path.join(__dirname, workerFile));
let sab = null;
let i32 = null;
let u8 = null;

const stats = {
  events: 0, kyoku: 0, requests: 0,
  actions: {}, wins: 0, ryukyoku: 0, violations: 0,
};
let result = null;
let sawEndGame = false;

function sendAction(obj) {
  const bytes = new TextEncoder().encode(JSON.stringify(obj));
  u8.set(bytes, 8);
  Atomics.store(i32, 1, bytes.length);
  Atomics.store(i32, 0, 1);
  Atomics.notify(i32, 0);
  const k = obj.action;
  stats.actions[k] = (stats.actions[k] || 0) + 1;
}

function pickDrawAction(req) {
  const o = req.options;
  if (o.tsumo) return { action: 'tsumo' };
  // Riichi before nuki, just to exercise both paths across games
  // (nukidora itself keeps the hand menzen and does NOT bar riichi).
  const reach = o.discards.filter((d) => d.riichi);
  if (reach.length && rnd() < 0.8)
    return { action: 'riichi', pai: reach[0].pai };
  if (o.ankan.length && rnd() < 0.5)
    return { action: 'ankan', pai: o.ankan[0] };
  if (o.kakan.length && rnd() < 0.5)
    return { action: 'kakan', pai: o.kakan[0] };
  if (o.nuki && rnd() < 0.5) return { action: 'nuki' };
  // Prefer tsumogiri (the drawn tile) most of the time.
  const drawn = req.view.drawn;
  const tsumogiri = o.discards.find((d) => d.pai === drawn);
  if (tsumogiri && rnd() < 0.7) return { action: 'discard', pai: drawn };
  const d = o.discards[Math.floor(rnd() * o.discards.length)];
  return { action: 'discard', pai: d.pai };
}

function handleRequest(data) {
  const req = JSON.parse(data);
  stats.requests++;
  const o = req.options || {};
  if (req.kind === 'draw') {
    sendAction(pickDrawAction(req));
  } else if (req.kind === 'discard_response') {
    if (o.ron) sendAction({ action: 'ron' });
    else if (o.daiminkan && rnd() < 0.4) sendAction({ action: 'daiminkan' });
    else if (o.pon && rnd() < 0.5) sendAction({ action: 'pon' });
    else sendAction({ action: 'pass' });
  } else if (req.kind === 'kan_response' || req.kind === 'nuki_response') {
    if (o.ron && rnd() < 0.8) sendAction({ action: 'ron' });
    else sendAction({ action: 'pass' });
  } else {
    sendAction({ action: 'pass' });
  }
}

worker.on('message', (msg) => {
  if (msg.type === 'ready') {
    sab = msg.sab;
    i32 = new Int32Array(sab);
    u8 = new Uint8Array(sab);
    console.log(`ready; starting hanchan seed=${seed} humanSeat=${seat}`);
    worker.postMessage({ type: 'start', seed, seat });
    return;
  }
  if (msg.type === 'request') {
    handleRequest(msg.data);
    return;
  }
  if (msg.type === 'event') {
    let e = null;
    try { e = JSON.parse(msg.data); } catch { /* ignore */ }
    if (!e) return;
    stats.events++;
    if (e.type === 'start_kyoku') {
      stats.kyoku++;
      console.log(`  kyoku ${stats.kyoku}: ${e.bakaze}${e.kyoku} honba=${e.honba} oya=${e.oya}`);
    } else if (e.type === 'hora') {
      stats.wins++;
    } else if (e.type === 'ryukyoku') {
      stats.ryukyoku++;
    } else if (e.type === 'violation') {
      stats.violations++;
      console.log('  VIOLATION:', e.message);
    } else if (e.type === 'end_game') {
      sawEndGame = true;
      console.log('  end_game scores=', JSON.stringify(e.scores));
    } else if (e.type === 'result') {
      result = e;
    } else if (e.type === 'fulllog') {
      require('node:fs').writeFileSync(
        path.join(__dirname, 'test-hanchan-log.jsonl'), e.log);
      console.log(`  fulllog saved (${e.log.length} bytes)`);
    }
    return;
  }
});

worker.on('error', (err) => {
  console.error('worker error:', err);
  process.exit(3);
});

const timer = setTimeout(() => {
  console.error(`TIMEOUT after ${timeoutSec}s; stats=${JSON.stringify(stats)}`);
  process.exit(2);
}, timeoutSec * 1000);

// Poll for completion.
const poll = setInterval(() => {
  if (result && sawEndGame) {
    clearTimeout(timer);
    clearInterval(poll);
    console.log('--- summary ---');
    console.log('events:', stats.events, 'kyoku:', stats.kyoku,
                'requests:', stats.requests);
    console.log('human actions:', JSON.stringify(stats.actions));
    console.log('hora events:', stats.wins, 'ryukyoku:', stats.ryukyoku);
    console.log('result:', JSON.stringify(result));
    const ok = result.violations === 0 && stats.violations === 0 &&
               result.fallbacks === 0 && result.kyoku === stats.kyoku &&
               stats.kyoku >= 6;
    console.log(ok ? 'TEST PASSED' : 'TEST FAILED');
    worker.terminate().then(() => process.exit(ok ? 0 : 1));
  }
}, 250);
