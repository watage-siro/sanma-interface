// Verification for the hora_detail stream event (winner's fu /
// han / yakuman + concealed hand, posted just before each hora):
//
//   node test/test_hora_detail.cjs [seed] [seat] [timeoutSec]
//
// Drives one hanchan with the same auto-policy as test_hanchan.cjs
// and asserts, for every hora in the game:
//   1. a hora_detail with the same actor arrives immediately
//      before the hora event;
//   2. paymentsFor(han, fu, dealer, tsumo, yakuman) computed here
//      (an independent port of engine/score.cpp) equals the hand
//      value that actually moved (deltas / score diff, honba and
//      kyotaku pool stripped);
//   3. detail.tehai equals the winner's concealed hand minus the
//      winning tile, reconstructed by replaying the FULL
//      (unredacted) log that arrives at the end of the game.
'use strict';
const { Worker } = require('node:worker_threads');
const path = require('node:path');

const seed = parseInt(process.argv[2] || '42', 10);
const seat = parseInt(process.argv[3] || '0', 10);
const timeoutSec = parseInt(process.argv[4] || '600', 10);

function mulberry32(a) {
  return function () {
    a |= 0; a = (a + 0x6d2b79f5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
const rnd = mulberry32(seed * 1000 + 7);

// --- independent port of sanma::paymentsFor (engine/score.cpp) ---
function ceil100(x) { return Math.ceil(x / 100) * 100; }
function paymentsTotal(han, fu, dealer, tsumo, yakuman) {
  let base;
  if (yakuman >= 1 || han >= 13) base = 8000 * Math.max(yakuman, 1);
  else if (han >= 11) base = 6000;
  else if (han >= 8) base = 4000;
  else if (han >= 6) base = 3000;
  else {
    const raw = fu * (2 ** (han + 2));
    base = (han === 5 || raw >= 2000) ? 2000 : raw;
  }
  if (!tsumo) return ceil100(dealer ? 6 * base : 4 * base);
  if (dealer) return 2 * ceil100(2 * base);
  return ceil100(base) + ceil100(2 * base);
}

const worker = new Worker(path.join(__dirname, 'game-node-worker.cjs'));
let sab = null, i32 = null, u8 = null;

const failures = [];
function fail(msg) {
  failures.push(msg);
  console.log('  FAIL:', msg);
}

// Live-stream bookkeeping (redacted stream is enough for scores).
let dealer = 0, honba = 0, pool = 0, scores = [35000, 35000, 35000];
let pendingDetail = null; // hora_detail waiting for its hora
const detailChecks = [];  // {detail, hora} pairs, in order
let horaCount = 0, result = null, sawEndGame = false, fullLog = null;

function sendAction(obj) {
  const bytes = new TextEncoder().encode(JSON.stringify(obj));
  u8.set(bytes, 8);
  Atomics.store(i32, 1, bytes.length);
  Atomics.store(i32, 0, 1);
  Atomics.notify(i32, 0);
}

function pickDrawAction(req) {
  const o = req.options;
  if (o.tsumo) return { action: 'tsumo' };
  const reach = o.discards.filter((d) => d.riichi);
  if (reach.length && rnd() < 0.8)
    return { action: 'riichi', pai: reach[0].pai };
  if (o.ankan.length && rnd() < 0.5)
    return { action: 'ankan', pai: o.ankan[0] };
  if (o.kakan.length && rnd() < 0.5)
    return { action: 'kakan', pai: o.kakan[0] };
  if (o.nuki && rnd() < 0.5) return { action: 'nuki' };
  const drawn = req.view.drawn;
  const tsumogiri = o.discards.find((d) => d.pai === drawn);
  if (tsumogiri && rnd() < 0.7) return { action: 'discard', pai: drawn };
  const d = o.discards[Math.floor(rnd() * o.discards.length)];
  return { action: 'discard', pai: d.pai };
}

function handleRequest(data) {
  const req = JSON.parse(data);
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

function onLiveEvent(e) {
  switch (e.type) {
    case 'start_kyoku':
      dealer = e.oya; honba = e.honba; pool = e.kyotaku;
      scores = e.scores.slice();
      break;
    case 'reach':
      scores[e.actor] -= 1000;
      pool++;
      break;
    case 'hora_detail':
      if (pendingDetail)
        fail('hora_detail arrived while another was still unconsumed');
      pendingDetail = e;
      break;
    case 'hora': {
      horaCount++;
      const d = pendingDetail;
      pendingDetail = null;
      if (!d) { fail(`hora #${horaCount} has no preceding hora_detail`); break; }
      if (d.actor !== e.actor)
        fail(`hora #${horaCount}: detail actor ${d.actor} != hora actor ${e.actor}`);
      if (d.pai !== e.pai)
        fail(`hora #${horaCount}: detail pai ${d.pai} != hora pai ${e.pai}`);
      if (!(d.han >= 1))
        fail(`hora #${horaCount}: detail han=${d.han} (fu=${d.fu})`);
      if (d.yakuman === 0 && !(d.fu >= 20 && (d.fu % 10 === 0 || d.fu === 25)))
        fail(`hora #${horaCount}: implausible fu=${d.fu}`);
      // Result-panel rows: yaku list + dora breakdown must sum to
      // the displayed han (pattern yakuman rows carry 13 each).
      if (!Array.isArray(d.yaku) || !d.yaku.length)
        fail(`hora #${horaCount}: detail has no yaku list`);
      else if (!(d.yakuman >= 1 && !d.kazoe)) {
        const rowSum = d.yaku.reduce((a, y) => a + y.han, 0) +
          (d.dora || 0) + (d.akadora || 0) + (d.nukidora || 0) +
          (d.uradora || 0);
        if (rowSum !== d.han)
          fail(`hora #${horaCount}: yaku rows sum ${rowSum} != han ${d.han} ` +
               JSON.stringify(d.yaku));
      }
      const tsumo = e.actor === e.target;
      let actual;
      if (!tsumo) {
        actual = e.deltas[e.actor] - 200 * honba;
      } else {
        const gain = e.scores[e.actor] - scores[e.actor];
        actual = gain - 1000 * pool - 200 * honba;
        scores = e.scores.slice();
        pool = 0;
      }
      const expected = paymentsTotal(d.han, d.fu, e.actor === dealer,
                                     tsumo, d.yakuman);
      if (expected !== actual)
        fail(`hora #${horaCount}: payments(han=${d.han}, fu=${d.fu}, ` +
             `yakuman=${d.yakuman}, dealer=${e.actor === dealer}, ` +
             `tsumo=${tsumo}) = ${expected} != actual ${actual}`);
      detailChecks.push({ detail: d, hora: e });
      break;
    }
    case 'hora_scores':
      scores = e.scores.slice();
      pool = 0;
      break;
    case 'ryukyoku':
      if (e.deltas) for (let p = 0; p < 3; p++) scores[p] += e.deltas[p];
      break;
    case 'end_game':
      sawEndGame = true;
      break;
    case 'result':
      result = e;
      break;
    case 'fulllog':
      fullLog = e.log;
      break;
    case 'violation':
      fail('engine violation: ' + e.message);
      break;
  }
}

// Replay the full log and compare each winner's concealed hand
// (minus the winning tile) with the hora_detail tehai.
function checkHandsAgainstFullLog() {
  const hands = [[], [], []];
  const expected = [];
  const removeOne = (arr, name) => {
    const i = arr.indexOf(name);
    if (i >= 0) arr.splice(i, 1);
  };
  for (const line of fullLog.split('\n')) {
    if (!line.trim()) continue;
    const e = JSON.parse(line);
    switch (e.type) {
      case 'start_kyoku':
        for (let p = 0; p < 3; p++) hands[p] = e.tehai[p].slice();
        break;
      case 'tsumo': hands[e.actor].push(e.pai); break;
      case 'dahai': removeOne(hands[e.actor], e.pai); break;
      case 'pon':
      case 'daiminkan':
        for (const c of e.consumed) removeOne(hands[e.actor], c);
        break;
      case 'ankan':
        for (const c of e.consumed) removeOne(hands[e.actor], c);
        break;
      case 'kakan':
        removeOne(hands[e.actor], e.consumed[e.consumed.length - 1]);
        break;
      case 'nukidora': removeOne(hands[e.actor], 'N'); break;
      case 'hora': {
        const h = hands[e.actor].slice();
        if (e.actor === e.target) removeOne(h, e.pai);
        expected.push(h.sort().join(' '));
        break;
      }
    }
  }
  if (expected.length !== detailChecks.length) {
    fail(`hora count mismatch: full log ${expected.length} vs live ${detailChecks.length}`);
    return;
  }
  detailChecks.forEach((c, i) => {
    const got = c.detail.tehai.slice().sort().join(' ');
    if (got !== expected[i])
      fail(`hora #${i + 1}: tehai mismatch\n    detail: ${got}\n    fulllog: ${expected[i]}`);
  });
}

worker.on('message', (msg) => {
  if (msg.type === 'ready') {
    sab = msg.sab;
    i32 = new Int32Array(sab);
    u8 = new Uint8Array(sab);
    worker.postMessage({ type: 'start', seed, seat });
    return;
  }
  if (msg.type === 'request') { handleRequest(msg.data); return; }
  if (msg.type === 'event') {
    let e = null;
    try { e = JSON.parse(msg.data); } catch { /* ignore */ }
    if (e) onLiveEvent(e);
  }
});

worker.on('error', (err) => {
  console.error('worker error:', err);
  process.exit(3);
});

const timer = setTimeout(() => {
  console.error(`TIMEOUT after ${timeoutSec}s`);
  process.exit(2);
}, timeoutSec * 1000);

const poll = setInterval(() => {
  if (result && sawEndGame && fullLog) {
    clearTimeout(timer);
    clearInterval(poll);
    checkHandsAgainstFullLog();
    if (result.violations !== 0) fail('result.violations = ' + result.violations);
    if (result.fallbacks !== 0) fail('result.fallbacks = ' + result.fallbacks);
    if (horaCount === 0) fail('no hora events in the whole hanchan');
    console.log(`hora events checked: ${horaCount}`);
    console.log(failures.length ? `TEST FAILED (${failures.length})` : 'TEST PASSED');
    worker.terminate().then(() => process.exit(failures.length ? 1 : 0));
  }
}, 250);
