#pragma once

#include "Core/JuceModules.h"
#include "Core/ProjectStore.h"
#include "Core/RoomReport.h"

#include <vector>
#include <string>
#include <optional>
#include <cstdint>
#include <limits>

namespace eeq::core::report_v2
{

// ---- 列挙型 ----

/** レポート出力フォーマット */
enum class ReportFormat
{
    pdf,
    png,
    html
};

/** 用紙の向き */
enum class PaperOrientation
{
    portrait,
    landscape
};

/** カラーテーマ */
enum class ReportTheme
{
    lightPrint,  // 白背景・黒文字（印刷向け）
    darkScreen   // 黒背景・白文字（画面向け）
};

/** セクションの種類（描画順 = この順） */
enum class SectionKind
{
    venueInfo,           // 会場情報
    systemsAndEq,        // 系統と EQ
    transferCurves,      // 伝達関数（周波数特性・位相・コヒーレンス）
    delayAndAlignment,   // 遅延とアライメント
    multiPointHeatmap,   // 多地点ヒートマップ
    reverbSummary,       // 残響サマリー
    liveSplSummary       // ライブ SPL サマリー
};

// ---- 設定構造体 ----

/** 個々のセクションの有効/無効・表示オプション */
struct SectionConfig
{
    SectionKind kind = SectionKind::venueInfo;
    bool enabled = true;
    bool includePhase = false;      // 位相を含めるか（transferCurves で使用）
    bool includeCoherence = true;   // コヒーレンスを含めるか（transferCurves で使用）
};

/** レポート全体の設定 */
struct ReportConfig
{
    juce::String presetId;                          // "pa_sheet", "alignment_detail", "room_acoustics", "live_spl"
    int sessionIndex = -1;                          // -1 = 最新セッション、0以上 = 指定セッション
    juce::StringArray selectedSystems;              // 空なら全系統
    std::vector<std::uint64_t> selectedSnapshotIds; // 空なら対象セッション&対象系統の可視スナップショットを自動採用
    std::vector<SectionConfig> sections;            // 順序 = 描画順
    ReportFormat format = ReportFormat::pdf;
    PaperOrientation orientation = PaperOrientation::portrait;
    bool fitOnePage = true;
    ReportTheme theme = ReportTheme::lightPrint;
    juce::String footerMemo;

    /** プリセット設定を作成（DESIGN_PA_REDESIGN_2026-12.md §6.3 準拠） */
    static ReportConfig makePreset (const juce::String& presetId);

    /** 永続化用: var へ変換 */
    juce::var toVar() const;

    /** 永続化用: var から復元 */
    static ReportConfig fromVar (const juce::var& v);
};

// ---- データ構造体 ----

/** ライブ SPL 測定のサマリー */
struct LiveSplSummary
{
    bool hasData = false;
    bool calibrated = false;
    double calibrationOffsetDb = 0.0;
    juce::String weighting;              // "A", "C", "Z"
    double leqSessionDb = 0.0, maxSplDb = 0.0, peakDb = 0.0;
    int warningCount = 0, limitExceedCount = 0;
    std::vector<std::pair<double, double>> historyPoints; // (経過分, dB)
};

/** 測定環境の情報（注記生成用） */
struct MeasurementEnvInfo
{
    bool systemCorrectionActive = false;     // ループバック補正 ON
    bool micCalibrationLoaded = false;       // マイク補正ファイル読込済み
    juce::String micCalibrationName;         // マイク補正ファイル名
    bool splCalibrated = false;              // SPL 校正済み
    double splCalibrationOffsetDb = 0.0;     // SPL 校正オフセット
    juce::String appVersion;                 // アプリバージョン
    juce::String commitHash;                 // Git コミットハッシュ
};

/** 1 本の曲線系列（伝達関数・位相・コヒーレンス） */
struct CurveSeries
{
    juce::String name;           // 表示名（スナップショット名）
    juce::String systemName;     // 系統名
    juce::String micPoint;       // マイクポイント名
    juce::Colour colour;         // 描画色
    std::vector<std::pair<double, double>> magPoints;   // (Hz, dB) 1/6 oct 平滑・相対 |H| dB
    std::vector<std::pair<double, double>> phasePoints; // (Hz, deg)
    std::vector<std::pair<double, double>> cohPoints;   // (Hz, 0..1)
    double delayMs = 0.0;        // 遅延 [ms]
    bool correctionApplied = false; // システム補正適用済み
};

/** レポート全体のドキュメント（描画層へ渡す完成データ） */
struct ReportDocument
{
    // 会場・セッション基本情報
    juce::String venueName;
    juce::String equipment;
    juce::String notes;
    juce::String sessionName;
    juce::String footerMemo;
    juce::Time venueDate;
    juce::Time generatedAt;

    // 環境条件
    double temperatureC = 20.0;
    double humidityPercent = 0.0;
    double subCrossoverHz = 0.0;

    // 部屋寸法
    double roomWidthM = 0.0;
    double roomDepthM = 0.0;
    double roomHeightM = 0.0;

    // 系統情報（選択系統のみ）
    std::vector<SpeakerSystemInfo> systems;

    // 曲線データ（選択セッション・系統・スナップショットのみ）
    // micPoint == "-" や未選択系統の混入を構造的に防ぐ
    std::vector<CurveSeries> curves;

    // 多地点測定ポイント（選択系統に属するスナップショットのみで集計し、computeDeviations を呼ぶ）
    // 異系統混在を防止
    std::vector<eeq::core::report::PointData> points;

    // 残響記録
    std::vector<ReverbRecord> reverbRecords;

    // ライブ SPL
    LiveSplSummary liveSpl;

    // 必須注記: ループバック補正 ON/OFF、マイク補正有無、SPL 校正状態/未校正警告、±1.5 dB 精度注記を自動生成
    juce::StringArray notices;
};

// ---- 公開関数 ----

/** セッション選択ヘルパ: startedAt の時系列（古い順）で解釈する。
    sessionIndex == -1（および範囲外）は最新セッション、0 以上は古いほうから数えた指定セッション。
    セッションがなければ nullptr を返す。保存順（ベクトルの並び）には依存しない。 */
const eeq::core::Session* resolveReportSession (const Venue& venue, int sessionIndex);

/** 会場データと設定からレポート用の完成データを収集する */
ReportDocument collectReportData (const Venue& venue,
                                  const ReportConfig& config,
                                  const MeasurementEnvInfo& env,
                                  const LiveSplSummary& liveSpl = {});

} // namespace eeq::core::report_v2