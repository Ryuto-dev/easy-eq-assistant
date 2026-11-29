#pragma once

#include "ProjectStore.h"

#include "Core/JuceModules.h"

#include <limits>
#include <optional>
#include <vector>

namespace eeq::core::report
{

// 部屋レポート（多地点測定・3D 図・残響。issue #99）。
// 会場データ（Venue）から、マイクポイントごとの周波数特性（伝達関数スナップショットの最新）と
// 残響（残響測定の記録の最新）を集め、ネットワーク不要の 1 枚の HTML（インライン SVG + JS + CSS）と
// CSV にする。ブラウザの「PDF として保存」で A4 の PDF にできる（印刷用 CSS つき）。
// UI に依存しない（テストから直接使う）

/** オクターブ帯域の中心（帯域レベルと残響の表） */
inline constexpr double octaveBandsHz[] = { 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 };
inline constexpr int numOctaveBands = 8;

struct PointData
{
    juce::String name, description;
    bool hasPosition = false;
    double x = 0.0, y = 0.0, z = 0.0;

    // 周波数特性（このポイントの最新のスナップショット）
    bool hasTf = false;
    juce::String snapshotName, systemName;
    juce::Time tfTime;
    std::vector<double> bandLevelDb;     // octaveBandsHz ごと（NaN = 無し）。|H| のパワー平均
    std::vector<double> bandDeviationDb; // 各帯域の、全ポイントの平均（空間平均）との差
    double coherenceMean = std::numeric_limits<double>::quiet_NaN(); // 100 Hz〜10 kHz の γ² 平均
    std::vector<std::pair<double, double>> curve; // (Hz, dB) 1/6 oct 平滑、1/12 oct ごと

    // 残響（このポイントの最新の記録）
    std::optional<ReverbRecord> reverb;
};

struct SystemData
{
    juce::String name;
    int outputChannel = 0;
    juce::Colour colour;
    bool delaySet = false, polaritySet = false, invertPolarity = false, eqSet = false, entered = false;
    double delayMs = 0.0;
    std::vector<eeq::dsp::peq::Band> eqBands;
    juce::String note;
    bool hasPosition = false;
    double x = 0.0, y = 0.0, z = 0.0;
};

struct ReportData
{
    juce::String venueName, notes, equipment;
    juce::Time venueDate, generatedAt;
    double temperatureC = 20.0, humidityPercent = 0.0;
    juce::String appVersion, commit;
    double roomWidthM = 0.0, roomDepthM = 0.0, roomHeightM = 0.0;
    std::vector<SystemData> systems;
    std::vector<PointData> points;
    std::vector<ReverbRecord> reverbRecords; // すべての記録（CSV 用。曲線は除いてよい）
};

/** 色分けに使える指標 */
struct MetricDef
{
    const char* key;
    juce::String label;
    juce::String unit;
    bool diverging; // 0 を中心に青〜赤（偏差）。false なら小〜大の連続色
};
const std::vector<MetricDef>& metrics();

/** ポイントの指標の値（無ければ NaN） */
double metricValue (const PointData& point, const MetricDef& metric);

/** スナップショットのフレームからオクターブ帯域のレベル（dB, NaN = 帯域にビンが無い） */
std::vector<double> octaveBandLevels (const eeq::dsp::SpectrumFrame& frame);

/** 会場データからレポートの材料を集める（帯域偏差も計算する） */
ReportData collect (const Venue& venue, const juce::String& appVersion, const juce::String& commit);

/** 帯域ごとの空間平均との差を（再）計算する */
void computeDeviations (std::vector<PointData>& points);

/** HTML 全体（単体で開ける。外部への参照なし）。summary = true なら A4 1 枚に収める要約版 */
juce::String buildHtml (const ReportData& data, bool summary = false);

/** ポイントごとの帯域レベル・偏差（CSV） */
juce::String pointsCsv (const ReportData& data);
/** 残響測定の記録（1 行 = 1 記録 × 1 帯域） */
juce::String reverbCsv (const std::vector<ReverbRecord>& records);

/** 書き出し先 <base>/<会場名>_<YYYYMMDD_HHMM> */
juce::File reportDirectory (const juce::File& base, const juce::String& venueName, juce::Time when);
/** 既定の置き場所 ~/Documents/EasyEQAssistant/reports */
juce::File defaultReportBase();

/** report.html / points.csv / reverb.csv を dir に書く。エラー（成功時は空） */
[[nodiscard]] juce::String writeReport (const ReportData& data, const juce::File& dir);

/** CSV を UTF-8（BOM 付き: Excel で文字化けしない）で書く */
[[nodiscard]] juce::String writeCsv (const juce::String& text, const juce::File& file);

} // namespace eeq::core::report
