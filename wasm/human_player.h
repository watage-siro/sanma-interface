#pragma once

// HumanPlayer: a sim::Player whose decisions come from an external
// UI through the JS bridge (bridge.js). The engine calls the usual
// Player callbacks; onDraw always asks, while the response callbacks
// (onDiscard / onKan / onNuki) only ask when the human actually has
// a choice (ron / pon / kan) and auto-pass otherwise, so the game
// does not stop on every opponent discard.
//
// Legality of the offered options comes from the engine's shared
// legal API (engine/legal.h legalActions over legalStateFor(View),
// D01 single source of truth); HumanPlayer only expands type-keyed
// actions to physical tiles and applies the caller-side four-kan
// abort masking. One known gap, shared with the bots: an
// ippatsu-only tsumo is not offered, because the View does not
// expose the ippatsu window.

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
