# タスク指示書: T014-wave2-report-pdf-backend

- 担当ワーカー: `implementer`（Wave 2A — ブラウザ不要のネイティブ PDF / PNG 書き出しバックエンド）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md` §6.4
- 並列実行注意: T013（ReportModel / ReportLayout）と同時実行するため、`CMakeLists.txt`・`src/UI/` は触らず、自分の新規ファイルのみ作成すること（ビルド実行も禁止）。

## 1. 目的と完了条件

外部ライブラリや Web ブラウザに一切依存せず、`juce::Graphics` のページ描画コールバックから直接マルチページ PDF および 300 DPI PNG を出力する低レベルバックエンドを実装する。

### 作成するファイル
1. **`src/Core/ReportPdfBackend.h`**（namespace `eeq::core::report_pdf`）
   ```cpp
   #pragma once
   #include "Core/JuceModules.h"
   #include <functional>

   namespace eeq::core::report_pdf
   {
   struct PageSpec
   {
       float widthPt = 595.28f;   // A4 portrait width in points (1 pt = 1/72 inch)
       float heightPt = 841.89f;  // A4 portrait height in points
       int pageCount = 1;
       juce::String title;
       juce::String author;
   };

   using PagePainter = std::function<void (juce::Graphics&, int pageIndex, juce::Rectangle<float> boundsPt)>;

   /** マルチページ PDF を原子的に書き出す。成功時は空文字、失敗時はエラーメッセージを返す。
       macOS では CoreGraphics のベクタ PDF (CGPDFContext + juce::CoreGraphicsContext)、
       その他 OS (Windows/Linux) では 300 DPI ラスタ PDF 1.4 を使う。 */
   [[nodiscard]] juce::String writePdf (const juce::File& destinationFile,
                                        const PageSpec& spec,
                                        const PagePainter& paintPage);

   /** ラスタ PDF 1.4 ライター（Windows/クロスプラットフォーム実装。macOS でも単体テストできるよう公開） */
   [[nodiscard]] juce::String writeRasterPdf (const juce::File& destinationFile,
                                              const PageSpec& spec,
                                              const PagePainter& paintPage,
                                              float dpi = 200.0f);

   /** 300 DPI PNG 書き出し。pageCount == 1 は destinationFile そのまま、
       複数ページ時は <stem>_p1.png, <stem>_p2.png ... として保存し、保存したファイル一覧を outFiles へ返す。 */
   [[nodiscard]] juce::String writePngPages (const juce::File& destinationFile,
                                             const PageSpec& spec,
                                             const PagePainter& paintPage,
                                             juce::Array<juce::File>& outFiles,
                                             float dpi = 300.0f);
   }
   ```

2. **`src/Core/ReportPdfMac.mm`**（macOS 専用ベクタ PDF 実装）
   - **重要規約**: Apple フレームワーク（`#import <CoreGraphics/CoreGraphics.h>`, `#import <CoreFoundation/CoreFoundation.h>`）は **必ず `Core/JuceModules.h` より前に include する**こと（`Point` 衝突防止）。
   - `CGPDFContextCreateWithURL` で一時ファイルへ直接マルチページベクタ PDF を描画し、成功後に `destinationFile` へ原子的に差し替える（既存 `exporters::writeFileAtomically` と同じ一時ファイル → `moveFileTo` パターン）。
   - 各ページで `CGPDFContextBeginPage(pdfCtx, nullptr)` → `juce::CoreGraphicsContext cg(pdfCtx, spec.heightPt)` → `juce::Graphics g(cg)` → `paintPage(g, i, {0.0f, 0.0f, spec.widthPt, spec.heightPt})` → `CGPDFContextEndPage(pdfCtx)`。
   - `CGPDFContextClose(pdfCtx)` と `CGContextRelease(pdfCtx)` を確実に解放（RAII ガード推奨）。
   - `spec.pageCount <= 0` や無効寸法はエラー文字列を返して安全に弾く。

3. **`src/Core/ReportPdfRaster.cpp`**（全プラットフォーム共通: `writeRasterPdf` + `writePngPages` + 非 macOS 時の `writePdf` フォールバック）
   - `writeRasterPdf`:
     - 各ページを `juce::Image(juce::Image::RGB, widthPx, heightPx, true)`（`widthPx = roundToInt(widthPt * dpi / 72.0f)`）へ描画（`g.addTransform(AffineTransform::scale(dpi / 72.0f))` してから `paintPage(g, i, {0, 0, widthPt, heightPt})`）。
     - 各ページ画像を `juce::JPEGImageFormat`（品質 `0.90f`）でメモリへエンコードし、標準 **PDF 1.4**（`/Filter /DCTDecode`, `/ColorSpace /DeviceRGB`, `/BitsPerComponent 8`）の Image XObject として埋め込む。
     - オブジェクト構成: `1 0 obj` (Catalog) → `2 0 obj` (Pages) → ページごとに Page obj / Content stream (`q W 0 0 H 0 0 cm /Im0 Do Q`) / Image XObject → 正確なバイトオフセットの `xref` テーブル → `trailer` → `startxref` → `%%EOF`。
     - `exporters::writeFileAtomically` を使って原子的に保存する。
     - ロケール非依存（数値フォーマットに `juce::String(val, 2)` を使い、カンマ小数点にならないようにする）。
   - `writePngPages`:
     - 300 DPI の `juce::Image(juce::Image::ARGB, widthPx, heightPx, true)` へ `scale(dpi / 72.0f)` で描画し、`exporters::writePng` で保存。
     - 1 ページなら `destinationFile`（拡張子 `.png` 補完）、複数ページなら `<stem>_p1.png`, `<stem>_p2.png` …。
   - `#if ! JUCE_MAC` ブロックで `writePdf` を `writeRasterPdf(..., 200.0f)` へ委譲する。

4. **`tests/ReportPdfTests.cpp`**（GoogleTest）
   - `writeRasterPdf`: 2 ページ PDF を一時ディレクトリへ書き出し、`%PDF-1.4` で始まり `%%EOF` を含み、`/Count 2` と有効な `xref` を持つことを検証。
   - `writePdf`: 現 OS（macOS なら CoreGraphics ベクタ PDF）で 2 ページ PDF を書き出し、`%PDF-` で始まり `%%EOF` を含み、サイズ > 500 バイトであることを検証。
   - `writePngPages`: 1 ページおよび 2 ページ出力でファイルが生成され、`juce::ImageFileFormat::loadFrom` で期待解像度（A4 @ 72 DPI 等、テストは軽量 DPI で高速実行）の画像として読み戻せることを検証。
   - 異常入力（`pageCount == 0` 等）でクラッシュせずエラー文字列を返すことを検証。
   - 一時ディレクトリはテスト終了時にクリーンアップする。

## 2. 規約・制約
- 日本語文字列リテラルには必ず `u8` プレフィックスを付ける。
- `JuceHeader.h` は include せず `Core/JuceModules.h` を使う。
- `ReportPdfMac.mm` は Apple ヘッダを JUCE より前に include する。
- `CMakeLists.txt` は触らないこと。ビルドコマンドも実行禁止。

## 3. 完了報告
- `.orchestra/reports/T014-wave2-report-pdf-backend.md` に作成ファイル・PDF 構造・注意点を記録すること。
