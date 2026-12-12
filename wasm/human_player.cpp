#include "human_player.h"

#include <algorithm>
#include <cstring>
#include <set>

#include <nlohmann/json.hpp>

#include "legal.h"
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
// Offered options: single source of truth is the engine legal API
// (D01). HumanPlayer only expands the type-keyed legal actions to
// the physical tiles the UI presents, plus the caller-side
// four-kan abort masking the API leaves to callers (legal.h).
// ------------------------------------------------------------------

struct Offered {
    std::set<int> discardTypes, riichiTypes, ankans, kakans;
    bool tsumo = false, ron = false, pon = false, daiminkan = false;
    bool nuki = false, kyushu = false;
};

Offered offeredActions(const View& v, const WindowContext& w) {
    Offered o;
    for (const auto& a : legalActions(legalStateFor(v), w)) {
        switch (a.kind) {
            case LegalActionKind::Discard:
                o.discardTypes.insert(a.tileType);
                break;
            case LegalActionKind::Riichi:
                o.riichiTypes.insert(a.tileType);
                break;
            case LegalActionKind::Ankan:
                o.ankans.insert(a.tileType);
                break;
            case LegalActionKind::Kakan:
                o.kakans.insert(a.tileType);
                break;
            case LegalActionKind::Tsumo: o.tsumo = true; break;
            case LegalActionKind::Ron: o.ron = true; break;
            case LegalActionKind::Pon: o.pon = true; break;
            case LegalActionKind::Daiminkan: o.daiminkan = true; break;
            case LegalActionKind::Nuki: o.nuki = true; break;
            case LegalActionKind::Kyushu: o.kyushu = true; break;
            case LegalActionKind::Pass: break;
        }
    }
    return o;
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
    const bool inRiichi = v.riichi[v.self];
    WindowContext window;
    window.window = DecisionWindow::Draw;
    const Offered o = offeredActions(v, window);

    // Discard candidates as distinct physical tiles (type + red),
    // expanding the legal discard types. Under riichi the hand is
    // locked, so only the drawn instance itself is offered even
    // when the hand holds another copy of the same type.
    std::vector<PhysTile> discards;
    {
        std::set<std::pair<int, bool>> seen;
        for (const auto& t : v.hand) {
            if (!o.discardTypes.count(t.type)) continue;
            if (inRiichi && !(t == v.drawn)) continue;
            if (seen.insert({t.type, t.red}).second)
                discards.push_back(t);
        }
    }
    const std::set<int>& riichiTypes = o.riichiTypes;
    const bool canTsumo = o.tsumo;
    const bool canNuki = o.nuki;
    const std::vector<int> ankans(o.ankans.begin(), o.ankans.end());
    const std::vector<int> kakans(o.kakans.begin(), o.kakans.end());
    const bool canKyushu = o.kyushu;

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
    WindowContext window;
    window.window = DecisionWindow::DiscardResponse;
    window.tileType = tile.type;
    window.tileRed = tile.red;
    window.riichiDeclaration = riichiDeclaration;
    const Offered o = offeredActions(v, window);
    const bool canRon = o.ron;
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
    // The legal API covers the drawable() > 0 condition (haitei
    // responses are ron-only, Codex audit A3); only the suukaikan
    // masking above stays caller-side.
    const bool canPon = o.pon && !suukaikanPending;
    const bool canDaiminkan = o.daiminkan && !suukaikanPending;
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
    WindowContext window;
    window.window = DecisionWindow::KanResponse;
    window.tileType = tileType;
    window.kan = kind == KanWindow::Kakan ? KanKind::Kakan
                                           : KanKind::Ankan;
    const bool canRon = offeredActions(v, window).ron;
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
    WindowContext window;
    window.window = DecisionWindow::NukiResponse;
    const bool canRon = offeredActions(v, window).ron;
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
