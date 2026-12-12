#!/bin/bash
# Build the playable sanmaAI interface (WASM) from the unmodified
# sanma-ai sources plus the interface-only sources in wasm/.
#
#   ./build_wasm.sh           -> web/game.js + web/game.wasm (browser worker)
#   ./build_wasm.sh --node    -> test/game-node.js + .wasm (Node test build)
#
# Requires emcc on PATH (emsdk: ~/workspace/emsdk).
set -euo pipefail
cd "$(dirname "$0")"

SANMA=${SANMA_AI_DIR:-$HOME/workspace/sanma-ai}
# defense.cpp / defense_select.cpp are linked because sim/players.cpp
# references them; the shipped bot runs with defense ON, enabled in
# wasm/wasm_main.cpp (bot swap 2026-12-11). sanma-ai stays read-only:
# point SANMA_AI_DIR at a clean checkout of a committed SHA for
# distribution builds (see docs/build-record-*.md).
SRCS="$SANMA/engine/shanten.cpp $SANMA/engine/score.cpp $SANMA/engine/ev.cpp
      $SANMA/engine/legal.cpp $SANMA/engine/nuki_value.cpp
      $SANMA/engine/defense.cpp $SANMA/engine/defense_select.cpp
      $SANMA/sim/engine.cpp $SANMA/sim/players.cpp
      wasm/human_player.cpp wasm/wasm_main.cpp wasm/analyze.cpp"

COMMON=(-std=c++17 -O2 -fexceptions -Wall
        -I"$SANMA/engine" -I"$SANMA/sim" -I"$SANMA/third_party" -Iwasm
        --js-library wasm/bridge.js
        -sMODULARIZE=1 -sEXPORT_NAME=GameModule
        "-sEXPORTED_FUNCTIONS=['_start_game','_analyze_position']"
        "-sEXPORTED_RUNTIME_METHODS=['ccall']"
        -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=16777216)

if [[ "${1:-}" == "--node" ]]; then
    mkdir -p test
    em++ "${COMMON[@]}" -sENVIRONMENT=node $SRCS -o test/game-node.js
    echo "built test/game-node.js"
else
    mkdir -p web
    em++ "${COMMON[@]}" -sENVIRONMENT=worker $SRCS -o web/game.js
    echo "built web/game.js"
fi
