// Targeted checks for HumanPlayer's offered options, with the JS
// bridge stubbed out: js_post_request records the request JSON and
// js_wait_action returns a scripted answer.
//
//   g++ -std=c++17 -I<sanma>/engine -I<sanma>/sim -I<sanma>/third_party
//       -Iwasm <sanma>/engine/shanten.cpp <sanma>/engine/score.cpp
//       <sanma>/engine/ev.cpp
//       wasm/human_player.cpp test/test_options.cpp -o build/test_options
//
// Scenarios:
//  1. Tenpai hand + winning draw: options offer tsumo AND a riichi
//     discard; scripted "riichi" and "tsumo" answers map to the
//     right engine actions.
//  2. Tenpai hand facing its winning tile: ron is offered and maps.
//  3. Facing a useless tile: auto-pass WITHOUT asking the UI.
//  4. Regression: tenpai AFTER nukidora (nuki >= 1) must still
//     offer riichi -- nukidora keeps the hand menzen (engine
//     legalDrawAction has no nuki condition). A previous version
//     required nuki == 0 and barred riichi for the whole kyoku.
//  5. Regression: in the post-pon window (hasDrawn == false) nuki
//     and kans must NOT be offered -- the engine requires a discard
//     there and replaces anything else with a fallback (an offered
//     nuki produced a violation + fallback at seed 2026, seat 0).

#include <cstring>
#include <iostream>
#include <string>

#include <nlohmann/json.hpp>

#include "human_player.h"

using namespace sim;
using nlohmann::json;

// ---- bridge stubs ----
static std::string g_lastRequest;
static int g_requestCount = 0;
static std::string g_nextAction;

extern "C" {
void js_post_event(const char*, int) {}
void js_post_request(const char* s, int len) {
    g_lastRequest.assign(s, static_cast<size_t>(len));
    ++g_requestCount;
}
int js_wait_action(char* out, int cap) {
    const int n = static_cast<int>(
        std::min<size_t>(g_nextAction.size(), static_cast<size_t>(cap)));
    std::memcpy(out, g_nextAction.data(), n);
    return n;
}
}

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

// 2p3p4p 3p4p5p 6p7p8p 2s3s4s + 5s pair/tanki (tanyao shape).
static std::vector<PhysTile> tenpaiHand13() {
    return {{10, false}, {11, false}, {12, false},  // 2p 3p 4p
            {11, false}, {12, false}, {13, false},  // 3p 4p 5p
            {14, false}, {15, false}, {16, false},  // 6p 7p 8p
            {19, false}, {20, false}, {21, false},  // 2s 3s 4s
            {22, false}};                           // 5s
}

static View baseView() {
    View v;
    v.self = 0;
    v.dealer = 0;
    v.roundWind = 27;
    v.scores = {35000, 35000, 35000};
    v.doraIndicators = {0}; // 1m indicator
    v.drawable = 40;
    return v;
}

int main() {
    HumanPlayer human;

    // ---- scenario 1: draw the winning 5s ----
    {
        View v = baseView();
        v.hand = tenpaiHand13();
        v.hand.push_back({22, false}); // drew 5s
        v.hasDrawn = true;
        v.drawn = {22, false};
        v.liveDraws = 5;
        v.ownDraws = 5;

        g_nextAction = R"({"action":"riichi","pai":"5s"})";
        const int before = g_requestCount;
        Action a = human.onDraw(v);
        CHECK(g_requestCount == before + 1, "draw decision asked once");
        json req = json::parse(g_lastRequest);
        CHECK(req["options"]["tsumo"] == true, "tsumo offered");
        bool riichiOffered = false;
        for (const auto& d : req["options"]["discards"])
            if (d["pai"] == "5s" && d["riichi"] == true) riichiOffered = true;
        CHECK(riichiOffered, "riichi discard 5s offered");
        CHECK(a.type == ActType::Riichi && a.tileType == 22,
              "riichi answer maps to Riichi action");

        g_nextAction = R"({"action":"tsumo"})";
        Action b = human.onDraw(v);
        CHECK(b.type == ActType::Tsumo, "tsumo answer maps to Tsumo action");
    }

    // ---- scenario 2: ron on the winning tile ----
    {
        View v = baseView();
        v.hand = tenpaiHand13();
        v.liveDraws = 5;
        v.ownDraws = 5;
        g_nextAction = R"({"action":"ron"})";
        const int before = g_requestCount;
        Action a = human.onDiscard(v, 1, {22, false}, false);
        CHECK(g_requestCount == before + 1, "ron decision asked once");
        json req = json::parse(g_lastRequest);
        CHECK(req["options"]["ron"] == true, "ron offered");
        CHECK(a.type == ActType::Ron, "ron answer maps to Ron action");
    }

    // ---- scenario 4: riichi still offered after nukidora ----
    for (int nuki = 1; nuki <= 2; ++nuki) {
        View v = baseView();
        v.hand = tenpaiHand13();
        v.hand.push_back({22, false}); // drew 5s
        v.hasDrawn = true;
        v.drawn = {22, false};
        v.liveDraws = 5;
        v.ownDraws = 5;
        v.nuki[0] = nuki;

        g_nextAction = R"({"action":"riichi","pai":"5s"})";
        Action a = human.onDraw(v);
        json req = json::parse(g_lastRequest);
        bool riichiOffered = false;
        for (const auto& d : req["options"]["discards"])
            if (d["pai"] == "5s" && d["riichi"] == true) riichiOffered = true;
        CHECK(riichiOffered,
              "riichi offered after nukidora (nuki=" +
                  std::to_string(nuki) + ")");
        CHECK(a.type == ActType::Riichi && a.tileType == 22,
              "post-nuki riichi answer maps to Riichi action");
    }

    // ---- scenario 5: post-pon window offers no nuki / kan ----
    {
        View v = baseView();
        // 11 closed tiles after a pon of 2m: four 9p (ankan bait),
        // a North (nuki bait) and a spare 2m (kakan bait).
        v.hand = {{17, false}, {17, false}, {17, false}, {17, false},
                  {30, false},
                  {1, false}, {2, false}, {3, false},
                  {22, false}, {23, false}, {24, false}};
        MeldState pon;
        pon.kind = MeldKind::Pon;
        pon.tiles = {{1, false}, {1, false}, {1, false}};
        pon.from = 1;
        pon.calledType = 1;
        v.melds[0] = {pon};
        v.hasDrawn = false;
        v.ponCalledType = 1;
        v.liveDraws = 5;
        v.ownDraws = 5;

        g_nextAction = R"({"action":"nuki"})";
        Action a = human.onDraw(v);
        json req = json::parse(g_lastRequest);
        CHECK(req["options"]["nuki"] == false,
              "nuki not offered in post-pon window");
        CHECK(req["options"]["ankan"].empty(),
              "ankan not offered in post-pon window");
        CHECK(req["options"]["kakan"].empty(),
              "kakan not offered in post-pon window");
        CHECK(a.type == ActType::Discard,
              "post-pon nuki answer falls back to a discard");
    }

    // ---- scenario 3: useless tile -> silent auto-pass ----
    {
        View v = baseView();
        v.hand = tenpaiHand13();
        const int before = g_requestCount;
        Action a = human.onDiscard(v, 1, {0, false}, false); // 1m
        CHECK(g_requestCount == before, "no request posted for auto-pass");
        CHECK(a.type == ActType::Pass, "auto-pass returns Pass");
    }

    std::cout << (failures ? "OPTIONS TEST FAILED\n" : "OPTIONS TEST PASSED\n");
    return failures ? 1 : 0;
}
