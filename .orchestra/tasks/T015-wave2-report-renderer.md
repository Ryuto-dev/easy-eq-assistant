# タスク指示書: T015-wave2-report-renderer

- 担当ワーカー: `implementer`（Wave 2B — WYSIWYG レポート描画層＆統合エクスポータ）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md` §6
- 並列実行注意: T012c（既存 UI 修正）および T014（`ReportPdfBackend.h` / `ReportPdfMac.mm` / `ReportPdfRaster.cpp`）と同時実行中。`CMakeLists.txt` や既存ファイルは触らず、新規ファイル 4 本のみ作成すること（ビルドコマンド実行禁止）。

## 1. 目的と完了条件

`ReportModel.h` / `ReportLayout.h`（作成済み）と `ReportPdfBackend.h`（T014 で作成中）を接続し、プレビューと PDF/PNG 出力で **完全に同じ描画結果（WYSIWYG）** を生成する純 JUCE 描画層および統合エクスポータを作成する。

### 参照する既存・並列 API
- `src/Core/ReportModel.h`: `eeq::core::report_v2::{ReportConfig, ReportDocument, SectionKind, SectionConfig, ReportFormat, ReportTheme, CurveSeries, LiveSplSummary, MeasurementEnvInfo}`
- `src/Core/ReportLayout.h`: `eeq::core::report_v2::{LayoutResult, PageLayout, SectionPlacement, HEADER_HEIGHT_PT, FOOTER_NOTES_HEIGHT_PT}`
- `src/Core/Idw.h`: 既存の `idw::makeGrid`（ヒートマップ描画に流用可能）
- `src/Core/RoomReport.h`: `eeq::core::report::{buildHtml, collect}`（HTML 任意出力時に流用可能）
- `src/Core/Exporters.h`: `eeq::core::exporters::writeFileAtomically`
- `src/Core/ReportPdfBackend.h`（T014 契約）:
  ```cpp
  namespace eeq::core::report_pdf {
      struct PageSpec { float widthPt; float heightPt; int pageCount; juce::String title; juce::String author; };
      using PagePainter = std::function<void (juce::Graphics&, int pageIndex, juce::Rectangle<float> boundsPt)>;
      juce::String writePdf (const juce::File& destinationFile, const PageSpec& spec, const PagePainter& paintPage);
      juce::String writePngPages (const juce::File& destinationFile, const PageSpec& spec, const PagePainter& paintPage,
                                  juce::Array<juce::File>& outFiles, float dpi = 300.0f);
  }
  ```

### 作成するファイル
1. **`src/UI/ReportRenderer.h` / `src/UI/ReportRenderer.cpp`**（namespace `eeq::ui::report_v2`）
   - `struct RenderPalette`: `ReportTheme::lightPrint`（白紙印刷用: 背景 `#FFFFFF`, カード `#F8FAFC`, 枠 `#CBD5E1`, 文字 `#0F172A`, 補助文字 `#475569`, 強調 `#0369A1`, 警告 `#B45309`, 危険 `#B91C1C`）と `ReportTheme::darkScreen`（ダーク: 背景 `#0F172A`, カード `#1E293B`, 枠 `#334155`, 文字 `#F1F5F9`, 補助文字 `#94A3B8`, 強調 `#38BDF8`, 警告 `#FBBF24`, 危険 `#F87171`）を切り替えるパレット。
   - `class ReportRenderer`:
     - コンストラクタ: `ReportRenderer (const eeq::core::report_v2::ReportDocument& doc, const eeq::core::report_v2::ReportConfig& cfg, const eeq::core::report_v2::LayoutResult& layout);`
     - `int getPageCount() const noexcept;`
     - `juce::Rectangle<float> getPageSizePt() const noexcept;`
     - `void paintPage (juce::Graphics& g, int pageIndex, juce::Rectangle<float> targetBounds) const;`
       - `targetBounds` に対して `(targetBounds.getWidth() / pageWidthPt, targetBounds.getHeight() / pageHeightPt)` のスケーリング＋平行移動を適用し、A4 ポイント座標系で全要素を描画する（プレビュー UI でも PDF/PNG でも完全 WYSIWYG）。
       - **ヘッダ帯**（各ページ上部）: タイトル `Easy EQ assistant — PA 調整レポート`、会場名・日付・気温/湿度・クロスオーバー、ページ番号 `1 / N`。
       - **フッタ＆必須注記帯**（各ページ下部）: `doc.notices` を折り返しまたは連結で明瞭に描画（補正状態・マイク補正・SPL 未校正警告・±1.5 dB 精度注記）、右側に `doc.footerMemo` と生成日時。
       - **7 セクション描画**（すべて `juce::Graphics` で重なりゼロ・見切れゼロ・クリップ保護付き）:
         1. `venueInfo`: 会場名・日付・温湿度・部屋寸法・使用機材・自由メモ（`juce::TextLayout` で折り返し描画）。
         2. `systemsAndEq`: 系統一覧テーブル（系統名・色チップ・ch・ディレイ ms/m・極性・卓入力済 ✓）＋各系統の 5 列 EQ 表（有効 / 種別 / 周波数 / ゲイン / Q）＋チューニングメモ。
         3. `transferCurves`: 対数周波数軸（20 Hz〜20 kHz, 目盛り 20/50/100/200/500/1k/2k/5k/10k/20k）の振幅グラフ（相対 `|H|` dB、自動中心±18 dB）＋`SectionConfig::includeCoherence` ON 時は下段に γ² (0..1) グラフ＋`includePhase` ON 時は位相 (±180°) グラフ＋凡例。
         4. `delayAndAlignment`: 系統ごとのディレイ値（ms / m）・極性・到達差一覧と、系統間ディレイ比較バー表示＋クロスオーバー周波数注記。
         5. `multiPointHeatmap`: 座標ありポイントが 2 点以上かつ部屋寸法ありなら `idw::makeGrid` で 1 kHz または広帯域偏差の 2D ヒートマップを描画、あわせて全ポイントのオクターブ帯域偏差表（63 Hz〜8 kHz、±dB 色分け）。データなし時は「多地点データなし」案内。
         6. `reverbSummary`: 残響記録テーブル（ポイント名・T30 帯域別 125Hz〜4kHz・C80・STI）。データなし時は案内表示。
         7. `liveSplSummary`: 校正状態（未校正時は警告ラベル）・Leq / Max / Peak / 超過回数カード＋履歴時系列折れ線グラフ。データなし時は案内表示。

2. **`src/Core/ReportExporter.h` / `src/Core/ReportExporter.cpp`**（namespace `eeq::core::report_v2`）
   - `struct ExportResult { bool ok = false; juce::String errorMessage; juce::Array<juce::File> writtenFiles; };`
   - `ExportResult exportReport (const Venue& venue, const ReportConfig& config, const MeasurementEnvInfo& env, const juce::File& destinationFile, const LiveSplSummary& liveSpl = {});`
     - `ReportFormat::pdf`: `collectReportData` → `computeLayout` → `eeq::ui::report_v2::ReportRenderer` → `eeq::core::report_pdf::writePdf`（ブラウザは一切起動しない）。
     - `ReportFormat::png`: 同上 → `eeq::core::report_pdf::writePngPages(..., 300.0f)`。
     - `ReportFormat::html`: `eeq::core::report::collect` + `buildHtml`（既存の単体 HTML）を `exporters::writeFileAtomically` で保存（**ブラウザ起動 `startAsProcess` は絶対に呼ばない**）。
   - `juce::String suggestedFileName (const Venue& venue, const ReportConfig& config);`（例: `市民ホール_PAレポート_20261201_1400.pdf`、`createLegalFileName` でサニタイズ）。

## 2. 規約・制約
- 日本語文字列リテラルには必ず `u8` プレフィックスを付ける。
- `JuceHeader.h` は include せず `Core/JuceModules.h` を使う。
- `CMakeLists.txt` や既存ファイルは触らないこと。ビルドコマンド実行禁止。
- `juce::Font(juce::FontOptions(...))` を使う（JUCE 8 の非推奨コンストラクタ警告を避ける）。

## 3. 完了報告
- `.orchestra/reports/T015-wave2-report-renderer.md` に作成ファイル・描画仕様・注意点を記録すること。
