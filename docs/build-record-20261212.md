# ビルド記録 2026-12-12（牌譜解析）

D02 方針に基づき、再生モードの解析機能とドラ表示調整を加えたローカルビルドを記録する。

## 配布 WASM の識別情報

- 配布物は `web/game.wasm.b64`。Vercel ビルド時に `web/game.wasm` に復元する。
- `web/game.wasm`（940,269 バイト）の SHA256 は
  `e63a20e50e541c41f70f8ebc7b8b7e69d86674d166ab7cfe33a13905573af705`。
- `web/game.wasm.b64`（1,270,188 バイト）の SHA256 は
  `fe0d0c01894c98ab09a7969914d6a6a0c1045f3924236a299c944fe9a1af9cb9`。
- `web/game.js`（27,830 バイト）の SHA256 は
  `981413ff8346302d895c8cc7bba69d1538e9dcc744d9c2c3f16c6a1229c35942`。
- b64 デコード結果、配布用 WASM、Node 用 WASM のバイト一致を確認した。

## ソース対応関係

- sanma-ai コミット SHA は `e2e018db1438d941e131605ce09b3bda88556f36`。
  `/tmp/watai-sanma-build` の clean checkout（未コミット差分なし）を使用した。
- sanma-interface のベースは `30a6e9e8820ea4f97cddeede7122277147329f39`。
  以下の変更を加えた未コミット状態でビルドした。
- ビルド日は 2026-12-12。

## bot 構成と解析

- 対局中は従来どおり `evSimProfile()` に `defense = true` を設定。
  cap6 と共通 T はエンジン既定の ON。思考時間の上限なし。
- 解析時のみ同じ構成に `defenseTrace = true` と `defenseTraceOut` を追加。
  `wasm/analyze.cpp` の `analyze_position` が局頭から決定点までを再構築し、
  `PublicTracker` と合法手 API を使って当該席の `View` を作る。
  `EvPlayer::onDraw` の選択と、打牌の V・立直の V_reach を統合した順位を返す。
  高向聴バイパス時は bot の実際の選択に加え、バイパスを切った再実行による
  参考評価を明示して表示する（bot の選択自体はヒューリスティックのまま）。
  応答判断は対象外。
- 手牌の北には西が表示牌のときのみ印を付ける。抜き北の表示行には付けない。
  河のドラには最新打牌の赤枠より内側に印を付ける。

## ビルド条件

- Emscripten 3.1.64（a1fe3902bf73a3802eae0357d273d0e37ea79898）
- コマンド

```sh
export SANMA_AI_DIR=/tmp/watai-sanma-build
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

- `test/test_options.cpp`（上記 sanma-ai でビルド）全チェック合格
- `test/test_tracker.cpp`（同上）全チェック合格
- `node test/test_ui.cjs` で TEST PASSED
- `node test/test_hanchan.cjs 42 0` で TEST PASSED（7局、violations=0、fallbacks=0）
- 実際の配布用 Worker を `test/web-sim-worker.cjs` で実行し、
  決定点以外の拒否、北抜き、打牌、立直を確認した。
- `node test/test_analyze.cjs` で ANALYSIS TEST PASSED（seed=42、人間席=0）。
  bot 席は 176 位置すべて一致、不一致 0。内訳は通常打牌 148、北抜き 9、
  立直 8、その宣言打牌 8、ツモ和了 3。人間席は 86 位置で成功。
  全席で 203 位置に評価値があり（高向聴バイパスの参考評価を含む）、
  立直候補は計 39 件。
  位置 19 の上位 3 候補は有限値で、首位は 6p。
