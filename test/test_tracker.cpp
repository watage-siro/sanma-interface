// Targeted checks for the HandTracker in wasm/wasm_main.cpp
// (hora_detail fu / han), driven with synthetic event streams
// through PostStreamBuf -- no full games, so this stays light.
//
//   g++ -std=c++17 -I<sanma>/engine -I<sanma>/sim -I<sanma>/third_party
//       -Iwasm <sanma>/engine/*.cpp <sanma>/sim/engine.cpp <sanma>/sim/players.cpp
//       wasm/human_player.cpp test/test_tracker.cpp -o build/test_tracker
//
// Scenarios (all Codex interface audit B items; the payment is
// always correct in the engine -- only the DISPLAYED fu/han was
// wrong):
//  B5. Haitei-only tsumo in a kyoku with a daiminkan: the tracker
//      must count replacement (rinshan) draws in its remaining-
//      tile count, or the last live draw is never seen as haitei.
//  B6. Houtei-only ron on a discarded North (a plain dahai, NOT a
//      nukidora): the old code treated every North ron as a nuki
//      ron and dropped the houtei. Control: a normal riichi ron
//      on a North dahai still scores exactly the scoreHand value.
//  B7. Chankan-only ron on a kakan attempt: the engine emits no
//      kakan event when the ron lands, so the tracker must infer
//      the chankan from the target's pending draw + pon. Control:
//      a plain dahai ron is not upgraded to chankan.
//  B8. Rinshan-only tsumo, West indicator, two nukied Norths: the
//      nukied Norths count BOTH as the flat nukidora bonus and as
//      indicator dora (engine countDoraAll stacks them) -- 5 han,
//      where the old tracker estimated 3 and "reconciled" to 4.

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

using nlohmann::json;

// ---- bridge stubs (js_post_event captures the tracker output) ----
static std::vector<json> g_posts;
extern "C" {
void js_post_event(const char* s, int len) {
    json j = json::parse(std::string(s, static_cast<size_t>(len)),
                         nullptr, false);
    if (!j.is_discarded() && j.is_object()) g_posts.push_back(j);
}
void js_post_request(const char*, int) {}
int js_wait_action(char*, int) { return 0; }
}

#include "../wasm/wasm_main.cpp"

using namespace sim;

static int failures = 0;
#define CHECK(cond, msg)                                       \
    do {                                                       \
        if (!(cond)) {                                         \
            std::cout << "FAIL: " << msg << "\n";              \
            ++failures;                                        \
        } else {                                               \
            std::cout << "ok: " << msg << "\n";                \
        }                                                      \
    } while (0)

struct Feeder {
    PostStreamBuf buf{0};
    std::ostream os{&buf};
    void line(const json& e) { os << e.dump() << '\n'; os.flush(); }
};

static json startKyoku(
    int oya, const std::string& marker,
    const std::array<std::vector<std::string>, 3>& tehai) {
    json t = json::array();
    for (const auto& h : tehai) {
        json a = json::array();
        for (const auto& s : h) a.push_back(s);
        t.push_back(a);
    }
    return {{"type", "start_kyoku"},
            {"oya", oya},
            {"bakaze", "E"},
            {"honba", 0},
            {"kyotaku", 0},
            {"scores", {35000, 35000, 35000}},
            {"dora_marker", marker},
            {"tehai", t}};
}

static json ev(const std::string& type, int actor) {
    return {{"type", type}, {"actor", actor}};
}
static json evPai(const std::string& type, int actor,
                  const std::string& pai) {
    return {{"type", type}, {"actor", actor}, {"pai", pai}};
}
static json callEv(const std::string& type, int actor, int target,
                   const std::string& pai,
                   const std::vector<std::string>& consumed) {
    json c = json::array();
    for (const auto& s : consumed) c.push_back(s);
    return {{"type", type},
            {"actor", actor},
            {"target", target},
            {"pai", pai},
            {"consumed", c}};
}

// The single hora_detail posted since `mark` (g_posts index).
static json takeDetail(size_t mark, const char* what) {
    std::vector<json> found;
    for (size_t i = mark; i < g_posts.size(); ++i)
        if (g_posts[i].value("type", "") == "hora_detail")
            found.push_back(g_posts[i]);
    CHECK(found.size() == 1,
          std::string(what) + ": exactly one hora_detail posted");
    return found.empty() ? json::object() : found[0];
}

static sanma::ScoreContext baseCtx(int seatWind, bool tsumo,
                                   std::vector<int> doraInd) {
    sanma::ScoreContext ctx;
    ctx.seatWind = seatWind;
    ctx.roundWind = 27;
    ctx.tsumo = tsumo;
    ctx.doraIndicators = doraInd;
    return ctx;
}

static MeldState ponMeld(int type, int from) {
    MeldState m;
    m.kind = MeldKind::Pon;
    m.tiles = {{type, false}, {type, false}, {type, false}};
    m.from = from;
    m.calledType = type;
    return m;
}

// Construct the deal from one physical sanma wall. Reserve scripted
// draws and indicators before filling the unspecified hands. Filler
// draws are consumed once and immediately discarded.
struct LegalRound {
    using Hands = std::array<std::vector<std::string>, 3>;
    std::vector<json> events;
    std::vector<std::string> unused;
    Hands hand;
    std::array<int, 3> meldCount{};
    int drawsLeft = 55;

    LegalRound(int dealer, const std::string& marker, Hands initial,
               const std::vector<std::string>& reserved)
        : hand(std::move(initial)) {
        for (int t = 0; t < sanma::kTileTypes; ++t) {
            if (t >= 1 && t <= 7) continue;
            for (int i = 0; i < 4; ++i)
                unused.push_back(mjaiName({t, i == 0 && (t == 13 || t == 22)}));
        }
        take(unused, marker);
        for (const auto& tile : reserved) take(unused, tile);
        for (const auto& h : hand)
            for (const auto& tile : h) take(unused, tile);
        for (auto& h : hand)
            while (h.size() < 13) h.push_back(nextUnused());
        events.push_back(startKyoku(dealer, marker, hand));
    }

    static void take(std::vector<std::string>& tiles, const std::string& tile) {
        auto it = std::find(tiles.begin(), tiles.end(), tile);
        if (it == tiles.end()) throw std::logic_error("Unavailable tile: " + tile);
        tiles.erase(it);
    }

    std::string nextUnused(const std::string& avoid = "") {
        auto it = std::find_if(unused.begin(), unused.end(),
                               [&](const auto& t) { return t != avoid && t != avoid + "r"; });
        if (it == unused.end()) throw std::logic_error("Fixture wall exhausted");
        auto tile = *it;
        unused.erase(it);
        return tile;
    }

    void draw(int p, const std::string& tile) {
        if (drawsLeft <= 0 || hand[p].size() + 3 * meldCount[p] != 13)
            throw std::logic_error("Invalid fixture draw");
        --drawsLeft;
        hand[p].push_back(tile);
        events.push_back(evPai("tsumo", p, tile));
    }

    void discard(int p, const std::string& tile) {
        if (hand[p].size() + 3 * meldCount[p] != 14)
            throw std::logic_error("Invalid fixture discard");
        take(hand[p], tile);
        events.push_back(evPai("dahai", p, tile));
    }

    void turn(int p, const std::string& avoid = "") {
        const auto tile = nextUnused(avoid);
        draw(p, tile);
        discard(p, tile);
    }

    void call(int p, int from, const std::string& tile, bool kan = false) {
        std::vector<std::string> consumed(kan ? 3 : 2, tile);
        for (const auto& t : consumed) take(hand[p], t);
        ++meldCount[p];
        events.push_back(callEv(kan ? "daiminkan" : "pon", p, from, tile, consumed));
    }

    void reach(int p, const std::string& avoid) {
        const auto tile = nextUnused(avoid);
        draw(p, tile);
        events.push_back(ev("reach", p));
        discard(p, tile);
        events.push_back(ev("reach_accepted", p));
    }

    void nuki(int p) {
        take(hand[p], "N");
        events.push_back(ev("nukidora", p));
    }
};

static void checkWin(LegalRound& round, int target, const std::string& tile,
                     int han, int fu, const sanma::Payments& pay,
                     const char* label) {
    json hora = {{"type", "hora"}, {"actor", 0}, {"target", target}, {"pai", tile}};
    auto checkDetail = [&] {
        const size_t mark = g_posts.size();
        Feeder replay;
        for (const auto& event : round.events) replay.line(event);
        replay.line(hora);
        const auto d = takeDetail(mark, label);
        CHECK(d.value("han", 0) == han && d.value("fu", 0) == fu &&
              d.value("yakuman", -1) == 0, label);
    };

    // Probe the score before reconciliation. The paid event below
    // also exercises the normal log path with the same hand.
    checkDetail();
    if (target == 0) {
        hora["scores"] = {35000 + pay.total, 35000 - pay.tsumoFromNonDealer,
                          35000 - pay.tsumoFromDealer};
    } else {
        std::array<int, 3> deltas{};
        deltas[0] = pay.ron;
        deltas[target] = -pay.ron;
        hora["deltas"] = deltas;
    }
    checkDetail();
}

static void legalLastTileWins() {
    {
        LegalRound r(2, "9s",
                     {{{"1m", "1m", "P", "2p", "2p", "2p", "3p",
                        "4p", "6s", "7s", "8s", "5s", "5s"},
                       {"9m"}, {"1m", "9m", "9m", "9m"}}},
                     {"2p", "8p"});
        r.draw(2, r.nextUnused());
        r.discard(2, "1m");
        r.call(0, 2, "1m");
        r.discard(0, "P");
        r.draw(1, r.nextUnused());
        r.discard(1, "9m");
        r.call(2, 1, "9m", true);
        r.turn(2); // replacement draw, then flip the owed kan dora
        r.events.push_back({{"type", "dora"}, {"pai", "8p"}});
        for (int p = 0; r.drawsLeft > 1; p = (p + 1) % 3) r.turn(p);
        const auto closed = countsOf(parsePaiArray(json(r.hand[0])));
        r.draw(0, "2p");
        const auto ctx = baseCtx(seatWindOf(0, 2), true, {26, 16});
        const auto melds = toScoreMelds({ponMeld(0, 2)});
        const int fu = sanma::fuForCompleteHand(closed, melds, 10, ctx);
        CHECK(fu > 0 && !sanma::scoreHand(closed, melds, 10, ctx).win,
              "B5 legal: complete with no ordinary yaku");
        checkWin(r, 0, "2p", 1, fu, sanma::paymentsFor(1, fu, false, true, 0),
                 "B5 legal: haitei after a replacement draw");
    }
    {
        LegalRound r(1, "9s",
                     {{{"1m", "1m", "9m", "2p", "2p", "2p", "3p",
                        "4p", "5p", "6s", "7s", "8s", "N"},
                       {}, {"1m"}}}, {"N"});
        r.turn(1);
        r.draw(2, r.nextUnused());
        r.discard(2, "1m");
        r.call(0, 2, "1m");
        r.discard(0, "9m");
        for (int p = 1; r.drawsLeft > 1; p = (p + 1) % 3)
            r.turn(p, p == 0 ? "N" : "");
        r.draw(2, "N");
        r.discard(2, "N");
        const auto closed = countsOf(parsePaiArray(json(r.hand[0])));
        const auto ctx = baseCtx(seatWindOf(0, 1), false, {26});
        const auto melds = toScoreMelds({ponMeld(0, 2)});
        const int fu = sanma::fuForCompleteHand(closed, melds, sanma::kNorth, ctx);
        CHECK(fu > 0 && !sanma::scoreHand(closed, melds, sanma::kNorth, ctx).win,
              "B6 legal: complete with no ordinary yaku");
        checkWin(r, 2, "N", 1, fu, sanma::paymentsFor(1, fu, false, false, 0),
                 "B6 legal: houtei on the last North discard");
    }
}

static void legalRobberyWins() {
    for (bool riichi : {false, true}) {
        std::array<int, 2> payments{};
        for (bool chankan : {false, true}) {
            const std::vector<std::string> winner = riichi
                ? std::vector<std::string>{"1s", "1s", "1s", "3p", "4p", "7p",
                                           "8p", "9p", "2s", "3s", "4s", "6s", "6s"}
                : std::vector<std::string>{"P", "P", "9m", "3p", "4p", "7p",
                                           "8p", "9p", "2s", "3s", "4s", "6s", "6s"};
            LegalRound r(2, "W", {{winner, {"2p", "2p", "C"}, {"P", "2p"}}}, {"2p"});
            r.draw(2, r.nextUnused());
            r.discard(2, "P");
            if (riichi) {
                r.turn(0, "5p");
            } else {
                r.call(0, 2, "P");
                r.discard(0, "9m");
            }
            r.turn(1);
            r.draw(2, r.nextUnused());
            r.discard(2, "2p");
            r.call(1, 2, "2p");
            r.discard(1, "C");
            r.turn(2);
            if (riichi) r.reach(0, "5p");
            else r.turn(0, "5p");
            r.draw(1, "2p");
            if (!chankan) r.discard(1, "2p");

            auto ctx = baseCtx(seatWindOf(0, 2), false, {29});
            ctx.riichi = riichi ? 1 : 0;
            ctx.ippatsu = riichi;
            const auto closed = countsOf(parsePaiArray(json(r.hand[0])));
            const auto melds = riichi ? std::vector<sanma::Meld>{}
                                     : toScoreMelds({ponMeld(31, 2)});
            const auto score = sanma::scoreHand(closed, melds, 10, ctx);
            CHECK(score.win && score.han == (riichi ? 2 : 1),
                  "B7/R01: ordinary ron is white pon or riichi plus ippatsu");
            const int han = score.han + chankan;
            const auto pay = sanma::paymentsFor(han, score.fu, false, false, 0);
            payments[chankan] = pay.ron;
            checkWin(r, 1, "2p", han, score.fu, pay,
                     chankan ? (riichi ? "R01: chankan and ippatsu" : "B7 legal: chankan")
                             : (riichi ? "R01: discard ron and ippatsu" : "B7 control: discard ron"));
        }
        CHECK(payments[0] < payments[1] && payments[1] < 8000,
              "B7/R01: chankan adds one han with a distinct sub-mangan payment");
    }

    LegalRound r(2, "9s",
                 {{{"2p", "2p", "2p", "3p", "4p", "5p", "7p",
                    "8p", "9p", "2s", "3s", "4s", "N"}, {}, {}}}, {"N"});
    r.turn(2);
    r.turn(0, "N");
    r.turn(1);
    r.turn(2);
    r.reach(0, "N");
    r.draw(1, "N"); // nuki attempt is robbed before a nukidora event
    auto ctx = baseCtx(seatWindOf(0, 2), false, {26});
    ctx.riichi = 1;
    ctx.ippatsu = true;
    const auto score = sanma::scoreHand(countsOf(parsePaiArray(json(r.hand[0]))),
                                        {}, sanma::kNorth, ctx);
    CHECK(score.win && score.han == 2, "R01: North ron oracle has riichi and ippatsu");
    checkWin(r, 1, "N", score.han, score.fu,
             sanma::paymentsFor(score.han, score.fu, false, false, 0),
             "R01: North robbery keeps ippatsu without chankan");
}

static void legalRinshanDora() {
    LegalRound r(2, "W",
                 {{{"1m", "1m", "9m", "9m", "9m", "2p", "2p",
                    "2p", "3p", "4p", "5s", "5s", "9s"},
                   {}, {"1m", "9m"}}}, {"N", "N", "2p"});
    r.draw(2, r.nextUnused());
    r.discard(2, "1m");
    r.call(0, 2, "1m");
    r.discard(0, "9s");
    r.turn(1);
    r.turn(2);
    for (int i = 0; i < 2; ++i) {
        r.draw(0, "N");
        r.nuki(0);
    }
    r.turn(0); // second nuki's replacement draw
    r.turn(1);
    r.draw(2, r.nextUnused());
    r.discard(2, "9m");
    r.call(0, 2, "9m", true);
    const auto closed = countsOf(parsePaiArray(json(r.hand[0])));
    r.draw(0, "2p"); // rinshan win before the owed kan dora flips

    auto ctx = baseCtx(seatWindOf(0, 2), true, {29});
    ctx.nukidora = 2;
    std::vector<sanma::Meld> melds = {{MeldKind::Pon, {0, 0, 0}},
                                      {MeldKind::Daiminkan, {8, 8, 8, 8}}};
    const int fu = sanma::fuForCompleteHand(closed, melds, 10, ctx);
    CHECK(fu > 0 && !sanma::scoreHand(closed, melds, 10, ctx).win,
          "B8 legal: complete with rinshan as the only yaku");
    // Give the scoring oracle a white pon so scoreHand exposes its
    // bonus counts. Neither pon tile is dora with a West indicator.
    melds[0].tiles = {31, 31, 31};
    const auto oracle = sanma::scoreHand(closed, melds, 10, ctx);
    CHECK(oracle.win && oracle.dora == 2 && oracle.nukidora == 2,
          "B8 legal: score.cpp counts the Norths in both bonuses");
    const int han = 1 + oracle.dora + oracle.nukidora;
    checkWin(r, 0, "2p", han, fu, sanma::paymentsFor(han, fu, false, true, 0),
             "B8 legal: rinshan plus both North bonuses");
}

int main() {
    // ---------- B5: haitei tsumo after a daiminkan ----------
    {
        const size_t mark = g_posts.size();
        Feeder f;
        f.line(startKyoku(0, "9s",
                          {{{"1m", "1m", "9m", "2p", "2p", "2p", "3p",
                             "4p", "6s", "7s", "8s", "5s", "5s"},
                            {"3m", "3m", "3m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"},
                            {"1m", "3m", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"}}}));
        f.line(evPai("dahai", 2, "1m"));
        f.line(callEv("pon", 0, 2, "1m", {"1m", "1m"}));
        f.line(evPai("dahai", 0, "9m"));
        f.line(evPai("dahai", 2, "3m"));
        f.line(callEv("daiminkan", 1, 2, "3m", {"3m", "3m", "3m"}));
        f.line(evPai("tsumo", 1, "5m")); // rinshan draw (#1)
        f.line(evPai("dahai", 1, "5m"));
        const int cycle[3] = {1, 2, 0};
        for (int d = 2; d <= 54; ++d) { // draws #2..#54
            const int a = cycle[(d - 2) % 3];
            f.line(evPai("tsumo", a, "5m"));
            f.line(evPai("dahai", a, "5m"));
        }
        f.line(evPai("tsumo", 0, "2p")); // draw #55: the last tile

        Counts closed{};
        for (int t : {10, 10, 10, 11, 12, 23, 24, 25, 22, 22})
            closed[t]++;
        const auto ctx = baseCtx(27, true, {26});
        const int fu = sanma::fuForCompleteHand(
            closed, toScoreMelds({ponMeld(0, 2)}), 10, ctx);
        CHECK(fu > 0, "B5: test hand has a fu decomposition");
        const long total =
            sanma::paymentsFor(1, fu, true, true, 0).total;
        f.line({{"type", "hora"},
                {"actor", 0},
                {"target", 0},
                {"pai", "2p"},
                {"scores", {35000 + total, 35000, 35000}}});
        const json d = takeDetail(mark, "B5");
        CHECK(d.value("han", 0) == 1,
              "B5: haitei-only tsumo shows 1 han after a kan kyoku");
        CHECK(d.value("fu", 0) == fu, "B5: fu matches the engine fu");
        CHECK(d.value("yakuman", -1) == 0, "B5: no yakuman");
    }

    // ---------- B6: houtei ron on a discarded North ----------
    {
        const size_t mark = g_posts.size();
        Feeder f;
        f.line(startKyoku(0, "9s",
                          {{{"1m", "1m", "9m", "2p", "2p", "2p", "3p",
                             "4p", "5p", "6s", "7s", "8s", "N"},
                            {"5m", "5m", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"},
                            {"1m", "5m", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"}}}));
        f.line(evPai("dahai", 2, "1m"));
        f.line(callEv("pon", 0, 2, "1m", {"1m", "1m"}));
        f.line(evPai("dahai", 0, "9m"));
        const int cycle[3] = {1, 2, 0};
        for (int d = 1; d <= 54; ++d) { // draws #1..#54
            const int a = cycle[(d - 1) % 3];
            f.line(evPai("tsumo", a, "5m"));
            f.line(evPai("dahai", a, "5m"));
        }
        f.line(evPai("tsumo", 1, "N"));  // draw #55: the last tile
        f.line(evPai("dahai", 1, "N"));  // final discard is a North

        Counts closed{};
        for (int t : {10, 10, 10, 11, 12, 13, 23, 24, 25, sanma::kNorth})
            closed[t]++;
        const auto ctx = baseCtx(27, false, {26});
        const int fu = sanma::fuForCompleteHand(
            closed, toScoreMelds({ponMeld(0, 2)}), sanma::kNorth, ctx);
        CHECK(fu > 0, "B6: test hand has a fu decomposition");
        const long pay = sanma::paymentsFor(1, fu, true, false, 0).total;
        f.line({{"type", "hora"},
                {"actor", 0},
                {"target", 1},
                {"pai", "N"},
                {"deltas", {pay, -pay, 0}}});
        const json d = takeDetail(mark, "B6");
        CHECK(d.value("han", 0) == 1,
              "B6: houtei ron on a North dahai shows 1 han");
        CHECK(d.value("fu", 0) == fu, "B6: fu matches the engine fu");
    }

    // ---------- B6 control: riichi ron on a North dahai ----------
    {
        const size_t mark = g_posts.size();
        Feeder f;
        f.line(startKyoku(0, "9s",
                          {{{"2p", "2p", "2p", "3p", "4p", "5p", "7p",
                             "8p", "9p", "2s", "3s", "4s", "N"},
                            {"N", "5m", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"},
                            {"5m", "5m", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"}}}));
        f.line(evPai("tsumo", 0, "9m"));
        f.line(ev("reach", 0));
        f.line(evPai("dahai", 0, "9m"));
        f.line(ev("reach_accepted", 0));
        f.line(evPai("tsumo", 1, "5m"));
        f.line(evPai("dahai", 1, "N"));
        Counts closed{};
        for (int t : {10, 10, 10, 11, 12, 13, 15, 16, 17, 19, 20, 21, sanma::kNorth})
            closed[t]++;
        auto ctx = baseCtx(27, false, {26});
        ctx.riichi = 2;
        ctx.ippatsu = true;
        const auto sr = sanma::scoreHand(closed, {}, sanma::kNorth, ctx);
        CHECK(sr.win, "B6 control: scoreHand confirms the North ron");
        const long pay = sanma::paymentsFor(sr.han, sr.fu, true, false, sr.yakuman).total;
        f.line({{"type", "hora"}, {"actor", 0}, {"target", 1}, {"pai", "N"},
                {"deltas", {pay, -pay, 0}}});
        const json d = takeDetail(mark, "B6 control");
        CHECK(d.value("han", 0) == sr.han, "B6 control: han equals scoreHand");
        CHECK(d.value("fu", 0) == sr.fu, "B6 control: fu equals scoreHand");
    }

    // ---------- B7: chankan ron with no kakan event ----------
    {
        const size_t mark = g_posts.size();
        Feeder f;
        f.line(startKyoku(0, "9s",
                          {{{"1m", "1m", "9m", "3p", "4p", "7p", "8p",
                             "9p", "2s", "3s", "4s", "6s", "6s"},
                            {"2p", "2p", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"},
                            {"1m", "2p", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"}}}));
        f.line(evPai("dahai", 2, "1m"));
        f.line(callEv("pon", 0, 2, "1m", {"1m", "1m"}));
        f.line(evPai("dahai", 0, "9m"));
        f.line(evPai("tsumo", 1, "5m"));
        f.line(evPai("dahai", 1, "5m"));
        f.line(evPai("dahai", 2, "2p"));
        f.line(callEv("pon", 1, 2, "2p", {"2p", "2p"}));
        f.line(evPai("dahai", 1, "5m"));
        f.line(evPai("tsumo", 1, "2p")); // the fourth copy for kakan
        // NO kakan event: the engine goes straight to hora when
        // the chankan ron lands.
        Counts closed{};
        for (int t : {11, 12, 15, 16, 17, 19, 20, 21, 24, 24})
            closed[t]++;
        const auto ctx = baseCtx(27, false, {26});
        const int fu = sanma::fuForCompleteHand(
            closed, toScoreMelds({ponMeld(0, 2)}), 10, ctx);
        CHECK(fu > 0, "B7: test hand has a fu decomposition");
        const long pay = sanma::paymentsFor(1, fu, true, false, 0).total;
        f.line({{"type", "hora"},
                {"actor", 0},
                {"target", 1},
                {"pai", "2p"},
                {"deltas", {pay, -pay, 0}}});
        const json d = takeDetail(mark, "B7");
        CHECK(d.value("han", 0) == 1,
              "B7: chankan-only ron shows 1 han without a kakan event");
        CHECK(d.value("fu", 0) == fu, "B7: fu matches the engine fu");
    }

    // ---------- B8: rinshan + West indicator + two nukis ----------
    {
        const size_t mark = g_posts.size();
        Feeder f;
        f.line(startKyoku(2, "W",
                          {{{"1m", "1m", "3m", "3m", "3m", "2p", "2p",
                             "2p", "3p", "4p", "5s", "5s", "9s"},
                            {"5m", "5m", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"},
                            {"1m", "3m", "5m", "5m", "5m", "5m", "5m",
                             "5m", "5m", "5m", "5m", "5m", "5m"}}}));
        f.line(evPai("dahai", 2, "1m"));
        f.line(callEv("pon", 0, 2, "1m", {"1m", "1m"}));
        f.line(evPai("dahai", 0, "9s"));
        for (int i = 0; i < 2; ++i) {
            f.line(evPai("tsumo", 0, "N"));
            f.line(ev("nukidora", 0));
            f.line(evPai("tsumo", 0, "5m")); // rinshan after nuki
            f.line(evPai("dahai", 0, "5m"));
        }
        f.line(evPai("dahai", 2, "3m"));
        f.line(callEv("daiminkan", 0, 2, "3m", {"3m", "3m", "3m"}));
        f.line(evPai("tsumo", 0, "2p")); // rinshan, the winning tile

        MeldState dm;
        dm.kind = MeldKind::Daiminkan;
        dm.tiles = {{2, false}, {2, false}, {2, false}, {2, false}};
        dm.from = 2;
        dm.calledType = 2;
        Counts closed{};
        for (int t : {10, 10, 10, 11, 12, 22, 22}) closed[t]++;
        auto ctx = baseCtx(seatWindOf(0, 2), true, {29});
        ctx.nukidora = 2;
        const int fu = sanma::fuForCompleteHand(
            closed, toScoreMelds({ponMeld(0, 2), dm}), 10, ctx);
        CHECK(fu > 0, "B8: test hand has a fu decomposition");
        const long total =
            sanma::paymentsFor(5, fu, false, true, 0).total;
        f.line({{"type", "hora"},
                {"actor", 0},
                {"target", 0},
                {"pai", "2p"},
                {"scores", {35000 + total, 35000, 35000}}});
        const json d = takeDetail(mark, "B8");
        CHECK(d.value("han", 0) == 5,
              "B8: rinshan + 2 nukidora + 2 north-dora shows 5 han");
        CHECK(d.value("fu", 0) == fu, "B8: fu matches the engine fu");
        CHECK(d.value("yakuman", -1) == 0, "B8: no yakuman");
    }

    legalLastTileWins();
    legalRobberyWins();
    legalRinshanDora();

    std::cout << (failures ? "TRACKER TEST FAILED\n"
                           : "TRACKER TEST PASSED\n");
    return failures ? 1 : 0;
}
