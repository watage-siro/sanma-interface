# ビルド記録 2026-12-12 その2（和了結果パネル）

D02 方針に基づき、天鳳形式の和了・流し満貫結果パネル追加に伴う
ローカルビルドを記録する。`hora_detail` に役一覧と
ドラ／赤ドラ／抜きドラ／裏ドラ内訳を追加したため WASM 再ビルドした。
bot 構成・強さは前回ビルド（build-record-20261212.md）と同一。

## 配布 WASM の識別情報

- 配布物は `web/game.wasm.b64`。Vercel ビルド時に `web/game.wasm` に復元する。
- `web/game.wasm`（954,692 バイト）の SHA256 は
  `d8a0b3d2c48249f19837b8ac02449df21aee2b2d060c678539f99a6f6d38ebf0`。
- `web/game.wasm.b64`（1,289,673 バイト）の SHA256 は
  `28f54da7daa646698264dff563c064913c746f05948673fb6b7ade863e1b949c`。
- `web/game.js`（27,830 バイト）の SHA256 は
  `981413ff8346302d895c8cc7bba69d1538e9dcc744d9c2c3f16c6a1229c35942`
  （前回と同一）。
- b64 デコード結果、配布用 WASM、Node 用 WASM のバイト一致を確認した。

## ソース対応関係

- sanma-ai コミット SHA は `e2e018db1438d941e131605ce09b3bda88556f36`
  （前回と同一。origin/main はこの時点で同 SHA）。
  `/tmp/watai-sanma-build` の clean checkout（未コミット差分なし）を使用した。
- sanma-interface のベースは `1af6634`。
  以下の変更を加えた未コミット状態でビルドした。
- ビルド日は 2026-12-12。

## 変更内容

- `wasm/wasm_main.cpp`: `hora_detail` に `yaku`（役名キー＋飜数、
  役牌は牌別に分割、状況役含む）、`dora` / `akadora` / `nukidora` /
  `uradora`、`kazoe` を追加。裏ドラは精算で確定した飜数から
  見えている分を引いた残りで、役行の合計は表示飜数と一致する
  （支払い帯域内では従来どおり最大1飜少なく出る場合がある）。
- ページ側: 和了・流し満貫を天鳳形式パネルで表示（OKなし自動遷移、
  表示4秒）、再生 `<<` `>>`（自分の選択へジャンプ）、
  `<` `>` 長押しリピート、iOS ダブルタップ拡大抑止。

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

- `node test/test_ui.cjs` で TEST PASSED
  （結果パネル・流し満貫・<<>>・長押し・iOS抑止のケース追加）
- `test/test_options.cpp`（上記 sanma-ai でビルド）OPTIONS TEST PASSED
- `test/test_tracker.cpp`（同上）TRACKER TEST PASSED
- `node test/test_hanchan.cjs 42 0` で TEST PASSED
  （7局、violations=0、fallbacks=0）
- `node test/test_hora_detail.cjs 42 0` で TEST PASSED
  （hora 8件、役行合計＝表示飜数を検証）
