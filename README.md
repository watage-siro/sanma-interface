# sanmaAI 人間用インターフェース

sanmaAI（C++）と人間が対戦できる Web UI。頭脳は JS に移植せず、
**エンジン＋bot を WebAssembly にコンパイルしてブラウザ内で完結**させる
（静的ホスティングに置ける。DESIGN.md の方針「C++ 側を正とする」と整合）。

## 構成

```
wasm/
  human_player.h/.cpp  sim::Player の人間席実装（追加ファイルのみ）
  wasm_main.cpp        start_game(seed, seat): 人間 + EV bot(SIM)×2 で半荘
  bridge.js            Emscripten --js-library（イベント送信 / 行動待ち）
web/
  index.html           対戦画面（描画と入力だけ。ルール判定は持たない）
  game-worker.js       WASM をホストする Web Worker
  game.js / game.wasm  ビルド生成物
  tiles/               牌画像（CC0, FluffyStuff）
  vercel.json          COOP/COEP ヘッダ（SharedArrayBuffer に必須）
serve.py               ローカル確認用サーバー（同ヘッダ付き）
build_wasm.sh          ビルド（要 emsdk: ~/workspace/emsdk）
test/                  Node での自動対局テスト一式
```

sanma-ai 側の既存コードは一切変更していない（読み取り専用でリンク）。

## 通信方式

- エンジンの mjai JSONL ログを Worker からページへ逐次送信。
  ただし他家の配牌・ツモ牌は伏せて送る（終局後に完全な牌譜を
  ダウンロード用に送る）。
- 和了時は hora の直前に `hora_detail` イベントを割り込ませる
  （wasm_main.cpp の HandTracker が生ログから全員の手牌・副露・
  立直状態を追跡して生成）。中身は和了者の符・飜・役満数と、
  上がり牌を除いた手牌（UI が3秒ポーズ中に公開表示する）。
  符・飜はエンジン自身の scoreHand で再計算し（evalWin の状況役
  処理もミラー）、裏ドラだけはイベントから知り得ないため、
  実際に動いた点数と paymentsFor が一致する飜数に補正する。
  支払い段位のプラトー内（6-7飜・8-10飜・11-12飜）で裏ドラ
  1飜分だけが違うケースは点数から判別できないため、小さい方
  の飜数を表示する。
- 人間の判断点では Worker がリクエスト JSON を送り、
  SharedArrayBuffer 上の応答（Atomics.wait）をブロックして待つ。
  応答のない打牌（ロン・ポン等が不可能な場合）は自動パスで止まらない。
- SharedArrayBuffer のため配信には COOP/COEP ヘッダと
  secure context（https / localhost）が必要。

## ビルドと起動

```
source ~/workspace/emsdk/emsdk_env.sh
./build_wasm.sh            # web/game.js, web/game.wasm を生成
python3 serve.py 8321      # http://localhost:8321/
```

Vercel 等の静的ホスティングに web/ を置く場合も vercel.json の
ヘッダ設定でそのまま動く想定。

## デプロイ（Vercel）

GitHub リポジトリ（watage-siro/sanma-interface）のルートに vercel.json が
あり、Vercel でこのリポジトリを Import すればそのままデプロイできる：

- game.wasm はバイナリのため GitHub には `web/game.wasm.b64`
  （Base64 テキスト）として置き、Vercel のビルド時に
  `base64 -d web/game.wasm.b64 > web/game.wasm` で復元する
  （ルート vercel.json の buildCommand）。wasm を作り直したら
  `base64 web/game.wasm > web/game.wasm.b64` で b64 も更新すること。
- Output Directory は web/（ルート vercel.json で指定済み）。
- COOP/COEP ヘッダもルート vercel.json で全パスに付与する。

## テスト

```
./build_wasm.sh --node                       # テスト用ビルド
node test/test_hanchan.cjs 42 0              # 人間席を自動操作で半荘完走
HANCHAN_WORKER=web-sim-worker.cjs \
  node test/test_hanchan.cjs 555 2           # Web Worker 版ビルドで同様に
node test/test_hora_detail.cjs 42 0          # hora_detail の符・飜・手牌を検証
node test/test_ui.cjs                        # UI の DOM スタブテスト
```

## 対応アクション / 既知の制限

- 対応：打牌、立直、北抜き、ツモ、ロン、ポン、大明槓、暗槓、加槓、
  槍槓、北ロン、九種九牌。合法手の提示はエンジンの判定をミラー。
  立直中の北抜き・暗槓も、待ちが変わらない場合に限りエンジンと
  同じ条件で提示する（送り槓は提示しない）。
- 自動設定（画面上のトグル、いずれもデフォルト OFF・対局中に
  切替可）：自動和了（ツモ/ロンを自動で取る）、鳴きなし（ポン/
  大明槓を自動でパス。ロンは自動和了の設定に従う）、自動北抜き
  （北を自動で抜く。立直中も同様）。
- 立直後は、北抜き・暗槓の判断がある場合を除き自動でツモ切り
  になる（ツモ和了の判断は自動和了が OFF なら従来通り止まる）。
- 手牌の見た目：発光・枠のハイライトは付けない。唯一の明暗差分
  は、立直選択時に宣言できない牌が暗くなることだけ。
- 牌サイズは手牌 5.4x7.2cqw・相手手牌 4.5x6cqw・河/副露/ドラ
  4.05x5.4cqw（旧サイズの 9 割、比率は維持）。
- 牌画像は再描画のたびに作り直さず、プールで使い回す（＋全牌を
  事前に読み込む）。作り直すと SVG が再デコードされ、その間
  牌が白く点滅するため。
- 副露の鳴き牌は横向きの実寸（5.4x4.05）で場所を取り、加槓の
  追加牌もグループ内の専用スロットに収まる。左右の副露帯は
  中心線を固定し、手牌列や序盤〜中盤の河に重ならない（届くのは
  到達し得ない 19 打目以降の河セルのみ）。
- 手番表示：今の手番のプレイヤーは点数チップの発光で示す（牌
  自体は光らせない）。ツモ・打牌・鳴き応答のたびに追随する。
- 鳴き表示：ポンで「ポン」、槓（大明槓・暗槓・加槓の区別なし）
  で「カン」、立直で「立直」と大きく約1秒表示する。和了・流局
  の表示が優先。
- 打牌アニメーション：ツモ牌は自分・相手とも手の右端に離して
  置かれ、打牌時は約160msの飛行で出所が分かる（ツモ切りは右端
  のツモ牌から、手出しは手牌の中のその位置から河へ移り、ツモ
  牌が手牌へ収まる）。飛行中の牌は、河に着地したときの向き
  （その家の回転。立直宣言牌は横向き）で最初から飛ぶ。打牌の
  モーションが終わるまで次の手番の描画は進まない（イベント
  処理を直列化）。
- 制限：**一発のみが役になるツモは提示されない**（View に一発の
  窓が露出していないため。既存 bot も同じ制限）。嶺上・海底・河底・
  槍槓が唯一の役になる和了は符計算チェックで提示する。
- 相手は EV bot（SIM プロファイル）×2。現行 bot は門前専用なので
  AI 側は鳴かない（フェーズ4の課題。インターフェース側の問題ではない）。
- 人間の席は開始時にランダム（0〜2）。
