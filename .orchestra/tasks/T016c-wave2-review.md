# タスク指示書: T016c-wave2-review

- 担当ワーカー: `reviewer`（Wave 2 ネイティブ PDF/PNG レポートのコードレビュー・読み取り専用）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md` §6
- 制約: 読み取り専用。ビルド禁止。ソース編集禁止（レポート作成のみ）。

## 1. レビュー対象
直近コミット（`git show --stat HEAD`）で追加・変更された Wave 2 ファイル群:
- `src/Core/ReportModel.{h,cpp}`, `src/Core/ReportLayout.{h,cpp}`
- `src/Core/ReportPdfBackend.h`, `src/Core/ReportPdfMac.mm`, `src/Core/ReportPdfRaster.cpp`
- `src/Core/ReportExporter.{h,cpp}`
- `src/UI/ReportRenderer.{h,cpp}`, `src/UI/ReportDialog.{h,cpp}`
- `src/MainComponent.{h,cpp}`, `src/UI/VenueTab.{h,cpp}`

重点チェック:
1. メモリ／CoreGraphics リーク・RAII 漏れ（`ReportPdfMac.mm` の `CGPDFContext`/`CFURL`/`CFData` 等）。
2. `ReportDialog` のライフタイム安全性（`DialogWindow` 閉じ時、`FileChooser::launchAsync` の `SafePointer`、`revealButton` のファイル参照）。
3. `ReportPdfRaster.cpp` の PDF 1.4 構文・`xref` 10桁ゼロパディング・`%%EOF`・ロケール非依存性。
4. `ReportModel` の異系統混在防止・必須注記生成・空データ時のクラッシュ耐性（0 系統 / 0 セッション / 0 スナップショット / 0 残響）。
5. ブラウザ自動起動が残っていないこと。

## 2. 出力形式
`.orchestra/reports/T016c-wave2-review.md` に判定（`approve` / `request_changes`）と Critical/High の実バグのみ簡潔に記録すること。
