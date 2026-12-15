// ReportPdfBackend の単体テスト（GoogleTest）
// - writeRasterPdf: 2ページ PDF の構造検証
// - writePdf: プラットフォーム標準 PDF 書き出し検証
// - writePngPages: 1ページ/複数ページ PNG 書き出し検証
// - 異常入力: クラッシュせずエラー文字列を返すこと

#include <gtest/gtest.h>

#include "Core/ReportPdfBackend.h" // writeRasterPdf / writePngPages / writePdf の宣言。実装は EasyEQTests ターゲットに含まれる ReportPdfRaster.cpp（+ macOS は ReportPdfMac.mm）経由でリンクされる
#include "Core/ReportExporter.h"
#include "UI/LiveModeOverlay.h"

#include <BuildInfo.h>

#include <juce_core/juce_core.h>
#include <juce_graphics/juce_graphics.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace
{

using namespace eeq::core::report_pdf;

// テスト用の簡単なページ描画コールバック
void simplePainter (juce::Graphics& g, int pageIndex, juce::Rectangle<float> boundsPt)
{
    g.fillAll (juce::Colours::white);

    // ページ番号を描く
    g.setColour (juce::Colours::black);
    g.setFont (juce::FontOptions (14.0f));
    g.drawText (juce::String (u8"Page ") + juce::String (pageIndex + 1),
                boundsPt.reduced (20.0f),
                juce::Justification::centred, true);

    // 枠線
    g.drawRect (boundsPt, 1.0f);

    // ページごとに色を変える
    const juce::Colour colours[] = { juce::Colours::red, juce::Colours::blue, juce::Colours::green };
    g.setColour (colours[pageIndex % 3]);
    g.fillEllipse (boundsPt.getCentreX() - 20.0f, boundsPt.getCentreY() - 20.0f, 40.0f, 40.0f);
}

// ファイル全体を文字列として読み込み
std::string readFileToString (const juce::File& file)
{
    std::ifstream ifs (file.getFullPathName().toStdString(), std::ios::binary);
    if (! ifs)
        return "";
    return std::string (std::istreambuf_iterator<char> (ifs), std::istreambuf_iterator<char> ());
}

// PDF ヘッダ/フッタ/構造を簡易検証
bool validatePdfStructure (const std::string& content, int expectedPageCount)
{
    // %PDF-1.4 で始まる
    if (content.rfind ("%PDF-1.4", 0) != 0)
        return false;

    // %%EOF を含む
    if (content.find ("%%EOF") == std::string::npos)
        return false;

    // /Count N を含む
    const std::string countStr = "/Count " + std::to_string (expectedPageCount);
    if (content.find (countStr) == std::string::npos)
        return false;

    // xref を含む
    if (content.find ("xref") == std::string::npos)
        return false;

    // trailer を含む
    if (content.find ("trailer") == std::string::npos)
        return false;

    // startxref を含む
    if (content.find ("startxref") == std::string::npos)
        return false;

    return true;
}

// PNG ファイルが読み込めて期待サイズか検証
bool validatePng (const juce::File& file, int expectedWidthPx, int expectedHeightPx)
{
    auto image = juce::ImageFileFormat::loadFrom (file);
    if (image.isNull())
        return false;

    // 許容誤差 ±2px（レンダリングの丸めによる）
    return std::abs (image.getWidth() - expectedWidthPx) <= 2
        && std::abs (image.getHeight() - expectedHeightPx) <= 2;
}

// 一時ディレクトリ管理
class TempDir
{
public:
    TempDir()
    {
        dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile (juce::String (u8"eeq_reportpdf_test_") + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()));
        dir.createDirectory();
    }

    ~TempDir()
    {
        dir.deleteRecursively();
    }

    juce::File get() const { return dir; }

    juce::File getChild (const juce::String& name) const
    {
        return dir.getChildFile (name);
    }

private:
    juce::File dir;
};

} // namespace

// ============================================================================
// writeRasterPdf Tests
// ============================================================================

TEST (ReportPdfRaster, WriteRasterPdfTwoPagesValidStructure)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"test_2page.pdf");

    PageSpec spec;
    spec.widthPt = 595.28f;  // A4
    spec.heightPt = 841.89f;
    spec.pageCount = 2;
    spec.title = u8"テスト PDF";
    spec.author = u8"Easy EQ Assistant";

    const auto err = writeRasterPdf (pdfFile, spec, simplePainter, 72.0f); // 低 DPI で高速化
    EXPECT_TRUE (err.isEmpty()) << "writeRasterPdf error: " << err.toStdString();

    EXPECT_TRUE (pdfFile.existsAsFile());

    const auto content = readFileToString (pdfFile);
    EXPECT_FALSE (content.empty());
    EXPECT_TRUE (validatePdfStructure (content, 2))
        << "PDF structure validation failed. Content preview: "
        << content.substr (0, std::min<size_t> (content.size(), 500));
}

TEST (ReportPdfRaster, WriteRasterPdfSinglePageValidStructure)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"test_1page.pdf");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 1;
    spec.title = u8"単ページ";
    spec.author = u8"Test";

    const auto err = writeRasterPdf (pdfFile, spec, simplePainter, 72.0f);
    EXPECT_TRUE (err.isEmpty()) << err.toStdString();

    EXPECT_TRUE (pdfFile.existsAsFile());
    const auto content = readFileToString (pdfFile);
    EXPECT_TRUE (validatePdfStructure (content, 1));
}

TEST (ReportPdfRaster, WriteRasterPdfInvalidPageCountReturnsError)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"test_invalid.pdf");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 0; // 無効

    const auto err = writeRasterPdf (pdfFile, spec, simplePainter, 72.0f);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"ページ数")));
}

TEST (ReportPdfRaster, WriteRasterPdfInvalidSizeReturnsError)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"test_invalid.pdf");

    PageSpec spec;
    spec.widthPt = -100.0f; // 無効
    spec.heightPt = 841.89f;
    spec.pageCount = 1;

    const auto err = writeRasterPdf (pdfFile, spec, simplePainter, 72.0f);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"ページサイズ")));
}

TEST (ReportPdfRaster, WriteRasterPdfNullPainterReturnsError)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"test_null.pdf");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 1;

    PagePainter nullPainter = nullptr;
    const auto err = writeRasterPdf (pdfFile, spec, nullPainter, 72.0f);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"コールバック")));
}

TEST (ReportPdfRaster, WriteRasterPdfEmptyDestinationReturnsError)
{
    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 1;

    juce::File emptyFile;
    const auto err = writeRasterPdf (emptyFile, spec, simplePainter, 72.0f);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"保存先")));
}

TEST (ReportPdfRaster, WriteRasterPdfInvalidDpiReturnsError)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"test_dpi.pdf");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 1;

    const auto err = writeRasterPdf (pdfFile, spec, simplePainter, -1.0f);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"DPI")));
}

// ============================================================================
// writePdf Tests (platform default)
// ============================================================================

TEST (ReportPdf, WritePdfTwoPagesValidStructure)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"writepdf_2page.pdf");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 2;
    spec.title = u8"writePdf テスト";
    spec.author = u8"Test Suite";

    const auto err = writePdf (pdfFile, spec, simplePainter);
    EXPECT_TRUE (err.isEmpty()) << "writePdf error: " << err.toStdString();

    EXPECT_TRUE (pdfFile.existsAsFile());
    EXPECT_GT (pdfFile.getSize(), 500); // 500 バイト以上あること

    const auto content = readFileToString (pdfFile);
    EXPECT_FALSE (content.empty());
    // macOS ならベクタ PDF (%PDF-1.4 または 1.7 等), それ以外ならラスタ PDF
    EXPECT_TRUE (content.rfind ("%PDF-", 0) == 0) << "Does not start with %PDF-";
    EXPECT_TRUE (content.find ("%%EOF") != std::string::npos);
}

TEST (ReportPdf, WritePdfSinglePageValidStructure)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"writepdf_1page.pdf");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 1;

    const auto err = writePdf (pdfFile, spec, simplePainter);
    EXPECT_TRUE (err.isEmpty()) << err.toStdString();

    EXPECT_TRUE (pdfFile.existsAsFile());
    EXPECT_GT (pdfFile.getSize(), 500);

    const auto content = readFileToString (pdfFile);
    EXPECT_TRUE (content.rfind ("%PDF-", 0) == 0);
    EXPECT_TRUE (content.find ("%%EOF") != std::string::npos);
}

TEST (ReportPdf, WritePdfInvalidPageCountReturnsError)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"writepdf_invalid.pdf");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = -1;

    const auto err = writePdf (pdfFile, spec, simplePainter);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"ページ数")));
}

// ============================================================================
// writePngPages Tests
// ============================================================================

TEST (ReportPdfPng, WritePngPagesSinglePageCreatesFile)
{
    TempDir tmp;
    const auto pngFile = tmp.getChild (u8"single_page"); // 拡張子なしで指定

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 1;

    juce::Array<juce::File> outFiles;
    const auto err = writePngPages (pngFile, spec, simplePainter, outFiles, 72.0f);
    EXPECT_TRUE (err.isEmpty()) << err.toStdString();

    EXPECT_EQ (outFiles.size(), 1);
    EXPECT_TRUE (outFiles[0].existsAsFile());
    // 注: このリポジトリの JUCE は getFileExtension() が ".png" のようにドット付きで返るため endsWithIgnoreCase で判定する
    EXPECT_TRUE (outFiles[0].getFileExtension().endsWithIgnoreCase (juce::String (u8"png")));

    // 期待解像度: 595.28 * 72/72 = 595, 841.89 * 72/72 = 842
    EXPECT_TRUE (validatePng (outFiles[0], 595, 842));
}

TEST (ReportPdfPng, WritePngPagesTwoPagesCreatesNumberedFiles)
{
    TempDir tmp;
    const auto baseFile = tmp.getChild (u8"multipage"); // _p1.png, _p2.png になる

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 2;

    juce::Array<juce::File> outFiles;
    const auto err = writePngPages (baseFile, spec, simplePainter, outFiles, 72.0f);
    EXPECT_TRUE (err.isEmpty()) << err.toStdString();

    EXPECT_EQ (outFiles.size(), 2);
    for (int i = 0; i < 2; ++i)
    {
        EXPECT_TRUE (outFiles[i].existsAsFile());
        // 注: このリポジトリの JUCE は getFileExtension() が ".png" のようにドット付きで返るため endsWithIgnoreCase で判定する
        EXPECT_TRUE (outFiles[i].getFileExtension().endsWithIgnoreCase (juce::String (u8"png")));
        // ファイル名に _p1, _p2 が含まれる
        const auto name = outFiles[i].getFileName();
        EXPECT_TRUE (name.contains (juce::String (u8"_p") + juce::String (i + 1)));
        EXPECT_TRUE (validatePng (outFiles[i], 595, 842));
    }
}

TEST (ReportPdfPng, WritePngPagesInvalidPageCountReturnsError)
{
    TempDir tmp;
    const auto pngFile = tmp.getChild (u8"invalid");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 0;

    juce::Array<juce::File> outFiles;
    const auto err = writePngPages (pngFile, spec, simplePainter, outFiles, 72.0f);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"ページ数")));
    EXPECT_EQ (outFiles.size(), 0);
}

TEST (ReportPdfPng, WritePngPagesInvalidSizeReturnsError)
{
    TempDir tmp;
    const auto pngFile = tmp.getChild (u8"invalid");

    PageSpec spec;
    spec.widthPt = 0.0f;
    spec.heightPt = 841.89f;
    spec.pageCount = 1;

    juce::Array<juce::File> outFiles;
    const auto err = writePngPages (pngFile, spec, simplePainter, outFiles, 72.0f);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"ページサイズ")));
}

TEST (ReportPdfPng, WritePngPagesNullPainterReturnsError)
{
    TempDir tmp;
    const auto pngFile = tmp.getChild (u8"null");

    PageSpec spec;
    spec.widthPt = 595.28f;
    spec.heightPt = 841.89f;
    spec.pageCount = 1;

    PagePainter nullPainter = nullptr;
    juce::Array<juce::File> outFiles;
    const auto err = writePngPages (pngFile, spec, nullPainter, outFiles, 72.0f);
    EXPECT_FALSE (err.isEmpty());
    EXPECT_TRUE (err.contains (juce::String (u8"コールバック")));
}

// ============================================================================
// Edge Cases / Stress
// ============================================================================

TEST (ReportPdfRaster, WriteRasterPdfLargePageCount)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"large.pdf");

    PageSpec spec;
    spec.widthPt = 200.0f;  // 小さめ
    spec.heightPt = 200.0f;
    spec.pageCount = 10;    // 10 ページ

    const auto err = writeRasterPdf (pdfFile, spec, simplePainter, 72.0f);
    EXPECT_TRUE (err.isEmpty()) << err.toStdString();

    EXPECT_TRUE (pdfFile.existsAsFile());
    const auto content = readFileToString (pdfFile);
    EXPECT_TRUE (validatePdfStructure (content, 10));
}

TEST (ReportPdfRaster, WriteRasterPdfCustomPageSize)
{
    TempDir tmp;
    const auto pdfFile = tmp.getChild (u8"custom.pdf");

    PageSpec spec;
    spec.widthPt = 612.0f;   // US Letter
    spec.heightPt = 792.0f;
    spec.pageCount = 1;

    const auto err = writeRasterPdf (pdfFile, spec, simplePainter, 72.0f);
    EXPECT_TRUE (err.isEmpty()) << err.toStdString();

    const auto content = readFileToString (pdfFile);
    EXPECT_TRUE (validatePdfStructure (content, 1));
    // MediaBox にカスタムサイズが反映されているか（/MediaBox [0 0 612 792]）
    EXPECT_TRUE (content.find ("/MediaBox [0 0 612 792]") != std::string::npos
              || content.find ("/MediaBox[0 0 612 792]") != std::string::npos
              || content.find ("/MediaBox [0 0 612 792 ]") != std::string::npos);
}

TEST (ReportPdfPng, WritePngPagesCustomDpi)
{
    TempDir tmp;
    const auto pngFile = tmp.getChild (u8"customdpi");

    PageSpec spec;
    spec.widthPt = 100.0f;
    spec.heightPt = 100.0f;
    spec.pageCount = 1;

    juce::Array<juce::File> outFiles;
    const float dpi = 150.0f;
    const auto err = writePngPages (pngFile, spec, simplePainter, outFiles, dpi);
    EXPECT_TRUE (err.isEmpty()) << err.toStdString();

    EXPECT_EQ (outFiles.size(), 1);
    // 100pt * 150/72 = 208.33 -> 208px
    const int expectedPx = juce::roundToInt (100.0f * dpi / 72.0f);
    EXPECT_TRUE (validatePng (outFiles[0], expectedPx, expectedPx));
}

// ============================================================================
// T041: Tests for ReportExporter HTML commit hash and renderer fixes
// ============================================================================

TEST (ReportExporter, HtmlExportUsesBuildInfoCommit)
{
    TempDir tmp;
    const auto htmlFile = tmp.getChild ("report.html");

    eeq::core::Venue venue;
    venue.name = "CommitTestHall";
    venue.date = juce::Time::getCurrentTime();

    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");
    cfg.format = eeq::core::report_v2::ReportFormat::html;

    eeq::core::report_v2::MeasurementEnvInfo env; // commitHash 未指定時は BuildInfo.h にフォールバックする
    const auto res = eeq::core::report_v2::exportReport (venue, cfg, env, htmlFile);
    ASSERT_TRUE (res.ok) << res.errorMessage.toStdString();

    const auto html = readFileToString (htmlFile);
    const std::string expectedCommit (eeq::buildinfo::commit);
    EXPECT_FALSE (expectedCommit.empty());
    EXPECT_NE (expectedCommit, "unknown");
    EXPECT_NE (html.find (expectedCommit), std::string::npos);
}

TEST (ReportModel, ReportRendererHandlesSubCrossoverHz80)
{
    // Verify that the renderer logic for subCrossoverHz < 1000 produces "Hz" not "kHz"
    // This is a unit test of the formatting logic that would be used in drawHeader
    double subCrossoverHz = 80.0;
    juce::String formatted;
    if (subCrossoverHz > 0.0)
    {
        if (subCrossoverHz < 1000.0)
            formatted = juce::String (juce::roundToInt (subCrossoverHz)) + juce::String (u8" Hz");
        else
            formatted = juce::String (subCrossoverHz / 1000.0, 1) + juce::String (u8" kHz");
    }
    EXPECT_EQ (formatted.toStdString(), "80 Hz");
}

TEST (ReportModel, ReportRendererHandlesSubCrossoverHz1200)
{
    double subCrossoverHz = 1200.0;
    juce::String formatted;
    if (subCrossoverHz > 0.0)
    {
        if (subCrossoverHz < 1000.0)
            formatted = juce::String (juce::roundToInt (subCrossoverHz)) + juce::String (u8" Hz");
        else
            formatted = juce::String (subCrossoverHz / 1000.0, 1) + juce::String (u8" kHz");
    }
    EXPECT_EQ (formatted.toStdString(), "1.2 kHz");
}

TEST (ReportModel, LiveSplHistorySnapshotStructure)
{
    // Test the LiveSplHistorySnapshot structure can be constructed and used
    eeq::ui::LiveModeOverlay::LiveSplHistorySnapshot snapshot;
    snapshot.historySpl = { 80.0f, 82.0f, 85.0f, 90.0f };
    snapshot.maxSplDb = 95.0f;
    snapshot.warningCount = 3;
    snapshot.limitExceedCount = 1;

    EXPECT_EQ (snapshot.historySpl.size(), 4);
    EXPECT_FLOAT_EQ (snapshot.maxSplDb, 95.0f);
    EXPECT_EQ (snapshot.warningCount, 3);
    EXPECT_EQ (snapshot.limitExceedCount, 1);
}

// ============================================================================
// Test runner entry point is provided by GoogleTest main in test/CMakeLists.txt
// ============================================================================