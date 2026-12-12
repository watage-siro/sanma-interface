# ビルド記録 2026-12-12 その3（bot差し替え：北抜きガード＋B1）

D02 方針に基づき、ユーザー決定（2026-12-12 16:38「北抜きガード＋B1で
差し替えて」）による bot 差し替えビルドを記録する。sanma-ai main
`0064f40`（北抜きガード再設計の既定ON化＋B1精算・集計修正の統合後）
へ差し替えた。bot 構成は現行維持：守備ON・思考時間上限なし・
共通T一般化D既定ON。北抜きガードは main 既定ON（`EvProfile::nukiValue`
既定 true）のまま。

## 配布 WASM の識別情報

- 配布物は `web/game.wasm.b64`。Vercel ビルド時に `web/game.wasm` に復元する。
- `web/game.wasm`（963,289 バイト）の SHA256 は
  `f4401c2ab71e40876c3a3672cadf9e4aa1fd9af891360e8b5fc70f4c9c8e5007`。
- `web/game.wasm.b64`（1,301,288 バイト）の SHA256 は
  `ebee773a82361c7878e5c86ada193841ed26835d416282bf9261cac4d0f1f08e`。
- `web/game.js`（28,411 バイト）の SHA256 は
  `c2f2981bc8cd796fa95c9d1083898e59d72cd6a2401b318e3821782c5cd757e7`。
- b64 デコード結果、配布用 WASM、Node 用 WASM のバイト一致を確認した。

## ソース対応関係

- sanma-ai コミット SHA は `0064f408d9c203c41b46a679162e8717525cc137`
  （origin/main）。`/tmp/watai-sanma-build2` の clean checkout
  （未コミット差分なし）を使用した。前回は `e2e018d`。
- sanma-interface のベースは `6263d4e`。
  以下の変更を加えた未コミット状態でビルドした。
- ビルド日は 2026-12-12。

## 変更内容

- `build_wasm.sh`: リンク対象に `engine/nuki_value.cpp` を追加
  （北抜きガード再設計で新設。`sim/players.cpp` が参照する）。
  API 変更への適応はこれのみで、sanma-ai 本体は未変更。
- `wasm/human_player.cpp` / `.h`: D01 残債の合法手API移行。
  ローカル再実装（フリテン・ツモ／ロン判定・立直／鳴き／カン／
  北抜き／九種九牌の合法判定）を削除し、提示オプションを
  `legalActions(legalStateFor(View), window)` から取得する形に
  一本化した。残したのは表示用展開（合法打牌種→物理牌、立直時は
  ツモ牌インスタンスのみ）と、四槓散了保留時の鳴きマスク
  （legal API が呼び出し側責務とするもの）のみ。
- `test/test_options.cpp`: ビルド手順コメントのリンク対象を更新
  （`ev.cpp` → `legal.cpp`）。

## ビルド条件

- Emscripten 3.1.64（a1fe3902bf73a3802eae0357d273d0e37ea79898）
- コマンド

```sh
export SANMA_AI_DIR=/tmp/watai-sanma-build2
export PATH=/home/hatch/workspace/emsdk/upstream/emscripten:$PATH
export EM_CACHE=$PWD/build/em-cache
./build_wasm.sh --node
./build_wasm.sh
base64 web/game.wasm > web/game.wasm.b64
base64 -d web/game.wasm.b64 | cmp - web/game.wasm
```

- 配布用オプション（Node テスト用は `-sENVIRONMENT=node`）

```
-std=c++17 -O2 -fexceptions -Wall
-I$SANMA_AI_DIR/engine -I$SANMA_AI_DIR/sim -I$SANMA_AI_DIR/third_party -Iwasm
--js-library wasm/bridge.js -sMODULARIZE=1 -sEXPORT_NAME=GameModule
-sEXPORTED_FUNCTIONS=['_start_game','_analyze_position']
-sEXPORTED_RUNTIME_METHODS=['ccall']
-sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=16777216 -sENVIRONMENT=worker
```

## ゲート結果

- 移行前ベースライン（新 sanma-ai＋旧 HumanPlayer）:
  `test_options` OPTIONS TEST PASSED、`test_tracker`
  TRACKER TEST PASSED、`node test/test_ui.cjs` TEST PASSED、
  `node test/test_hanchan.cjs 42 0` TEST PASSED
  （7局、violations=0、fallbacks=0）
- 移行後: `test_options` OPTIONS TEST PASSED（全99件）、
  `test_tracker` TRACKER TEST PASSED、`node test/test_ui.cjs`
  TEST PASSED、`node test/test_hanchan.cjs 42 0` TEST PASSED
  （7局、violations=0、fallbacks=0、結果は移行前と同一）
- `node test/test_analyze.cjs` ANALYSIS TEST PASSED
  （決定点262件、bot席176件すべて botAction が実際の手と一致、
  不一致0、人間席86件成功、評価値あり203件、立直候補39件）
