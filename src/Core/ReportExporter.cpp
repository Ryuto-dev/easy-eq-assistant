#include "Core/ReportExporter.h"
#include "Core/ReportPdfBackend.h"
#include "UI/ReportRenderer.h"
#include <BuildInfo.h>

#include <ctime>

namespace eeq::core::report_v2
{

// ---- 内部ヘルパ ----

/** ファイル名用に不正文字を置換 */
static juce::String sanitizeFileName (const juce::String& input)
{
    juce::String result = input;
    // Windows/Unix 両方で安全な文字のみ残す
    result = result.replaceCharacter ('/', '_')
                   .replaceCharacter ('\\', '_')
                   .replaceCharacter (':', '_')
                   .replaceCharacter ('*', '_')
                   .replaceCharacter ('?', '_')
                   .replaceCharacter ('"', '_')
                   .replaceCharacter ('<', '_')
                   .replaceCharacter ('>', '_')
                   .replaceCharacter ('|', '_')
                   .replaceCharacter ('\r', '_')
                   .replaceCharacter ('\n', '_');
    // 連続アンダースコアを1つに
    while (result.contains ("__"))
        result = result.replace ("__", "_");
    // 前後のアンダースコア除去
    result = result.trimCharactersAtStart ("_").trimCharactersAtEnd ("_");
    return result.isEmpty() ? u8"report" : result;
}

/** タイムスタンプ文字列生成 (YYYYMMDD_HHMM) */
static juce::String makeTimestampString (const juce::Time& t)
{
    return t.toString (true, true, false, false) // YYYY-MM-DD
           .replace ("-", "")
           + juce::String (u8"_")
           + t.toString (false, false, true, true) // HH:MM
           .replace (":", "");
}

/** 拡張子をフォーマットに合わせて返す */
static juce::String extensionForFormat (ReportFormat fmt)
{
    switch (fmt)
    {
        case ReportFormat::pdf:  return u8".pdf";
        case ReportFormat::png:  return u8".png";
        case ReportFormat::html: return u8".html";
    }
    return u8".pdf";
}

// ---- 公開関数 ----

juce::String suggestedFileName (const Venue& venue, const ReportConfig& config)
{
    const auto base = sanitizeFileName (venue.name) + juce::String (u8"_PA\u30EC\u30DD\u30FC\u30C8_") + makeTimestampString (juce::Time::getCurrentTime());
    return base + extensionForFormat (config.format);
}

ExportResult exportReport (const Venue& venue,
                           const ReportConfig& config,
                           const MeasurementEnvInfo& env,
                           const juce::File& destinationFile,
                           const LiveSplSummary& liveSpl)
{
    ExportResult result;
    result.ok = false;

    // Ensure parent directory exists
    if (!destinationFile.getParentDirectory().createDirectory())
    {
        result.errorMessage = juce::String (u8"出力先ディレクトリの作成に失敗: ") + destinationFile.getParentDirectory().getFullPathName();
        return result;
    }

    // ---- 共通: レポートデータ収集 ----
    const auto doc = collectReportData (venue, config, env, liveSpl);

    // ---- フォーマット別処理 ----
    switch (config.format)
    {
        case ReportFormat::pdf:
        {
            // Layout
            const auto layout = computeLayout (doc, config);

            // Renderer
            eeq::ui::report_v2::ReportRenderer renderer (doc, config, layout);

            // PDF spec
            eeq::core::report_pdf::PageSpec spec;
            spec.widthPt = layout.pageWidthPt;
            spec.heightPt = layout.pageHeightPt;
            spec.pageCount = static_cast<int> (layout.pages.size());
            spec.title = juce::String (u8"PA 調整レポート - ") + venue.name;
            spec.author = juce::String (u8"Easy EQ Assistant");

            // Page painter lambda
            const auto paintPage = [&renderer] (juce::Graphics& g, int pageIndex, juce::Rectangle<float> boundsPt)
            {
                renderer.paintPage (g, pageIndex, boundsPt);
            };

            // Write PDF
            const auto err = eeq::core::report_pdf::writePdf (destinationFile, spec, paintPage);

            if (err.isNotEmpty())
            {
                result.errorMessage = juce::String (u8"PDF 書き出しエラー: ") + err;
                return result;
            }

            result.ok = true;
            result.writtenFiles.add (destinationFile);
            break;
        }

        case ReportFormat::png:
        {
            // Layout
            const auto layout = computeLayout (doc, config);

            // Renderer
            eeq::ui::report_v2::ReportRenderer renderer (doc, config, layout);

            // PDF spec (used for page dimensions)
            eeq::core::report_pdf::PageSpec spec;
            spec.widthPt = layout.pageWidthPt;
            spec.heightPt = layout.pageHeightPt;
            spec.pageCount = static_cast<int> (layout.pages.size());
            spec.title = juce::String (u8"PA 調整レポート - ") + venue.name;
            spec.author = juce::String (u8"Easy EQ Assistant");

            // Page painter lambda
            const auto paintPage = [&renderer] (juce::Graphics& g, int pageIndex, juce::Rectangle<float> boundsPt)
            {
                renderer.paintPage (g, pageIndex, boundsPt);
            };

            // Write PNG pages (300 DPI)
            const auto err = eeq::core::report_pdf::writePngPages (destinationFile, spec, paintPage,
                                                                   result.writtenFiles, 300.0f);

            if (err.isNotEmpty())
            {
                result.errorMessage = juce::String (u8"PNG 書き出しエラー: ") + err;
                result.ok = false;
                return result;
            }

            result.ok = true;
            break;
        }

        case ReportFormat::html:
        {
            // Use existing RoomReport HTML generator
            const auto appVersion = env.appVersion.isNotEmpty()
                                    ? env.appVersion
                                    : (juce::JUCEApplicationBase::isStandaloneApp()
                                           ? juce::JUCEApplicationBase::getInstance()->getApplicationVersion()
                                           : juce::String (u8"dev"));
            const auto commitHash = env.commitHash.isNotEmpty()
                                    ? env.commitHash
                                    : juce::String (eeq::buildinfo::commit);

            auto reportData = eeq::core::report::collect (venue, appVersion, commitHash);

            // Compute deviations for the heatmap/table
            eeq::core::report::computeDeviations (reportData.points);

            const auto html = eeq::core::report::buildHtml (reportData, false); // full report

            const auto err = eeq::core::exporters::writeFileAtomically (destinationFile,
                                                                        [&html] (juce::OutputStream& out) -> bool
            {
                out.writeText (html, false, false, "\n");
                return true;
            });

            if (err.isNotEmpty())
            {
                result.errorMessage = juce::String (u8"HTML 書き出しエラー: ") + err;
                return result;
            }

            result.ok = true;
            result.writtenFiles.add (destinationFile);
            break;
        }
    }

    return result;
}

} // namespace eeq::core::report_v2