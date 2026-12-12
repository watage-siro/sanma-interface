// Build with ./build_wasm.sh --node, then run node test/test_analyze.cjs.
'use strict';
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const GameModule = require('./game-node.js');

async function main() {
  // Reuse the hanchan gate's deterministic human policy and SAB driver.
  execFileSync(process.execPath, [path.join(__dirname, 'test_hanchan.cjs'), '42', '0'],
    {stdio:'inherit'});
  const log = fs.readFileSync(path.join(__dirname, 'test-hanchan-log.jsonl'), 'utf8');
  const events = log.trim().split('\n').map(JSON.parse);
  const mod = await GameModule({});
  const analyze = pos => JSON.parse(mod.ccall('analyze_position', 'string',
    ['string','number'], [log, pos]));
  assert.equal(analyze(-1).ok, false);
  assert.equal(analyze(events.length).ok, false);
  const stats = {bot:0, matches:0, mismatches:0, human:0, evaluated:0, reachRows:0};
  const actions = {};
  let declarations = 0;
  let known = false;
  for (const [pos, e] of events.entries()) {
    if (!['dahai','reach','nukidora','ankan','kakan'].includes(e.type) &&
        !(e.type === 'hora' && e.actor === e.target)) {
      if (e.type === 'hora' || pos === 2) assert.equal(analyze(pos).ok, false);
      continue;
    }
    const r = analyze(pos);
    assert.equal(r.ok, true, 'pos ' + pos + ': ' + r.error);
    assert.equal(r.seat, e.actor);
    const pai = e.type === 'reach' ? events[pos+1].pai :
      e.type === 'nukidora' ? 'N' : e.type === 'ankan' ? e.consumed[0] : e.pai;
    assert.deepEqual(r.actual, {type:e.type, pai}, 'actual at ' + pos);
    // Reach and its dahai encode a single onDraw action. Check BOTH
    // positions against the declaration and its exact physical tile.
    const declaration = e.type === 'dahai' && events[pos-1].type === 'reach';
    const type = declaration ? 'reach' : e.type;
    if (e.actor !== 0) {
      stats.bot++;
      if (declaration) declarations++;
      else actions[type] = (actions[type] || 0) + 1;
      if (r.botAction.type === type && r.botAction.pai === pai) stats.matches++;
      else {
        stats.mismatches++;
        console.error({pos, expected:{type,pai}, botAction:r.botAction, note:r.note});
      }
    } else stats.human++;

    const rows = r.candidates;
    if (rows.length) stats.evaluated++;
    else assert.ok(r.note, 'missing bypass reason at ' + pos);
    for (const [i,c] of rows.entries()) {
      assert.ok(['dahai','reach'].includes(c.action) && typeof c.pai === 'string' &&
        typeof c.eligible === 'boolean' && [c.value,c.A,c.L,c.winProb].every(Number.isFinite),
        'invalid row at ' + pos);
      if (c.action === 'reach') stats.reachRows++;
      // Selector ranks eligible rows first, then descending V in each group.
      if (i) {
        const prev = rows[i-1];
        assert.ok(prev.eligible === c.eligible ? prev.value >= c.value : prev.eligible,
          'incorrect order at ' + pos);
      }
    }
    if (pos === 19) {
      assert.equal(rows.slice(0,3).length, 3);
      assert.equal(rows[0].pai, '6p');
      known = true;
    }
  }
  console.log('oracle', JSON.stringify(stats), 'bot actions', JSON.stringify(actions),
    'additional declaration discards', declarations);
  assert.ok(known && stats.human && stats.bot && stats.reachRows);
  assert.equal(stats.mismatches, 0);
  console.log('ANALYSIS TEST PASSED');
}
main().catch(err => { console.error(err); process.exitCode = 1; });
