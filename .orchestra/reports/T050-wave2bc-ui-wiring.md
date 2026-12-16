# 完了報告書: T050-wave2bc-ui-wiring

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  - 既存の TopBar / RtaSplTab / MainComponent の Wave 2B-2 / 2C 結線に加え、`MainComponent` の macOS メニューバーへ第 2 トップレベルメニュー「拡張ツール」を追加し、ID 101..105 を各ダイアログ表示（AoIP / 出力トリム・ルーティング / 多ch SPL・WebViewer / マルチポイント同時測定 / タイマーマクロ）に割り当てた。
  - `MainComponent.cpp` に `UI/AoipDialog.h` の include を追加し、メニューから `AoipDialogContent::show` を参照できるようにした。
  - 指示書の制約によりビルド・テストは実行していない。
- 変更したファイル:
  - `src/MainComponent.cpp`
  - `.orchestra/reports/T050-wave2bc-ui-wiring.md`（新規）

### 実装メモ
- `getMenuBarNames()` は `{ "表示", "拡張ツール" }` を返す。
- `getMenuForIndex (1, ...)` に 101 `Dante / AES67 (AoIP)...`、102 `出力トリム / ルーティング...`、103 `多ch SPL / WebViewer...`、104 `マルチポイント同時測定...`、105 `タイマーマクロ...` を追加（101..105 の 5 ID に合わせ、マルチ測定・マクロは 104/105 の 2 項目とした。どちらも `MultiMeasureMacroDialogContent::show` を開く）。
- `menuItemSelected()` は既存 ID 1 の生位相トグルを維持しつつ、101..105 で各ダイアログを表示する。
- 既存実装済みだった TopBar（`preferredHeight = 232` 維持、AoIP ボタン・出力トリム・マルチ/マクロ）、RtaSplTab（多ch SPL ボタン・状態ラベル）、MainComponent のメンバ・コンストラクタ結線・`makeMacroCallbacks()`・デストラクタ停止処理・`timerCallback()` のマクロ進行・`handleEscapeKey()` の 3 分岐 abort を確認した。

## 2. 実行したテスト・確認コマンドと結果抜粋
```text
（指示書 §3 の制約により、このタスク内では cmake / make / ninja によるビルド・テストは実行していません。
  司令塔による一括ビルド・検証待ちです。）
```

## 3. 未解決事項・司令塔への判断依頼
- 指示書の「ID 101..105」と列挙された 4 ダイアログ（Aoip / OutputRouting / MultiSplWeb / MultiMeasureMacro）の対応を、MultiMeasureMacro を「104 マルチポイント同時測定」「105 タイマーマクロ」の 2 項目に分けて 5 ID を埋める形にしています。1 項目にまとめる場合は調整します。
- 既存の `MainComponent.cpp` は `AoipDialogContent` を使用しているのに `AoipDialog.h` を include していなかったため、コンパイル用に include を追加しました。


verdict: accepted
