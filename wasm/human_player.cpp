#include "human_player.h"

#include <algorithm>
#include <cstring>
#include <set>

#include <nlohmann/json.hpp>

#include "score.h"
#include "shanten.h"

// JS bridge (wasm/bridge.js, linked via --js-library).
extern "C" {
void js_post_request(const char* s, int len);
int js_wait_action(char* out, int cap);
}

namespace sim {
namespace {

using nlohmann::json;
using namespace sanma;

// ------------------------------------------------------------------
// Tile name <-> PhysTile
// ------------------------------------------------------------------

PhysTile parsePai(const std::string& s) {
    PhysTile t{-1, false};
    if (s.empty()) return t;
    std::string base = s;
    if (base.back() == 'r') {
        t.red = true;
        base.pop_back();
    }
    if (base.size() == 1) {
        const char* order[7] = {"E", "S", "W", "N", "P", "F", "C"};
        for (int i = 0; i < 7; ++i)
            if (base == order[i]) {
                t.type = 27 + i;
                return t;
            }
        return t;
    }
    if (base.size() == 2 && base[0] >= '1' && base[0] <= '9') {
        const int num = base[0] - '1';
        if (base[1] == 'm') t.type = num;
        else if (base[1] == 'p') t.type = 9 + num;
        else if (base[1] == 's') t.type = 18 + num;
    }
    return t;
}

// ------------------------------------------------------------------
// Furiten (mirrors the sim helper removed in D01-2 chunk 6 when the
// bot side moved to the legal API; HumanPlayer still re-checks
// legality locally -- D01 debt, to be replaced by the shared
// legalActions API when that migration reaches the interface)
// ------------------------------------------------------------------

bool isFuriten(const View& v) {
    if (v.selfTempFuriten || v.selfRiichiFuriten) return true;
    const Counts closed = countsOf(v.hand);
    for (int t : shapeWaits(closed, (int)v.melds[v.self].size()))
        if (v.discardCounts[v.self][t] > 0) return true;
    return false;
}

// ------------------------------------------------------------------
// Win detection (mirrors sim/players.cpp playerScoreCtx / tsumoWin /
// ronWin, plus the engine's situational fu path)
// ------------------------------------------------------------------

ScoreContext playerScoreCtx(const View& v, bool tsumo, int winReds) {
    ScoreContext c;
    c.seatWind = v.seatWind();
    c.roundWind = v.roundWind;
    c.tsumo = tsumo;
    c.riichi = v.riichi[v.self] ? (v.dblRiichi[v.self] ? 2 : 1) : 0;
    c.doraIndicators = v.doraIndicators;
    c.nukidora = v.nuki[v.self];
    c.redFives = redsOf(v.hand) + redsOfMelds(v.melds[v.self]) + winReds;
    return c;
}

bool situationalWin(const View& v, int winType, bool tsumo) {
    // Rinshan / haitei / houtei / chankan as the only yaku: the hand
    // is complete and has a fu decomposition (engine evalWin path).
    // The wait check runs on the hand WITHOUT the winning tile:
    // shapeWaits skips any type already held four times, so with
    // the drawn tile still included, a fourth-copy draw (the win
    // tile making four of a kind in the raw counts) never registers
    // as a wait and the situational tsumo is never offered -- the
    // engine judges the same hand on the drawn-reduced counts and
    // accepts it (Codex interface audit A2).
    Counts closed = countsOf(v.hand);
    if (tsumo) closed[winType]--;
    const auto waits = shapeWaits(closed, (int)v.melds[v.self].size());
    if (std::find(waits.begin(), waits.end(), winType) == waits.end())
        return false;
    ScoreContext ctx = playerScoreCtx(v, tsumo, 0);
    return fuForCompleteHand(closed, toScoreMelds(v.melds[v.self]),
                             winType, ctx) > 0;
}

bool tsumoWin(const View& v) {
    if (!v.hasDrawn) return false;
    const Counts c = countsOf(v.hand);
    if (static_cast<int>(v.hand.size()) % 3 != 2) return false;
    // Completeness gate. shantenFast() targets a full 4-set hand,
    // so on the closed part of a melded hand (11/8/5 tiles) it can
    // never return -1: no open hand was ever offered tsumo, and the
    // scoreHand check below never ran (2026-12-10 report: honitsu +
    // hatsu pon hand drew its winning tile, no tsumo button). With
    // melds, the closed part only needs (4 - melds) sets + a pair,
    // and chiitoi / kokushi completions are impossible with melds,
    // so the standard-form check is sufficient there. Menzen keeps
    // the shantenFast gate, which also covers chiitoi / kokushi.
    const int meldSets = static_cast<int>(v.melds[v.self].size());
    const bool complete =
        meldSets == 0
            ? shantenFast(c) == -1
            : shantenStandardFor(c, 4 - meldSets) == -1;
    if (!complete) return false;
    Counts closed = c;
    closed[v.drawn.type]--;
    ScoreContext ctx = playerScoreCtx(v, true, 0);
    if (v.liveDraws == 1 && v.callsMade == 0) {
        ctx.tenhou = (v.self == v.dealer);
        ctx.chiihou = (v.self != v.dealer);
    }
    ScoreResult r = scoreHand(closed, toScoreMelds(v.melds[v.self]),
                              v.drawn.type, ctx);
    if (r.win) return true;
    if (v.drawnFromRinshan || v.drawable == 0)
        return situationalWin(v, v.drawn.type, true);
    return false;
}

bool ronWin(const View& v, PhysTile tile, bool situational) {
    if (static_cast<int>(v.hand.size()) % 3 != 1) return false;
    ScoreContext ctx = playerScoreCtx(v, false, tile.red ? 1 : 0);
    ScoreResult r = scoreHand(countsOf(v.hand),
                              toScoreMelds(v.melds[v.self]), tile.type, ctx);
    if (r.win && !r.yaku.empty()) return true;
    if (situational) return situationalWin(v, tile.type, false);
    return false;
}

bool kokushiWin(const View& v, int tileType) {
    if (static_cast<int>(v.hand.size()) % 3 != 1 ||
        !v.melds[v.self].empty())
        return false;
    ScoreContext ctx = playerScoreCtx(v, false, 0);
    ScoreResult r =
        scoreHand(countsOf(v.hand), {}, tileType, ctx);
    if (!r.win || r.yakuman == 0) return false;
    for (const auto& y : r.yaku)
        if (y.name.rfind("kokushi", 0) == 0) return true;
    return false;
}

int totalKans(const View& v) {
    int n = 0;
    for (int p = 0; p < 3; ++p)
        for (const auto& m : v.melds[p])
            if (m.kind == MeldKind::Ankan || m.kind == MeldKind::Kakan ||
                m.kind == MeldKind::Daiminkan)
                ++n;
    return n;
}

// ------------------------------------------------------------------
// View snapshot for the UI
// ------------------------------------------------------------------

json meldJson(const MeldState& m) {
    json j;
    j["kind"] = m.kind == MeldKind::Pon          ? "pon"
                : m.kind == MeldKind::Ankan      ? "ankan"
                : m.kind == MeldKind::Daiminkan  ? "daiminkan"
                                                 : "kakan";
    j["from"] = m.from;
    json tiles = json::array();
    for (const auto& t : m.tiles) tiles.push_back(mjaiName(t));
    j["tiles"] = tiles;
    return j;
}

json viewJson(const View& v) {
    json j;
    j["self"] = v.self;
    j["dealer"] = v.dealer;
    j["round_wind"] = tileName(v.roundWind);
    j["seat_wind"] = tileName(v.seatWind());
    j["honba"] = v.honba;
    j["pool"] = v.pool;
    j["scores"] = v.scores;
    j["drawable"] = v.drawable;
    j["has_drawn"] = v.hasDrawn;
    if (v.hasDrawn) j["drawn"] = mjaiName(v.drawn);
    json hand = json::array();
    for (const auto& t : v.hand) hand.push_back(mjaiName(t));
    j["hand"] = hand;
    json melds = json::array(), rivers = json::array();
    for (int p = 0; p < 3; ++p) {
        json ms = json::array();
        for (const auto& m : v.melds[p]) ms.push_back(meldJson(m));
        melds.push_back(ms);
        json rv = json::array();
        for (const auto& t : v.rivers[p]) rv.push_back(mjaiName(t));
        rivers.push_back(rv);
    }
    j["melds"] = melds;
    j["rivers"] = rivers;
    j["nuki"] = v.nuki;
    j["riichi"] = v.riichi;
    json ind = json::array();
    for (int t : v.doraIndicators) ind.push_back(tileName(t));
    j["dora_indicators"] = ind;
    return j;
}

// ------------------------------------------------------------------
// Request / response plumbing
// ------------------------------------------------------------------

// Sends the request to the UI and blocks until it answers. Returns
// the parsed action JSON, or an empty object after `maxBad`
// malformed / out-of-options answers.
json askRaw(const json& req) {
    const std::string s = req.dump();
    js_post_request(s.data(), static_cast<int>(s.size()));
    char buf[1024];
    const int n = js_wait_action(buf, static_cast<int>(sizeof(buf)) - 1);
    if (n <= 0) return json::object();
    buf[n] = '\0';
    json a = json::parse(buf, nullptr, false);
    if (a.is_discarded() || !a.is_object()) return json::object();
    return a;
}

std::string actionKind(const json& a) {
    if (a.contains("action") && a["action"].is_string())
        return a["action"].get<std::string>();
    return "";
}

PhysTile actionTile(const json& a) {
    if (a.contains("pai") && a["pai"].is_string())
        return parsePai(a["pai"].get<std::string>());
    return PhysTile{-1, false};
}

Action makeDiscard(ActType t, PhysTile tile) {
    Action a;
    a.type = t;
    a.tileType = tile.type;
    a.discardRed = tile.red;
    return a;
}

} // namespace

// ------------------------------------------------------------------
// onDraw
// ------------------------------------------------------------------

Action HumanPlayer::onDraw(const View& v) {
    const Counts hc = countsOf(v.hand);
    const bool inRiichi = v.riichi[v.self];

    // Discard candidates as distinct physical tiles (type + red).
    std::vector<PhysTile> discards;
    {
        std::set<std::pair<int, bool>> seen;
        for (const auto& t : v.hand) {
            if (inRiichi && !(t == v.drawn)) continue;
            if (!v.hasDrawn && v.ponCalledType >= 0 &&
                t.type == v.ponCalledType)
                continue;
            if (seen.insert({t.type, t.red}).second)
                discards.push_back(t);
        }
    }
    // Riichi-capable discard types (engine legalDrawAction Riichi).
    // Nukidora does NOT open the hand (it is an ankan for menzen
    // purposes), so any number of prior nukis is fine -- the engine
    // check has no nuki condition. (An earlier version required
    // nuki == 0 here, which silently barred riichi for the rest of
    // the kyoku after a single nukidora.)
    std::set<int> riichiTypes;
    if (!inRiichi && v.menzen() && v.scores[v.self] >= 1000 &&
        v.drawable >= 3) {
        for (int t = 0; t < kTileTypes; ++t) {
            if (hc[t] == 0) continue;
            Counts after = hc;
            after[t]--;
            const int s = v.melds[v.self].empty()
                              ? shantenFast(after)
                              : shantenStandardFor(
                                    after, 4 - (int)v.melds[v.self].size());
            if (s == 0) riichiTypes.insert(t);
        }
    }
    const bool canTsumo = tsumoWin(v);
    // Nuki and both kans are draw-turn actions: in the post-pon
    // window (hasDrawn == false) the engine requires a discard
    // (legalDrawAction rejects them there), so they must not be
    // offered. Offering them made the engine replace the answer
    // with a fallback discard (seed 2026, seat 0).
    //
    // Under riichi the engine still allows nuki and ankan, under
    // different conditions for each (legalDrawAction): a riichi
    // ankan must be made with the tile just drawn (okurikikan is
    // prohibited) and keep the same waits with the kan counted as
    // one more fixed meld. A riichi nuki, by the confirmed rule
    // (2026-12-10), may take ONLY the just-drawn North: the hand
    // is locked, so a held North may not leave even when removing
    // it would preserve the wait set. (An earlier version mirrored
    // the ankan wait-preservation check for nuki as well and
    // offered held-North nukis the engine rejects, degrading the
    // answer to a tsumogiri fallback + violation -- Codex
    // interface audit A1. The UI's auto-nuki sends through this
    // same option flag, so it is fixed by the same condition.)
    const int meldSets = static_cast<int>(v.melds[v.self].size());
    bool canNuki = v.hasDrawn && hc[kNorth] > 0 && v.drawable > 0;
    if (canNuki && inRiichi) canNuki = (v.drawn.type == kNorth);
    std::vector<int> ankans, kakans;
    if (v.hasDrawn && v.drawable > 0 && totalKans(v) < 4) {
        if (!inRiichi) {
            for (int t = 0; t < kTileTypes; ++t)
                if (hc[t] == 4) ankans.push_back(t);
        } else if (hc[v.drawn.type] == 4) {
            // Riichi ankan: only with the drawn tile, waits intact.
            const int t = v.drawn.type;
            Counts before = hc;
            before[v.drawn.type]--;
            Counts after = hc;
            after[t] -= 4;
            if (shapeWaits(before, meldSets) ==
                shapeWaits(after, meldSets + 1))
                ankans.push_back(t);
        }
        for (const auto& m : v.melds[v.self])
            if (m.kind == MeldKind::Pon && hc[m.tiles[0].type] > 0)
                kakans.push_back(m.tiles[0].type);
    }
    bool canKyushu = false;
    if (v.hasDrawn && v.liveDraws == 1 && v.callsMade == 0) {
        int kinds = 0;
        for (int t = 0; t < kTileTypes; ++t)
            if (hc[t] > 0 && (t >= 27 || t % 9 == 0 || t % 9 == 8))
                ++kinds;
        canKyushu = kinds >= 9;
    }

    json opts;
    json dj = json::array();
    for (const auto& t : discards) {
        json d;
        d["pai"] = mjaiName(t);
        d["riichi"] = riichiTypes.count(t.type) > 0;
        dj.push_back(d);
    }
    opts["discards"] = dj;
    opts["tsumo"] = canTsumo;
    opts["nuki"] = canNuki;
    opts["kyushu"] = canKyushu;
    json aj = json::array(), kj = json::array();
    for (int t : ankans) aj.push_back(tileName(t));
    for (int t : kakans) kj.push_back(tileName(t));
    opts["ankan"] = aj;
    opts["kakan"] = kj;

    json req;
    req["kind"] = "draw";
    req["view"] = viewJson(v);
    req["options"] = opts;

    for (int attempt = 0; attempt < 8; ++attempt) {
        json a = askRaw(req);
        const std::string kind = actionKind(a);
        const PhysTile tile = actionTile(a);
        if (kind == "discard" || kind == "riichi") {
            const bool offered =
                std::any_of(discards.begin(), discards.end(),
                            [&](const PhysTile& t) { return t == tile; });
            if (!offered || tile.type < 0) continue;
            if (kind == "riichi") {
                if (!riichiTypes.count(tile.type)) continue;
                return makeDiscard(ActType::Riichi, tile);
            }
            return makeDiscard(ActType::Discard, tile);
        }
        if (kind == "tsumo" && canTsumo) {
            Action act;
            act.type = ActType::Tsumo;
            return act;
        }
        if (kind == "nuki" && canNuki) {
            Action act;
            act.type = ActType::Nuki;
            return act;
        }
        if (kind == "ankan" &&
            std::find(ankans.begin(), ankans.end(), tile.type) !=
                ankans.end()) {
            Action act;
            act.type = ActType::Ankan;
            act.tileType = tile.type;
            return act;
        }
        if (kind == "kakan" &&
            std::find(kakans.begin(), kakans.end(), tile.type) !=
                kakans.end()) {
            Action act;
            act.type = ActType::Kakan;
            act.tileType = tile.type;
            return act;
        }
        if (kind == "kyushu" && canKyushu) {
            Action act;
            act.type = ActType::Kyushu;
            return act;
        }
    }
    // Fallback: tsumogiri, or the first offered discard after a pon.
    if (v.hasDrawn) return makeDiscard(ActType::Discard, v.drawn);
    if (!discards.empty()) return makeDiscard(ActType::Discard, discards[0]);
    return Action{};
}

// ------------------------------------------------------------------
// onDiscard (response to another player's discard)
// ------------------------------------------------------------------

Action HumanPlayer::onDiscard(const View& v, int discarder, PhysTile tile,
                              bool riichiDeclaration) {
    const Counts hc = countsOf(v.hand);
    const bool canRon =
        ronWin(v, tile, /*situational=*/v.drawable == 0) && !isFuriten(v);
    // Suukaikan: when the fourth kan is split across 2+ players,
    // the engine aborts the kyoku at the first discard resolution
    // after it (ron alone is still processed; calls are dropped
    // before the pon / daiminkan step). So while that abort is
    // pending, offering a call only invites an answer that can
    // never take effect. The pending state is exactly "four kans
    // on the table, not all by one player" at a discard response:
    // the abort fires at that first resolution, so no later
    // discard response can ever observe it (Codex audit A4).
    bool suukaikanPending = false;
    if (totalKans(v) == 4) {
        std::array<int, 3> kansBy{};
        for (int p = 0; p < 3; ++p)
            for (const auto& m : v.melds[p])
                if (m.kind == MeldKind::Ankan ||
                    m.kind == MeldKind::Kakan ||
                    m.kind == MeldKind::Daiminkan)
                    ++kansBy[p];
        suukaikanPending =
            kansBy[0] != 4 && kansBy[1] != 4 && kansBy[2] != 4;
    }
    // Pon needs the same drawable() > 0 condition as daiminkan:
    // the engine's legalPon refuses every call on the final
    // discard (haitei responses are ron-only), and an offered pon
    // there degraded to a recorded fallback (Codex audit A3).
    const bool canPon = !v.riichi[v.self] && hc[tile.type] >= 2 &&
                        v.drawable > 0 && !suukaikanPending;
    const bool canDaiminkan = !v.riichi[v.self] && hc[tile.type] >= 3 &&
                              totalKans(v) < 4 && v.drawable > 0 &&
                              !suukaikanPending;
    if (!canRon && !canPon && !canDaiminkan) return Action{}; // auto-pass

    json opts;
    opts["ron"] = canRon;
    opts["pon"] = canPon;
    opts["daiminkan"] = canDaiminkan;
    opts["pass"] = true;
    json req;
    req["kind"] = "discard_response";
    req["view"] = viewJson(v);
    req["options"] = opts;
    req["context"] = {{"discarder", discarder},
                      {"pai", mjaiName(tile)},
                      {"riichi_declaration", riichiDeclaration}};

    for (int attempt = 0; attempt < 8; ++attempt) {
        json a = askRaw(req);
        const std::string kind = actionKind(a);
        if (kind == "ron" && canRon) {
            Action act;
            act.type = ActType::Ron;
            return act;
        }
        if (kind == "pon" && canPon) {
            Action act;
            act.type = ActType::Pon;
            return act;
        }
        if (kind == "daiminkan" && canDaiminkan) {
            Action act;
            act.type = ActType::Daiminkan;
            return act;
        }
        if (kind == "pass") return Action{};
    }
    return Action{};
}

// ------------------------------------------------------------------
// onKan (chankan window) / onNuki (ron on a nukied North)
// ------------------------------------------------------------------

Action HumanPlayer::onKan(const View& v, int actor, KanWindow kind,
                          int tileType) {
    bool canRon = false;
    if (!isFuriten(v)) {
        if (kind == KanWindow::Kakan)
            canRon = ronWin(v, PhysTile{tileType, false},
                            /*situational=*/true);
        else
            canRon = kokushiWin(v, tileType);
    }
    if (!canRon) return Action{};

    json req;
    req["kind"] = "kan_response";
    req["view"] = viewJson(v);
    req["options"] = {{"ron", true}, {"pass", true}};
    req["context"] = {{"actor", actor},
                      {"pai", tileName(tileType)},
                      {"kan_kind", kind == KanWindow::Kakan ? "kakan"
                                                            : "ankan"}};
    for (int attempt = 0; attempt < 8; ++attempt) {
        json a = askRaw(req);
        if (actionKind(a) == "ron") {
            Action act;
            act.type = ActType::Ron;
            return act;
        }
        if (actionKind(a) == "pass") return Action{};
    }
    return Action{};
}

Action HumanPlayer::onNuki(const View& v, int actor) {
    const PhysTile north{kNorth, false};
    const bool canRon = ronWin(v, north, /*situational=*/false) &&
                        !isFuriten(v);
    if (!canRon) return Action{};

    json req;
    req["kind"] = "nuki_response";
    req["view"] = viewJson(v);
    req["options"] = {{"ron", true}, {"pass", true}};
    req["context"] = {{"actor", actor}, {"pai", "N"}};
    for (int attempt = 0; attempt < 8; ++attempt) {
        json a = askRaw(req);
        if (actionKind(a) == "ron") {
            Action act;
            act.type = ActType::Ron;
            return act;
        }
        if (actionKind(a) == "pass") return Action{};
    }
    return Action{};
}

} // namespace sim
