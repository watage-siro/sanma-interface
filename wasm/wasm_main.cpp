// WASM entry point for the playable sanmaAI interface.
//
// Runs one hanchan in-process: HumanPlayer (decisions arrive from
// the browser UI through bridge.js) against two EV bots (SIM
// profile, the shipped simulator lineup). The engine's mjai JSONL
// log is streamed to the page line by line; hidden information
// (opponents' dealt hands and drawn tiles) is redacted from the
// live stream, and the complete unredacted log is posted once at
// the end for download / review.
//
// The stream tracker below mirrors the kyoku from the raw events
// (it sees the unredacted stream) for three UI features:
//   * at a hora it posts a "hora_detail" event just before the hora
//     line, carrying the winner's concealed hand (so the UI can
//     reveal it during the win presentation), the hand's fu /
//     han / yakuman count, and the yaku list with the dora /
//     akadora / nukidora / uradora breakdown for the Tenhou-style
//     result panel. Uradora is the reconciled han minus everything
//     visible, so the rows always sum to the displayed han (within
//     a payment plateau it can undercount by the same 1 han the
//     han itself can).
//   * fu/han are recomputed with the engine's own scoreHand on the
//     tracked state, mirroring sim/engine.cpp's evalWin (including
//     the situational-yaku path). The only inputs the event stream
//     cannot carry are the ura-dora indicators, so the recomputed
//     han is reconciled against the actual points moved: with fu
//     exact (fu never depends on dora), the true han is the one
//     whose paymentsFor total equals the points the winner actually
//     received. Within a payment plateau (6-7 han, 8-10, 11-12) an
//     ura-only difference of 1 han is not identifiable from the
//     points; the smallest matching han is reported then.
//   * after every event that changes a concealed hand it posts a
//     "hands" event (posted just BEFORE the triggering event line,
//     like hora_detail): every player's concealed tiles plus each
//     player's just-drawn tile. The page only uses it for the
//     opt-in opponent-hand display (default OFF) -- e.g. to see
//     what hand a bot is taking a long time over. The live stream
//     itself stays redacted as before.

#include <algorithm>
#include <array>
#include <cstdlib>
#include <ostream>
#include <streambuf>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine.h"
#include "human_player.h"
#include "players.h"

extern "C" {
void js_post_event(const char* s, int len);
}

namespace {

using nlohmann::json;
using namespace sim;

void postJson(const json& j) {
    const std::string s = j.dump();
    js_post_event(s.data(), static_cast<int>(s.size()));
}

// mjai tile name ("5pr", "N", ...) -> PhysTile. Local copy of the
// parser in human_player.cpp (which keeps its own in an anonymous
// namespace).
PhysTile parsePaiName(const std::string& s) {
    PhysTile t{-1, false};
    if (s.empty()) return t;
    std::string base = s;
    if (base.back() == 'r') {
        t.red = true;
        base.pop_back();
    }
    if (base.size() == 1) {
        const char* order = "ESWNPFC";
        for (int i = 0; i < 7; ++i)
            if (base[0] == order[i]) {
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

std::vector<PhysTile> parsePaiArray(const json& arr) {
    std::vector<PhysTile> out;
    if (arr.is_array())
        for (const auto& x : arr)
            if (x.is_string()) out.push_back(parsePaiName(x.get<std::string>()));
    return out;
}

// Remove one copy of `t`: prefer the exact (type, red) match, fall
// back to any copy of the type (mirrors the engine's takeFromHand).
void removeOne(std::vector<PhysTile>& hand, const PhysTile& t) {
    int fallback = -1;
    for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
        if (hand[i].type != t.type) continue;
        if (hand[i].red == t.red) {
            hand.erase(hand.begin() + i);
            return;
        }
        fallback = i;
    }
    if (fallback >= 0) hand.erase(hand.begin() + fallback);
}

void removeTiles(std::vector<PhysTile>& hand,
                 const std::vector<PhysTile>& tiles) {
    for (const auto& t : tiles) removeOne(hand, t);
}

// Situational-yaku kinds, mirroring sim/engine.cpp's Sit.
enum class Sit { None, Rinshan, Haitei, Houtei, Chankan };

// Mirrors one kyoku from the raw event stream: every player's
// concealed hand, melds, riichi/ippatsu state, dora indicators and
// scores. Used only to enrich hora events (see file header).
class HandTracker {
public:
    // Snapshot of every concealed hand (mjai names, acquisition
    // order) plus each player's just-drawn tile (null when the
    // player has no pending draw). Consumed by the page's opt-in
    // opponent-hand display only.
    void postHands() const {
        json tehai = json::array();
        json drawn = json::array();
        for (int p = 0; p < 3; ++p) {
            json arr = json::array();
            for (const auto& t : hand_[p]) arr.push_back(mjaiName(t));
            tehai.push_back(arr);
            drawn.push_back(hasDrawn_[p] ? json(mjaiName(drawn_[p]))
                                         : json(nullptr));
        }
        postJson({{"type", "hands"}, {"tehai", tehai}, {"drawn", drawn}});
    }

    void process(const json& e) {
        const std::string type = e.value("type", std::string());
        if (type == "start_kyoku") resetKyoku(e);
        else if (type == "tsumo") onTsumo(e);
        else if (type == "dahai") onDahai(e);
        else if (type == "reach") onReach(e);
        else if (type == "reach_accepted")
            ippatsu_[actorOf(e)] = true;
        else if (type == "pon") onCall(e, MeldKind::Pon);
        else if (type == "daiminkan") onCall(e, MeldKind::Daiminkan);
        else if (type == "ankan") onAnkan(e);
        else if (type == "kakan") onKakan(e);
        else if (type == "nukidora") onNuki(e);
        else if (type == "dora")
            doraInd_.push_back(parsePaiName(e.value("pai", "")).type);
        else if (type == "hora") onHora(e);
        else if (type == "hora_scores") {
            setScores(e);
            pool_ = 0;
        } else if (type == "ryukyoku" && e.contains("deltas")) {
            for (int p = 0; p < 3; ++p)
                scores_[p] += e["deltas"][p].get<int>();
        }
    }

private:
    static int actorOf(const json& e) { return e.value("actor", -1); }

    void resetKyoku(const json& e) {
        dealer_ = e.value("oya", 0);
        const std::string bz = e.value("bakaze", "E");
        roundWind_ = bz == "S" ? 28 : bz == "W" ? 29 : 27;
        honba_ = e.value("honba", 0);
        pool_ = e.value("kyotaku", 0);
        setScores(e);
        doraInd_.clear();
        doraInd_.push_back(parsePaiName(e.value("dora_marker", "")).type);
        for (int p = 0; p < 3; ++p) {
            hand_[p] = e.contains("tehai") && e["tehai"].is_array() &&
                               e["tehai"].size() > static_cast<size_t>(p)
                           ? parsePaiArray(e["tehai"][p])
                           : std::vector<PhysTile>{};
            melds_[p].clear();
            hasDrawn_[p] = false;
            nuki_[p] = 0;
            riichi_[p] = dblRiichi_[p] = false;
            ippatsu_[p] = closeIppatsu_[p] = false;
            dahaiCount_[p] = liveDraws_[p] = 0;
            lastSit_[p] = Sit::None;
        }
        callsMade_ = 0;
        drawable_ = 55; // 108 - 14 dead wall - 39 dealt
        rinshanPending_ = -1;
    }

    void setScores(const json& e) {
        if (e.contains("scores") && e["scores"].is_array())
            for (int p = 0; p < 3; ++p)
                scores_[p] = e["scores"][p].get<int>();
    }

    void clearIppatsuAll() {
        ippatsu_.fill(false);
        closeIppatsu_.fill(false);
    }

    void onTsumo(const json& e) {
        const int a = actorOf(e);
        if (a < 0) return;
        const bool fromRinshan = (rinshanPending_ == a);
        if (fromRinshan) {
            rinshanPending_ = -1;
        } else {
            ++liveDraws_[a];
        }
        // The engine's drawable() is liveEnd - drawPtr: a rinshan
        // draw consumes the live wall's tail, so the count drops
        // on EVERY draw. Counting only live draws left drawable_
        // high by the number of kan / nuki replacement draws, and
        // haitei / houtei were never recognised in such a kyoku
        // (Codex interface audit B5).
        --drawable_;
        const PhysTile drawnTile = parsePaiName(e.value("pai", ""));
        hand_[a].push_back(drawnTile);
        drawn_[a] = drawnTile;
        hasDrawn_[a] = true;
        // Engine drawSituational, evaluated after the draw.
        lastSit_[a] = fromRinshan ? Sit::Rinshan
                                  : (drawable_ == 0 ? Sit::Haitei : Sit::None);
        // The ippatsu window stays open during this draw's turn and
        // closes when the turn ends (at the player's dahai).
        if (ippatsu_[a] && !fromRinshan) closeIppatsu_[a] = true;
    }

    void onDahai(const json& e) {
        const int a = actorOf(e);
        if (a < 0) return;
        hasDrawn_[a] = false;
        removeOne(hand_[a], parsePaiName(e.value("pai", "")));
        ++dahaiCount_[a];
        if (closeIppatsu_[a]) {
            ippatsu_[a] = false;
            closeIppatsu_[a] = false;
        }
    }

    void onReach(const json& e) {
        const int a = actorOf(e);
        if (a < 0) return;
        riichi_[a] = true;
        // Engine: dblRiichi = first discard of the kyoku, no calls yet.
        dblRiichi_[a] = (dahaiCount_[a] == 0 && callsMade_ == 0);
        scores_[a] -= 1000;
        ++pool_;
    }

    void onCall(const json& e, MeldKind kind) {
        const int a = actorOf(e);
        if (a < 0) return;
        const PhysTile called = parsePaiName(e.value("pai", ""));
        const std::vector<PhysTile> consumed =
            parsePaiArray(e.value("consumed", json::array()));
        removeTiles(hand_[a], consumed);
        MeldState m;
        m.kind = kind;
        m.from = e.value("target", -1);
        m.calledType = called.type;
        m.tiles.push_back(called);
        for (const auto& t : consumed) m.tiles.push_back(t);
        melds_[a].push_back(m);
        ++callsMade_;
        clearIppatsuAll();
        if (kind == MeldKind::Daiminkan) rinshanPending_ = a;
    }

    void onAnkan(const json& e) {
        const int a = actorOf(e);
        if (a < 0) return;
        hasDrawn_[a] = false; // rinshan draw sets it again
        const std::vector<PhysTile> consumed =
            parsePaiArray(e.value("consumed", json::array()));
        removeTiles(hand_[a], consumed);
        MeldState m;
        m.kind = MeldKind::Ankan;
        m.from = -1;
        m.calledType = consumed.empty() ? -1 : consumed[0].type;
        m.tiles = consumed;
        melds_[a].push_back(m);
        ++callsMade_;
        clearIppatsuAll();
        rinshanPending_ = a;
    }

    void onKakan(const json& e) {
        const int a = actorOf(e);
        if (a < 0) return;
        hasDrawn_[a] = false; // rinshan draw sets it again
        const int addedType = parsePaiName(e.value("pai", "")).type;
        const std::vector<PhysTile> all =
            parsePaiArray(e.value("consumed", json::array()));
        // The added tile is the last of the meld's four tiles.
        if (!all.empty()) removeOne(hand_[a], all.back());
        for (auto& m : melds_[a]) {
            if (m.kind == MeldKind::Pon && m.calledType == addedType) {
                m.kind = MeldKind::Kakan;
                if (all.size() == 4) m.tiles = all;
                break;
            }
        }
        ++callsMade_;
        clearIppatsuAll();
        rinshanPending_ = a;
    }

    void onNuki(const json& e) {
        const int a = actorOf(e);
        if (a < 0) return;
        hasDrawn_[a] = false; // rinshan draw sets it again
        removeOne(hand_[a], PhysTile{sanma::kNorth, false});
        ++nuki_[a];
        ++callsMade_;
        clearIppatsuAll();
        rinshanPending_ = a;
    }

    bool hasPonOf(int p, int type) const {
        for (const auto& m : melds_[p])
            if (m.kind == MeldKind::Pon && m.calledType == type)
                return true;
        return false;
    }

    void onHora(const json& e) {
        const int w = e.value("actor", -1);
        const int t = e.value("target", -1);
        if (w < 0) return;
        const PhysTile win = parsePaiName(e.value("pai", ""));
        const bool tsumo = (w == t);

        Sit sit = Sit::None;
        if (tsumo) sit = lastSit_[w];
        else if (hasDrawn_[t]) {
            // The engine resolves robbery before emitting a kan or
            // nukidora event. A pending draw and a matching pon mark
            // kakan robbery. Ankan and nuki robbery give no situational
            // yaku, and all three actions require a drawable tile.
            if (hasPonOf(t, win.type)) sit = Sit::Chankan;
        } else if (drawable_ == 0) {
            // A dahai clears the pending draw, including a North dahai.
            sit = Sit::Houtei;
        }

        Counts closed = countsOf(hand_[w]);
        if (tsumo && win.type >= 0) closed[win.type]--;
        const int redFives = redsOf(hand_[w]) + redsOfMelds(melds_[w]) +
                             (!tsumo && win.red ? 1 : 0);
        sanma::ScoreContext ctx;
        ctx.seatWind = seatWindOf(w, dealer_);
        ctx.roundWind = roundWind_;
        ctx.tsumo = tsumo;
        ctx.riichi = riichi_[w] ? (dblRiichi_[w] ? 2 : 1) : 0;
        ctx.ippatsu = ippatsu_[w];
        if (tsumo && liveDraws_[w] == 1 && callsMade_ == 0) {
            ctx.tenhou = (w == dealer_);
            ctx.chiihou = (w != dealer_);
        }
        ctx.doraIndicators = doraInd_;
        // ctx.uraIndicators stays empty: the event stream never
        // reveals them. The han is reconciled against the actual
        // points below instead.
        ctx.nukidora = nuki_[w];
        ctx.redFives = redFives;
        const std::vector<sanma::Meld> melds = toScoreMelds(melds_[w]);
        const bool dealerWin = (w == dealer_);

        int han = 0, fu = 0, yakuman = 0;
        // Yaku rows for the result panel: scoreHand's list (romaji
        // keys, the page maps them to Japanese) plus the
        // situational yaku evalWin adds on top. Dora counts ride
        // along separately; uradora is derived after the han
        // reconciliation below.
        std::vector<sanma::YakuHan> yakuRows;
        int doraN = 0, akaN = 0, nukiN = 0;
        const sanma::ScoreResult sr =
            sanma::scoreHand(closed, melds, win.type, ctx);
        if (sr.win) {
            han = sr.han;
            fu = sr.fu;
            yakuman = sr.yakuman;
            yakuRows = sr.yaku;
            doraN = sr.dora;
            akaN = sr.akadora;
            nukiN = sr.nukidora;
            if (sit != Sit::None && yakuman == 0) ++han; // evalWin
        } else if (sit != Sit::None) {
            // Situational yaku as the only yaku (evalWin's path):
            // fu from the yaku-free decomposition, han = 1 + dora.
            const int f =
                sanma::fuForCompleteHand(closed, melds, win.type, ctx);
            if (f > 0) {
                Counts full = fullCounts(hand_[w], melds_[w]);
                if (!tsumo) full[win.type]++;
                int dora = redFives + nuki_[w];
                for (int ind : doraInd_) {
                    const int type = doraFromIndicator(ind);
                    dora += full[type];
                    // When an indicator points at North (a West
                    // indicator), the nukied Norths also scan as
                    // indicator dora, on top of the flat nukidora
                    // bonus already counted above: the engine's
                    // countDoraAll stacks both, the tracker used
                    // to drop the second term (Codex audit B8).
                    if (type == sanma::kNorth)
                        dora += nuki_[w];
                }
                fu = f;
                han = 1 + dora;
                akaN = redFives;
                nukiN = nuki_[w];
                doraN = dora - akaN - nukiN;
            }
        }
        // The situational yaku is a row of its own (scoreHand does
        // not know about it). Pattern yakuman already carry their
        // rows; a situational yaku never stacks on one.
        if (sit != Sit::None && sr.yakuman == 0 && han > 0) {
            const char* name = sit == Sit::Rinshan   ? "rinshan"
                               : sit == Sit::Haitei  ? "haitei"
                               : sit == Sit::Houtei  ? "houtei"
                                                     : "chankan";
            yakuRows.push_back({name, 1});
        }

        // Reconcile against the points that actually moved (the
        // hand value = paymentsFor total; honba shares and the
        // kyotaku pool are not part of it).
        long actual = -1;
        if (!tsumo && e.contains("deltas") && e["deltas"].is_array()) {
            actual = static_cast<long>(e["deltas"][w].get<int>()) -
                     200L * honba_;
        } else if (tsumo && e.contains("scores") && e["scores"].is_array()) {
            const long gain =
                static_cast<long>(e["scores"][w].get<int>()) - scores_[w];
            actual = gain - 1000L * pool_ - 200L * honba_;
        }
        if (actual >= 0 && yakuman == 0 && (sr.win || fu > 0)) {
            auto totalFor = [&](int h, int y) {
                return static_cast<long>(
                    sanma::paymentsFor(h, fu, dealerWin, tsumo, y).total);
            };
            if (totalFor(han, 0) != actual) {
                int best = -1, bestY = 0;
                for (int h = std::max(1, han - 2); h <= han + 15 && h <= 39;
                     ++h) {
                    const int y = h >= 13 ? 1 : 0;
                    if (totalFor(h, y) == actual &&
                        (best < 0 || std::abs(h - han) < std::abs(best - han))) {
                        best = h;
                        bestY = y;
                    }
                }
                if (best >= 0) {
                    han = best;
                    yakuman = bestY;
                }
            }
        }

        // Split a bare "yakuhai" row into per-tile rows
        // ("yakuhai:F" etc.) when the honor triplets in the full
        // hand account for exactly its han, like Tenhou's
        // 役牌 發. A pair never counts: only triplets / kans.
        {
            Counts full = fullCounts(hand_[w], melds_[w]);
            if (!tsumo && win.type >= 0) full[win.type]++;
            const int seatWind = seatWindOf(w, dealer_);
            std::vector<sanma::YakuHan> split;
            for (const auto& y : yakuRows) {
                if (y.name != "yakuhai") {
                    split.push_back(y);
                    continue;
                }
                std::vector<sanma::YakuHan> tiles;
                int sum = 0;
                for (int t = 27; t < 34; ++t) {
                    if (full[t] < 3) continue;
                    int h = (t >= 31) ? 1 : 0; // dragons
                    if (t == seatWind) ++h;
                    if (t == roundWind_) ++h;
                    if (h == 0) continue;
                    tiles.push_back(
                        {std::string("yakuhai:") + "ESWNPFC"[t - 27], h});
                    sum += h;
                }
                if (sum == y.han && !tiles.empty())
                    split.insert(split.end(), tiles.begin(), tiles.end());
                else
                    split.push_back(y);
            }
            yakuRows = split;
        }

        // Uradora = reconciled han minus everything visible. The
        // rows then always sum to the displayed han; inside a
        // payment plateau the ura row can undercount by the same
        // 1 han the han itself can. A negative remainder (the
        // reconciliation picked a lower han) trims the dora rows.
        int uraN = 0;
        const bool kazoe = yakuman >= 1 && sr.yakuman == 0;
        if (sr.yakuman == 0 && han > 0) {
            int known = doraN + akaN + nukiN;
            for (const auto& y : yakuRows) known += y.han;
            uraN = han - known;
            if (uraN < 0) {
                doraN = std::max(0, doraN + uraN);
                uraN = 0;
            }
        }
        json yakuJson = json::array();
        for (const auto& y : yakuRows)
            yakuJson.push_back({{"name", y.name}, {"han", y.han}});

        // Concealed hand without the winning tile (the UI appends
        // the winning tile itself, like a drawn tile).
        std::vector<PhysTile> concealed = hand_[w];
        if (tsumo) removeOne(concealed, win);
        json tehai = json::array();
        for (const auto& tile : concealed) tehai.push_back(mjaiName(tile));
        postJson({{"type", "hora_detail"},
                  {"actor", w},
                  {"han", han},
                  {"fu", fu},
                  {"yakuman", yakuman},
                  {"kazoe", kazoe},
                  {"yaku", yakuJson},
                  {"dora", doraN},
                  {"akadora", akaN},
                  {"nukidora", nukiN},
                  {"uradora", uraN},
                  {"tehai", tehai},
                  {"pai", e.value("pai", "")}});

        if (tsumo && e.contains("scores")) {
            setScores(e);
            pool_ = 0;
        }
    }

    int dealer_ = 0;
    int roundWind_ = 27;
    int honba_ = 0;
    int pool_ = 0;
    std::array<int, 3> scores_{};
    std::array<std::vector<PhysTile>, 3> hand_;
    std::array<PhysTile, 3> drawn_{};
    std::array<bool, 3> hasDrawn_{};
    std::array<std::vector<MeldState>, 3> melds_;
    std::array<int, 3> nuki_{};
    std::array<bool, 3> riichi_{}, dblRiichi_{}, ippatsu_{}, closeIppatsu_{};
    std::array<int, 3> dahaiCount_{}, liveDraws_{};
    std::array<Sit, 3> lastSit_{};
    std::vector<int> doraInd_;
    int callsMade_ = 0;
    int drawable_ = 55;
    int rinshanPending_ = -1;
};

// streambuf that forwards the engine log to JS, one line at a time,
// redacting the human's opponents' hidden tiles from the live feed
// while keeping the full log for the end-of-game download.
class PostStreamBuf : public std::streambuf {
public:
    explicit PostStreamBuf(int humanSeat) : humanSeat_(humanSeat) {}

    const std::string& fullLog() const { return full_; }

protected:
    int overflow(int ch) override {
        if (ch == EOF) return 0;
        const char c = static_cast<char>(ch);
        full_ += c;
        if (c == '\n') {
            emitLine();
        } else {
            line_ += c;
        }
        return ch;
    }

private:
    void emitLine() {
        if (line_.empty()) return;
        std::string out = line_;
        json e = json::parse(line_, nullptr, false);
        if (!e.is_discarded() && e.is_object()) {
            // The tracker sees the raw event; at a hora it posts
            // hora_detail BEFORE the hora line itself goes out.
            tracker_.process(e);
            const std::string type =
                e.value("type", std::string());
            // Same pattern for the hands snapshot: posted before
            // the line that changed the hands, so the page's next
            // render already sees the new state.
            if (type == "start_kyoku" || type == "tsumo" ||
                type == "dahai" || type == "pon" ||
                type == "daiminkan" || type == "ankan" ||
                type == "kakan" || type == "nukidora")
                tracker_.postHands();
            if (type == "start_kyoku" && e.contains("tehai")) {
                for (int p = 0; p < 3; ++p) {
                    if (p == humanSeat_) continue;
                    json hidden = json::array();
                    for (int i = 0; i < 13; ++i) hidden.push_back("?");
                    e["tehai"][p] = hidden;
                }
                out = e.dump();
            } else if (type == "tsumo" &&
                       e.value("actor", -1) != humanSeat_) {
                e["pai"] = "?";
                out = e.dump();
            }
        }
        js_post_event(out.data(), static_cast<int>(out.size()));
        line_.clear();
    }

    int humanSeat_;
    std::string line_;
    std::string full_;
    HandTracker tracker_;
};

} // namespace

extern "C" void start_game(int seed, int humanSeat) {
    if (humanSeat < 0 || humanSeat > 2) humanSeat = 0;
    HumanPlayer human;
    // Bot swap 2026-12-11: defense ON (user decision). The profile
    // is otherwise the shipped simulator preset (tier caps, cap6,
    // common-T horizon default-on in the engine).
    EvProfile botProfile = evSimProfile();
    botProfile.defense = true;
    EvPlayer evA(botProfile);
    EvPlayer evB(botProfile);
    std::array<Player*, 3> lineup{};
    lineup[humanSeat] = &human;
    int slot = 0;
    for (int p = 0; p < 3; ++p) {
        if (p == humanSeat) continue;
        lineup[p] = (slot++ == 0) ? static_cast<Player*>(&evA)
                                  : static_cast<Player*>(&evB);
    }

    PostStreamBuf buf(humanSeat);
    std::ostream log(&buf);
    EngineOptions opt;
    opt.validate = true;
    opt.log = &log;
    opt.onViolation = [](const std::string& msg) {
        postJson({{"type", "violation"}, {"message", msg}});
    };

    const HanchanResult res =
        playHanchan(lineup, static_cast<uint64_t>(seed), opt);
    log.flush();

    postJson({{"type", "fulllog"}, {"log", buf.fullLog()}});
    postJson({{"type", "result"},
              {"scores", {res.finalScores[0], res.finalScores[1],
                          res.finalScores[2]}},
              {"violations", static_cast<long long>(res.violations)},
              {"fallbacks", static_cast<long long>(res.fallbacks)},
              {"kyoku", static_cast<long long>(res.kyoku.size())}});
}
