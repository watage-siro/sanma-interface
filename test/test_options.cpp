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
//  6. Riichi nuki: drawing the North itself preserves the wait
//     set, so nuki IS offered under riichi (engine legalDrawAction
//     allows it) and maps to a Nuki action.
//  7. Riichi nuki negative: nuking one North of a North pair on an
//     unrelated draw breaks the pair and changes the wait, so
//     nuki must NOT be offered under riichi.
//  8. Riichi ankan: four copies completed by the drawn tile with
//     the wait set preserved -> offered and maps.
//  9. Riichi ankan negative: the same four copies on an unrelated
//     draw are okurikikan (prohibited) -> not offered.
// 10. Regression: tsumo must be offered on an OPEN hand. The old
//     completeness gate used shantenFast() on the closed counts
//     alone; its 4-set target can never be met by an 11/8/5-tile
//     closed part, so no melded hand was ever offered tsumo
//     (2026-12-10 user report: honitsu + hatsu pon hand drew its
//     winning tile and got no tsumo button). Ron was unaffected
//     (no shanten gate on that path).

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

    // ---- scenario 6: riichi nuki offered on a drawn North ----
    {
        View v = baseView();
        v.hand = tenpaiHand13();
        v.hand.push_back({30, false}); // drew North (type 30)
        v.hasDrawn = true;
        v.drawn = {30, false};
        v.liveDraws = 5;
        v.ownDraws = 5;
        v.riichi[0] = true;

        g_nextAction = R"({"action":"nuki"})";
        Action a = human.onDraw(v);
        json req = json::parse(g_lastRequest);
        CHECK(req["options"]["nuki"] == true,
              "riichi nuki offered when the drawn tile is North");
        CHECK(a.type == ActType::Nuki,
              "riichi nuki answer maps to Nuki action");
    }

    // ---- scenario 7: riichi nuki barred when it breaks the pair ----
    {
        View v = baseView();
        // 234p 345p 678p 23s + North pair (tenpai on 1s/4s), drew 9s.
        v.hand = {{10, false}, {11, false}, {12, false},
                  {11, false}, {12, false}, {13, false},
                  {14, false}, {15, false}, {16, false},
                  {19, false}, {20, false},
                  {30, false}, {30, false},
                  {26, false}}; // drew 9s
        v.hasDrawn = true;
        v.drawn = {26, false};
        v.liveDraws = 5;
        v.ownDraws = 5;
        v.riichi[0] = true;

        g_nextAction = R"({"action":"discard","pai":"9s"})";
        Action a = human.onDraw(v);
        json req = json::parse(g_lastRequest);
        CHECK(req["options"]["nuki"] == false,
              "riichi nuki not offered when it breaks the North pair");
        CHECK(a.type == ActType::Discard && a.tileType == 26,
              "riichi tsumogiri answer maps to Discard action");
    }

    // ---- scenario 8: riichi ankan offered with the drawn 4th copy ----
    {
        View v = baseView();
        // 111m + 234p 345p 678p + 5s tanki; drew the fourth 1m.
        // Kan leaves the same {5s} wait with the kan as a fixed meld.
        v.hand = {{0, false}, {0, false}, {0, false},
                  {10, false}, {11, false}, {12, false},
                  {11, false}, {12, false}, {13, false},
                  {14, false}, {15, false}, {16, false},
                  {22, false},
                  {0, false}}; // drew 1m
        v.hasDrawn = true;
        v.drawn = {0, false};
        v.liveDraws = 5;
        v.ownDraws = 5;
        v.riichi[0] = true;

        g_nextAction = R"({"action":"ankan","pai":"1m"})";
        Action a = human.onDraw(v);
        json req = json::parse(g_lastRequest);
        bool ankanOffered = false;
        for (const auto& t : req["options"]["ankan"])
            if (t == "1m") ankanOffered = true;
        CHECK(ankanOffered,
              "riichi ankan offered with the drawn 4th copy");
        CHECK(a.type == ActType::Ankan && a.tileType == 0,
              "riichi ankan answer maps to Ankan action");
    }

    // ---- scenario 9: riichi ankan barred on an unrelated draw ----
    {
        View v = baseView();
        // Same four 1m in hand, but the drawn tile is the 5s tanki
        // tile: a riichi kan must be made with the drawn tile.
        v.hand = {{0, false}, {0, false}, {0, false}, {0, false},
                  {10, false}, {11, false}, {12, false},
                  {11, false}, {12, false}, {13, false},
                  {14, false}, {15, false}, {16, false},
                  {22, false}}; // drew 5s
        v.hasDrawn = true;
        v.drawn = {22, false};
        v.liveDraws = 5;
        v.ownDraws = 5;
        v.riichi[0] = true;

        g_nextAction = R"({"action":"discard","pai":"5s"})";
        Action a = human.onDraw(v);
        json req = json::parse(g_lastRequest);
        CHECK(req["options"]["ankan"].empty(),
              "riichi ankan not offered on an unrelated draw");
        CHECK(a.type == ActType::Discard && a.tileType == 22,
              "riichi tsumogiri answer maps in ankan-negative case");
    }

    // ---- scenario 10: tsumo offered on an open (pon) hand ----
    {
        // Closed part 1p 1p 2p 3p 3p 4p 5pr 7p 8p 9p + pon of hatsu:
        // waits on 1p / 4p (11p pair, 234p, 345p, 789p, hatsu pon;
        // honitsu + yakuhai hatsu).
        auto openHand10 = [] {
            return std::vector<PhysTile>{
                {9, false}, {9, false}, {10, false}, {11, false},
                {11, false}, {12, false}, {13, true}, {15, false},
                {16, false}, {17, false}};
        };
        auto ponView = [&] {
            View v = baseView();
            v.hand = openHand10();
            MeldState pon;
            pon.kind = MeldKind::Pon;
            pon.tiles = {{32, false}, {32, false}, {32, false}};
            pon.from = 1;
            pon.calledType = 32;
            v.melds[0] = {pon};
            v.liveDraws = 8;
            v.ownDraws = 8;
            return v;
        };

        // Draw the 4p wait -> tsumo offered and maps.
        {
            View v = ponView();
            v.hand.push_back({12, false}); // drew 4p
            v.hasDrawn = true;
            v.drawn = {12, false};
            g_nextAction = R"({"action":"tsumo"})";
            Action a = human.onDraw(v);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["tsumo"] == true,
                  "tsumo offered on pon hand drawing 4p");
            CHECK(a.type == ActType::Tsumo,
                  "pon-hand tsumo answer maps to Tsumo action");
        }
        // Draw the 1p wait -> tsumo offered too.
        {
            View v = ponView();
            v.hand.push_back({9, false}); // drew 1p
            v.hasDrawn = true;
            v.drawn = {9, false};
            g_nextAction = R"({"action":"tsumo"})";
            Action a = human.onDraw(v);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["tsumo"] == true,
                  "tsumo offered on pon hand drawing 1p");
            CHECK(a.type == ActType::Tsumo,
                  "pon-hand 1p tsumo answer maps to Tsumo action");
        }
        // Draw a non-winning tile (2p) -> tsumo NOT offered.
        {
            View v = ponView();
            v.hand.push_back({10, false}); // drew 2p
            v.hasDrawn = true;
            v.drawn = {10, false};
            g_nextAction = R"({"action":"discard","pai":"2p"})";
            Action a = human.onDraw(v);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["tsumo"] == false,
                  "tsumo not offered on pon hand drawing 2p");
            CHECK(a.type == ActType::Discard && a.tileType == 10,
                  "pon-hand non-winning draw discards normally");
        }
        // Ron on the 4p wait was already offered (unaffected path).
        {
            View v = ponView();
            g_nextAction = R"({"action":"ron"})";
            Action a = human.onDiscard(v, 1, {12, false}, false);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["ron"] == true,
                  "ron offered on pon hand facing 4p");
            CHECK(a.type == ActType::Ron,
                  "pon-hand ron answer maps to Ron action");
        }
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
