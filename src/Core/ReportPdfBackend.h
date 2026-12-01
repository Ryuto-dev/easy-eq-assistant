#pragma once

#include "Core/JuceModules.h"
#include <functional>

// レポート出力の低レベル PDF / PNG バックエンド（仕様 6.4 出力バックエンド）。
// 外部ライブラリ・Web ブラウザ非依存。ページの描画は juce::Graphics のコールバック
// （PagePainter）で受け、プレビュー（ReportRenderer::paintPage）と同じ描画コードを
// そのままファイル出力に使える（WYSIWYG）。
namespace eeq::core::report_pdf
{

// ページ設定。寸法はポイント単位（1 pt = 1/72 inch）。
struct PageSpec
{
    float widthPt = 595.28f;   // A4 portrait width in points (1 pt = 1/72 inch)
    float heightPt = 841.89f;  // A4 portrait height in points
    int pageCount = 1;
    juce::String title;
    juce::String author;
};

// 1 ページを描くコールバック。boundsPt はページ全体（{0, 0, widthPt, heightPt}）。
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

} // namespace eeq::core::report_pdf
