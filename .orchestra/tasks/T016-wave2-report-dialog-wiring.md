# タスク指示書: T016-wave2-report-dialog-wiring

- 担当ワーカー: `implementer`（Wave 2C — レポート作成ダイアログ UI・結線・CMake 登録・ビルド＆テスト検証）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md` §6.2〜6.4

## 1. 目的と完了条件

T013（`ReportModel`/`ReportLayout`）・T014（`ReportPdfBackend`/`ReportPdfMac`/`ReportPdfRaster`）・T015（`ReportRenderer`/`ReportExporter`）を UI ダイアログおよびアプリ本体へ統合し、**ブラウザを開かずにアプリ内でリアルタイム A4 プレビューしながら PDF / PNG / 任意 HTML をカスタマイズ書き出し**できるようにする。

### 実装・結線要件
1. **新規作成: `src/UI/ReportDialog.h` / `src/UI/ReportDialog.cpp`**（namespace `eeq::ui::report_v2`）
   - `docs/DESIGN_PA_REDESIGN_2026-12.md §6.2` のワイヤーフレーム通りに `1040 × 720`（最小 `860 × 580`）の 2 カラム構成ダイアログコンポーネント `ReportDialogComponent` と、モーダル／独立ウィンドウで開く静的ヘルパー `ReportDialog::show (UiContext& ctx, const eeq::core::report_v2::LiveSplSummary& liveSpl = {})` を実装する。
   - **左カラム（幅 `340px`, `juce::Viewport` スクロール対応）**:
     - **プリセット** ComboBox（4 種: `PA調整控え（既定）` / `系統アライメント詳細` / `会場音響レポート（多地点・残響）` / `本番 SPL 監視サマリー`）＋`[既定として保存]` ボタン（`ctx.settings` に `"reportConfigJson"` で JSON 永続化・次回起動時に復元）。
     - **対象データ**:
       - セッション選択 ComboBox（最新 / 各セッション名）
       - 対象系統チェックボックス群（会場の `systems` ごと）
       - 対象スナップショットチェックボックス群（選択セッション＆対象系統のもの）
     - **含めるセクション（7 種）**: 各行に `[x] セクション名` と `[↑]` `[↓]` 並替ボタン。`transferCurves` 行には追加で `[x] 位相`・`[x] γ²` 小トグル（またはオプション行）。
     - **出力オプション**:
       - 形式 ComboBox / ラジオ: `PDF`（既定） / `PNG (300 DPI)` / `HTML（単体・ブラウザ自動起動なし）`
       - 用紙向き ComboBox: `A4 縦` / `A4 横`
       - `[x] 1 ページに収める` ToggleButton
       - 配色 ComboBox: `白地（印刷用）` / `ダーク（画面用）`
       - フッターメモ `TextEditor`（例: `担当: ...`）
   - **右カラム（残り全幅、`juce::Viewport` 内 A4 比率ライブプレビュー）**:
     - 設定変更のたびに `collectReportData` → `computeLayout` → `ReportRenderer` を更新し、`PreviewCanvas` が `renderer.paintPage (g, currentPage, bounds)` でそのまま描画する（WYSIWYG）。
     - 下部に `[ ◀ ]  1 / N ページ  [ ▶ ]` ページ切替バー。
   - **最下部アクションバー**:
     - 左: 状態メッセージラベル（書き出し結果・エラー・保存パス）
     - 右: `[キャンセル]`・`[書き出し (PDF/PNG/HTML)…]`（`juce::FileChooser::launchAsync` で保存先を選び、`exportReport()` を実行。成功後はブラウザを起動せず、ステータス表示＋「フォルダを表示」`revealToUser()` ボタンまたは完了通知を出す）。
   - **ライフタイム安全**: すべての非同期コールバック（`FileChooser` 等）で `juce::Component::SafePointer` を必ず使用すること。

2. **既存 UI への結線**:
   - `src/MainComponent.{h,cpp}`:
     - `applySheet.onReportRequested` で `ReportDialog::show (uiContext, buildLiveSplSummary())` を直接開くように接続する（仮の `venueTab` 遷移を置き換える）。
     - `venueTab` のレポート書き出しボタン（旧簡易 PNG / 旧 HTML ブラウザ起動）も、`onReportDialogRequested` コールバック経由で同じ `ReportDialog::show(...)` を開くように統一する（旧 `RoomReport` のブラウザ自動起動 `startAsProcess` は呼ばない）。
     - `LiveModeOverlay` から取得できる直近の SPL 統計（`LiveSplSummary`）があれば `ReportDialog` へ渡す（無ければ `hasData = false` で安全に動作）。
   - `src/UI/VenueTab.{h,cpp}`:
     - 既存の「レポート出力」「部屋レポート」ボタンを、ブラウザ起動しない新しい `onReportDialogRequested` へ統合（ボタンラベルは分かりやすく `レポート作成 (PDF/PNG)…` に統一、既存 CSV 書き出し等は壊さない）。

3. **`CMakeLists.txt` 登録**:
   - `EasyEQAssistant` に追加:
     - `src/Core/ReportModel.h`, `src/Core/ReportModel.cpp`
     - `src/Core/ReportLayout.h`, `src/Core/ReportLayout.cpp`
     - `src/Core/ReportPdfBackend.h`, `src/Core/ReportPdfRaster.cpp`
     - `src/Core/ReportExporter.h`, `src/Core/ReportExporter.cpp`
     - `src/UI/ReportRenderer.h`, `src/UI/ReportRenderer.cpp`
     - `src/UI/ReportDialog.h`, `src/UI/ReportDialog.cpp`
     - `if(APPLE)`: `src/Core/ReportPdfMac.mm`
   - `EasyEQTests` に追加:
     - `tests/ReportModelTests.cpp`, `tests/ReportPdfTests.cpp`
     - `src/Core/ReportModel.cpp`, `src/Core/ReportLayout.cpp`, `src/Core/ReportPdfRaster.cpp`, `src/Core/ReportExporter.cpp`, `src/UI/ReportRenderer.cpp`
     - `if(APPLE)`: `src/Core/ReportPdfMac.mm`

4. **ビルド＆テスト検証**:
   - T013 / T014 / T015 の新規コードにコンパイルエラー・API 不一致があれば修正する。
   - `cmake --build build --target EasyEQTests && ./build/EasyEQTests --gtest_brief=1` が全 PASS（実機スキップ 3 件除く。新規テスト `ReportModelTests` 14件 + `ReportPdfTests` 19件もすべて PASS すること）。
   - `cmake --build build --target EasyEQAssistant` でアプリ本体もコンパイル＆リンク成功すること。

## 2. 規約・制約
- 日本語文字列リテラルには必ず `u8` プレフィックスを付ける。
- `JuceHeader.h` は include せず `Core/JuceModules.h` を使う。
- `ReportPdfMac.mm` は Apple ヘッダを JUCE より前に include する。
- ブラウザ自動起動（`startAsProcess` / `launchInDefaultBrowser`）は一切行わないこと。

## 3. 完了報告
- `.orchestra/reports/T016-wave2-report-dialog-wiring.md` に変更一覧・ビルド＆テスト結果抜粋・状態（`done` / `blocked`）を記録すること。
