# タスク指示書: T012-wave1-wiring-and-build

- 担当ワーカー: `implementer`（Wave 1 統合・結線・ビルド検証）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md`
- 期限目安: 15分以内

## 1. 目的と完了条件

並列実装した **T009（Theme/Buttons/SideNav/StatusStrip/BottomBar/SetupPage）・T010a（DelayIrTab）・T010b（EQTab/TransferFunctionTab/FrequencyGraphView/ApplyValues）・T011（LiveModeOverlay/Waterfall/RtaSplTab/LimitTestTab/VenueTab）** を `MainComponent.{h,cpp}` と `Strings.h` に正しく結線し、コンパイルエラー・テスト失敗をすべて解消して Wave 1 をグリーンにする。

### 実装・結線要件
1. **シェル・ナビ・ステータス帯の結線（`src/MainComponent.{h,cpp}`）**:
   - `resized()`: `StatusStrip::preferredHeight`、`SideNav::preferredWidth`（`<1240px` 時は `164`）、`BottomBar` の高さを整合させる。
   - `StatusStrip` の系統切替コールバック（T009 で追加された `onSystemSwitchRequested` / `onSystemSelected` 等）を接続し、系統切替時に `uiState.currentSystemName` と `engine.setOutputRoutingMask()` を同期する。
   - `BottomBar::resetOverLimitConfirmation()` を、デバイス切替・Esc 緊急停止時に呼び出す。
   - `ApplySheetPage::onReportRequested` を接続する（現時点では `venueTab` へ移動してレポート書き出しを呼び出すか、`showPage(pageVenue)` + 案内）。
   - `keyPressed`:
     - 入力欄にフォーカスがないときの `L` キーで本番モードをトグル（仕様 `§2.1`）。
     - モーダルダイアログ表示中の `Esc` がダイアログを閉じずに全停止を誤爆する問題（C-3）を修正：モーダルが開いているときは通常の `Esc` をモーダルキャンセルへ通し、緊急停止は非モーダル時の `Esc` または `Shift+Esc`／画面上の赤「全停止」ボタンとする。
   - `SideNav` の完了マーク（✓）条件を改善（`pageMeasure` は「遅延適用済み ＆ 今セッションでスナップショット 1 件以上、または平均 8 回以上」として、平均リセット `R` で ✓ が消えないようにする）。
2. **Wave 1 全体のコンパイルエラー・警告・整合性の解消**:
   - T009 / T010a / T010b / T011 の変更ファイル間で API 不一致・欠落ヘッダ・未定義メンバ・重複定義があればすべて修正する（特に `ApplyValues.cpp` の `File::replaceWithText()` は `bool` を返すため `Result` 扱いにしないこと、`RtaSplTab` で校正トーン停止時に励振ソースをピンクノイズへ戻すこと）。
   - `cmake --build build --target EasyEQTests` がエラーなく成功し、`./build/EasyEQTests --gtest_brief=1` が全 PASS（実機スキップ 3 件除く）すること。
   - `cmake --build build --target EasyEQAssistant` で UI を含むアプリ本体もコンパイル＆リンク成功すること（並列コンパイルで十分、完了まで待機）。

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/MainComponent.h`, `src/MainComponent.cpp`
  - `src/UI/Strings.h`
  - T009〜T011 で編集した `src/UI/*`・`src/Main.cpp`・`src/DSP/Waterfall.h`（コンパイルエラー・結線不整合の修正に限る）
  - `.orchestra/reports/T012-wave1-wiring-and-build.md`
- **編集禁止**:
  - Wave 0 で完了した `src/DSP/`（`Waterfall.h` 以外）・`src/Audio/`・`src/Core/` のロジックは壊さないこと。

## 3. 完了報告
- `.orchestra/reports/T012-wave1-wiring-and-build.md` に変更一覧・ビルド＆テスト結果抜粋・状態（`done` / `blocked`）を記録すること。
