// DOM-stub tests for web/index.html's game UI.
//
//   node test/test_ui.cjs
//
// Loads the page's <script> into a vm context with a minimal DOM
// stub (no init()/Worker: the driver calls onEvent/onRequest
// directly) and checks these behaviours:
//   A. A hora_detail event reveals the winner's hand face-up for
//      the win presentation, the Tenhou-style panel shows
//      "N符M飜 P点" (or 役満), yaku rows and seat deltas, and the
//      reveal clears at the next kyoku. M covers mangan /
//      nagashi panels and title tiers; the replay section covers
//      << >> decision jumps and long-press step repeat.
//   B. Hand-tile selection is per tile INSTANCE: with three copies
//      of the same tile, tapping one floats only that one; tapping
//      another copy moves the selection (no discard); tapping the
//      same copy again discards it.
//   C. While riichi is armed there is no frame highlight: only the
//      non-declaring tiles are dimmed, declaring tiles keep their
//      normal look.
//   D. In normal mode there is NO visual difference on the hand:
//      non-discardable tiles are not dimmed either -- dimming is
//      exclusive to the riichi-armed state (and the hand tile CSS
//      carries no glow/frame box-shadow at all).
//   E. Auto-play toggles (自動和了 / 鳴きなし / 自動北抜き,
//      default OFF): auto-win takes tsumo/ron, no-calls passes
//      pon (a ron chance still stops), auto-nuki nukis. After
//      riichi, discards auto-tsumogiri unless the engine offers
//      nuki / ankan, and a tsumo chance still stops when auto-win
//      is off. Toggling a setting applies to a pending request.
//   F. Tile backs come from the set's Back.svg; side-seat layout.
//   G. Turn glow on the score chips, the pon/kan shout banner
//      (win presentation has priority), and the discard origin:
//      a drawn tile sits separated at the hand's right end (mine
//      and the opponents'), tsumogiri leaves from it, tedashi
//      leaves from inside the hand and the drawn tile merges in.
//   H. The riichi shout banner (mine and the opponents'; the win
//      presentation has priority), the discard flight carrying
//      the pond tile's settling rotation from the first frame
//      (side seats and riichi tiles included), and the message
//      pump serializing discards: a dahai dwells for its flight,
//      so the next tsumo is only processed once the motion has
//      finished. H runs with stubbed layout rects (A-G run
//      without, which is what exercises the pop fallback).
//   I. Tile <img> nodes are recycled across renders (a fresh
//      <img> re-decodes its SVG and flashes white on the real
//      device): after the pool is warm, a sequence of events
//      that re-renders hands, ponds and melds must not create
//      a single new <img>. And the meld called tile sits in a
//      footprint wrap (a kakan wrap stacks the added tile in
//      its own slot), so meld groups cannot paint over each
//      other.
//   J/K. Draw reveals, dora and waits. Worker tests also exercise replay.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

/* ---------------- minimal DOM stub ---------------- */
class El {
  constructor(tag) {
    this.tagName = tag;
    this.children = [];
    this.parent = null;
    this._classes = new Set();
    this.style = {};
    this._listeners = {};
    this.textContent = '';
    this.disabled = false;
    this._html = '';
  }
  get className() { return [...this._classes].join(' '); }
  set className(v) {
    this._classes = new Set(String(v).split(/\s+/).filter(Boolean));
  }
  get classList() {
    const s = this._classes;
    return {
      add: (...cs) => cs.forEach((c) => s.add(c)),
      remove: (...cs) => cs.forEach((c) => s.delete(c)),
      contains: (c) => s.has(c),
      toggle: (c, force) => {
        if (force === undefined) force = !s.has(c);
        if (force) s.add(c); else s.delete(c);
        return force;
      },
    };
  }
  set innerHTML(v) {
    this._html = v;
    if (v === '') this.children = [];
  }
  get innerHTML() { return this._html; }
  appendChild(ch) { ch.parent = this; this.children.push(ch); return ch; }
  remove() {
    if (this.parent) {
      const i = this.parent.children.indexOf(this);
      if (i >= 0) this.parent.children.splice(i, 1);
      this.parent = null;
    }
  }
  addEventListener(type, fn) {
    (this._listeners[type] = this._listeners[type] || []).push(fn);
  }
  click() {
    for (const fn of this._listeners.click || []) fn({ target: this, preventDefault: () => {}, stopPropagation: () => { this.stopped = true; } });
  }
  closest(sel) {
    let n = this;
    while (n) {
      if (n._classes && sel.split('.').every((c) => !c || n._classes.has(c)))
        return n;
      n = n.parent;
    }
    return null;
  }
}

const byId = {};
const documentStub = {
  body: new El('body'),
  createElement: (tag) => new El(tag),
  getElementById: (id) => byId[id] || (byId[id] = new El('div')),
  addEventListener: () => {},
};

const html = fs.readFileSync(path.join(__dirname, '..', 'web', 'index.html'),
                             'utf8');
const m = html.match(/<script>([\s\S]*)<\/script>/);
if (!m) { console.error('no <script> found'); process.exit(1); }

const sandbox = {
  document: documentStub,
  window: {},
  console,
  setTimeout,
  clearTimeout,
  setInterval,
  clearInterval,
  requestAnimationFrame: (cb) => { cb(0); return 0; },
  cancelAnimationFrame: () => {},
  TextEncoder,
  TextDecoder,
  SharedArrayBuffer,
};
vm.createContext(sandbox);
vm.runInContext(m[1], sandbox, { filename: 'index.html.js' });

async function checkWorkerMessages(failures) {
  const source = fs.readFileSync(path.join(__dirname, '../web/game-worker.js'), 'utf8');
  let worker;
  let reloaded = false;
  sandbox.window = {
    crossOriginIsolated: true,
    location: { reload: () => { reloaded = true; } },
  };
  const failureDom = {};
  const failureContext = {
    ...sandbox,
    document: {
      ...documentStub,
      getElementById(id) { return failureDom[id] ||= new El('div'); },
    },
    Worker: class {
      constructor() { throw new Error('Worker unavailable'); }
    },
  };
  vm.runInNewContext(m[1] + '\ninit();', failureContext);
  failureDom.reloadBtn.click();
  if (!failureDom.startBtn.disabled || failureDom.reloadBtn.hidden !== false ||
      !failureDom.status.textContent.includes('読み込みに失敗') ||
      !failureDom.err.textContent.includes('再読み込み') || !reloaded) {
    failures.push('R05: Worker constructor failure must show a working reload button');
  }
  reloaded = false;
  const starts = [], analyses = [];
  sandbox.Worker = class {
    constructor() { worker = this; }
    postMessage(message) {
      (message.type === 'analyze' ? analyses : starts).push(message);
    }
  };
  vm.runInContext('init()', sandbox);
  const run = (code) => vm.runInContext(code, sandbox);
  const assert = (condition, message) => {
    if (!condition) failures.push('C01: ' + message);
  };
  const receive = (message) => worker.onmessage({ data: message });
  const event = (game, data) =>
    receive({ game_id: game.game_id, type: 'event', data: JSON.stringify(data) });
  const drain = () => run(`while (msgQueue.length || pumpTimer !== null) {
    clearTimeout(pumpTimer); pumpTimer = null; pumpQueue();
  }`);
  let savedLog;
  sandbox.Blob = Blob;
  sandbox.URL = {
    createObjectURL(blob) { savedLog = blob; return 'blob:test'; },
    revokeObjectURL() {},
  };
  assert(byId.startBtn.disabled && /id="opening"[^>]*display:flex/.test(html),
    'opening visible with start disabled until ready');
  receive({ type: 'ready', sab: new SharedArrayBuffer(4096) });
  assert(!byId.startBtn.disabled, 'ready enables start');
  byId.startBtn.click();
  assert(byId.opening.style.display === 'none' && byId.replayBtn.disabled &&
    byId.logBtn.disabled, 'live game hides opening and disables review');
  const oldGame = starts[0];
  const me = oldGame.seat, right = (me + 1) % 3, left = (me + 2) % 3;
  const tehai = [];
  tehai[me] = run('ready13');
  tehai[right] = ['P','P','P','1s','2s','3s','4p','5p','6p','7p','8p','9p','C'];
  tehai[left] = ['1m','9m','1p','3p','4p','5pr','6s','7s','9s','S','W','N','F'];
  const scores = [];
  scores[me] = 35000; scores[right] = 38200; scores[left] = 33500;
  const round = {type:'start_kyoku', tehai, scores, honba:2, kyotaku:0,
    oya:me, bakaze:'E', kyoku:1, dora_marker:'2p'};
  event(oldGame, round);
  event(oldGame, {type:'tsumo',actor:me,pai:'C'});
  drain();
  run("onRequest({kind:'draw',options:{discards:[{pai:'C'}]}})");
  byId.hand0.children[13].click();
  const chip = p => byId.center.children[p+2].children[1].textContent;
  byId.center.click();
  assert(byId.center.stopped && run('selIdx === 13 && currentReq.kind === "draw"') &&
    chip(me) === '0' && chip(right) === '+3200' && chip(left) === '-1500' &&
    byId.center.children[0].textContent === '東1局', 'center toggles signed differences without deselect');
  byId.center.click();
  assert(+chip(right) === scores[right], 'center restores scores');
  run('clearSelection(); currentReq = null');
  const events = [{type:'start_game'}, round, {type:'tsumo',actor:right,pai:'N'},
    {type:'nukidora',actor:right}, {type:'tsumo',actor:right,pai:'C'},
    {type:'reach',actor:right}, {type:'dahai',actor:right,pai:'C',tsumogiri:true},
    {type:'reach_accepted',actor:right},
    {type:'ryukyoku',reason:'exhaustive',tenpai:scores.map((_,p)=>p !== left),scores},
    {type:'end_kyoku'}, {...round,kyoku:2}, {type:'tsumo',actor:me,pai:'C'},
    {type:'dahai',actor:me,pai:'C',tsumogiri:true},
    {type:'hora',actor:right,target:me,pai:'C',deltas:scores.map((_,p)=>p===me?-2000:p===right?2000:0)},
    {type:'hora_scores',scores:scores.map((s,p)=>s+(p===me?-2000:p===right?2000:0))},
    {type:'end_kyoku'}, {type:'end_game',scores}];
  const log = events.map(e => JSON.stringify(e)).join('\n') + '\n';
  event(oldGame, { type: 'end_game', scores: [36000, 35000, 34000] });
  assert(byId.final.style.display === 'flex' && byId.replayBtn.disabled &&
    byId.logBtn.disabled, 'end overlay waits for log');
  byId.againBtn.click();
  assert(byId.againBtn.disabled && starts.length === 1,
    'end_game must keep replay disabled, even if clicked immediately');
  event(oldGame, { type: 'fulllog', log: log });
  drain();
  assert(byId.againBtn.disabled && !byId.logBtn.disabled && !byId.replayBtn.disabled,
    'the log must be available while replay still waits for result');
  byId.logBtn.click();
  assert(savedLog && await savedLog.text() === log,
    'the old log must be downloadable before replay');
  const live = run('S'), snapshot = run('oppHands');
  byId.replayBtn.click();
  const forward = () => byId.nextEvent.click();
  // Wait panel rows: [seat label, (tile img, "N枚")...]. Flatten
  // my row back to "P（0枚）" form for the assertions below.
  const myWait = () => {
    const row = byId.waits.children.find(t => t.children[0]?.textContent.includes('あなた'));
    if (!row) return '';
    return row.children.slice(1)
      .map(it => it.children[0].children[0].alt + '（' + it.children[1].textContent + '）')
      .join(' ');
  };
  assert(run('replay.pos === 2 && replay.open && !backs("handR") && !backs("handL")') &&
    byId.final.style.display === 'none' && !byId.replayBar.hidden && byId.prevEvent.disabled &&
    myWait().includes('P（0枚）') && byId.waits.children.length === 2, 'review starts open at first deal');
  byId.center.click();
  assert(chip(right) === '+3200', 'replay center uses replay scores');
  assert(byId.analyzeBtn.disabled && byId.analysis.hidden, 'no decision at deal');
  assert(run(`['dahai','reach','nukidora','ankan','kakan'].every(type=>isDecision({type})) &&
    isDecision({type:'hora',actor:1,target:1}) && !isDecision({type:'hora',actor:1,target:2}) &&
    !isDecision({type:'pon'})`), 'analysis only at draw decisions');
  byId.center.click();
  forward();
  assert(byId.handR.children[13].classList.contains('drawn-out') &&
    run('S.remaining === 54') && byId.waits.children.length === 2, 'draw separated and ignored for waits');
  const {analyzeBtn, analysis} = byId;
  assert(!analyzeBtn.disabled, 'nuki decision enabled');
  analyzeBtn.click();
  const first = analyses[0];
  assert(first.log === log && first.index === 3 && analyzeBtn.disabled &&
    !analysis.hidden && analysis.textContent === '計算中…', 'request and pending state');
  forward();
  assert(analysis.hidden && analyzeBtn.disabled, 'navigation clears pending analysis');
  byId.prevEvent.click();
  analyzeBtn.click();
  const reply = (req, data) => receive({type:'analysis', req_id:req.req_id, data});
  reply(first, {ok:false,error:'stale'});
  assert(analysis.textContent === '計算中…' && analyzeBtn.disabled, 'ignore stale result');
  const nuki = {type:'nukidora',pai:'N'};
  reply(analyses[1], {ok:true,seat:right,botAction:nuki,actual:nuki,candidates:[],note:'北抜き'});
  assert(!analyzeBtn.disabled && ['東1局','3/17','AI '+right,'北抜き','★ bot','● 実際']
    .every(x => analysis.textContent.includes(x)), 'analysis note, seat and position');
  byId.handToggle.click();
  assert(run('backs("handR") && backs("handL")') && myWait().includes('P（3枚）') &&
    byId.waits.children.length === 2 && !byId.status.textContent.includes('N'), 'hidden wait perspective');
  forward();
  assert(run('S.nuki[(S.me+1)%3] === 1 && !flightCleanups.size'), 'replay nuki instant');
  byId.prevEvent.click();
  assert(run('replay.pos === 3 && !S.nuki[(S.me+1)%3]'), 'reverse step restores draw');
  forward(); forward();
  assert(!analyzeBtn.disabled, 'reach decision enabled');
  analyzeBtn.click();
  const candidates = ['1p','2p','3p','4p','C'].map((pai,i) =>
    ({action:i===4?'reach':'dahai',pai,value:5-i,eligible:true}));
  reply(analyses[2], {ok:true,seat:right,botAction:{type:'dahai',pai:'1p'},
    actual:{type:'reach',pai:'C'}, candidates});
  assert(['1位　打 1p　5.00　★ bot','2位','3位','5位　立直 C　1.00　● 実際']
    .every(x=>analysis.textContent.includes(x)) && !analysis.textContent.includes('4位'),
    'top three and actual outside top three');
  forward();
  assert(!analyzeBtn.disabled && analysis.hidden, 'discard decision enabled');
  analyzeBtn.click();
  reply(analyses[3], {ok:true,seat:right,botAction:{type:'dahai',pai:'1p'},
    actual:{type:'dahai',pai:'2p'},candidates});
  assert(analysis.textContent.includes('2位　打 2p　4.00　● 実際') &&
    !analysis.textContent.includes('5位'), 'actual in top three');
  forward();
  assert(byId.status.textContent.includes('ツモ切り') && byId.callBanner.style.display === 'none' &&
    run('!flightCleanups.size && !S.discardAnim'), 'silent replay discard');
  forward();
  assert(+chip(right) === 37200, 'reach deposit on acceptance');
  forward();
  assert(run('!backs("handR") && backs("handL")') && byId.banner.textContent.includes('流局'),
    'hidden mode reveals tenpai on exhaustive draw');
  byId.prevRound.click();
  assert(run('replay.pos === 2'), 'first previous goes to current deal');
  byId.nextRound.click();
  assert(run('replay.pos === 11 && S.kyoku === 2 && backs("handR")'), 'jump to next deal');
  byId.prevRound.click();
  assert(run('replay.pos === 2'), 'previous at deal goes to previous deal');
  byId.nextRound.click(); forward();
  assert(run('S.myDrawn === "C"'), 'own draw restored');
  forward(); forward(); forward();
  assert(['ロン','放銃','C','+2000'].every(x => byId.banner.textContent.includes(x)),
    'replay win banner with settlement');
  forward(); forward();
  assert(byId.nextEvent.disabled && byId.banner.textContent.includes('終局') &&
    byId.final.style.display === 'none', 'end game stays in review');
  // << >> jump between my decision points (here: my dahai at pos 12).
  assert(byId.nextDecision.disabled && !byId.prevDecision.disabled,
    'no next decision at the end');
  byId.prevDecision.click();
  assert(run('replay.pos === 12') && !byId.analyzeBtn.disabled &&
    byId.prevDecision.disabled && byId.nextDecision.disabled,
    '<< lands on my discard decision');
  byId.nextEvent.click(); byId.nextEvent.click();
  assert(run('replay.pos === 14') && !byId.prevDecision.disabled,
    'stepping past the decision re-enables <<');
  byId.prevDecision.click();
  assert(run('replay.pos === 12'), '<< returns to the decision');
  // Long-press repeat on the step buttons: press steps once, the
  // trailing click is suppressed, holding only starts repeating
  // after the 2s lag, then repeats fast, release stops it.
  const press = (el, type) =>
    (el._listeners[type] || []).forEach(fn => fn({ preventDefault() {} }));
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  assert(run('REPEAT_DELAY_MS === 2000 && REPEAT_INTERVAL_MS === 50'),
    'repeat lag 2s, interval 50ms');
  press(byId.nextEvent, 'pointerdown');
  assert(run('replay.pos === 13'), 'press steps once');
  press(byId.nextEvent, 'pointerup');
  byId.nextEvent.click();
  assert(run('replay.pos === 13'), 'trailing click suppressed');
  await sleep(20);
  press(byId.nextEvent, 'pointerdown');
  await sleep(600);
  assert(run('replay.pos === 14'),
    'no repeat before the 2s lag, pos=' + run('replay.pos'));
  await sleep(1700);
  const heldPos = run('replay.pos');
  assert(heldPos >= 16, 'holding past the lag repeats fast, pos=' + heldPos);
  press(byId.nextEvent, 'pointerup');
  await sleep(160);
  assert(run('replay.pos') === heldPos, 'release stops the repeat');
  event(oldGame, { type: 'result', violations: 0, fallbacks: 0 });
  drain();
  assert(run('!!replay && !!replay.live.result'), 'late result belongs to live game');
  byId.exitReplay.click();
  assert(byId.replayBar.hidden && byId.final.style.display === 'flex' &&
    run('S') === live && run('oppHands') === snapshot && !byId.againBtn.disabled,
    'restore results and unlock rematch');
  byId.replayBtn.click();
  assert(run('replay.open'), 'review reopens with hands visible');
  const meldLog = [round, {type:'tsumo',actor:me,pai:'P'},
    {type:'dahai',actor:me,pai:'P',tsumogiri:true},
    {type:'pon',actor:right,target:me,pai:'P',consumed:['P','P']},
    {type:'dahai',actor:right,pai:'C'},
    {type:'tsumo',actor:right,pai:'9m'},
    {type:'kakan',actor:right,pai:'P',consumed:Array(4).fill('P')},
    {type:'dora',pai:'8p'}];
  sandbox.meldLog = meldLog;
  run('replay.events = meldLog; replay.starts = [1]; seek(8)');
  assert(run(`S.rivers[S.me].length === 0 && S.dora[1] === '8p' &&
    S.melds[(S.me+1)%3][0].kind === 'kakan' &&
    oppHands.tehai[(S.me+1)%3].length === 10 &&
    !oppHands.drawn[(S.me+1)%3] && !flightCleanups.size`), 'replay pon, kakan and kan dora');
  run('seek(4)');
  assert(run(`S.melds[(S.me+1)%3][0].kind === 'pon' &&
    S.dora.length === 1 && oppHands.tehai[(S.me+1)%3].length === 11`),
    'rewind restores original pon and concealed hand');
  byId.exitReplay.click();
  run(`currentReq = { kind: 'draw' }; riichiArmed = true;
    selIdx = 2; selTime = 123;
    msgQueue.push({ type: 'event', data: '{"type":"fulllog","log":"QUEUED"}' });
    pumpTimer = setTimeout(pumpQueue, 10000);
    showCall('ポン');
    onEvent({ type: 'tsumo', actor: S.me, pai: '1p' });
    onEvent({ type: 'dahai', actor: S.me, pai: '1p', tsumogiri: true });`);
  assert(run('flightCleanups.size > 0'), 'an active flight must exist before replay');
  byId.againBtn.click();
  const newGame = starts[1];
  assert(newGame && newGame.game_id !== oldGame.game_id,
    'replay must allocate a new game ID');
  assert(run(`msgQueue.length === 0 && pumpTimer === null && currentReq === null &&
    !riichiArmed && selIdx === -1 && selTime === 0 && callTimer === null &&
    flightCleanups.size === 0 && !pendingFlight && !lastFlight &&
    S.fullLog === null && !S.result && !replay`) && byId.logBtn.disabled && byId.replayBtn.disabled,
    'replay must reset queued messages, timers, request, selection and log');
  if (newGame) {
    event(oldGame, { type: 'fulllog', log: 'LATE OLD LOG' });
    event(oldGame, { type: 'result', violations: 99, fallbacks: 99 });
    const oldRequest = { kind: 'discard_response',
      options: { pass: true }, context: { discarder: 1, pai: '1p' } };
    receive({ game_id: oldGame.game_id, type: 'request',
      data: JSON.stringify(oldRequest) });
    event(newGame, { type: 'start_kyoku', scores: [35000, 35000, 35000],
      honba: 0, kyotaku: 0, oya: 0, bakaze: 'E', kyoku: 1, dora_marker: 'E',
      tehai: Array.from({ length: 3 }, () => Array(13).fill('1p')) });
    drain();
    assert(run(`S.myHand.length === 13 && S.fullLog === null &&
      !S.result && currentReq === null`) && byId.logBtn.disabled &&
      byId.startBtn.disabled, 'late old events and requests must be ignored');
  }

  // Exercise the worker side of the protocol as well as the page stub.
  let onMessage, response, call;
  await vm.runInNewContext(source + '\nmodulePromise;', {
    importScripts() {},
    SharedArrayBuffer,
    GameModule: () => ({ccall(...args) {
      call = args;
      return JSON.stringify({ok:true,seat:right});
    }}),
    self: {
      addEventListener(type, fn) { if (type === 'message') onMessage = fn; },
      postMessage(message) { response = message; },
    },
  });
  onMessage({data:first});
  await Promise.resolve();
  assert(JSON.stringify(call) === JSON.stringify(
    ['analyze_position','string',['string','number'],[log,3]]) &&
    response.type === 'analysis' && response.req_id === first.req_id &&
    response.data.seat === right, 'worker analysis protocol');

  const messages = [];
  await vm.runInNewContext(source + '\nmodulePromise;', {
    importScripts() {},
    SharedArrayBuffer,
    GameModule: () => Promise.reject(new Error('game.wasm unavailable')),
    self: {
      addEventListener() {},
      postMessage(message) {
        messages.push(message.type);
        worker.onmessage({ data: message });
      },
    },
  });
  byId.reloadBtn.click();
  if (messages.join() !== 'load_failed' || !byId.startBtn.disabled ||
      byId.reloadBtn.hidden !== false || !reloaded ||
      !byId.status.textContent.includes('読み込みに失敗')) {
    failures.push('C10: WASM rejection must show failure and a working reload button');
  }
}

/* ---------------- driver (runs in the page's context) ---------------- */
const driver = String.raw`
'use strict';
const failures = [];
function assert(cond, msg) { if (!cond) failures.push(msg); }
const $id = (id) => document.getElementById(id);
function imgSrcs(box) {
  // hand boxes hold .sidewrap > .tile > img (opponents) or .tile > img
  const out = [];
  const walk = (el) => {
    if (el.tagName === 'img') out.push(el.src);
    for (const c of el.children) walk(c);
  };
  walk(box);
  return out;
}
function startKyoku(tehai0) {
  onEvent({ type: 'start_kyoku', scores: [35000, 35000, 35000],
    honba: 0, kyotaku: 0, oya: 0, bakaze: 'E', kyoku: 1,
    dora_marker: 'E',
    tehai: [tehai0, Array(13).fill('?'), Array(13).fill('?')] });
}
const HAND13 = ['2m','3m','4m','3p','4p','5p','6s','7s','8s','9s','E','F','5s'];

/* ---- A: reveal + fu/han banner (ron) ---- */
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
let srcs = imgSrcs($id('handR'));
assert(srcs.length === 13 && srcs.every((s) => s.includes('Back')),
  'A: opponent hand should start as 13 backs, got ' + JSON.stringify(srcs));
onEvent({ type: 'hora_detail', actor: 1, han: 3, fu: 40, yakuman: 0,
  yaku: [{name:'yakuhai:F',han:1}], dora: 2, akadora: 0, nukidora: 0, uradora: 0,
  tehai: ['1m','2m','3m','4p','5p','6p','7s','8s','9s','2s','3s'],
  pai: '4s' });
onEvent({ type: 'hora', actor: 1, target: 0, pai: '4s',
  deltas: [-8000, 8000, 0] });
onEvent({ type: 'hora_scores', scores: [27000, 43000, 35000] });
srcs = imgSrcs($id('handR'));
assert(srcs.length === 12,
  'A: revealed hand should show 11 concealed + winning tile, got ' + srcs.length);
assert(srcs.every((s) => !s.includes('Back')),
  'A: revealed hand must be face-up, got ' + JSON.stringify(srcs));
assert(srcs[srcs.length - 1].includes('Sou4'),
  'A: last revealed tile should be the winning tile 4s, got ' + srcs[srcs.length - 1]);
const panelA = $id('winPanel').innerHTML;
assert($id('winPanel').style.display === 'flex',
  'A: win panel should be up');
assert(panelA.includes('40符3飜 8000点') && !panelA.includes('∀'),
  'A: ron title is the plain total, no ∀: ' + panelA);
assert(panelA.includes('役牌 發') && panelA.includes('ドラ') &&
  panelA.includes('2飜'), 'A: yaku + dora rows: ' + panelA);
assert(panelA.includes('ロン（放銃') && panelA.includes('+8000') &&
  panelA.includes('-8000') && panelA.includes('43000'),
  'A: ron sub-line and seat deltas: ' + panelA);
assert($id('banner').textContent === 'ロン' &&
  $id('banner').style.display === 'block' &&
  String($id('winPanel').style.animation).includes('800ms') &&
  String($id('winPanel').style.animation).includes('1500ms'),
  'A: ロン word first, panel fades in after 1.5s: ' +
  $id('banner').textContent + ' / ' + $id('winPanel').style.animation);
startKyoku(HAND13);
srcs = imgSrcs($id('handR'));
assert(srcs.length === 13 && srcs.every((s) => s.includes('Back')),
  'A: reveal must clear at the next kyoku');

/* ---- A2: tsumo yakuman reveal (left seat) ---- */
onEvent({ type: 'tsumo', actor: 2, pai: '?' });
onEvent({ type: 'hora_detail', actor: 2, han: 13, fu: 0, yakuman: 1,
  yaku: [{name:'kokushi musou',han:13}],
  tehai: ['1m','9m','1p','9p','1s','9s','E','S','W','N','P','F','C'],
  pai: 'N' });
onEvent({ type: 'hora', actor: 2, target: 2, pai: 'N',
  deltas: [-24000, -8000, 32000], scores: [19000, 27000, 59000] });
srcs = imgSrcs($id('handL'));
assert(srcs.length === 14 && srcs.every((s) => !s.includes('Back')),
  'A2: tsumo winner hand should be revealed (14 tiles), got ' + srcs.length);
const panelA2 = $id('winPanel').innerHTML;
assert(panelA2.includes('役満 8000-16000') && !panelA2.includes('∀'),
  'A2: ko yakuman tsumo split title, no ∀: ' + panelA2);
assert(panelA2.includes('国士無双'), 'A2: yakuman yaku row: ' + panelA2);
assert($id('banner').textContent === 'ツモ',
  'A2: ツモ word shown before the panel, got ' + $id('banner').textContent);

/* ---- B: per-instance selection ---- */
S = freshKyoku(); S.me = 0;
startKyoku(['3p','3p','3p','7s','9s','2m','4m','6m','8m','1p','9p','E','F']);
onEvent({ type: 'tsumo', actor: 0, pai: '5s' });
sab = new SharedArrayBuffer(4096);
sabI32 = new Int32Array(sab);
sabU8 = new Uint8Array(sab);
const discardsB = ['3p','7s','9s','2m','4m','6m','8m','1p','9p','E','F','5s']
  .map((p) => ({ pai: p, riichi: false }));
onRequest({ kind: 'draw', options: { discards: discardsB, tsumo: false,
  nuki: false, ankan: [], kakan: [], kyushu: false } });
const handTiles = () => $id('hand0').children;
const pin3Idx = () => handTiles()
  .map((t, i) => (t.children[0] && t.children[0].src.includes('Pin3') ? i : -1))
  .filter((i) => i >= 0);
const selectedIdx = () => handTiles()
  .map((t, i) => (t.classList.contains('selected') ? i : -1))
  .filter((i) => i >= 0);
assert(pin3Idx().length === 3, 'B: expected three 3p tiles, got ' + pin3Idx().length);
let p3 = pin3Idx();
handTiles()[p3[0]].click();
assert(JSON.stringify(selectedIdx()) === JSON.stringify([p3[0]]),
  'B: tapping one 3p must float only that copy, selected=' + selectedIdx());
handTiles()[p3[1]].click();
assert(JSON.stringify(selectedIdx()) === JSON.stringify([p3[1]]),
  'B: tapping another copy must move the selection only, selected=' + selectedIdx());
assert(Atomics.load(sabI32, 0) === 0, 'B: no discard may be sent yet');
handTiles()[p3[1]].click();
assert(Atomics.load(sabI32, 0) === 1, 'B: second tap on same copy must discard');
const lenB = Atomics.load(sabI32, 1);
const sentB = JSON.parse(new TextDecoder().decode(sabU8.slice(8, 8 + lenB)));
assert(sentB.action === 'discard' && sentB.pai === '3p',
  'B: sent action should be discard 3p, got ' + JSON.stringify(sentB));

/* ---- C: riichi-armed display ---- */
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'tsumo', actor: 0, pai: '2p' });
const discardsC = ['2m','3m','4m','3p','4p','5p','6s','7s','8s','9s','E','F','5s','2p']
  .map((p) => ({ pai: p, riichi: p === '5s' }));
onRequest({ kind: 'draw', options: { discards: discardsC, tsumo: false,
  nuki: false, ankan: [], kakan: [], kyushu: false } });
const reachBtn = $id('actions').children
  .find((b) => b.textContent === '立直');
assert(!!reachBtn, 'C: riichi button should be offered');
reachBtn.click();
assert($id('hand0').classList.contains('reach-mode'),
  'C: hand should be in reach-mode while riichi is armed');
let reachOkCount = 0, declaringDim = -1, otherDim = -1;
for (const t of handTiles()) {
  if (t.classList.contains('reach-ok')) reachOkCount++;
  const src = t.children[0] ? t.children[0].src : '';
  if (src.includes('Sou5') && !src.includes('Dora')) declaringDim = t.classList.contains('dim') ? 1 : 0;
  if (src.includes('Man2')) otherDim = t.classList.contains('dim') ? 1 : 0;
}
assert(reachOkCount === 0, 'C: no tile may carry a frame highlight (reach-ok)');
assert(declaringDim === 0, 'C: declaring tile (5s) must NOT be dimmed');
assert(otherDim === 1, 'C: non-declaring tile (2m) must be dimmed');

/* ---- D: no visual difference in normal mode ---- */
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'tsumo', actor: 0, pai: '2p' });
// 'E' is deliberately NOT among the discard options.
const discardsD = ['2m','3m','4m','3p','4p','5p','6s','7s','8s','9s','F','5s','2p']
  .map((p) => ({ pai: p, riichi: false }));
onRequest({ kind: 'draw', options: { discards: discardsD, tsumo: false,
  nuki: false, ankan: [], kakan: [], kyushu: false } });
for (const t of handTiles()) {
  const src = t.children[0] ? t.children[0].src : '';
  if (src.includes('Ton'))
    assert(!t.classList.contains('dim') && !t.classList.contains('clickable'),
      'D: non-discardable tile must look plain in normal mode (no dim)');
  if (src.includes('Man2'))
    assert(t.classList.contains('clickable') && !t.classList.contains('dim'),
      'D: discardable tile is clickable but not dimmed in normal mode');
}

/* ---- E: auto-play toggles ---- */
Atomics.store(sabI32, 0, 0); // drop section B's leftover flag
buildToggles();
const togBtn = (key) => $id('toggles').children.find((b) => b.id === 'tog-' + key);
assert(togBtn('autoWin') && togBtn('noCalls') && togBtn('autoNuki'),
  'E: the three toggle buttons exist');
assert(!settings.autoWin && !settings.noCalls && !settings.autoNuki,
  'E: all toggles default to OFF');
assert(!togBtn('autoWin').classList.contains('on'),
  'E: toggle buttons start in the off state');
function lastSent() {
  if (Atomics.load(sabI32, 0) !== 1) return null;
  const len = Atomics.load(sabI32, 1);
  const o = JSON.parse(new TextDecoder().decode(sabU8.slice(8, 8 + len)));
  Atomics.store(sabI32, 0, 0);
  return o;
}
const drawReq = (opts, drawn) => onRequest({ kind: 'draw',
  view: { drawn, self: S.me, riichi: S.riichi.slice() },
  options: Object.assign({ discards: [], tsumo: false,
    nuki: false, ankan: [], kakan: [], kyushu: false }, opts) });
const actBtn = (label) => $id('actions').children
  .find((b) => b.textContent === label);

// E1: auto-win takes a tsumo automatically.
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'tsumo', actor: 0, pai: '5s' });
togBtn('autoWin').click();
assert(settings.autoWin && togBtn('autoWin').classList.contains('on'),
  'E1: clicking the toggle turns auto-win ON');
drawReq({ tsumo: true, discards: [{ pai: '5s', riichi: false }] }, '5s');
let sent = lastSent();
assert(sent && sent.action === 'tsumo',
  'E1: auto-win should send tsumo, got ' + JSON.stringify(sent));
assert(currentReq === null, 'E1: request consumed by auto-win');

// E2: with auto-win OFF the same request stops for a decision.
togBtn('autoWin').click();
drawReq({ tsumo: true, discards: [{ pai: '5s', riichi: false }] }, '5s');
assert(lastSent() === null && currentReq !== null,
  'E2: tsumo decision must stop when auto-win is OFF');
actBtn('ツモ').click();
sent = lastSent();
assert(sent && sent.action === 'tsumo', 'E2: manual tsumo button still works');

// E3: no-calls passes a pon; a ron chance still stops (auto-win off).
togBtn('noCalls').click();
onRequest({ kind: 'discard_response',
  context: { discarder: 1, pai: '5s' },
  options: { ron: false, pon: true, daiminkan: false, pass: true } });
sent = lastSent();
assert(sent && sent.action === 'pass',
  'E3: no-calls should auto-pass a pon, got ' + JSON.stringify(sent));
const ronAndCalls = { kind: 'discard_response',
  context: { discarder: 1, pai: '2p' },
  options: { ron: true, pon: true, daiminkan: true, pass: true } };
onRequest(ronAndCalls);
assert(lastSent() === null && currentReq !== null,
  'E3: ron chance must stop even with no-calls ON (auto-win OFF)');
assert(actBtn('ロン') && actBtn('パス') && !actBtn('ポン') && !actBtn('大明槓'),
  'C9: no-calls hides both calls while leaving ron and pass');
togBtn('noCalls').click();
assert(actBtn('ポン') && actBtn('大明槓'),
  'C9: switching no-calls off restores both calls on the pending request');
togBtn('noCalls').click();
assert(!actBtn('ポン') && !actBtn('大明槓') && lastSent() === null,
  'C9: switching no-calls on hides both calls without answering ron');
actBtn('パス').click();
lastSent();

// E4: auto-win takes the ron even with no-calls on.
togBtn('autoWin').click();
onRequest({ kind: 'discard_response',
  context: { discarder: 1, pai: '5s' },
  options: { ron: true, pon: true, daiminkan: false, pass: true } });
sent = lastSent();
assert(sent && sent.action === 'ron',
  'E4: auto-win should send ron, got ' + JSON.stringify(sent));
togBtn('autoWin').click(); // back OFF
togBtn('noCalls').click(); // back OFF

// E5: auto-nuki fires on a draw offer.
togBtn('autoNuki').click();
drawReq({ nuki: true, discards: [{ pai: '5s', riichi: false }] }, '5s');
sent = lastSent();
assert(sent && sent.action === 'nuki',
  'E5: auto-nuki should send nuki, got ' + JSON.stringify(sent));
togBtn('autoNuki').click(); // back OFF

// E6: riichi locks discards to auto-tsumogiri.
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'tsumo', actor: 0, pai: '2p' });
onEvent({ type: 'reach', actor: 0 });
onEvent({ type: 'dahai', actor: 0, pai: '5s', tsumogiri: false });
assert(S.riichi[0] === true, 'E6: riichi state tracked');
onEvent({ type: 'tsumo', actor: 0, pai: '7s' });
drawReq({ discards: [{ pai: '7s', riichi: false }] }, '7s');
assert(lastSent() === null && currentReq !== null &&
  autoPaceReq === currentReq,
  'E6: riichi auto-tsumogiri is paced, not instant');
// Cancel the pace timer here; driver2 verifies it fires.
clearTimeout(autoPaceTimer); autoPaceTimer = null;
autoPaceReq = null; currentReq = null;

// E7: ... but an offered ankan stops the auto-tsumogiri.
onEvent({ type: 'tsumo', actor: 0, pai: '7s' });
drawReq({ discards: [{ pai: '7s', riichi: false }], ankan: ['7s'] }, '7s');
assert(lastSent() === null && currentReq !== null,
  'E7: an offered ankan must stop the riichi auto-tsumogiri');
$id('actions').children.find((b) => b.textContent.indexOf('暗槓') === 0).click();
sent = lastSent();
assert(sent && sent.action === 'ankan', 'E7: manual ankan still works');

// E8: an offered nuki stops too; toggling auto-nuki ON mid-request
// applies to the pending request immediately.
onEvent({ type: 'tsumo', actor: 0, pai: 'N' });
drawReq({ discards: [{ pai: 'N', riichi: false }], nuki: true }, 'N');
assert(lastSent() === null && currentReq !== null,
  'E8: an offered nuki must stop the riichi auto-tsumogiri');
togBtn('autoNuki').click();
sent = lastSent();
assert(sent && sent.action === 'nuki',
  'E8: toggling auto-nuki ON should nuki the pending request, got ' +
  JSON.stringify(sent));
togBtn('autoNuki').click(); // back OFF

// E9: a tsumo chance under riichi still stops when auto-win is OFF.
onEvent({ type: 'tsumo', actor: 0, pai: '7s' });
drawReq({ tsumo: true, discards: [{ pai: '7s', riichi: false }] }, '7s');
assert(lastSent() === null && currentReq !== null,
  'E9: riichi tsumo chance must stop when auto-win is OFF');
actBtn('ツモ').click();
lastSent();

/* ---- C03: riichi with ankan, only the drawn copy can be discarded ---- */
S = freshKyoku(); S.me = 0;
startKyoku(['1m','1m','1m','2p','3p','4p','3p','4p','5p','6p','7p','8p','5s']);
// Leave the event-derived state behind the request snapshot.
onRequest({ kind: 'draw', view: { self: 0, riichi: [true, false, false],
  drawn: '1m' }, options: { discards: [{ pai: '1m', riichi: false }],
  ankan: ['1m'], kakan: [] } });
const ones = handTiles().filter((tile) => tile.children[0].src.includes('Man1'));
const drawnOne = ones.find((tile) => tile.classList.contains('drawn'));
assert(ones.length === 4 && drawnOne &&
  ones.filter((tile) => tile.classList.contains('clickable')).length === 1 &&
  drawnOne.classList.contains('clickable') && actBtn('暗槓 1m'),
  'C03: only the drawn 1m should be clickable while ankan is offered');
ones[0]?.click();
assert(selectedIdx().length === 0 && lastSent() === null,
  'C03: a concealed 1m must never be selected or discarded');
$id('hand0').children.find((tile) => tile.classList.contains('drawn'))?.click();
$id('hand0').children.find((tile) => tile.classList.contains('drawn'))?.click();
sent = lastSent();
assert(sent && sent.action === 'discard' && sent.pai === '1m',
  'C03: clicking the drawn 1m twice sends discard 1m');

/* ---- C04: self win reveal, red winning tile, double ron and reset ---- */
S = freshKyoku(); S.me = 0;
const waitHand = ['1m','1m','1m','3p','4p','6p','7p','8p','2s','3s','4s','6s','6s'];
startKyoku(waitHand);
const redWin = { type: 'hora_detail', actor: 0, han: 3, fu: 40,
  yakuman: 0, tehai: waitHand, pai: '5pr' };
const checkSelfWin = (label) => {
  const tiles = imgSrcs($id('hand0'));
  assert(tiles.length === 14 && tiles.filter((src) => src.includes('Pin5-Dora')).length === 1 &&
    tiles[13].includes('Pin5-Dora') && handTiles()[13].classList.contains('drawn') &&
    !handTiles().some((tile) => tile.classList.contains('clickable')),
    'C04: ' + label + ' should separate exactly one red winning tile');
};
onEvent(redWin);
onEvent({ type: 'hora', actor: 0, target: 2, pai: '5pr', deltas: [5200, 0, -5200] });
checkSelfWin('self ron');
onEvent({ ...redWin, actor: 1,
  tehai: ['9m','9m','9m','1p','2p','3p','3p','4p','7s','8s','9s','7p','7p'] });
onEvent({ type: 'hora', actor: 1, target: 2, pai: '5pr', deltas: [0, 5200, -5200] });
onEvent({ type: 'hora_scores', scores: [40200, 40200, 24600] });
checkSelfWin('double ron');
assert(imgSrcs($id('handR')).length === 14 &&
  imgSrcs($id('handR'))[13].includes('Pin5-Dora'),
  'C04: the second ron winner should also reveal the winning tile');
startKyoku(waitHand);
assert(imgSrcs($id('hand0')).length === 13 &&
  !handTiles().some((tile) => tile.classList.contains('drawn')) &&
  imgSrcs($id('handR')).every((src) => src.includes('Back')),
  'C04: the next kyoku must clear both reveals');
onEvent({ type: 'tsumo', actor: 0, pai: '5pr' });
onEvent(redWin);
onEvent({ type: 'hora', actor: 0, target: 0, pai: '5pr',
  deltas: [5200, -2600, -2600], scores: [40200, 32400, 32400] });
checkSelfWin('self tsumo');

/* ---- F: tile backs use the set's Back.svg; side-seat layout ---- */
// (geometry of the meld stacks is verified separately by an
// analytic rect check over the CSS values)
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
// dora panel: 1 indicator + 4 face-down slots, all backs = Back.svg
srcs = imgSrcs($id('doraPanel'));
assert(srcs.length === 5 && srcs.slice(1).every((s) => s.includes('Back')),
  'F: dora panel face-down slots should use Back.svg, got ' + JSON.stringify(srcs));
// opponent backs carry the .back class (full-bleed Back.svg)
(function () {
  const tiles = [];
  const walk = (el) => {
    if (el._classes && el._classes.has('tile')) tiles.push(el);
    for (const c of el.children) walk(c);
  };
  walk($id('handR'));
  assert(tiles.length === 13 && tiles.every((t) => t._classes.has('back')),
    'F: opponent backs should carry the back class');
  assert(tiles.every((t) => t._classes.has('sz-side')),
    'F: opponent hand tiles should use the side size class');
})();
// an ankan's two face-down tiles are backs too; a side-seat nuki
// row is rotated as a group (tiles inside stay unrotated)
onEvent({ type: 'ankan', actor: 1, consumed: ['3p', '3p', '3p', '3p'] });
onEvent({ type: 'nukidora', actor: 1 });
srcs = imgSrcs($id('meldsR'));
assert(srcs.filter((s) => s.includes('Back')).length === 2,
  'F: ankan should show exactly 2 backs, got ' + JSON.stringify(srcs));
(function () {
  let nuki = null;
  const walk = (el) => {
    if (el._classes && el._classes.has('nuki')) nuki = el;
    for (const c of el.children) walk(c);
  };
  walk($id('meldsR'));
  assert(nuki && String(nuki.style.transform || '').includes('rotate(-90deg)'),
    'F: right-seat nuki row should be rotated as a group');
  const inner = [];
  const walk2 = (el) => {
    if (el._classes && el._classes.has('tile')) inner.push(el);
    for (const c of el.children) walk2(c);
  };
  walk2(nuki);
  assert(inner.length === 1 &&
    !inner[0]._classes.has('rot-r') && !inner[0]._classes.has('rot-l'),
    'F: tiles inside a side nuki group must not be rotated individually');
})();

/* ---- G: turn glow / call banner / discard origin ---- */
const chipFor = (posCls) => $id('center').children
  .find((c) => c._classes.has('cscore') && c._classes.has(posCls));

// G1: the score-chip glow tracks whose turn it is.
S = freshKyoku(); S.me = 0;
startKyoku(HAND13); // oya = 0 = me
assert(chipFor('bottom').classList.contains('turn'),
  'G1: the dealer (me) should be lit at kyoku start');
onEvent({ type: 'tsumo', actor: 1, pai: '?' });
assert(chipFor('right').classList.contains('turn') &&
  !chipFor('bottom').classList.contains('turn'),
  'G1: the glow should move to the right seat on its tsumo');
onEvent({ type: 'dahai', actor: 1, pai: '5s', tsumogiri: true });
assert(chipFor('right').classList.contains('turn'),
  'G1: the glow should stay with the discarder during the response window');
onRequest({ kind: 'draw', options: { discards: discardsD, tsumo: false,
  nuki: false, ankan: [], kakan: [], kyushu: false } });
assert(chipFor('bottom').classList.contains('turn'),
  'G1: a draw request should light my chip');
onRequest({ kind: 'discard_response',
  context: { discarder: 2, pai: '5s' },
  options: { ron: false, pon: false, daiminkan: false, pass: true } });
assert(chipFor('left').classList.contains('turn'),
  'G1: a response window should light the discarder (left seat)');
$id('actions').children.find((b) => b.textContent === 'パス').click();
lastSent();

// G2: pon / kan shout banner (all kans are just カン).
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'tsumo', actor: 0, pai: '5s' });
onEvent({ type: 'dahai', actor: 0, pai: '5s', tsumogiri: true });
onEvent({ type: 'pon', actor: 1, target: 0, pai: '5s',
  consumed: ['5s', '5s'] });
let cb = $id('callBanner');
assert(cb.textContent === 'ポン' && cb.style.display === 'block',
  'G2: pon should shout ポン, got "' + cb.textContent + '" / ' + cb.style.display);
onEvent({ type: 'dahai', actor: 1, pai: '2m', tsumogiri: false });
onEvent({ type: 'kakan', actor: 1, pai: '5s',
  consumed: ['5s', '5s', '5s', '5s'] });
assert(cb.textContent === 'カン' && cb.style.display === 'block',
  'G2: kakan should shout カン, got "' + cb.textContent + '"');
onEvent({ type: 'tsumo', actor: 1, pai: '?' });
onEvent({ type: 'ankan', actor: 1, consumed: ['9s', '9s', '9s', '9s'] });
assert(cb.textContent === 'カン' && cb.style.display === 'block',
  'G2: ankan should shout カン, got "' + cb.textContent + '"');
onEvent({ type: 'tsumo', actor: 1, pai: '?' });
onEvent({ type: 'dahai', actor: 1, pai: '3m', tsumogiri: true });
onEvent({ type: 'daiminkan', actor: 2, target: 1, pai: '3m',
  consumed: ['3m', '3m', '3m'] });
assert(cb.textContent === 'カン' && cb.style.display === 'block',
  'G2: daiminkan should shout カン, got "' + cb.textContent + '"');
// The win presentation has priority: a call during it is not shown.
onEvent({ type: 'hora_detail', actor: 2, han: 2, fu: 30, yakuman: 0,
  tehai: ['1m','2m','3m','4p','5p','6p','7s','8s','9s','2s','3s'],
  pai: '4s' });
onEvent({ type: 'hora', actor: 2, target: 1, pai: '4s',
  deltas: [0, -8000, 8000] });
onEvent({ type: 'hora_scores', scores: [35000, 27000, 43000] });
assert($id('winPanel').style.display === 'flex',
  'G2: win panel should be up before the priority check');
onEvent({ type: 'pon', actor: 0, target: 1, pai: '4s',
  consumed: ['4s', '4s'] });
assert(cb.style.display !== 'block',
  'G2: a call banner must not cover the win presentation');

// G3: drawn-tile separation and the discard's origin.
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'tsumo', actor: 1, pai: '?' });
(function () {
  const kids = $id('handR').children;
  assert(kids.length === 14,
    'G3: right hand should show 14 backs after its tsumo, got ' + kids.length);
  assert(kids[13].classList.contains('drawn-out'),
    'G3: the last back should be the separated drawn tile');
  assert(!kids[12].classList.contains('drawn-out'),
    'G3: only the drawn tile is separated');
})();
onEvent({ type: 'dahai', actor: 1, pai: '6s', tsumogiri: true });
assert(lastFlight && lastFlight.origin === 'drawn' && lastFlight.actor === 1,
  'G3: an opponent tsumogiri should leave from the drawn tile, got ' +
  JSON.stringify(lastFlight));
(function () {
  const kids = $id('handR').children;
  assert(kids.length === 13 &&
    !kids.some((k) => k.classList.contains('drawn-out')),
    'G3: the separation should be gone after the discard');
})();
onEvent({ type: 'tsumo', actor: 1, pai: '?' });
onEvent({ type: 'dahai', actor: 1, pai: '2m', tsumogiri: false });
assert(lastFlight && lastFlight.origin === 'hand',
  'G3: an opponent tedashi should leave from inside the hand, got ' +
  JSON.stringify(lastFlight));
(function () {
  // No layout in the stub -> no flight; the pond tile pops once.
  const cells = $id('pondR').children;
  const t = cells[cells.length - 1].children[0];
  assert(t.classList.contains('discard-anim'),
    'G3: the newest pond tile should carry the one-shot pop');
  render();
  const t2 = $id('pondR').children[cells.length - 1].children[0];
  assert(!t2.classList.contains('discard-anim'),
    'G3: the pop must not replay on a later render');
})();
// My own hand: the drawn tile sits separated at the right end.
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'tsumo', actor: 0, pai: '5s' });
(function () {
  const kids = $id('hand0').children;
  assert(kids[kids.length - 1].classList.contains('drawn'),
    'G3: my drawn tile should sit separated at the right end');
})();
onEvent({ type: 'dahai', actor: 0, pai: '5s', tsumogiri: true });
assert(lastFlight && lastFlight.origin === 'drawn' && lastFlight.actor === 0,
  'G3: my tsumogiri should leave from the drawn tile, got ' +
  JSON.stringify(lastFlight));
onEvent({ type: 'tsumo', actor: 0, pai: '9p' });
onEvent({ type: 'dahai', actor: 0, pai: 'E', tsumogiri: false });
assert(lastFlight && lastFlight.origin === 'hand',
  'G3: my tedashi should leave from the hand tile position, got ' +
  JSON.stringify(lastFlight));
(function () {
  const kids = $id('hand0').children;
  assert(kids.length === 13 &&
    !kids.some((k) => k.classList.contains('drawn')),
    'G3: after tedashi the drawn tile should merge into the sorted hand');
})();

/* ---- I: img recycling (no white flash); meld footprint wrap ---- */
(function () {
  // Count <img> creations from here on: once the pool is warm,
  // re-rendering must not create any new tile image nodes.
  const origCE = document.createElement;
  let imgCreations = 0;
  document.createElement = (tag) => {
    if (tag === 'img') imgCreations++;
    return origCE(tag);
  };
  S = freshKyoku(); S.me = 0;
  startKyoku(HAND13); // warms the pool; not measured
  imgCreations = 0;
  onEvent({ type: 'tsumo', actor: 1, pai: '?' });
  onEvent({ type: 'dahai', actor: 1, pai: '6s', tsumogiri: true });
  onEvent({ type: 'tsumo', actor: 2, pai: '?' });
  onEvent({ type: 'dahai', actor: 2, pai: '9p', tsumogiri: false });
  onEvent({ type: 'tsumo', actor: 0, pai: '5s' });
  onEvent({ type: 'dahai', actor: 0, pai: '5s', tsumogiri: true });
  onEvent({ type: 'ankan', actor: 1, consumed: ['3p', '3p', '3p', '3p'] });
  onEvent({ type: 'nukidora', actor: 2 });
  render();
  assert(imgCreations === 0,
    'I1: re-rendering hands/ponds/melds must not create new tile ' +
    '<img> nodes (a fresh one re-decodes and flashes white), created ' +
    imgCreations);
  document.createElement = origCE;
})();
// A pon's called tile sits in a called-wrap; after a kakan the
// wrap carries the kakan class and holds both stacked tiles.
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'tsumo', actor: 2, pai: '?' });
onEvent({ type: 'dahai', actor: 2, pai: '5s', tsumogiri: true });
onEvent({ type: 'pon', actor: 1, target: 2, pai: '5s',
  consumed: ['5s', '5s'] });
function findWrap(box) {
  let wrap = null;
  const walk = (el) => {
    if (el._classes && el._classes.has('called-wrap')) wrap = el;
    for (const c of el.children) walk(c);
  };
  walk(box);
  return wrap;
}
let wrapI = findWrap($id('meldsR'));
assert(!!wrapI, 'I2: a pon should render its called tile in a called-wrap');
assert(wrapI && !wrapI.classList.contains('kakan'),
  'I2: a plain pon wrap must not be a kakan wrap');
onEvent({ type: 'kakan', actor: 1, pai: '5s',
  consumed: ['5s', '5s', '5s', '5s'] });
wrapI = findWrap($id('meldsR'));
assert(wrapI && wrapI.classList.contains('kakan'),
  'I2: after kakan the wrap should carry the kakan class');
const wrapTiles = wrapI ? wrapI.children
  .filter((c) => c._classes && c._classes.has('tile')) : [];
assert(wrapTiles.length === 2 &&
  wrapTiles.some((t) => t.classList.contains('called')) &&
  wrapTiles.some((t) => t.classList.contains('added')),
  'I2: a kakan wrap should hold the called tile and the added tile');
assert(wrapTiles.every((t) => String(t.style.transform || '')
    .includes('rotate(')),
  'I2: both stacked tiles should carry the sideways rotation');

/* ---- J: live snapshots, exhaustive draws and dora ---- */
S = freshKyoku(); S.me = 0;
const ready13 = ['1p','2p','3p','4s','5sr','6s','7s','8s','9s','E','E','E','P'];
startKyoku(ready13);
onEvent({ type:'hands', tehai:[ready13,ready13,HAND13], drawn:[] });
render();
const backs = id => imgSrcs($id(id)).every(s => s.includes('Back'));
assert(!togBtn('showHands') && backs('handR'), 'J: live snapshots stay hidden');
for (const reason of ['suukaikan','kyushu kyuhai']) {
  assert(onEvent({type:'ryukyoku', reason, tenpai:[true,true,false]}) === 3000 &&
    backs('handR'), 'J: special draw ' + reason);
}
assert(onEvent({type:'ryukyoku', reason:'nagashi mangan', nagashi:1,
  deltas:[-4000,8000,-4000], scores:[31000,43000,31000]}) === WIN_DWELL_MS &&
  backs('handR'), 'J: nagashi panel dwell, no reveal');
assert(onEvent({type:'ryukyoku', reason:'exhaustive', tenpai:[true,true,false]}) === 5000 &&
  !backs('handR') && backs('handL'), 'J: only tenpai opponents open on exhaustive draw');
assert($id('handR').children.some(w => w.children[0].classList.contains('dora')),
  'J: revealed red five marked');
startKyoku(ready13);
assert(backs('handR'), 'J: reveal resets');
onEvent({type:'ryukyoku', reason:'exhaustive', tenpai:[false,false,true]});
assert(backs('hand0') && backs('handR') && !backs('handL'), 'J: self also concealed when not ready');
startKyoku(ready13);
S.dora = ['9m','9s','4pr','N','C'];
assert(['1m','1s','5p','E','P','5sr'].every(isDora) && !isDora('4p'), 'F1: dora cycles');
S.dora = ['1m','E','P'];
assert(['9m','S','F'].every(isDora), 'F1: man, wind, dragon successors');
onEvent({type:'tsumo',actor:0,pai:'N'});
assert(!$id('hand0').children[13].classList.contains('dora'), 'F1: ordinary North unmarked');
onEvent({type:'dora',pai:'W'});
assert($id('hand0').children[13].classList.contains('dora'), 'F1: West indicator marks held North');
assert(onEvent({type:'nukidora', actor:0}) === FLIGHT_DWELL_MS &&
  !$id('melds0').children[0].children[0].children[0].classList.contains('dora'),
  'F1: extracted North unmarked, presentation dwells for its flight');
onEvent({type:'dahai', actor:1, pai:'F'});
assert(['dora','latest'].every(c => $id('pondR').children[0].children[0].classList.contains(c)),
  'F1: river dora retains latest frame');
onEvent({type:'pon',actor:2,target:1,pai:'F',consumed:['F','F']});
assert($id('meldsL').children[0].children[0].children.some(t => t.classList.contains('dora')),
  'F1: meld marked');

/* ---- K: waits and visibility ---- */
assert(waitsFor(ready13).join() === 'P', 'K: standard single wait');
assert(waitsFor(['1p','1p','3p','3p','5pr','5p','7s','7s','E','E','C','C','9m']).join() === '9m',
  'K: seven pairs including red five');
assert(waitsFor(ORPHANS).length === 13 && waitsFor(ORPHANS.slice(1).concat('E')).join() === '1m',
  'K: both kokushi waits');
assert(!waitsFor(['1p','2p','5p','9p','3s','6s','9s','E','S','P','F','N','C']).length,
  'K: scattered hand');
assert(waitsFor(ready13.slice(3), [{tiles:['9m','9m','9m']}]).join() === 'P',
  'K: open hand');
assert(waitsFor(ready13.slice(0,9).concat('2p','3p','F','F')).join() === '1p,4p',
  'K: two-sided wait');
startKyoku(ready13);
S.dora = ['5s','P']; S.nuki[2] = 2;
S.rivers[1].push({pai:'P'});
S.melds[2].push({tiles:['1m','1m','1m'],kind:'pon',called:'1m',from:1});
const left = remainingTiles();
assert(left[tileType('5s')] === 2 && left[tileType('P')] === 1 &&
  left[tileType('N')] === 2 && left[tileType('1m')] === 1,
  'K: red, indicators, river, North, meld counted');
onEvent({type:'tsumo',actor:0,pai:'P'});
onRequest({kind:'draw', options:{discards:[{pai:'P',riichi:true}]}});
for (const armed of [false,true]) {
  if (armed) $id('actions').children[0].click();
  $id('hand0').children[13].click();
  const waitRowK = $id('waits').children[0];
  assert(waitRowK?.children[0].textContent.includes('あなたの待ち') &&
    waitRowK.children[1].children[0].children[0].alt === 'P' &&
    waitRowK.children[1].children[1].textContent === '0枚',
    'K: wait panel shows tile image + 0枚, selected discard counted even in reach mode');
  clearSelection();
  assert(!$id('waits').children.length, 'K: deselect clears waits');
}
currentReq = null; riichiArmed = false;

/* ---- L: karakiri (空切り) is tedashi, drawn instance is tsumogiri ---- */
S = freshKyoku(); S.me = 0;
pendingMyDiscard = null; myDahaiSeq = 0; karakiriSeqs = new Set();
startKyoku(['3p','3p','7s','9s','2m','4m','6m','8m','1p','9p','E','F','5s']);
onEvent({ type: 'tsumo', actor: 0, pai: '3p' });
const discardsL = ['3p','7s','9s','2m','4m','6m','8m','1p','9p','E','F','5s']
  .map((p) => ({ pai: p, riichi: false }));
const reqL = () => onRequest({ kind: 'draw', options: { discards: discardsL,
  tsumo: false, nuki: false, ankan: [], kakan: [], kyushu: false } });
const handIdxOf = (pai, drawn) => $id('hand0').children
  .map((t, i) => (t.children[0]?.alt === pai &&
    t.classList.contains('drawn') === drawn ? i : -1))
  .filter((i) => i >= 0);
reqL();
// Tap a HAND copy of 3p twice: karakiri.
let idxL = handIdxOf('3p', false)[0];
$id('hand0').children[idxL].click();
$id('hand0').children[idxL].click();
assert(pendingMyDiscard && pendingMyDiscard.pai === '3p' &&
  pendingMyDiscard.fromDrawn === false,
  'L: hand-instance discard recorded as not-from-drawn');
// The engine still calls it tsumogiri (type equality); UI must
// reclassify to tedashi everywhere.
onEvent({ type: 'dahai', actor: 0, pai: '3p', tsumogiri: true });
assert(S.rivers[0][0].tsumogiri === false,
  'L: karakiri river tile is tedashi (not greyed)');
assert(lastFlight.origin === 'hand' && lastFlight.tsumogiri === false,
  'L: karakiri flight leaves from the hand, got ' + JSON.stringify(lastFlight));
assert(S.myDrawn === null && S.myHand.length === 13 &&
  S.myHand.filter((n) => n === '3p').length === 2,
  'L: drawn tile merges into the hand after karakiri');
// Now draw 3p again and tap the DRAWN instance: true tsumogiri.
onEvent({ type: 'tsumo', actor: 0, pai: '3p' });
reqL();
idxL = handIdxOf('3p', true)[0];
$id('hand0').children[idxL].click();
$id('hand0').children[idxL].click();
assert(pendingMyDiscard && pendingMyDiscard.fromDrawn === true,
  'L: drawn-instance discard recorded as from-drawn');
onEvent({ type: 'dahai', actor: 0, pai: '3p', tsumogiri: true });
assert(S.rivers[0][1].tsumogiri === true && lastFlight.origin === 'drawn',
  'L: drawn instance stays tsumogiri');
// The fulllog patch flips only the karakiri dahai (own seq 0).
const logL = [
  { type: 'dahai', actor: 0, pai: '3p', tsumogiri: true },
  { type: 'dahai', actor: 1, pai: '3p', tsumogiri: true },
  { type: 'dahai', actor: 0, pai: '3p', tsumogiri: true },
].map((e) => JSON.stringify(e)).join('\n') + '\n';
onEvent({ type: 'fulllog', log: logL });
const patchedL = S.fullLog.trim().split('\n').map((l) => JSON.parse(l));
assert(patchedL[0].tsumogiri === false && patchedL[1].tsumogiri === true &&
  patchedL[2].tsumogiri === true,
  'L: fulllog karakiri patched to tedashi, others untouched');
currentReq = null;

/* ---- M: Tenhou-style result panel (mangan / nagashi) ---- */
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
onEvent({ type: 'hora_detail', actor: 0, han: 5, fu: 30, yakuman: 0,
  yaku: [{name:'riichi',han:1},{name:'ippatsu',han:1},{name:'menzen tsumo',han:1}],
  dora: 1, akadora: 1, nukidora: 0, uradora: 0,
  tehai: HAND13, pai: 'C' });
const dwellM = onEvent({ type: 'hora', actor: 0, target: 0, pai: 'C',
  deltas: [8000, -4000, -4000], scores: [43000, 31000, 31000] });
const panelM = $id('winPanel').innerHTML;
assert(panelM.includes('満貫 4000点∀'),
  'M: dealer mangan tsumo is per-payer + ∀: ' + panelM);
assert(['立直','一発','門前清自摸和','ドラ','赤ドラ'].every((x) => panelM.includes(x)),
  'M: yaku/dora rows: ' + panelM);
assert(dwellM === WIN_DWELL_MS && WIN_PANEL_DELAY_MS === 1500 &&
  WIN_PANEL_FADE_MS === 800 && WIN_PANEL_READ_MS === 4000 &&
  WIN_DWELL_MS === 6300,
  'M: win dwell 1.5s word + 0.8s fade + 4s read = 6.3s, got ' + dwellM);
startKyoku(HAND13);
assert($id('winPanel').style.display === 'none',
  'M: panel clears at the next kyoku');
// Nagashi mangan gets the same panel (ko nagashi: 2000-4000).
const dwellN = onEvent({ type: 'ryukyoku', reason: 'nagashi mangan',
  nagashi: 1, deltas: [-4000, 6000, -2000], scores: [31000, 41000, 33000] });
const panelN = $id('winPanel').innerHTML;
assert($id('winPanel').style.display === 'flex' &&
  panelN.includes('流し満貫 2000-4000') && panelN.includes('+6000'),
  'M: ko nagashi panel split notation: ' + panelN);
assert(dwellN === WIN_DWELL_MS, 'M: nagashi dwell 6.3s, got ' + dwellN);
assert($id('banner').textContent === '流し満貫',
  'M: 流し満貫 word shown before the panel, got ' + $id('banner').textContent);
// Double ron: both winners in the word banner and the panel.
S = freshKyoku(); S.me = 0;
startKyoku(HAND13);
for (const actor of [1, 2]) {
  onEvent({ type: 'hora_detail', actor, han: 2, fu: 30, yakuman: 0,
    yaku: [{name:'tanyao',han:1}], dora: 1, akadora: 0, nukidora: 0,
    uradora: 0, tehai: HAND13.slice(0, 11), pai: '4s' });
  onEvent({ type: 'hora', actor, target: 0, pai: '4s',
    deltas: actor === 1 ? [-4000, 4000, 0] : [-4000, 0, 4000] });
}
onEvent({ type: 'hora_scores', scores: [27000, 39000, 39000] });
assert($id('banner').textContent === 'AI 1 ロン\nAI 2 ロン',
  'M: double ron word lists both winners, got ' + $id('banner').textContent);
assert(($id('winPanel').innerHTML.match(/wp-title/g) || []).length === 2,
  'M: double ron panel has two blocks');
startKyoku(HAND13);
// Tsumo payment notation: ko winner shows the ko-dealer split
// with no ∀, dealer winner shows per-payer + ∀, honba excluded.
// (Dealer is seat 0 in startKyoku.)
function tsumoPanel(actor, han, fu, scores, honba) {
  startKyoku(HAND13);
  if (honba) S.honba = honba;
  onEvent({ type: 'hora_detail', actor, han, fu, yakuman: 0,
    yaku: [{name:'riichi',han:1}], dora: 0, akadora: 0, nukidora: 0,
    uradora: 0, tehai: HAND13, pai: 'C' });
  onEvent({ type: 'hora', actor, target: actor, pai: 'C', scores });
  return $id('winPanel').innerHTML;
}
assert(tsumoPanel(1, 6, 30, [29000, 44000, 32000]).includes('跳満 3000-6000'),
  'M: ko haneman tsumo 3000-6000');
assert(tsumoPanel(1, 5, 30, [31000, 41000, 33000]).includes('満貫 2000-4000'),
  'M: ko mangan tsumo 2000-4000');
assert(tsumoPanel(1, 3, 40, [32400, 38900, 33700]).includes('40符3飜 1300-2600'),
  'M: ko 40fu3han tsumo 1300-2600');
assert(tsumoPanel(0, 6, 30, [47000, 29000, 29000]).includes('跳満 6000点∀'),
  'M: dealer haneman tsumo 6000点∀');
// 2 honba: payers add 200 each, the title split is unchanged.
assert(tsumoPanel(1, 6, 30, [28800, 44400, 31800], 2).includes('跳満 3000-6000'),
  'M: honba stays out of the tsumo title');
// Dealer nagashi mangan: per-payer + ∀.
startKyoku(HAND13);
onEvent({ type: 'ryukyoku', reason: 'nagashi mangan',
  nagashi: 0, deltas: [8000, -4000, -4000], scores: [43000, 31000, 31000] });
assert($id('winPanel').innerHTML.includes('流し満貫 4000点∀'),
  'M: dealer nagashi 4000点∀: ' + $id('winPanel').innerHTML);
startKyoku(HAND13);
// Title tiers.
assert(winTitle({han:6,fu:30}, '12000点') === '跳満 12000点', 'M: haneman');
assert(winTitle({han:4,fu:40}, '8000点') === '満貫 8000点', 'M: kiriage-free mangan cap');
assert(winTitle({han:13,fu:30,yakuman:1,kazoe:true}, '8000-16000') === '数え役満 8000-16000',
  'M: kazoe yakuman');
assert(winTitle({han:26,fu:0,yakuman:2}, '64000点') === 'ダブル役満 64000点',
  'M: double yakuman');

JSON.stringify(failures);
`;

/* ---------------- driver 2: section H (needs layout) ---------------- */
// Runs after the harness stubs getBoundingClientRect onto every
// created element, so captureFlightSource / runFlight take the
// real flight path (A-G above deliberately run without layout).
const driver2 = String.raw`
'use strict';
(async () => {
  const F = [];
  const A = (cond, msg) => { if (!cond) F.push(msg); };
  const $id2 = (id) => document.getElementById(id);
  const flightsInTable = () => {
    const out = [];
    const walk = (el) => {
      if (el._classes && el._classes.has('flight')) out.push(el);
      for (const c of el.children) walk(c);
    };
    walk($id2('table'));
    return out;
  };
  const lastFlightTransform = () => {
    const fl = flightsInTable();
    return fl.length ? String(fl[fl.length - 1].style.transform || '') : null;
  };

  /* ---- H1: riichi shout banner ---- */
  S = freshKyoku(); S.me = 0;
  startKyoku(HAND13);
  onEvent({ type: 'tsumo', actor: 1, pai: '?' });
  onEvent({ type: 'reach', actor: 1 });
  const cbH = $id2('callBanner');
  A(cbH.textContent === '立直' && cbH.style.display === 'block',
    'H1: an opponent riichi should shout 立直, got "' + cbH.textContent +
    '" / ' + cbH.style.display);
  onEvent({ type: 'dahai', actor: 1, pai: '5s', tsumogiri: false });
  onEvent({ type: 'tsumo', actor: 0, pai: '2p' });
  onEvent({ type: 'reach', actor: 0 });
  A(cbH.textContent === '立直' && cbH.style.display === 'block',
    'H1: my own riichi should shout 立直 too, got "' + cbH.textContent +
    '" / ' + cbH.style.display);
  onEvent({ type: 'dahai', actor: 0, pai: '5s', tsumogiri: false });
  // The win presentation has priority over the riichi shout.
  onEvent({ type: 'hora_detail', actor: 2, han: 2, fu: 30, yakuman: 0,
    tehai: ['1m','2m','3m','4p','5p','6p','7s','8s','9s','2s','3s'],
    pai: '4s' });
  onEvent({ type: 'hora', actor: 2, target: 1, pai: '4s',
    deltas: [0, -8000, 8000] });
  onEvent({ type: 'hora_scores', scores: [35000, 27000, 43000] });
  A($id2('winPanel').style.display === 'flex',
    'H1: the win panel should be up before the priority check');
  hideCallBanner();
  onEvent({ type: 'reach', actor: 1 });
  A(cbH.style.display !== 'block',
    'H1: a riichi shout must not cover the win presentation');

  /* ---- H2: flight rotation + the dahai dwell ---- */
  S = freshKyoku(); S.me = 0;
  startKyoku(HAND13);
  const dwellTsumo = onEvent({ type: 'tsumo', actor: 1, pai: '?' });
  A(dwellTsumo === BOT_TSUMO_PACE_MS,
    'H2: a bot tsumo dwells for the discard pace, got ' + dwellTsumo);
  const flightsBefore = flightsInTable().length;
  const dwellR = onEvent({ type: 'dahai', actor: 1, pai: '6s', tsumogiri: true });
  A(dwellR >= 160,
    'H2: a dahai should dwell for its flight (>=160ms), got ' + dwellR);
  A(flightsInTable().length === flightsBefore + 1,
    'H2: the dahai should launch exactly one flight clone');
  let tf = lastFlightTransform();
  A(tf !== null && tf.includes('rotate(-90deg)'),
    'H2: a right-seat flight should carry rotate(-90deg) from the ' +
    'first frame, got ' + tf);
  A(tf !== null && tf.includes('translate('),
    'H2: the flight transform should compose translate + rotate, got ' + tf);
  onEvent({ type: 'tsumo', actor: 2, pai: '?' });
  onEvent({ type: 'dahai', actor: 2, pai: '6s', tsumogiri: true });
  tf = lastFlightTransform();
  A(tf !== null && tf.includes('rotate(90deg)'),
    'H2: a left-seat flight should carry rotate(90deg), got ' + tf);
  onEvent({ type: 'tsumo', actor: 0, pai: '9p' });
  onEvent({ type: 'dahai', actor: 0, pai: '9p', tsumogiri: true });
  tf = lastFlightTransform();
  A(tf !== null && tf.includes('rotate(0deg)'),
    'H2: a self flight should carry rotate(0deg), got ' + tf);
  // A riichi declaration tile settles sideways (inline rotation
  // on the pond tile: 180deg for the right seat); the flight
  // must use that same rotation, not the river's base rotation.
  onEvent({ type: 'tsumo', actor: 1, pai: '?' });
  onEvent({ type: 'reach', actor: 1 });
  onEvent({ type: 'dahai', actor: 1, pai: '2m', tsumogiri: false });
  tf = lastFlightTransform();
  A(tf !== null && tf.includes('rotate(180deg)'),
    'H2: a right-seat riichi flight should carry rotate(180deg), got ' + tf);
  // pondRotation itself: the seat classes and the inline override.
  A(pondRotation($id2('pondR').children[0].children[0]) === -90,
    'H2: pondRotation should read the right river base as -90');
  A(pondRotation($id2('pondL').children[0].children[0]) === 90,
    'H2: pondRotation should read the left river base as 90');
  A(pondRotation($id2('pondR').children[1].children[0]) === 180,
    'H2: pondRotation should read a riichi tile inline rotation as 180');

  /* ---- H3: the pump serializes discards ---- */
  S = freshKyoku(); S.me = 0;
  startKyoku(HAND13);
  msgQueue.length = 0;
  if (pumpTimer !== null) { clearTimeout(pumpTimer); pumpTimer = null; }
  const evMsg = (e) => ({ type: 'event', data: JSON.stringify(e) });
  msgQueue.push(evMsg({ type: 'tsumo', actor: 1, pai: '?' }));
  msgQueue.push(evMsg({ type: 'dahai', actor: 1, pai: '6s', tsumogiri: true }));
  msgQueue.push(evMsg({ type: 'tsumo', actor: 2, pai: '?' }));
  pumpQueue();
  A(S.counts[1] === 14, 'H3: the first tsumo should be applied at once');
  A(S.rivers[1].length === 0, 'H3: the dahai should still be queued');
  await new Promise((r) => setTimeout(r, 60));
  A(S.rivers[1].length === 0,
    'H3: the bot dahai waits out the tsumo pace beat');
  await new Promise((r) => setTimeout(r, 240));
  A(S.rivers[1].length === 1, 'H3: the dahai should be applied next');
  A(S.counts[2] === 13,
    'H3: the next tsumo must wait for the discard flight to finish');
  await new Promise((r) => setTimeout(r, 240));
  A(S.counts[2] === 14,
    'H3: the next tsumo should be applied once the flight dwell elapsed');
  if (pumpTimer !== null) { clearTimeout(pumpTimer); pumpTimer = null; }
  msgQueue.length = 0;

  /* ---- H4: meld flights and queued input ---- */
  const call = (e, n) => {
    if (e.target === undefined) for (const cleanup of flightCleanups) cleanup();
    const dwell = onEvent(e);
    const want = e.actor === S.me ? FLIGHT_DWELL_MS
      : (e.type === 'pon' || e.type === 'daiminkan'
          ? BOT_CALL_PACE_MS : BOT_RINSHAN_CALL_PACE_MS);
    A(dwell === want && flightsInTable().length === n,
      'H4: clone count and dwell for ' + e.type + ' got ' + dwell);
  };
  startKyoku(['N','E','E','E','F','F','F','F','1p','2p','3p','5s','5s']);
  call({type:'nukidora', actor:0},1);
  call({type:'ankan', actor:0, consumed:Array(4).fill('F')},4);
  onEvent({type:'dahai',actor:1,pai:'E'});
  call({type:'pon',actor:0,target:1,pai:'E',consumed:['E','E']},3);
  call({type:'kakan',actor:0,pai:'E',consumed:Array(4).fill('E')},1);
  onEvent({type:'dahai',actor:0,pai:'5s'});
  call({type:'daiminkan',actor:2,target:0,pai:'5s',consumed:Array(3).fill('5s')},4);
  await new Promise(r => setTimeout(r, 220));
  A(!flightsInTable().length, 'H4: cleanup after dwell');
  startKyoku(['P','P',...HAND13.slice(2)]);
  onEvent({type:'dahai',actor:2,pai:'P'});
  currentReq = null;
  msgQueue.push(evMsg({type:'pon',actor:0,target:2,pai:'P',consumed:['P','P']}),
    {type:'request',data:JSON.stringify({kind:'draw',options:{discards:[{pai:'E'}]}})});
  pumpQueue();
  A(!currentReq && msgQueue.length === 1, 'H4: post-pon request queued');
  await new Promise(r => setTimeout(r, 300));
  A(currentReq?.kind === 'draw', 'H4: post-pon request delivered');
  currentReq = null;

  /* ---- H5: riichi auto-tsumogiri pace ---- */
  S = freshKyoku(); S.me = 0;
  startKyoku(HAND13);
  onEvent({ type: 'tsumo', actor: 0, pai: '2p' });
  onEvent({ type: 'reach', actor: 0 });
  onEvent({ type: 'dahai', actor: 0, pai: '5s', tsumogiri: false });
  onEvent({ type: 'tsumo', actor: 0, pai: '7s' });
  Atomics.store(sabI32, 0, 0);
  onRequest({ kind: 'draw',
    view: { drawn: '7s', self: 0, riichi: S.riichi.slice() },
    options: { discards: [{ pai: '7s', riichi: false }], tsumo: false,
      nuki: false, ankan: [], kakan: [], kyushu: false } });
  A(Atomics.load(sabI32, 0) === 0 && currentReq !== null,
    'H5: auto-tsumogiri waits for its pace beat');
  await new Promise(r => setTimeout(r, RIICHI_AUTO_PACE_MS + 120));
  const lenH5 = Atomics.load(sabI32, 1);
  const sentH5 = Atomics.load(sabI32, 0) === 1
    ? JSON.parse(new TextDecoder().decode(sabU8.slice(8, 8 + lenH5))) : null;
  A(sentH5 && sentH5.action === 'discard' && sentH5.pai === '7s',
    'H5: auto-tsumogiri fires after the beat, got ' + JSON.stringify(sentH5));
  Atomics.store(sabI32, 0, 0);

  return JSON.stringify(F);
})()
`;

(async () => {
  let failures;
  try {
    failures = JSON.parse(vm.runInContext(driver, sandbox, { filename: 'driver.js' }));
  } catch (e) {
    console.error('driver error:', e);
    process.exit(1);
  }

  // Stub layout for section H: every element created from now on
  // reports a generic rect (and the table a fixed one), so the
  // flight path -- not the pop fallback -- is exercised.
  const origCreateElement = documentStub.createElement;
  documentStub.createElement = (tag) => {
    const el = origCreateElement(tag);
    el.getBoundingClientRect = () => el._rect ||
      { left: 120, top: 120, width: 28, height: 38, right: 148, bottom: 158 };
    return el;
  };
  documentStub.getElementById('table').getBoundingClientRect = () =>
    ({ left: 0, top: 0, width: 400, height: 400, right: 400, bottom: 400 });
  try {
    const extra = JSON.parse(await vm.runInContext(driver2, sandbox,
                                                   { filename: 'driver2.js' }));
    failures.push(...extra);
  } catch (e) {
    console.error('driver2 error:', e);
    process.exit(1);
  }

  await checkWorkerMessages(failures);

// CSS side of C/D: hand tiles carry no glow/frame at all (the
// clickable and selected rules must not set a box-shadow), and no
// reach-ok styling may remain anywhere in the page.
if (/\.hand \.tile\.clickable\s*\{[^}]*box-shadow/.test(html))
  failures.push('C: clickable hand tiles must not carry a glow/frame (box-shadow)');
if (/\.hand \.tile\.selected\s*\{[^}]*box-shadow/.test(html))
  failures.push('C: the selected hand tile must not carry a glow/frame (box-shadow)');
if (html.includes('reach-ok'))
  failures.push('C: reach-ok styling/logic still present in index.html');

// F (CSS/file side): the '?' placeholder is gone -- backs come
// from the tile set's own Back.svg, and the pond tiles are
// 4.05x5.4cqw (90% of the earlier enlarged 4.5x6 size).
if (html.includes('Blank.svg'))
  failures.push('F: Blank.svg placeholder still referenced in index.html');
if (!html.includes("return 'Back.svg'"))
  failures.push('F: tileFile should map ? to Back.svg');
if (!/\.sz-pond\s*\{\s*width: 4\.05cqw; height: 5\.4cqw;/.test(html))
  failures.push('F: pond tile size should be 4.05x5.4cqw');

// I (source side): tile images come from the recycling pool,
// and the meld called tile's wrap reserves its sideways
// footprint (kakan: two footprints tall).
if (!html.includes('imgPool') || !html.includes('harvestImgs'))
  failures.push('I1: tile images should be recycled via the img pool');
if (!/\.meld \.called-wrap\s*\{[^}]*width: 5\.4cqw; height: 4\.05cqw;/.test(html))
  failures.push('I2: called-wrap should reserve the sideways footprint 5.4x4.05cqw');
if (!/\.meld \.called-wrap\.kakan\s*\{\s*height: 8\.1cqw;/.test(html))
  failures.push('I2: kakan wrap should be two footprints tall (8.1cqw)');

// H (source side): riichi goes through the same shout banner as
// pon / kan, and the flight transform composes its rotation
// instead of replacing it.
if (!html.includes("showCall('立直')"))
  failures.push('H1: the reach event should shout 立直 via showCall');
if (!/flightTransform[\s\S]*?rotate\(/.test(html))
  failures.push('H2: flightTransform should compose translate + rotate');

if (/<header>[\s\S]*?<button[^>]*>[\s\S]*?<\/header>/.test(html))
  failures.push('Header must contain no game buttons');
if (!html.includes("e.type === 'hands'"))
  failures.push('J: the page should consume hands snapshots');

// iOS double-tap zoom / long-press callout suppression.
if (!/name="viewport"[^>]*user-scalable=no/.test(html) ||
    !/name="viewport"[^>]*maximum-scale=1/.test(html))
  failures.push('iOS: viewport must disable user scaling');
if (!/\*\s*\{[^}]*touch-action: manipulation/.test(html))
  failures.push('iOS: touch-action manipulation must apply globally');
if (!html.includes('-webkit-touch-callout: none'))
  failures.push('iOS: long-press callout must be suppressed');
if (!html.includes("addEventListener('dblclick'") ||
    !html.includes("addEventListener('gesturestart'"))
  failures.push('iOS: dblclick/gesturestart must be swallowed');
for (const id of ['prevDecision', 'nextDecision', 'winPanel'])
  if (!html.includes('id="' + id + '"'))
    failures.push('markup must contain #' + id);

if (failures.length) {
  for (const f of failures) console.log('FAIL:', f);
  console.log(`TEST FAILED (${failures.length})`);
  process.exit(1);
}
console.log('TEST PASSED');
})();
