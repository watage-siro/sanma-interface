// Targeted checks for HumanPlayer's offered options, with the JS
// bridge stubbed out: js_post_request records the request JSON and
// js_wait_action returns a scripted answer.
//
//   g++ -std=c++17 -I<sanma>/engine -I<sanma>/sim -I<sanma>/third_party
//       -Iwasm <sanma>/engine/shanten.cpp <sanma>/engine/score.cpp
//       <sanma>/engine/legal.cpp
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
// 11. Regression (Codex audit A1): under riichi, nuki may take
//     ONLY the just-drawn North. The audit counterexample -- 1m/9m
//     ankan'd, closed NNN PP 34p on a 2p/5p wait, riichi, draws P --
//     preserves the wait set when a held North leaves, so the old
//     wait-preservation mirror offered a nuki the engine rejects
//     (tsumogiri fallback + violation). A drawn North still works.
// 12. Regression (Codex audit A2): a situational-only tsumo whose
//     winning tile is the fourth copy of its type. shapeWaits
//     skips types held four times, so checking the waits on the
//     hand WITH the drawn tile never registered the wait and the
//     tsumo button never appeared (rinshan and haitei variants,
//     plus a non-situational negative control).
// 13. Regression (Codex audit A3): pon must not be offered on the
//     final discard (drawable == 0) -- legalPon is ron-only
//     there; daiminkan already had the condition.
// 14. Regression (Codex audit A4): with the fourth kan split
//     across 2+ players, the suukaikan abort fires at the next
//     discard resolution and calls are never processed, so pon /
//     daiminkan must not be offered on that discard. Controls:
//     three kans (offered) and four kans by one player
//     (suukantsu live, offered).
// 15. GPT audit A01: situational-only tsumo on a non-fourth-copy
//     draw after a 1p pon, plus no-yaku and incomplete controls.
// 16. Legal shanpon responses at houtei and after kans (R03/R04).

#include <cstring>
#include <iostream>
#include <stdexcept>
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

    // ---- scenario 11: riichi nuki takes only the drawn North ----
    {
        auto auditView = [] {
            View v = baseView();
            MeldState kan1, kan9;
            kan1.kind = MeldKind::Ankan;
            kan1.tiles = {{0, false}, {0, false}, {0, false}, {0, false}};
            kan1.from = -1;
            kan1.calledType = 0;
            kan9.kind = MeldKind::Ankan;
            kan9.tiles = {{8, false}, {8, false}, {8, false}, {8, false}};
            kan9.from = -1;
            kan9.calledType = 8;
            v.melds[0] = {kan1, kan9};
            // Closed NNN PP 34p (2p/5p wait), in riichi.
            v.hand = {{30, false}, {30, false}, {30, false},
                      {32, false}, {32, false},
                      {11, false}, {12, false}};
            v.hasDrawn = true;
            v.liveDraws = 5;
            v.ownDraws = 5;
            v.riichi[0] = true;
            return v;
        };
        // Drew P (haku): removing a held North preserves the waits,
        // but the confirmed rule allows only the drawn North.
        {
            View v = auditView();
            v.hand.push_back({32, false}); // drew P
            v.drawn = {32, false};
            g_nextAction = R"({"action":"nuki"})";
            Action a = human.onDraw(v);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["nuki"] == false,
                  "riichi nuki not offered for a held North (audit A1)");
            CHECK(a.type == ActType::Discard && a.tileType == 32,
                  "rejected nuki answer falls back to tsumogiri");
        }
        // Drew the North itself: still offered and maps.
        {
            View v = auditView();
            v.hand.push_back({30, false}); // drew N
            v.drawn = {30, false};
            g_nextAction = R"({"action":"nuki"})";
            Action a = human.onDraw(v);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["nuki"] == true,
                  "riichi nuki offered for the drawn North (audit A1)");
            CHECK(a.type == ActType::Nuki,
                  "drawn-North nuki answer maps to Nuki action");
        }
    }

    // ---- scenario 12: situational tsumo on a fourth-copy draw ----
    {
        auto fourthCopyView = [] {
            View v = baseView();
            MeldState pon;
            pon.kind = MeldKind::Pon;
            pon.tiles = {{0, false}, {0, false}, {0, false}}; // 1m
            pon.from = 1;
            pon.calledType = 0;
            v.melds[0] = {pon};
            // Closed 222p 34p 678s 55s + the fourth 2p as the draw:
            // completes as 222p + 234p + 678s + 55s, yaku-less, so
            // only rinshan / haitei can make it a win.
            v.hand = {{10, false}, {10, false}, {10, false},
                      {11, false}, {12, false},
                      {23, false}, {24, false}, {25, false},
                      {22, false}, {22, false},
                      {10, false}}; // drew 2p (fourth copy)
            v.hasDrawn = true;
            v.drawn = {10, false};
            v.liveDraws = 8;
            v.ownDraws = 8;
            return v;
        };
        // Rinshan draw.
        {
            View v = fourthCopyView();
            v.drawnFromRinshan = true;
            v.drawable = 10;
            g_nextAction = R"({"action":"tsumo"})";
            Action a = human.onDraw(v);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["tsumo"] == true,
                  "rinshan tsumo offered on fourth-copy draw (audit A2)");
            CHECK(a.type == ActType::Tsumo,
                  "fourth-copy rinshan tsumo maps to Tsumo action");
        }
        // Haitei (last live draw).
        {
            View v = fourthCopyView();
            v.drawnFromRinshan = false;
            v.drawable = 0;
            g_nextAction = R"({"action":"tsumo"})";
            Action a = human.onDraw(v);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["tsumo"] == true,
                  "haitei tsumo offered on fourth-copy draw (audit A2)");
            CHECK(a.type == ActType::Tsumo,
                  "fourth-copy haitei tsumo maps to Tsumo action");
        }
        // Negative control: mid-kyoku draw, no situational yaku and
        // no other yaku -> still no tsumo.
        {
            View v = fourthCopyView();
            v.drawnFromRinshan = false;
            v.drawable = 10;
            g_nextAction = R"({"action":"discard","pai":"2p"})";
            Action a = human.onDraw(v);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["tsumo"] == false,
                  "no tsumo on fourth-copy draw without a yaku");
            CHECK(a.type == ActType::Discard && a.tileType == 10,
                  "fourth-copy non-win discards normally");
        }
    }

    // ---- scenario 13: no pon on the final discard ----
    {
        // 111p 234p 678p 234s + 5s tanki (waits only on 5s), so a
        // 1p discard can be ponned but never ronned.
        auto ponView13 = [] {
            View v = baseView();
            v.hand = {{9, false}, {9, false}, {9, false},
                      {10, false}, {11, false}, {12, false},
                      {14, false}, {15, false}, {16, false},
                      {19, false}, {20, false}, {21, false},
                      {22, false}};
            v.liveDraws = 5;
            v.ownDraws = 5;
            return v;
        };
        // drawable == 0: auto-pass without asking.
        {
            View v = ponView13();
            v.drawable = 0;
            const int before = g_requestCount;
            Action a = human.onDiscard(v, 1, {9, false}, false);
            CHECK(g_requestCount == before,
                  "no request posted for a haitei pon (audit A3)");
            CHECK(a.type == ActType::Pass,
                  "haitei pon window auto-passes (audit A3)");
        }
        // drawable > 0: pon is offered and maps.
        {
            View v = ponView13();
            v.drawable = 40;
            g_nextAction = R"({"action":"pon"})";
            Action a = human.onDiscard(v, 1, {9, false}, false);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["pon"] == true,
                  "pon offered with draws remaining (audit A3)");
            CHECK(a.type == ActType::Pon,
                  "pon answer maps to Pon action (audit A3)");
        }
    }

    // ---- scenario 14: no calls while a suukaikan abort pends ----
    {
        auto kanMeld = [](MeldKind kind, int type, int from) {
            MeldState m;
            m.kind = kind;
            m.tiles = {{type, false}, {type, false},
                       {type, false}, {type, false}};
            m.from = from;
            m.calledType = type;
            return m;
        };
        // Self: closed 11p 234p 678p 55s + an ankan; a 1p discard
        // can be ponned, never ronned (no yaku either way).
        auto splitView = [&] {
            View v = baseView();
            v.hand = {{9, false}, {9, false},
                      {10, false}, {11, false}, {12, false},
                      {14, false}, {15, false}, {16, false},
                      {22, false}, {22, false}};
            v.melds[0] = {kanMeld(MeldKind::Ankan, 26, -1)};
            v.melds[1] = {kanMeld(MeldKind::Daiminkan, 1, 2),
                          kanMeld(MeldKind::Ankan, 4, -1)};
            v.melds[2] = {kanMeld(MeldKind::Ankan, 24, -1)};
            v.liveDraws = 5;
            v.ownDraws = 5;
            return v;
        };
        // Four kans split 1/2/1: the abort pends -> silent pass.
        {
            View v = splitView();
            const int before = g_requestCount;
            Action a = human.onDiscard(v, 1, {9, false}, false);
            CHECK(g_requestCount == before,
                  "no request posted while suukaikan pends (audit A4)");
            CHECK(a.type == ActType::Pass,
                  "suukaikan-pending window auto-passes (audit A4)");
        }
        // Control: only three kans -> pon offered.
        {
            View v = splitView();
            v.melds[2].clear();
            g_nextAction = R"({"action":"pon"})";
            Action a = human.onDiscard(v, 1, {9, false}, false);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["pon"] == true,
                  "pon offered with three kans (audit A4 control)");
            CHECK(a.type == ActType::Pon,
                  "three-kan pon answer maps to Pon action");
        }
        // Control: four kans all by the discarder (suukantsu
        // live) -> pon offered.
        {
            View v = baseView();
            v.hand = {{9, false}, {9, false}, {9, false},
                      {10, false}, {11, false}, {12, false},
                      {14, false}, {15, false}, {16, false},
                      {19, false}, {20, false}, {21, false},
                      {22, false}};
            v.melds[1] = {kanMeld(MeldKind::Ankan, 1, -1),
                          kanMeld(MeldKind::Ankan, 4, -1),
                          kanMeld(MeldKind::Daiminkan, 6, 2),
                          kanMeld(MeldKind::Daiminkan, 20, 0)};
            v.liveDraws = 5;
            v.ownDraws = 5;
            g_nextAction = R"({"action":"pon"})";
            Action a = human.onDiscard(v, 1, {9, false}, false);
            json req = json::parse(g_lastRequest);
            CHECK(req["options"]["pon"] == true,
                  "pon offered against a four-kan owner (audit A4)");
            CHECK(a.type == ActType::Pon,
                  "suukantsu pon answer maps to Pon action");
        }
    }

    // ---- scenario 15: GPT audit A01 ----
    {
        View v = baseView();
        MeldState pon;
        pon.kind = MeldKind::Pon;
        pon.tiles = {{9, false}, {9, false}, {9, false}}; // 1p
        pon.from = 1;
        pon.calledType = 9;
        v.melds[0] = {pon};
        v.hand = {{12, false}, {13, false}, {14, false}, // 456p
                  {24, false}, {25, false}, {26, false}, // 789s
                  {19, false}, {20, false}, {21, false}, // 234s
                  {13, false}, {13, false}}; // 5p + drawn 5p
        v.hasDrawn = true;
        v.drawn = v.hand.back();
        v.liveDraws = 8;
        v.ownDraws = 8;
        v.callsMade = 1;

        auto checkTsumo = [&](bool expected, const char* label) {
            g_nextAction = expected ? R"({"action":"tsumo"})"
                                    : R"({"action":"discard","pai":"5p"})";
            const int before = g_requestCount;
            const Action action = human.onDraw(v);
            CHECK(g_requestCount == before + 1, std::string(label) + " requests a decision");
            CHECK(json::parse(g_lastRequest)["options"]["tsumo"] == expected,
                  std::string(label) + " offers the expected tsumo option");
            CHECK(action.type == (expected ? ActType::Tsumo : ActType::Discard),
                  std::string(label) + " returns the expected action");
        };
        v.drawnFromRinshan = true;
        v.drawable = 10;
        checkTsumo(true, "A01: rinshan-only tsumo");
        v.drawnFromRinshan = false;
        v.drawable = 0;
        checkTsumo(true, "A01: haitei-only tsumo");
        v.drawable = 10;
        checkTsumo(false, "A01: completed hand without yaku");
        v.hand[9] = {27, false}; // E instead of the held 5p
        v.drawnFromRinshan = true;
        checkTsumo(false, "A01: incomplete on rinshan draw");
        v.drawnFromRinshan = false;
        v.drawable = 0;
        checkTsumo(false, "A01: incomplete on last live draw");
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

    // ---- scenario 16: legal shanpon, ron takes priority ----
    {
        // 234p 678p 234s 11p 66s has no ordinary yaku on 1p.
        // Replace 234s with a white triplet for the yaku-bearing cases.
        View v = baseView();
        v.doraIndicators = {29}; // West, no North in the winner's hand
        for (int t : {10, 11, 12, 14, 15, 16, 19, 20, 21, 9, 9, 24, 24})
            v.hand.push_back({t, false});
        const PhysTile discard{9, false};
        auto checkResponse = [&](bool ron, bool pon, const char* label,
                                 bool daiminkan = false) {
            View response = v;
            const auto closed = countsOf(v.hand);
            auto used = visibleCounts(v);
            for (int t = 0; t < sanma::kTileTypes; ++t) used[t] += closed[t];
            ++used[discard.type]; // reserve the discard that opens the window

            // All calls in this fixture are concealed kans. Each live
            // draw accounts for one discard; the kan replacement draws
            // add no separate discards. Fill the preceding rivers from
            // the unused physical tiles, keeping both waits out of them.
            for (int p = 0; p < 3; ++p) {
                const int earlier = v.draws[p] - static_cast<int>(v.melds[p].size()) -
                                    (p == 1 ? 1 : 0);
                for (int i = 0; i < earlier; ++i) {
                    int t = 0;
                    while (t < sanma::kTileTypes &&
                           ((t >= 1 && t <= 7) || t == 9 || t == 24 || used[t] >= 4))
                        ++t;
                    if (t == sanma::kTileTypes)
                        throw std::logic_error("Fixture river exhausted the wall");
                    const bool red = (t == 13 || t == 22) && used[t] == 3;
                    response.rivers[p].push_back({t, red});
                    ++used[t];
                    ++response.discardCounts[p][t];
                }
            }
            response.rivers[1].push_back(discard);
            ++response.discardCounts[1][discard.type];
            const auto counts = visibleCounts(response);
            bool physical = v.hand.size() == 13;
            for (int t = 0; t < sanma::kTileTypes; ++t) {
                const int total = counts[t] + closed[t];
                physical &= total <= 4 && (t < 1 || t > 7 || total == 0);
            }
            CHECK(physical, std::string(label) + ": legal visible tiles and hand");
            g_nextAction = ron ? R"({"action":"ron"})" : R"({"action":"pon"})";
            const int before = g_requestCount;
            const auto action = human.onDiscard(response, 1, discard, false);
            if (!ron && !pon && !daiminkan) {
                CHECK(g_requestCount == before && action.type == ActType::Pass, label);
                return;
            }
            CHECK(g_requestCount == before + 1, std::string(label) + ": new response");
            const auto opts = json::parse(g_lastRequest)["options"];
            CHECK(opts["ron"] == ron && opts["pon"] == pon &&
                  opts["daiminkan"] == daiminkan && opts["pass"] == true, label);
            CHECK(action.type == (ron ? ActType::Ron : ActType::Pon),
                  std::string(label) + ": selected action maps");
        };
        v.drawable = 0;
        v.liveDraws = v.ownDraws = 18;
        v.dealer = 1; // seat 1 draws and discards the 55th live tile
        v.draws = {18, 19, 18};
        checkResponse(true, false, "R04: houtei-only shanpon keeps ron");
        v.drawable = 40;
        v.draws = {5, 5, 5};
        v.liveDraws = v.ownDraws = 5;
        checkResponse(false, true, "R04 control: ordinary no-yaku shanpon offers pon");

        for (int i = 6; i < 9; ++i) v.hand[i] = {31, false};
        checkResponse(true, true, "R04 control: white triplet offers ron and pon");

        auto addAnkan = [&](int p, int type, int indicator) {
            MeldState kan;
            kan.kind = MeldKind::Ankan;
            kan.calledType = type;
            kan.tiles.assign(4, {type, false});
            v.melds[p].push_back(kan);
            v.doraIndicators.push_back(indicator);
            ++v.draws[p];
            ++v.callsMade;
            --v.drawable;
        };
        // Seat 2 can chain these three ankans from three triples plus
        // four successive draws, then discard. Seat 1 can complete its
        // own 7s ankan on a later turn before discarding the held 1p.
        addAnkan(2, 0, 13);
        addAnkan(2, 8, 18);
        addAnkan(2, 27, 23);
        checkResponse(true, true, "A4 legal control: three kans allow ron and pon");
        const View threeKans = v;
        addAnkan(1, 25, 26);
        checkResponse(true, false, "R04: split fourth kan keeps ron and blocks calls");
        const View splitKans = v;

        // With all four ankans owned by seat 1, the same 1p discard
        // can follow four chained ankans. The discarder starts with
        // the four triples plus the 1p, then draws the four matching
        // tiles and the final replacement tile.
        v.melds[1].insert(v.melds[1].end(), v.melds[2].begin(), v.melds[2].end());
        v.melds[2].clear();
        v.draws = {5, 9, 5};
        checkResponse(true, true, "A4 legal control: one four-kan owner allows pon");

        // A fourth copy of 1p can be called with this 5s tanki hand.
        // The three-kan control makes the daiminkan restriction observable.
        const std::vector<PhysTile> kanHand = {
            {9, false}, {9, false}, {9, false}, {10, false}, {11, false}, {12, false},
            {14, false}, {15, false}, {16, false}, {19, false}, {20, false},
            {21, false}, {22, false}};
        v = threeKans;
        v.hand = kanHand;
        checkResponse(false, true, "A4 legal control: daiminkan is offered with three kans", true);
        v = splitKans;
        v.hand = kanHand;
        checkResponse(false, false, "A4 legal: split fourth kan suppresses both calls");
    }

    std::cout << (failures ? "OPTIONS TEST FAILED\n" : "OPTIONS TEST PASSED\n");
    return failures ? 1 : 0;
}
