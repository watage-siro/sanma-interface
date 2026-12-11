# ビルド記録 2026-12-11（bot 入れ替え配布分）

正式な bot 入れ替え（2026-12-11 ユーザー決定：共通T一般化Dの既定ON化が
sanma-ai main にマージ完了次第、一度だけ入れ替える。守備ON、思考時間
上限なし）の配布ビルド記録。D02 方針（build-record-20261210.md）に基づく。

## 配布 WASM の識別情報

- 配布物：`web/game.wasm.b64`（Vercel ビルド時に `web/game.wasm` へ復元される）
- `web/game.wasm`（b64 デコード後、849,690 バイト）の SHA256：
  `51aa8d969d739726e9a1b4a7a1d3a44afba22529295d060c627fe23e54db240b`
- `web/game.wasm.b64` 自体の SHA256：
  `a692706af173813bbff74cdbb0de41a18542cfcb0e0aa717f6ec076a67e7fc05`
- `web/game.js` の SHA256：
  `a72c96420aa9e0de69d403af7223a69e00cbb6e22ad0559cdbc45200568c9364`
- ローカルの `web/game.wasm` と b64 デコード結果のバイト一致を確認済み。

## ソース対応関係

- sanma-ai コミット SHA：`71878e4f3ea338fa2276bd3c13e2e2d704eb7be0`
  （origin/main。共通T一般化D既定ON化 `4367b52` を含む）
- sanma-ai 側は上記 SHA の clean checkout（未コミット差分なし）から
  ビルドした。作業ツリー `~/workspace/sanma-ai` は使用していない。
- sanma-interface 側のベース：`04ed54b57d92041a66fbd0b6cae6eab05ecffd86`
  ＋本入れ替えの変更（下記）。入れ替え変更自体はビルド時点で未コミット
  であり、本記録と同一コミットで固定される。
- ビルド日時：2026-12-11 深夜〜12-12 00:00 JST 頃。

## bot 構成

- プロファイル：`evSimProfile()` ＋ `defense = true`
  （`wasm/wasm_main.cpp` の `start_game` で有効化。守備ONはユーザー決定）
- エンジン既定：cap6（root turn cap）既定ON、共通T一般化
  （common root horizon）既定ON（`4367b52`）。
- 思考時間の上限は付けていない（ユーザー決定）。

## 入れ替えに伴う interface 側の適応

- `engine/legal.cpp` をリンク対象に追加（D01-2 で sim/players.cpp が
  合法手API `isLegal` を使うようになったため）。
- D01-2 chunk 6 で sim 側から削除された `isFuriten` ヘルパーを
  `wasm/human_player.cpp` 内に同等実装として複製した。HumanPlayer の
  合法性再判定は D01 の残件（合法手生成の一本化）であり、本入れ替えでは
  挙動不変を優先して移行していない。

## ビルド条件

- Emscripten：3.1.64（a1fe3902bf73a3802eae0357d273d0e37ea79898）
- コマンド：`SANMA_AI_DIR=<clean checkout> ./build_wasm.sh`
  （EM_CACHE は新規ディレクトリを使用）
- オプション（build_wasm.sh の COMMON ＋ worker 環境）：
  `-std=c++17 -O2 -fexceptions -Wall --js-library wasm/bridge.js
  -sMODULARIZE=1 -sEXPORT_NAME=GameModule
  -sEXPORTED_FUNCTIONS=['_start_game']
  -sEXPORTED_RUNTIME_METHODS=['ccall']
  -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=16777216 -sENVIRONMENT=worker`

## ゲート結果（push 前に実施）

- `test/test_options.cpp`（新 sanma-ai ソースでビルド）：全チェック合格
- `test/test_tracker.cpp`（同上）：全チェック合格
- `node test/test_ui.cjs`：TEST PASSED
- 半荘完走スモーク（`--node` ビルド、`test/test_hanchan.cjs 42 0`）：
  TEST PASSED（7局、violations=0、fallbacks=0）
