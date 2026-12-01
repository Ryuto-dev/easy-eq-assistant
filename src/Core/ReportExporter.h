#pragma once

#include "Core/ReportModel.h"
#include "Core/RoomReport.h"
#include "Core/Exporters.h"

#include <vector>

namespace eeq::core::report_v2
{

// ---- 結果構造体 ----

/** エクスポート実行結果 */
struct ExportResult
{
    bool ok = false;
    juce::String errorMessage;
    juce::Array<juce::File> writtenFiles;
};

// ---- 公開関数 ----

/**
 * レポートを指定フォーマットで出力する統合エクスポータ。
 * - PDF: collectReportData → computeLayout → ReportRenderer → report_pdf::writePdf
 * - PNG: 同上 → report_pdf::writePngPages (300 DPI)
 * - HTML: 既存の report::collect + buildHtml → exporters::writeFileAtomically
 * いずれもブラウザは一切起動しない。
 *
 * @param venue        会場データ
 * @param config       レポート設定（フォーマット・テーマ・セクション等）
 * @param env          測定環境情報（注記生成用）
 * @param destinationFile  出力先ファイル（.pdf / .png / .html）
 * @param liveSpl      ライブ SPL サマリー（任意）
 * @return ExportResult 成否・エラー・書き出したファイル一覧
 */
ExportResult exportReport (const Venue& venue,
                           const ReportConfig& config,
                           const MeasurementEnvInfo& env,
                           const juce::File& destinationFile,
                           const LiveSplSummary& liveSpl = {});

/**
 * 推奨ファイル名を生成する（サニタイズ済み）。
 * 例: "市民ホール_PAレポート_20261201_1400.pdf"
 */
juce::String suggestedFileName (const Venue& venue, const ReportConfig& config);

} // namespace eeq::core::report_v2