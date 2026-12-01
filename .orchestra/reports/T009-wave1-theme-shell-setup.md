# 完了報告書: T009-wave1-theme-shell-setup

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: 現行 worktree（`/Users/ryuto/開発/easy_eq_assistant`）
- 備考: 指示書の「コマンド禁止」に従い、`cmake` / `ninja` / ビルド / テストは一切実行していない（結線と一括ビルドは T012 で実施）。本報告の確認は目視・静的 grep のみ。

## 1. 結果の要約と変更ファイル一覧

- 要約: 指示書 6 項目を HEAD の実装と突き合わせて検証し、不足していた箇所を修正した。特に (a) 準備完了判定に残っていた `isNoiseAudible()` 必須条件を実際に撤廃、(b) 準備ページの I/O 設定を Viewport 内へ移動して 1100×700 での見切れを解消、(c) ステータス帯の発振中ピルを赤地＋`onDanger` 文字に、(d) 発振ボタンのラベルを短いソース名（`ピンクノイズ N` / `1kHzトーン N` / `スイープ N`）へ、(e) テーマ切替で意味色が潰れない `eeqColourRole` ロール解決と TextEditor プレースホルダ再適用、(f) サイドナビのフォント最小 12pt とドロワー再レイアウトを修正した。
- 変更したファイル:
  - `src/UI/Theme.h` — 実装済みを確認（`onDanger` / `averageTrace` をダーク・ライト両方に定義）。今回は追加変更なし。
  - `src/Main.cpp` — 実装済みを確認（既定 `1360×820`、最小 `1100×700`）。今回は追加変更なし。
  - `src/UI/SideNav.h` — 実装済みを確認（`preferredWidth = 192`、`toolsExpanded = false`）。今回は追加変更なし。
  - `src/UI/SideNav.cpp` — ドロワー自動展開時に `resized()` を呼びレイアウトを引き直し、ヘッダ／サブタイトルのフォントを 11pt → 12pt、ヘッダのホバー表示、マウスカーソル判定の誤り（`index >= -1`）を修正。
  - `src/UI/StatusStrip.h` — 実装済みを確認（高さ 56、`onSystemSwitchRequested` / `onSystemSelected`、Tier1 フラグ）。今回は追加変更なし。
  - `src/UI/StatusStrip.cpp` — 発振中ピルを「赤ベタ地＋`onDanger`（白）」に修正。Tier の優先度を「Tier3（I/O・クロック・マイク）→ 出力OFF → Tier2（遅延・平均・補正・校正）」の順で畳むよう整理し、Tier1（CLIP・出力ON）だけを幅不足でも非表示にしない構成へ。補正失効判定を生の最新フレーム `measurement.getLatestFrame()` に変更し、未測定時は失効と断定しない。タイトル・会場名のフォントを 12pt 以上へ。
  - `src/UI/BottomBar.h` — 実装済みを確認（`resetOverLimitConfirmation()` 公開、`levelSlider` 最小幅 140 のコメント）。今回は追加変更なし。
  - `src/UI/BottomBar.cpp` — 発振ボタンのラベルを短縮ソース名（`ピンクノイズ N` / `スイープ N` / `WAV N` / `外部入力 N` / `1kHzトーン N` / `1kHz帯域 N`）に。`outputStatusText()` も同じ短縮名へ。ソース切替時と全停止時に `resetOverLimitConfirmation()` を呼ぶよう追加。`resized()` の未使用計算（`availableForSlider`）を削除。フォント 10/11.5pt → 12pt。
  - `src/UI/SetupPage.h` — Viewport とコンテンツの破棄順を安全にするため `checklistContent` を `checklistViewport` より先に宣言（viewed component のダングリング回避）。
  - `src/UI/SetupPage.cpp` — オーディオ I/O パネル（`TopBar`）も含めて `Viewport` 内へ移動し、`測定へ進む` フッターは固定。行高 52px を描画と操作ボタンで共通化。入力確認を「実入力ピーク > −60 dBFS または外部音楽ソース」で判定し、`isNoiseAudible()` を完了条件から撤廃（外部音楽ソースでも ✓）。ボタン文言を仕様 §3.1 の `チューニングへ進む →` に。バッジフォント 11.5pt → 12pt。
  - `src/UI/Buttons.h` — 意味色ロール `eeqColourRole`（`ColourId` の整数）を導入し、`restyleTree` がテーマ切替時に正確な `ColourId` で再解決（`warn` / `danger` / `onDanger` / `ok` / `textDim` を `text` 色へ潰さない）。`styleDangerButton` は赤面の文字を `onDanger`（白）に。`setPlaceholderText()` を追加し、`styleTextEditor()` がテーマ切替時にプレースホルダ色を再適用。`styleLabel` / `styleLabelWithColour` / `applyColourRole` で最小 12.0pt を保証。

## 2. 実行したテスト・確認コマンドと結果抜粋

指示書 §「コマンド禁止」によりビルド・テストは未実行。以下は静的確認のみ。

```text
$ git diff --stat -- src/UI/Buttons.h src/UI/SideNav.cpp src/UI/StatusStrip.cpp src/UI/BottomBar.cpp src/UI/SetupPage.cpp src/UI/SetupPage.h
 src/UI/BottomBar.cpp   | 69 +++++++++++++++---------------------
 src/UI/Buttons.h       | 96 +++++++++++++++++++++++++++++---------------------
 src/UI/SetupPage.cpp   | 59 +++++++++++++++++++++----------
 src/UI/SetupPage.h     |  2 +-
 src/UI/SideNav.cpp     | 28 +++++++++++----
 src/UI/StatusStrip.cpp | 54 ++++++++++++++--------------
 6 files changed, 175 insertions(+), 133 deletions(-)

$ grep -n "FontOptions (1[01]\.\|FontOptions (9\.\|FontOptions (10" src/UI/SideNav.cpp src/UI/StatusStrip.cpp src/UI/BottomBar.cpp src/UI/SetupPage.cpp src/UI/Buttons.h
（ヒットなし = 変更ファイル内に 9〜11pt 指定なし）

$ grep -rn "averageTrace\|onDanger" src
Theme.h: ダーク/ライト両モードに onDanger=0xffffffff / averageTrace=0xffe2e8f0(dark)・0xff1e293b(light) を確認
StatusStrip.cpp: 発振中ピル描画で onDanger を使用

$ grep -rn "resetOverLimitConfirmation" src
BottomBar.h（公開メソッド）、BottomBar.cpp（ソース切替・全停止）、MainComponent.cpp:1403/1426/1437/1771（T012 結線済み）を確認
```

## 3. 未解決事項・司令塔への判断依頼

1. **ビルド／テスト未実行**: 指示書の禁止事項に従ったため、コンパイル確認は T012 の一括ビルドに委ねる。特に `SetupPage` の Viewport 化（`TopBar` の親替え）と `Buttons.h` のロール解決は、ビルド時に一度確認してほしい。
2. **TextEditor プレースホルダの移行**: `setPlaceholderText()` を用意したが、呼び出し側（`EQTab.cpp` / `VenueTab.cpp` / `DelayIrTab.cpp` / `ApplyValues.cpp`）は本タスクの編集禁止範囲のため未移行。現状はテーマ切替後も生成時の `textDim` 色が残る（可読性は確保）。T012 以降で `setPlaceholderText()` へ置き換えれば完全追従する。
3. **`averageTrace` の消費側**: トークンは定義済みだが、平均トレース描画側（伝送関数タブ等）の色参照は編集禁止範囲のため未変更。必要なら後続タスクで `theme::get(ColourId::averageTrace)` へ差し替える。
4. **新規文言**: `チューニングへ進む →` は `u8` リテラルで実装（`Strings.h` は編集禁止）。T012 で `Strings.h` へ定数化するのが望ましい。
5. **サイドナビ幅**: `MainComponent` は狭幅時に 156px を渡している（指示書の例は 164px）。`SideNav` は 156px でも収まるよう最小 12pt・余白 10px で組んであるが、仕様どおり 164px に揃えるかは T012 の判断。
