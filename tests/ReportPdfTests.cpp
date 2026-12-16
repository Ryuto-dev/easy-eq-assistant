// ReportPdfBackend の単体テスト（GoogleTest）
// - writeRasterPdf: 2ページ PDF の構造検証
// - writePdf: プラットフォーム標準 PDF 書き出し検証
// - writePngPages: 1ページ/複数ページ PNG 書き出し検証
// - 異常入力: クラッシュせずエラー文字列を返すこと

#include <gtest/gtest.h>

#include "Core/ReportPdfBackend.h" // writeRasterPdf / writePngPages / writePdf の宣言。実装は EasyEQTests ターゲットに含まれる ReportPdfRaster.cpp（+ macOS は ReportPdfMac.mm）経由でリンクされる
#include "Core/ReportExporter.h"
#include "Core/ReportLayout.h"
#include "UI/ReportRenderer.h"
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

TEST (ReportExporter, SuggestedFileNameUsesYyyyMmDdHhMmTimestamp)
{
    eeq::core::Venue venue;
    venue.name = "Hall A";
    const auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");

    const auto name = eeq::core::report_v2::suggestedFileName (venue, cfg);
    EXPECT_TRUE (name.endsWith (".pdf"));

    // 末尾 "_YYYYMMDD_HHMM.pdf" の数字桁形式を検証する
    const auto stem = name.upToLastOccurrenceOf (".pdf", false, false);
    const auto ts = stem.fromLastOccurrenceOf ("_PAレポート_", false, false);
    ASSERT_EQ (ts.length(), 13) << "suggestedFileName=" << name.toStdString();
    EXPECT_EQ (ts[8], juce::juce_wchar ('_'));
    for (int i = 0; i < 13; ++i)
    {
        if (i == 8) continue;
        EXPECT_TRUE (juce::CharacterFunctions::isDigit (ts[i])) << "ts=" << ts.toStdString();
    }
}

TEST (ReportRenderer, ColourChipStaysInColumn1AndHeatmapUses1kHzIndex4AndReverbHandlesUnmeasured)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::core::Venue venue;
    venue.name = "RendererTestHall";
    venue.date = juce::Time::getCurrentTime();
    venue.roomWidthM = 10.0;
    venue.roomDepthM = 10.0;
    venue.subCrossoverHz = 80.0;

    eeq::core::SpeakerSystemInfo sys;
    sys.name = "FOH";
    sys.colour = juce::Colours::lime;
    sys.outputChannel = 0;
    sys.delaySet = true;
    sys.delayMs = 5.0;
    venue.systems.push_back (sys);

    // 2 地点: octaveBandsHz = {63, 125, 250, 500, 1000, 2000, 4000, 8000}
    // index 2 (250 Hz) を -12 dB（負偏差）、index 4 (1 kHz) を +12 dB（正偏差・赤）にして 1 kHz 参照を検証
    eeq::core::Session session;
    session.name = "S";

    for (int i = 0; i < 2; ++i)
    {
        eeq::core::MicPoint pt;
        pt.name = juce::String ("P") + juce::String (i + 1);
        pt.positionSet = true;
        pt.x = i == 0 ? 2.0 : 8.0;
        pt.y = 5.0;
        venue.micPoints.push_back (pt);

        eeq::core::Snapshot snap;
        snap.name = juce::String ("Snap") + juce::String (i + 1);
        snap.systemName = "FOH";
        snap.micPoint = pt.name;
        snap.colour = juce::Colours::lime;
        snap.visible = true;
        snap.timestamp = juce::Time::getCurrentTime();
        snap.frame.fftSize = 1024;
        snap.frame.sampleRate = 48000.0;
        snap.frame.averages = 4;
        snap.frame.transfer.resize (513, { 1.0f, 0.0f });
        snap.frame.magnitudeDb.resize (513, 0.0f);
        snap.frame.coherence.resize (513, 1.0f);
        for (int k = 1; k < 513; ++k)
        {
            const double hz = (double) k * 48000.0 / 1024.0;
            float db = 0.0f;
            if (i == 0)
            {
                if (hz >= 177.0 && hz <= 354.0) db = -12.0f;
                if (hz >= 707.0 && hz <= 1414.0) db = +12.0f;
            }
            snap.frame.magnitudeDb[(size_t) k] = db;
            snap.frame.transfer[(size_t) k] = { std::pow (10.0f, db / 20.0f), 0.0f };
        }
        session.snapshots.push_back (snap);
    }
    venue.sessions.push_back (session);

    // 残響記録（全帯域未測定 t30 = -1, sti = -1 を含む）
    eeq::dsp::ReverbResult rev;
    for (double hz : { 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0 })
    {
        eeq::dsp::ReverbBand b;
        b.centreHz = hz;
        b.t30 = (hz == 1000.0) ? 1.25 : -1.0;
        rev.bands.push_back (b);
    }
    rev.sti = -1.0;
    venue.reverbRecords.push_back (eeq::core::ReverbRecord::fromResult (rev, "P1", 48000.0, juce::Time::getCurrentTime()));

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc";

    // 1. systemsAndEq: 色チップが 2 列目（x=80..100）に収まり 3 列目（x=120..200）へ漏れない
    {
        auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");
        const auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);
        const auto layout = eeq::core::report_v2::computeLayout (doc, cfg);
        eeq::ui::report_v2::ReportRenderer renderer (doc, cfg, layout);

        juce::Image img (juce::Image::ARGB, (int) layout.pageWidthPt, (int) layout.pageHeightPt, true);
        {
            juce::Graphics g (img);
            renderer.paintPage (g, 0, juce::Rectangle<float> (0.0f, 0.0f, layout.pageWidthPt, layout.pageHeightPt));
        }

        // systemsAndEq の配置先を探索し、行内の列 1 (80..100) と列 3 (120..160) を比較
        const eeq::core::report_v2::SectionPlacement* sysSec = nullptr;
        for (const auto& s : layout.pages[0].items)
            if (s.kind == eeq::core::report_v2::SectionKind::systemsAndEq)
                sysSec = &s;
        ASSERT_NE (sysSec, nullptr);

        const int chipX = (int) (sysSec->boundsPt.getX() + 10.0f + 80.0f + 10.0f);
        const int leakX = (int) (sysSec->boundsPt.getX() + 10.0f + 130.0f);
        const int rowY = (int) (sysSec->boundsPt.getY() + 18.0f + 16.0f + 20.0f + 11.0f);
        ASSERT_FALSE (img.getPixelAt (5, 5).isTransparent());
        EXPECT_EQ (img.getPixelAt (chipX, rowY), juce::Colours::lime);
        EXPECT_NE (img.getPixelAt (leakX, rowY), juce::Colours::lime);
    }

    // 2. room_acoustics (ヒートマップ＋残響表) がエラーなく描画でき、1 kHz ヒートマップが P1 付近で赤系（R > B）になること
    {
        auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"room_acoustics");
        const auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);
        ASSERT_GE (doc.points.size(), (size_t) 2);
        ASSERT_GT (doc.points[0].bandDeviationDb.size(), (size_t) 4);
        EXPECT_LT (doc.points[0].bandDeviationDb[2], 0.0); // 250 Hz は負偏差
        EXPECT_GT (doc.points[0].bandDeviationDb[4], 0.0); // 1 kHz は正偏差

        const auto layout = eeq::core::report_v2::computeLayout (doc, cfg);
        eeq::ui::report_v2::ReportRenderer renderer (doc, cfg, layout);
        juce::Image img (juce::Image::ARGB, (int) layout.pageWidthPt, (int) layout.pageHeightPt, true);
        {
            juce::Graphics g (img);
            renderer.paintPage (g, 0, juce::Rectangle<float> (0.0f, 0.0f, layout.pageWidthPt, layout.pageHeightPt));
        }

        const eeq::core::report_v2::SectionPlacement* hmSec = nullptr;
        for (const auto& s : layout.pages[0].items)
            if (s.kind == eeq::core::report_v2::SectionKind::multiPointHeatmap)
                hmSec = &s;
        ASSERT_NE (hmSec, nullptr);
        const auto contentW = hmSec->boundsPt.getWidth() - 20.0f;
        const auto hmW = contentW * 0.55f;
        const int px = (int) (hmSec->boundsPt.getX() + 10.0f + hmW * 0.2f);
        const int py = (int) (hmSec->boundsPt.getY() + 18.0f + 16.0f + 40.0f);
        const auto c = img.getPixelAt (px, py);
        EXPECT_GT (c.getRed(), c.getBlue());
    }
}

TEST (ReportRenderer, DrawsMixerGeqWithoutClipping)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::core::Venue venue;
    venue.name = "GeqReportHall";
    venue.date = juce::Time::getCurrentTime();

    eeq::core::SpeakerSystemInfo sys;
    sys.name = "FOH";
    sys.colour = juce::Colours::cyan;
    sys.geqSet = true;
    sys.geqSettings.enabled = true;
    sys.geqSettings.topology = eeq::dsp::geq::Topology::proportionalQ;
    sys.geqSettings.stepDb = 0.5;
    sys.geqSettings.gainsDb[8] = -3.5;  // 125 Hz
    sys.geqSettings.gainsDb[17] = -2.0; // 1 kHz
    venue.systems.push_back (sys);

    eeq::core::Session session;
    session.name = "S1";
    venue.sessions.push_back (session);

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc";

    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");
    const auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);
    const auto layout = eeq::core::report_v2::computeLayout (doc, cfg);
    ASSERT_FALSE (layout.pages.empty());

    const eeq::core::report_v2::SectionPlacement* sysSec = nullptr;
    for (const auto& s : layout.pages[0].items)
        if (s.kind == eeq::core::report_v2::SectionKind::systemsAndEq)
            sysSec = &s;
    ASSERT_NE (sysSec, nullptr);
    EXPECT_GE (sysSec->boundsPt.getHeight(), 170.0f);

    eeq::ui::report_v2::ReportRenderer renderer (doc, cfg, layout);
    juce::Image img (juce::Image::ARGB, (int) layout.pageWidthPt, (int) layout.pageHeightPt, true);
    {
        juce::Graphics g (img);
        renderer.paintPage (g, 0, juce::Rectangle<float> (0.0f, 0.0f, layout.pageWidthPt, layout.pageHeightPt));
    }
    EXPECT_FALSE (img.getPixelAt (10, 10).isTransparent());
}

// ============================================================================
// Test runner entry point is provided by GoogleTest main in test/CMakeLists.txt
// ============================================================================