// Replay one kyoku from its full-log checkpoint. Only the seat making
// the decision gets a hand in the View passed to EvPlayer.
#include "players.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace {
using namespace sim;
using nlohmann::json;
using sanma::DecisionWindow;

PhysTile tile(const std::string& name) {
    int t = sanma::tileIndex(name);
    if (t < 0) throw std::invalid_argument("invalid tile");
    return {t, sanma::isRedFive(name)};
}

int seat(int p) {
    if (p < 0 || p >= 3) throw std::invalid_argument("invalid seat");
    return p;
}

struct Replay {
    View table;
    sanma::PublicTracker tracker;
    std::array<std::vector<PhysTile>, 3> hands;
    std::array<int, 3> live{};
    std::array<bool, 3> temp{}, permanent{}, ippatsu{};
    bool pendingDouble = false;
    int replacement = -1, pendingDiscard = -1, turn = -1;

    explicit Replay(const json& start) {
        tracker.resetKyoku();
        table.dealer = seat(start.at("oya"));
        table.roundWind = tile(start.at("bakaze")).type;
        table.honba = start.at("honba");
        table.pool = start.at("kyotaku");
        table.scores = start.at("scores").get<std::array<int, 3>>();
        table.doraIndicators.push_back(tile(start.at("dora_marker")).type);
        table.drawable = 55;
        for (int p = 0; p < 3; ++p) {
            for (const auto& name : start.at("tehai").at(p))
                hands[p].push_back(tile(name));
            if (hands[p].size() != 13) throw std::invalid_argument("invalid deal");
        }
    }

    View view(int p) const {
        View v = table;
        for (int i = 0; i < 3; ++i) {
            const auto& s = tracker.info().seats[i];
            v.discardCounts[i] = s.discardCounts;
            v.draws[i] = s.draws;
            v.riichi[i] = s.riichi;
            v.riichiDeclTile[i] = s.riichiDeclTile;
            v.riichiDeclOrdinal[i] = s.riichiDeclOrdinal;
            v.passedAfterRiichi[i] = s.passedAfterRiichi;
            v.nuki[i] = s.nukiCount;
        }
        v.self = p;
        v.hand = hands[p];
        v.ownDraws = v.draws[p];
        v.liveDraws = live[p];
        v.selfTempFuriten = temp[p];
        v.selfRiichiFuriten = permanent[p];
        if (turn != p) {
            v.hasDrawn = v.drawnFromRinshan = false;
            v.drawn = {};
            v.ponCalledType = -1;
        }
        return v;
    }

    void pass(int actor, sanma::WindowContext window) {
        // Same legality path as Game::legalRon / kanRonLegal, including
        // houtei, chankan, kokushi-only ankan, plain North and own river.
        // Ippatsu affects points only (it already requires riichi).
        for (int p = 0; p < 3; ++p) {
            if (p == actor) continue;
            const auto state = legalStateFor(view(p));
            if (sanma::isLegal(state, window, {sanma::LegalActionKind::Ron})) {
                if (state.riichi) permanent[p] = true;
                else temp[p] = true;
            }
        }
    }

    void remove(int p, PhysTile t) {
        auto& h = hands[p];
        auto it = std::find(h.begin(), h.end(), t);
        if (it == h.end()) throw std::invalid_argument("tile missing from hand");
        h.erase(it);
    }

    void apply(const json& e) {
        const auto type = e.at("type").get<std::string>();
        if (type == "dora") {
            table.doraIndicators.push_back(tile(e.at("pai")).type);
            return;
        }
        if (type == "reach_accepted") {
            int p = seat(e.at("actor"));
            tracker.onReachAccepted(p);
            table.scores[p] -= 1000;
            ++table.pool;
            table.dblRiichi[p] = pendingDouble;
            ippatsu[p] = true;
            return;
        }
        if (pendingDiscard >= 0) {
            const auto t = table.rivers[pendingDiscard].back();
            if (type != "hora" || e.at("target") != pendingDiscard)
                pass(pendingDiscard, {DecisionWindow::DiscardResponse, t.type, t.red});
            pendingDiscard = -1;
        }
        if (type == "hora" || type == "ryukyoku" || type == "end_kyoku")
            throw std::invalid_argument("round ended");

        int p = seat(e.at("actor"));
        if (type == "tsumo") {
            tracker.onTsumo(p);
            turn = p;
            table.hasDrawn = true;
            table.drawn = tile(e.at("pai"));
            hands[p].push_back(table.drawn);
            --table.drawable;
            table.drawnFromRinshan = replacement == p;
            if (!table.drawnFromRinshan) {
                ++live[p];
                temp[p] = false;
            }
            replacement = -1;
        } else if (type == "reach") {
            pendingDouble = !tracker.info().seats[p].dahaiCount && !table.callsMade;
            tracker.onReach(p);
        } else if (type == "dahai") {
            const auto t = tile(e.at("pai"));
            tracker.onDahai(p, t.type);
            remove(p, t);
            table.rivers[p].push_back(t);
            pendingDiscard = p;
            ippatsu[p] = false;
            table.ponCalledType = turn = -1;
        } else {
            call(e, type, p);
        }
    }

    void call(const json& e, const std::string& type, int p) {
        if (type == "nukidora") {
            pass(p, {DecisionWindow::NukiResponse, sanma::kNorth});
            // The engine extracts the drawn North first, preserving hand order.
            if (table.drawn.type == sanma::kNorth) hands[p].pop_back();
            else remove(p, {sanma::kNorth});
            tracker.onNukidora(p);
        } else {
            std::vector<PhysTile> used;
            for (const auto& name : e.at("consumed")) used.push_back(tile(name));
            if (type == "kakan" || type == "ankan") {
                // Kakan pai omits red, but consumed ends with the added copy.
                bool added = type == "kakan";
                auto t = used.at(added ? 3 : 0);
                pass(p, {DecisionWindow::KanResponse, t.type, t.red, false,
                         added ? sanma::KanKind::Kakan : sanma::KanKind::Ankan});
                if (added) {
                    remove(p, t);
                    auto& ms = table.melds[p];
                    auto it = std::find_if(ms.begin(), ms.end(), [&](const MeldState& m) {
                        return m.kind == MeldKind::Pon && m.calledType == t.type;
                    });
                    if (it == ms.end()) throw std::invalid_argument("missing pon");
                    it->kind = MeldKind::Kakan;
                    it->tiles = used;
                    tracker.onCall(p, sanma::CallKind::Kakan);
                } else {
                    for (auto u : used) remove(p, u);
                    table.melds[p].push_back({MeldKind::Ankan, used, -1, t.type});
                    tracker.onCall(p, sanma::CallKind::Ankan);
                }
            } else if (type == "pon" || type == "daiminkan") {
                int from = seat(e.at("target"));
                auto t = tile(e.at("pai"));
                auto& river = table.rivers[from];
                if (river.empty() || !(river.back() == t))
                    throw std::invalid_argument("missing called discard");
                river.pop_back();
                for (auto u : used) remove(p, u);
                used.insert(used.begin(), t);
                auto kind = type == "pon" ? MeldKind::Pon : MeldKind::Daiminkan;
                table.melds[p].push_back({kind, used, from, t.type});
                tracker.onCall(p, sanma::CallKind::Open);
            } else throw std::invalid_argument("unknown call");
        }
        ++table.callsMade;
        ippatsu.fill(false);
        table.hasDrawn = table.drawnFromRinshan = false;
        table.drawn = {};
        turn = p;
        table.ponCalledType = type == "pon" ? table.melds[p].back().calledType : -1;
        if (type != "pon") replacement = p;
    }
};

std::string discardName(const View& v, int t, bool red = false) {
    PhysTile preferred{t, red};
    if (std::find(v.hand.begin(), v.hand.end(), preferred) == v.hand.end())
        preferred.red = !red;
    return mjaiName(preferred);
}

json decision(const View& v, Action a) {
    switch (a.type) {
    case ActType::Tsumo: return {{"type","hora"},{"pai",mjaiName(v.drawn)}};
    case ActType::Kyushu: return {{"type","kyushu"},{"pai",nullptr}};
    case ActType::Nuki: return {{"type","nukidora"},{"pai","N"}};
    case ActType::Ankan:
    case ActType::Kakan:
        return {{"type",a.type == ActType::Ankan ? "ankan" : "kakan"},
                {"pai",discardName(v, a.tileType)}};
    case ActType::Riichi:
    case ActType::Discard:
        return {{"type",a.type == ActType::Riichi ? "reach" : "dahai"},
                {"pai",discardName(v, a.tileType, a.discardRed)}};
    default: throw std::runtime_error("unexpected bot action");
    }
}

json ranked(const View& v, const json& trace) {
    struct Row {
        bool eligible;
        double value, loss, risk;
        int safe;
        double win;
        int tile;
        json data;
        auto key() const {
            return std::make_tuple(!eligible, -value, loss, risk, -safe, -win, tile);
        }
    };
    // A fallback trace can retain partially priced candidates, including
    // default zeroes. They are not a usable evaluation.
    if (trace.at("fallback")) return json::array();
    std::vector<Row> rows;
    // The trace omits safe_count from the riichi rows. Both modes leave
    // exactly the same safe tiles after discarding the same tile.
    std::array<int, sanma::kTileTypes> safe{};
    auto add = [&](const json& c, bool reach) {
        int t = c.at("tile");
        if (!reach) safe.at(t) = c.at("safe_count");
        double value = c.at(reach ? "V_reach" : "V");
        double win = c.at(reach ? "q" : "win_prob");
        bool eligible = reach || c.at("eligible").get<bool>();
        json data = {{"action",reach ? "reach" : "dahai"},{"pai",discardName(v,t)},
                     {"value",value},{"eligible",eligible},{"winProb",win},
                     {"A",c.at(reach ? "A_reach" : "A")},{"L",c.at("L")}};
        if (reach) data["qualified"] = c.at("qualified");
        rows.push_back({eligible, value, c.at("L"), c.at("p_any"),
                        safe.at(t), win, t, data});
    };
    for (const auto& c : trace.at("candidates")) add(c, false);
    if (trace.contains("riichi"))
        for (const auto& c : trace.at("riichi").at("candidates"))
            if (c.at("eval_ok")) add(c, true);
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return a.key() < b.key();
    });
    json result = json::array();
    for (const auto& row : rows) result.push_back(row.data);
    return result;
}

json analyze(const char* log, int pos) {
    std::istringstream input(log ? log : "");
    std::vector<json> round;
    std::string line;
    int index = 0;
    json event;
    while (std::getline(input, line)) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        auto e = json::parse(line);
        if (index++ == pos) {
            event = std::move(e);
            break;
        }
        if (e.at("type") == "start_kyoku") round.clear();
        round.push_back(std::move(e));
    }
    if (event.is_null() || round.empty())
        throw std::invalid_argument("invalid position");
    const auto type = event.at("type").get<std::string>();
    if (type != "dahai" && type != "reach" && type != "ankan" &&
        type != "kakan" && type != "nukidora" &&
        !(type == "hora" && event.at("actor") == event.at("target")))
        throw std::invalid_argument("not a draw decision");
    int p = seat(event.at("actor"));
    json actual = {{"type",type}};
    if (type == "reach") {
        std::getline(input, line);
        auto discard = json::parse(line);
        if (discard.at("type") != "dahai" || discard.at("actor") != p)
            throw std::invalid_argument("missing declaration discard");
        actual["pai"] = discard.at("pai");
    } else if (type == "nukidora") actual["pai"] = "N";
    else if (type == "ankan") actual["pai"] = event.at("consumed").at(0);
    else actual["pai"] = event.at("pai");

    Replay replay(round.front());
    for (size_t i = 1; i < round.size(); ++i) replay.apply(round[i]);
    View v = replay.view(p);
    if (replay.turn != p || v.hand.size() + 3 * v.melds[p].size() != 14)
        throw std::invalid_argument("invalid decision hand");
    std::ostringstream out;
    auto profile = evSimProfile();
    profile.defense = profile.defenseTrace = true;
    profile.defenseTraceOut = &out;
    EvPlayer bot(profile);
    auto action = bot.onDraw(v);
    json candidates = json::array();
    if (!out.str().empty()) candidates = ranked(v, json::parse(out.str()));
    std::string note;
    if (candidates.empty() && bot.defenseCounters().bypassHighShanten) {
        // The bot itself used the heuristic here; rerun without the
        // bypass purely as a labeled reference evaluation.
        std::ostringstream refOut;
        auto refProfile = profile;
        refProfile.bypassHighShanten = false;
        refProfile.defenseTraceOut = &refOut;
        EvPlayer ref(refProfile);
        ref.onDraw(v);
        if (!refOut.str().empty())
            candidates = ranked(v, json::parse(refOut.str()));
        if (!candidates.empty())
            note = "高向聴バイパス（botはヒューリスティック選択。下は参考評価）";
    }
    if (candidates.empty()) {
        if (!v.hasDrawn) note = "ポン直後の打牌（ヒューリスティック）";
        else if (action.type == ActType::Tsumo) note = "ツモ和了";
        else if (action.type == ActType::Kyushu) note = "九種九牌";
        else if (action.type == ActType::Nuki) note = "北抜き";
        else if (action.type == ActType::Ankan) note = "暗槓";
        else if (action.type == ActType::Kakan) note = "加槓";
        else if (v.riichi[p]) note = "立直後のツモ切り固定";
        else if (bot.defenseCounters().bypassHighShanten) note = "高向聴バイパス（ヒューリスティック）";
        else note = "評価失敗のため代替選択";
    }
    return {{"ok",true},{"seat",p},{"actual",actual},{"botAction",decision(v,action)},
            {"candidates",candidates},{"note",note}};
}
} // namespace

extern "C" const char* analyze_position(const char* logJsonl, int pos) {
    static std::string result;
    try {
        result = analyze(logJsonl, pos).dump();
    } catch (const std::exception& e) {
        result = json{{"ok",false},{"error",e.what()}}.dump();
    }
    return result.c_str();
}
