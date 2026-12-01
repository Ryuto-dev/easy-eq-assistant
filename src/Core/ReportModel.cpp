#include "Core/ReportModel.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace eeq::core::report_v2
{

// ---- ReportConfig 実装 ----

ReportConfig ReportConfig::makePreset (const juce::String& presetId)
{
    ReportConfig cfg;
    cfg.presetId = presetId;

    if (presetId == u8"alignment_detail")
    {
        // 系統合わせ詳細: 遅延と位相に特化
        cfg.sections = {
            { SectionKind::venueInfo, true },
            { SectionKind::systemsAndEq, true },
            { SectionKind::transferCurves, true, true, true },  // 位相・コヒーレンス込み
            { SectionKind::delayAndAlignment, true },
            { SectionKind::multiPointHeatmap, false },
            { SectionKind::reverbSummary, false },
            { SectionKind::liveSplSummary, false }
        };
        cfg.format = ReportFormat::pdf;
        cfg.orientation = PaperOrientation::landscape;
        cfg.fitOnePage = false;
        cfg.theme = ReportTheme::darkScreen;
    }
    else if (presetId == u8"room_acoustics")
    {
        // 室内音響: 残響と多地点に特化
        cfg.sections = {
            { SectionKind::venueInfo, true },
            { SectionKind::systemsAndEq, false },
            { SectionKind::transferCurves, true, false, true },
            { SectionKind::delayAndAlignment, false },
            { SectionKind::multiPointHeatmap, true },
            { SectionKind::reverbSummary, true },
            { SectionKind::liveSplSummary, false }
        };
        cfg.format = ReportFormat::pdf;
        cfg.orientation = PaperOrientation::portrait;
        cfg.fitOnePage = true;
        cfg.theme = ReportTheme::lightPrint;
    }
    else if (presetId == u8"live_spl")
    {
        // ライブ SPL: 経過と統計に特化
        cfg.sections = {
            { SectionKind::venueInfo, true },
            { SectionKind::systemsAndEq, false },
            { SectionKind::transferCurves, false },
            { SectionKind::delayAndAlignment, false },
            { SectionKind::multiPointHeatmap, false },
            { SectionKind::reverbSummary, false },
            { SectionKind::liveSplSummary, true }
        };
        cfg.format = ReportFormat::pdf;
        cfg.orientation = PaperOrientation::portrait;
        cfg.fitOnePage = true;
        cfg.theme = ReportTheme::darkScreen;
    }
    else
    {
        // 既定: pa_sheet (PA 調整控え)
        cfg.presetId = u8"pa_sheet";
        cfg.sections = {
            { SectionKind::venueInfo, true },
            { SectionKind::systemsAndEq, true },
            { SectionKind::transferCurves, true, false, true },
            { SectionKind::delayAndAlignment, true },
            { SectionKind::multiPointHeatmap, false },
            { SectionKind::reverbSummary, false },
            { SectionKind::liveSplSummary, false }
        };
        cfg.format = ReportFormat::pdf;
        cfg.orientation = PaperOrientation::portrait;
        cfg.fitOnePage = true;
        cfg.theme = ReportTheme::lightPrint;
    }

    return cfg;
}

juce::var ReportConfig::toVar() const
{
    juce::DynamicObject::Ptr obj = new juce::DynamicObject();
    obj->setProperty (juce::Identifier (u8"presetId"), presetId);
    obj->setProperty (juce::Identifier (u8"sessionIndex"), sessionIndex);
    obj->setProperty (juce::Identifier (u8"selectedSystems"), selectedSystems);
    
    juce::Array<juce::var> snapshotIds;
    for (auto id : selectedSnapshotIds)
        snapshotIds.add (juce::var ((juce::int64) id));
    obj->setProperty (juce::Identifier (u8"selectedSnapshotIds"), snapshotIds);

    juce::Array<juce::var> sectionsVar;
    for (const auto& s : sections)
    {
        juce::DynamicObject::Ptr sObj = new juce::DynamicObject();
        sObj->setProperty (juce::Identifier (u8"kind"), (int) s.kind);
        sObj->setProperty (juce::Identifier (u8"enabled"), s.enabled);
        sObj->setProperty (juce::Identifier (u8"includePhase"), s.includePhase);
        sObj->setProperty (juce::Identifier (u8"includeCoherence"), s.includeCoherence);
        sectionsVar.add (juce::var (sObj));
    }
    obj->setProperty (juce::Identifier (u8"sections"), sectionsVar);

    obj->setProperty (juce::Identifier (u8"format"), (int) format);
    obj->setProperty (juce::Identifier (u8"orientation"), (int) orientation);
    obj->setProperty (juce::Identifier (u8"fitOnePage"), fitOnePage);
    obj->setProperty (juce::Identifier (u8"theme"), (int) theme);
    obj->setProperty (juce::Identifier (u8"footerMemo"), footerMemo);

    return juce::var (obj);
}

ReportConfig ReportConfig::fromVar (const juce::var& v)
{
    ReportConfig cfg;

    if (auto* obj = v.getDynamicObject())
    {
        cfg.presetId = obj->getProperty (juce::Identifier (u8"presetId")).toString();
        cfg.sessionIndex = (int) obj->getProperty (juce::Identifier (u8"sessionIndex"));
        
        auto systemsVar = obj->getProperty (juce::Identifier (u8"selectedSystems"));
        cfg.selectedSystems.clear();
        if (systemsVar.isArray())
        {
            for (int i = 0; i < systemsVar.size(); ++i)
                cfg.selectedSystems.add (systemsVar[i].toString());
        }

        auto idsVar = obj->getProperty (juce::Identifier (u8"selectedSnapshotIds"));
        if (idsVar.isArray())
        {
            for (int i = 0; i < idsVar.size(); ++i)
                cfg.selectedSnapshotIds.push_back ((std::uint64_t) (juce::int64) idsVar[i]);
        }

        auto sectionsVar = obj->getProperty (juce::Identifier (u8"sections"));
        if (sectionsVar.isArray())
        {
            for (int i = 0; i < sectionsVar.size(); ++i)
            {
                if (auto* sObj = sectionsVar[i].getDynamicObject())
                {
                    SectionConfig s;
                    s.kind = (SectionKind) (int) sObj->getProperty (juce::Identifier (u8"kind"));
                    s.enabled = (bool) sObj->getProperty (juce::Identifier (u8"enabled"));
                    s.includePhase = (bool) sObj->getProperty (juce::Identifier (u8"includePhase"));
                    s.includeCoherence = (bool) sObj->getProperty (juce::Identifier (u8"includeCoherence"));
                    cfg.sections.push_back (s);
                }
            }
        }

        cfg.format = (ReportFormat) (int) obj->getProperty (juce::Identifier (u8"format"));
        cfg.orientation = (PaperOrientation) (int) obj->getProperty (juce::Identifier (u8"orientation"));
        cfg.fitOnePage = (bool) obj->getProperty (juce::Identifier (u8"fitOnePage"));
        cfg.theme = (ReportTheme) (int) obj->getProperty (juce::Identifier (u8"theme"));
        cfg.footerMemo = obj->getProperty (juce::Identifier (u8"footerMemo")).toString();
    }

    return cfg;
}

// ---- ヘルパー関数 ----

// 1/6 octave 平滑化（パワー平均）で magnitudeDb から点列を作る
static std::vector<std::pair<double, double>> buildMagPoints (const eeq::dsp::SpectrumFrame& frame, double dbOffset = 0.0)
{
    std::vector<std::pair<double, double>> points;
    const auto bins = (int) frame.magnitudeDb.size();
    if (bins < 2 || frame.fftSize <= 0 || frame.sampleRate <= 0.0)
        return points;

    const auto binWidth = frame.sampleRate / (double) frame.fftSize;
    const double smoothingOct = 1.0 / 6.0;
    const double halfRatio = std::pow (2.0, smoothingOct * 0.5);

    // 対数グリッド (1/12 oct 刻み = 1/6 oct 平滑の表示用)
    const double fMin = 20.0;
    const double fMax = frame.sampleRate * 0.45;
    const double step = std::pow (2.0, 1.0 / 12.0);

    for (double f = fMin; f <= fMax * 1.0001; f *= step)
    {
        const double loHz = f / halfRatio;
        const double hiHz = f * halfRatio;
        const int kLo = std::max (1, (int) std::ceil (loHz / binWidth));
        const int kHi = std::min (bins - 1, (int) std::floor (hiHz / binWidth));

        if (kLo > kHi)
            continue;

        double powerSum = 0.0;
        int count = 0;
        for (int k = kLo; k <= kHi; ++k)
        {
            powerSum += std::pow (10.0, (frame.magnitudeDb[(size_t) k] + dbOffset) / 10.0);
            ++count;
        }

        if (count > 0)
        {
            const double avgDb = 10.0 * std::log10 (powerSum / count);
            points.emplace_back (f, avgDb);
        }
    }

    return points;
}

// 位相データを 1/12 oct グリッドでサンプリング
static std::vector<std::pair<double, double>> buildPhasePoints (const eeq::dsp::SpectrumFrame& frame)
{
    std::vector<std::pair<double, double>> points;
    const auto bins = (int) frame.phaseDeg.size();
    if (bins < 2 || frame.fftSize <= 0 || frame.sampleRate <= 0.0)
        return points;

    const auto binWidth = frame.sampleRate / (double) frame.fftSize;
    const double fMin = 20.0;
    const double fMax = frame.sampleRate * 0.45;
    const double step = std::pow (2.0, 1.0 / 12.0);

    for (double f = fMin; f <= fMax * 1.0001; f *= step)
    {
        const int k = std::clamp ((int) std::lround (f / binWidth), 0, bins - 1);
        points.emplace_back (f, (double) frame.phaseDeg[(size_t) k]);
    }

    return points;
}

// コヒーレンスデータを 1/12 oct グリッドでサンプリング
static std::vector<std::pair<double, double>> buildCohPoints (const eeq::dsp::SpectrumFrame& frame)
{
    std::vector<std::pair<double, double>> points;
    const auto bins = (int) frame.coherence.size();
    if (bins < 2 || frame.fftSize <= 0 || frame.sampleRate <= 0.0)
        return points;

    const auto binWidth = frame.sampleRate / (double) frame.fftSize;
    const double fMin = 20.0;
    const double fMax = frame.sampleRate * 0.45;
    const double step = std::pow (2.0, 1.0 / 12.0);

    for (double f = fMin; f <= fMax * 1.0001; f *= step)
    {
        const int k = std::clamp ((int) std::lround (f / binWidth), 0, bins - 1);
        double coh = frame.hasReliableCoherence() ? (double) frame.coherence[(size_t) k] : 1.0;
        points.emplace_back (f, coh);
    }

    return points;
}

// スナップショットから CurveSeries を構築
static CurveSeries snapshotToCurveSeries (const Snapshot& snap, const SpeakerSystemInfo& systemInfo)
{
    CurveSeries cs;
    cs.name = snap.name;
    cs.systemName = snap.systemName;
    cs.micPoint = snap.micPoint;
    cs.colour = snap.colour;
    cs.delayMs = snap.delaySamples / snap.frame.sampleRate * 1000.0;
    cs.correctionApplied = snap.correctionApplied;

    cs.magPoints = buildMagPoints (snap.frame, snap.dbOffset);
    cs.phasePoints = buildPhasePoints (snap.frame);
    cs.cohPoints = buildCohPoints (snap.frame);

    return cs;
}

// 遅延計算（systemsAndEq / delayAndAlignment 用）
static double computeSystemDelay (const SpeakerSystemInfo& system)
{
    return system.delaySet ? system.delayMs : 0.0;
}

// 注記自動生成
static juce::StringArray generateNotices (const MeasurementEnvInfo& env, const LiveSplSummary& liveSpl)
{
    juce::StringArray notices;

    // ループバック補正
    if (env.systemCorrectionActive)
        notices.add (juce::String (u8"ループバック補正: ON"));
    else
        notices.add (juce::String (u8"ループバック補正: OFF"));

    // マイク補正
    if (env.micCalibrationLoaded)
        notices.add (juce::String (u8"マイク補正: ") + env.micCalibrationName + juce::String (u8" (適用済み)"));
    else
        notices.add (juce::String (u8"マイク補正: なし"));

    // SPL 校正
    if (env.splCalibrated)
        notices.add (juce::String (u8"SPL 校正: 完了 (オフセット ") + juce::String (env.splCalibrationOffsetDb, 1) + juce::String (u8" dB)"));
    else
        notices.add (juce::String (u8"⚠ SPL 校正: 未実施 — 表示値は相対値です"));

    // 精度注記（±1.5 dB は設計仕様 §6.1 の測定精度）
    notices.add (juce::String (u8"測定精度: ±1.5 dB (代表値。環境・機材により変動します)"));

    // ライブ SPL 警告
    if (liveSpl.hasData && liveSpl.warningCount > 0)
    {
        notices.add (juce::String (u8"⚠ SPL 警告回数: ") + juce::String (liveSpl.warningCount));
    }
    if (liveSpl.hasData && liveSpl.limitExceedCount > 0)
    {
        notices.add (juce::String (u8"⚠ 基準値超過回数: ") + juce::String (liveSpl.limitExceedCount));
    }

    // バージョン情報
    if (env.appVersion.isNotEmpty())
        notices.add (juce::String (u8"Easy EQ Assistant ") + env.appVersion + juce::String (u8" (") + env.commitHash + juce::String (u8")"));

    return notices;
}

// 部屋レポートの PointData から report_v2 の PointData へ（互換）
static std::vector<eeq::core::report::PointData> filterPointsBySystem (const std::vector<eeq::core::report::PointData>& srcPoints,
                                                                        const juce::StringArray& selectedSystems)
{
    if (selectedSystems.isEmpty())
        return srcPoints;

    std::vector<eeq::core::report::PointData> result;
    for (const auto& p : srcPoints)
    {
        if (selectedSystems.contains (p.systemName))
            result.push_back (p);
    }
    return result;
}

// ---- 公開関数実装 ----

const eeq::core::Session* resolveReportSession (const Venue& venue, int sessionIndex)
{
    if (venue.sessions.empty())
        return nullptr;

    // startedAt 昇順（古い順）でソートしたインデックス配列を作る
    std::vector<std::pair<juce::Time, size_t>> indexed;
    indexed.reserve (venue.sessions.size());
    for (size_t i = 0; i < venue.sessions.size(); ++i)
        indexed.emplace_back (venue.sessions[i].startedAt, i);

    std::sort (indexed.begin(), indexed.end(),
               [] (const auto& a, const auto& b) { return a.first < b.first; });

    // sessionIndex == -1 または範囲外 → 最新（最後）
    // 0 以上 → 古い順の指定インデックス
    size_t sortedIndex;
    if (sessionIndex < 0 || static_cast<size_t> (sessionIndex) >= indexed.size())
        sortedIndex = indexed.size() - 1;
    else
        sortedIndex = static_cast<size_t> (sessionIndex);

    const size_t originalIndex = indexed[sortedIndex].second;
    return &venue.sessions[originalIndex];
}

ReportDocument collectReportData (const Venue& venue,
                                  const ReportConfig& config,
                                  const MeasurementEnvInfo& env,
                                  const LiveSplSummary& liveSpl)
{
    ReportDocument doc;

    // 基本情報
    doc.venueName = venue.name;
    doc.equipment = venue.equipment;
    doc.notes = venue.notes;
    doc.venueDate = venue.date;
    doc.generatedAt = juce::Time::getCurrentTime();
    doc.temperatureC = venue.temperatureC;
    doc.humidityPercent = venue.humidityPercent;
    doc.subCrossoverHz = venue.subCrossoverHz;
    doc.roomWidthM = venue.roomWidthM;
    doc.roomDepthM = venue.roomDepthM;
    doc.roomHeightM = venue.roomHeightM;
    doc.footerMemo = config.footerMemo;

    // セッション選択（startedAt 昇順で解釈）
    const auto* session = resolveReportSession (venue, config.sessionIndex);
    
    if (session == nullptr)
    {
        // セッションなし: 空のドキュメントを返す
        doc.notices = generateNotices (env, liveSpl);
        return doc;
    }

    doc.sessionName = session->name;

    // 系統フィルタ
    std::vector<SpeakerSystemInfo> filteredSystems;
    if (config.selectedSystems.isEmpty())
    {
        filteredSystems = venue.systems;
    }
    else
    {
        for (const auto& sys : venue.systems)
        {
            if (config.selectedSystems.contains (sys.name))
                filteredSystems.push_back (sys);
        }
    }
    doc.systems = filteredSystems;

    // 系統名セット（高速検索用）
    juce::StringArray selectedSystemNames;
    for (const auto& sys : filteredSystems)
        selectedSystemNames.add (sys.name);

    // スナップショット収集
    std::vector<CurveSeries> curves;
    const auto& snapshots = session->snapshots;

    for (const auto& snap : snapshots)
    {
        if (! snap.visible)
            continue;

        // 系統フィルタ
        if (! selectedSystemNames.isEmpty() && ! selectedSystemNames.contains (snap.systemName))
            continue;

        // スナップショットID指定がある場合
        if (! config.selectedSnapshotIds.empty())
        {
            if (std::find (config.selectedSnapshotIds.begin(), config.selectedSnapshotIds.end(), snap.id) == config.selectedSnapshotIds.end())
                continue;
        }

        // 対応する系統情報を探す
        auto it = std::find_if (filteredSystems.begin(), filteredSystems.end(),
                                [&] (const SpeakerSystemInfo& s) { return s.name == snap.systemName; });
        
        if (it != filteredSystems.end())
        {
            curves.push_back (snapshotToCurveSeries (snap, *it));
        }
    }
    doc.curves = curves;

    // 多地点測定ポイント収集（既存の RoomReport::collect を利用してからフィルタ）
    auto roomReportData = eeq::core::report::collect (venue, env.appVersion, env.commitHash);
    doc.points = filterPointsBySystem (roomReportData.points, selectedSystemNames);

    // 残響記録
    doc.reverbRecords = venue.reverbRecords;

    // ライブ SPL
    doc.liveSpl = liveSpl;

    // 注記生成
    doc.notices = generateNotices (env, liveSpl);

    return doc;
}

} // namespace eeq::core::report_v2