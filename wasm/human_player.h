#pragma once

// HumanPlayer: a sim::Player whose decisions come from an external
// UI through the JS bridge (bridge.js). The engine calls the usual
// Player callbacks; onDraw always asks, while the response callbacks
// (onDiscard / onKan / onNuki) only ask when the human actually has
// a choice (ron / pon / kan) and auto-pass otherwise, so the game
// does not stop on every opponent discard.
//
// Legality of the offered options mirrors the engine's own checks
// (sim/engine.cpp legalDrawAction / legalRon / legalPon /
// legalDaiminkan) using the same scoreHand-based win detection as
// the shipped bots (sim/players.cpp). One known gap, shared with
// the bots: an ippatsu-only tsumo is not offered, because the View
// does not expose the ippatsu window. Rinshan / haitei / houtei /
// chankan as the sole yaku ARE offered via fuForCompleteHand,
// mirroring the engine's situational-win path.

#include "sim_types.h"

namespace sim {

class HumanPlayer : public Player {
public:
    const char* name() const override { return "human"; }
    Action onDraw(const View& v) override;
    Action onDiscard(const View& v, int discarder, PhysTile tile,
                     bool riichiDeclaration) override;
    Action onKan(const View& v, int actor, KanWindow kind,
                 int tileType) override;
    Action onNuki(const View& v, int actor) override;
};

} // namespace sim
