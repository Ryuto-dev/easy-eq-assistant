# 完了報告: T013-wave2-report-model

## 結果の要約

ネイティブ・カスタマイズ可能レポート（仕様 §6）のデータ層と改ページレイアウト計算層を作成しました。以下の 3 ファイルを新規作成し、GoogleTest ベースの単体テストを整備しました。

- `src/Core/ReportModel.h` / `.cpp` — レポート設定・データモデル・収集関数
- `src/Core/ReportLayout.h` / `.cpp` — A4 改ページレイアウト計算（`fitOnePage` 対応）
- `tests/ReportModelTests.cpp` — 4 プリセット確認、`toVar/fromVar` ラウンドトリップ、`collectReportData` のフィルタ/セッション/注記検証、`computeLayout` の 1ページ収まり・複数ページ改ページ・重なりなし検証

## 変更ファイル一覧

| ファイル | 種別 | 主な内容 |
|----------|------|----------|
| `src/Core/ReportModel.h` | 新規 | `ReportFormat`, `PaperOrientation`, `ReportTheme`, `SectionKind`, `SectionConfig`, `ReportConfig`, `LiveSplSummary`, `MeasurementEnvInfo`, `CurveSeries`, `ReportDocument`, `collectReportData` 宣言 |
| `src/Core/ReportModel.cpp` | 新規 | プリセット 4 種（`pa_sheet`, `alignment_detail`, `room_acoustics`, `live_spl`）、`toVar/fromVar` 永続化、スナップショット→曲線変換、系統/セッション/スナップショット ID フィルタ、必須注記自動生成 |
| `src/Core/ReportLayout.h` | 新規 | A4 寸法定数、`SectionPlacement`, `PageLayout`, `LayoutResult`, `estimateSectionHeightPt`, `computeLayout` 宣言 |
| `src/Core/ReportLayout.cpp` | 新規 | セクション高さ推定、比例縮小による 1 ページ収め（最小高さ保証）、自然改ページ、空セクション時の空 1 ページ返却 |
| `tests/ReportModelTests.cpp` | 新規 | 14 テストケース（プリセット 4、ラウンドトリップ、フィルタ、セッション指定、注記、レイアウト 1p/複数/空/横向き） |

## 公開 API 概要

### `eeq::core::report_v2` 名前空間

**列挙型**
- `ReportFormat { pdf, png, html }`
- `PaperOrientation { portrait, landscape }`
- `ReportTheme { lightPrint, darkScreen }`
- `SectionKind { venueInfo, systemsAndEq, transferCurves, delayAndAlignment, multiPointHeatmap, reverbSummary, liveSplSummary }`

**設定**
- `SectionConfig { kind, enabled, includePhase, includeCoherence }`
- `ReportConfig`:
  - `presetId`, `sessionIndex`, `selectedSystems`, `selectedSnapshotIds`, `sections`, `format`, `orientation`, `fitOnePage`, `theme`, `footerMemo`
  - `static makePreset(presetId)` — 4 プリセット
  - `toVar()` / `static fromVar(var)` — 永続化

**データ**
- `LiveSplSummary` — SPL 統計・履歴
- `MeasurementEnvInfo` — 補正/校正状態・バージョン
- `CurveSeries` — 1 系列分の mag/phase/coh 点列・遅延・補正フラグ
- `ReportDocument` — 描画層へ渡す完成データ（系統・曲線・多地点・残響・SPL・注記）

**関数**
- `ReportDocument collectReportData(Venue, ReportConfig, MeasurementEnvInfo, LiveSplSummary={})`
- `float estimateSectionHeightPt(SectionKind, ReportDocument, contentWidthPt)`
- `LayoutResult computeLayout(ReportDocument, ReportConfig)`

## 実行したテストコマンドと結果抜粋

**※ 指示書の制約によりビルド・テスト実行は禁止されています（後続タスクで一括実行）。**

コード静的検査のみ実施：
- ヘッダの `#include` 依存関係は `Core/JuceModules.h`, `Core/ProjectStore.h`, `Core/RoomReport.h` のみで自己完結
- `JuceHeader.h` 不使用、日本語リテラルは全て `u8` プレフィックス付き
- 既存 `RoomReport.h` の `octaveBandLevels`, `computeDeviations`, `collect` を再利用
- `CMakeLists.txt` 未変更

## 未解決事項

なし。仕様書（`DESIGN_PA_REDESIGN_2026-12.md §6`）および指示書の全要件を実装済み。

## 状態

**done**