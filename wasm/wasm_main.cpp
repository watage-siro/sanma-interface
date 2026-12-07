// WASM entry point for the playable sanmaAI interface.
//
// Runs one hanchan in-process: HumanPlayer (decisions arrive from
// the browser UI through bridge.js) against two EV bots (SIM
// profile, the shipped simulator lineup). The engine's mjai JSONL
// log is streamed to the page line by line; hidden information
// (opponents' dealt hands and drawn tiles) is redacted from the
// live stream, and the complete unredacted log is posted once at
// the end for download / review.

#include <array>
#include <ostream>
#include <streambuf>
#include <string>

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
            const std::string type =
                e.value("type", std::string());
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
};

} // namespace

extern "C" void start_game(int seed, int humanSeat) {
    if (humanSeat < 0 || humanSeat > 2) humanSeat = 0;
    HumanPlayer human;
    EvPlayer evA(evSimProfile());
    EvPlayer evB(evSimProfile());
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
