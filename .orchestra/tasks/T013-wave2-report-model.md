# タスク指示書: T013-wave2-report-model

- 担当ワーカー: `implementer`（Wave 2A — レポートデータモデル・設定永続化・改ページレイアウト計算）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md` §6
- 並列実行注意: T014（PDF/PNG バックエンド）と同時実行するため、`CMakeLists.txt`・`src/UI/` は触らず、自分の新規ファイルのみ作成すること（ビルド実行も禁止）。

## 1. 目的と完了条件

ブラウザ不要のネイティブ・カスタマイズ可能レポート（仕様 `§6`）のデータ層と改ページレイアウト計算層を作成する。

### 作成するファイル
1. **`src/Core/ReportModel.h` / `src/Core/ReportModel.cpp`**（namespace `eeq::core::report_v2`）
   - `enum class ReportFormat { pdf, png, html };`
   - `enum class PaperOrientation { portrait, landscape };`
   - `enum class ReportTheme { lightPrint, darkScreen };`
   - `enum class SectionKind { venueInfo, systemsAndEq, transferCurves, delayAndAlignment, multiPointHeatmap, reverbSummary, liveSplSummary };`
   - `struct SectionConfig { SectionKind kind; bool enabled = true; bool includePhase = false; bool includeCoherence = true; };`
   - `struct ReportConfig`:
     - `juce::String presetId;`（`"pa_sheet"`, `"alignment_detail"`, `"room_acoustics"`, `"live_spl"`）
     - `int sessionIndex = -1;`（`-1` = 最新セッション、0 以上 = 指定セッション）
     - `juce::StringArray selectedSystems;`（空なら全系統）
     - `std::vector<std::uint64_t> selectedSnapshotIds;`（空なら対象セッション＆対象系統の可視スナップショットを自動採用）
     - `std::vector<SectionConfig> sections;`（順序 = 描画順）
     - `ReportFormat format = ReportFormat::pdf;`
     - `PaperOrientation orientation = PaperOrientation::portrait;`
     - `bool fitOnePage = true;`
     - `ReportTheme theme = ReportTheme::lightPrint;`
     - `juce::String footerMemo;`
     - ヘルパー: `static ReportConfig makePreset (const juce::String& presetId);`（4 プリセット: `pa_sheet` 既定、`alignment_detail`、`room_acoustics`、`live_spl`。`DESIGN_PA_REDESIGN_2026-12.md §6.3` 準拠）
     - 永続化: `juce::var toVar() const;` / `static ReportConfig fromVar (const juce::var& v);`
   - `struct LiveSplSummary`:
     - `bool hasData = false;`
     - `bool calibrated = false;`
     - `double calibrationOffsetDb = 0.0;`
     - `juce::String weighting;`（`"A"`, `"C"`, `"Z"`）
     - `double leqSessionDb = 0.0, maxSplDb = 0.0, peakDb = 0.0;`
     - `int warningCount = 0, limitExceedCount = 0;`
     - `std::vector<std::pair<double, double>> historyPoints;`（経過分, dB）
   - `struct MeasurementEnvInfo`:
     - `bool systemCorrectionActive = false;`
     - `bool micCalibrationLoaded = false;`
     - `juce::String micCalibrationName;`
     - `bool splCalibrated = false;`
     - `double splCalibrationOffsetDb = 0.0;`
     - `juce::String appVersion;`
     - `juce::String commitHash;`
   - `struct CurveSeries`:
     - `juce::String name, systemName, micPoint;`
     - `juce::Colour colour;`
     - `std::vector<std::pair<double, double>> magPoints;`（Hz, dB; 1/6 oct 平滑・相対 |H| dB）
     - `std::vector<std::pair<double, double>> phasePoints;`（Hz, deg）
     - `std::vector<std::pair<double, double>> cohPoints;`（Hz, 0..1）
     - `double delayMs = 0.0;`
     - `bool correctionApplied = false;`
   - `struct ReportDocument`:
     - `juce::String venueName, equipment, notes, sessionName, footerMemo;`
     - `juce::Time venueDate, generatedAt;`
     - `double temperatureC = 20.0, humidityPercent = 0.0, subCrossoverHz = 0.0;`
     - `double roomWidthM = 0.0, roomDepthM = 0.0, roomHeightM = 0.0;`
     - `std::vector<SpeakerSystemInfo> systems;`（選択系統のみ）
     - `std::vector<CurveSeries> curves;`（選択セッション・系統・スナップショットのみ。`micPoint == "-"` や未選択系統の混入を構造的に防ぐ）
     - `std::vector<eeq::core::report::PointData> points;`（選択系統に属するスナップショットのみで集計し、`computeDeviations` を呼ぶ。異系統混在を防止）
     - `std::vector<ReverbRecord> reverbRecords;`
     - `LiveSplSummary liveSpl;`
     - `juce::StringArray notices;`（**必須**: ループバック補正 ON/OFF、マイク補正有無、SPL 校正状態/未校正警告、±1.5 dB 精度注記を自動生成）
   - 関数:
     - `ReportDocument collectReportData (const Venue& venue, const ReportConfig& config, const MeasurementEnvInfo& env, const LiveSplSummary& liveSpl = {});`

2. **`src/Core/ReportLayout.h` / `src/Core/ReportLayout.cpp`**（namespace `eeq::core::report_v2`）
   - A4 寸法（pt）: Portrait `595.28f × 841.89f`、Landscape `841.89f × 595.28f`、余白 `34.0f pt`、ヘッダ高 `46.0f pt`、フッタ＆注記帯高 `34.0f pt`。
   - `struct SectionPlacement { SectionKind kind; juce::Rectangle<float> boundsPt; };`
   - `struct PageLayout { int pageIndex = 0; std::vector<SectionPlacement> items; };`
   - `struct LayoutResult { float pageWidthPt = 595.28f; float pageHeightPt = 841.89f; float marginPt = 34.0f; std::vector<PageLayout> pages; };`
   - `float estimateSectionHeightPt (SectionKind kind, const ReportDocument& doc, float contentWidthPt);`
   - `LayoutResult computeLayout (const ReportDocument& doc, const ReportConfig& config);`
     - `fitOnePage == true` の場合: 有効な全セクションを 1 ページへ比例縮小（ただし最小高さ下限を守り、どうしても収まらない異常件数時のみ 2 ページ目へ送る）して `pages.size() == 1` を実現する。
     - `fitOnePage == false` の場合: `estimateSectionHeightPt` に従い自然に複数ページへ改ページする。
     - 有効セクションが 0 件でも、空の 1 ページを返す（クラッシュ禁止）。

3. **`tests/ReportModelTests.cpp`**（GoogleTest）
   - 4 プリセットのセクション構成確認。
   - `ReportConfig` の `toVar` / `fromVar` ラウンドトリップ確認。
   - `collectReportData`:
     - 系統フィルタで別系統のスナップショットが多地点偏差へ混入しないこと。
     - セッション指定（最新 vs 過去セッション）が正しく絞られること。
     - `notices` に補正・校正・未校正警告が必ず入ること。
   - `computeLayout`:
     - `fitOnePage == true` で PA 調整控え 3 セクションが 1 ページに収まり、全セクションの `boundsPt` が重ならずコンテンツ領域内に収まること。
     - `fitOnePage == false` で全 7 セクションが複数ページに改ページされ、重なりが無いこと。

## 2. 規約・制約
- 日本語文字列リテラルには必ず `u8` プレフィックスを付ける。
- `JuceHeader.h` は include せず `Core/JuceModules.h` を使う。
- 既存の `src/Core/RoomReport.{h,cpp}` は壊さないこと（`octaveBandLevels` / `computeDeviations` 等を再利用してよい）。
- `CMakeLists.txt` は触らないこと（後続タスクで一括追加する）。ビルドコマンドも実行禁止。

## 3. 完了報告
- `.orchestra/reports/T013-wave2-report-model.md` に作成ファイル・公開 API 概要・注意点を記録すること。
