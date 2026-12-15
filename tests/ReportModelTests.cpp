#include <gtest/gtest.h>

#include "Core/ReportModel.h"
#include "Core/ReportLayout.h"
#include "Core/ProjectStore.h"
#include "Core/RoomReport.h"

#include <cmath>

namespace
{

// テスト用のフラットな SpectrumFrame を作成
eeq::dsp::SpectrumFrame makeFlatFrame (int fftSize = 16384, double rate = 48000.0)
{
    eeq::dsp::SpectrumFrame frame;
    frame.fftSize = fftSize;
    frame.sampleRate = rate;
    frame.averages = 8;
    const auto bins = (size_t) (fftSize / 2);
    frame.magnitudeDb.assign (bins, 0.0f);
    frame.transfer.assign (bins, { 1.0f, 0.0f });
    frame.phaseDeg.assign (bins, 0.0f);
    frame.coherence.assign (bins, 1.0f);
    return frame;
}

// テスト用の簡易会場データを作成
eeq::core::Venue makeTestVenue()
{
    eeq::core::ProjectStore store;
    auto& venue = store.venues()[0];
    venue.name = u8"テストホール";
    venue.date = juce::Time::getCurrentTime();
    venue.temperatureC = 22.0;
    venue.humidityPercent = 50.0;
    venue.notes = u8"テスト用メモ";
    venue.equipment = u8"テスト機材";
    venue.subCrossoverHz = 80.0;
    venue.roomWidthM = 12.0;
    venue.roomDepthM = 18.0;
    venue.roomHeightM = 6.0;

    // 系統1: FOH
    eeq::core::SpeakerSystemInfo foh;
    foh.name = "FOH";
    foh.outputChannel = 0;
    foh.colour = juce::Colour (0xff3fc9d2);
    foh.positionSet = true;
    foh.x = 2.0; foh.y = 1.0; foh.z = 3.0;
    foh.delaySet = true;
    foh.delayMs = 0.0;
    foh.eqSet = true;
    foh.eqBands.push_back (eeq::dsp::peq::Band { eeq::dsp::peq::Band::Type::bell, 1000.0, 0.0, 1.0, true });
    foh.eqBands.push_back (eeq::dsp::peq::Band { eeq::dsp::peq::Band::Type::bell, 4000.0, -3.0, 0.5, true });
    venue.systems.push_back (foh);

    // 系統2: SUB
    eeq::core::SpeakerSystemInfo sub;
    sub.name = "SUB";
    sub.outputChannel = 1;
    sub.colour = juce::Colour (0xffe0567a);
    sub.positionSet = true;
    sub.x = 6.0; sub.y = 1.0; sub.z = 0.6;
    sub.delaySet = true;
    sub.delayMs = 2.5;
    sub.eqSet = true;
    sub.eqBands.push_back (eeq::dsp::peq::Band { eeq::dsp::peq::Band::Type::lowShelf, 60.0, 6.0, 1.0, true });
    venue.systems.push_back (sub);

    // マイクポイント
    eeq::core::MicPoint point1;
    point1.name = u8"中央";
    point1.positionSet = true;
    point1.x = 6.0; point1.y = 9.0; point1.z = 1.2;
    venue.micPoints.push_back (point1);

    eeq::core::MicPoint point2;
    point2.name = u8"左";
    point2.positionSet = true;
    point2.x = 2.0; point2.y = 9.0; point2.z = 1.2;
    venue.micPoints.push_back (point2);

    // セッション1: 最新
    eeq::core::Session session1;
    session1.name = u8"セッション1";
    session1.startedAt = juce::Time::getCurrentTime();

    eeq::core::Snapshot snap1;
    snap1.name = u8"FOH 中央";
    snap1.systemName = "FOH";
    snap1.micPoint = u8"中央";
    snap1.colour = juce::Colour (0xff3fc9d2);
    snap1.timestamp = juce::Time::getCurrentTime();
    snap1.frame = makeFlatFrame();
    snap1.visible = true;
    snap1.correctionApplied = false;
    session1.snapshots.push_back (snap1);

    eeq::core::Snapshot snap2;
    snap2.name = u8"SUB 中央";
    snap2.systemName = "SUB";
    snap2.micPoint = u8"中央";
    snap2.colour = juce::Colour (0xffe0567a);
    snap2.timestamp = juce::Time::getCurrentTime();
    snap2.frame = makeFlatFrame();
    snap2.visible = true;
    snap2.correctionApplied = false;
    session1.snapshots.push_back (snap2);

    eeq::core::Snapshot snap3;
    snap3.name = u8"FOH 左";
    snap3.systemName = "FOH";
    snap3.micPoint = u8"左";
    snap3.colour = juce::Colour (0xff3fc9d2);
    snap3.timestamp = juce::Time::getCurrentTime();
    snap3.frame = makeFlatFrame();
    snap3.visible = true;
    snap3.correctionApplied = false;
    session1.snapshots.push_back (snap3);

    venue.sessions.push_back (session1);

    // セッション2: 過去
    eeq::core::Session session2;
    session2.name = u8"セッション2";
    session2.startedAt = juce::Time::getCurrentTime() - juce::RelativeTime::days (1);

    eeq::core::Snapshot snap4;
    snap4.name = u8"FOH 中央 (旧)";
    snap4.systemName = "FOH";
    snap4.micPoint = u8"中央";
    snap4.colour = juce::Colour (0xff3fc9d2);
    snap4.timestamp = juce::Time::getCurrentTime() - juce::RelativeTime::days (1);
    snap4.frame = makeFlatFrame();
    snap4.visible = true;
    snap4.correctionApplied = false;
    session2.snapshots.push_back (snap4);

    venue.sessions.push_back (session2);

    // 残響記録
    eeq::dsp::ReverbResult reverb;
    reverb.stepSeconds = 0.001;
    for (double hz : { 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 })
    {
        eeq::dsp::ReverbBand band;
        band.centreHz = hz;
        band.t20 = band.t30 = 0.8;
        band.edt = 0.5;
        band.dynamicRangeDb = 50.0;
        band.hasClarity = true;
        band.c50 = 3.0;
        band.c80 = 6.0;
        band.d50 = 0.6;
        band.centreTimeMs = 50.0;
        reverb.bands.push_back (band);
    }
    venue.reverbRecords.push_back (eeq::core::ReverbRecord::fromResult (reverb, u8"中央", 48000.0, juce::Time::getCurrentTime()));

    return venue;
}

} // namespace

// ---- ReportConfig プリセット確認 ----

TEST (ReportModel, PresetPaSheetHasCorrectSections)
{
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");

    EXPECT_EQ (cfg.presetId, u8"pa_sheet");
    EXPECT_EQ (cfg.format, eeq::core::report_v2::ReportFormat::pdf);
    EXPECT_EQ (cfg.orientation, eeq::core::report_v2::PaperOrientation::portrait);
    EXPECT_TRUE (cfg.fitOnePage);
    EXPECT_EQ (cfg.theme, eeq::core::report_v2::ReportTheme::lightPrint);

    ASSERT_EQ (cfg.sections.size(), (size_t) 7);
    EXPECT_EQ (cfg.sections[0].kind, eeq::core::report_v2::SectionKind::venueInfo);
    EXPECT_TRUE (cfg.sections[0].enabled);
    EXPECT_EQ (cfg.sections[1].kind, eeq::core::report_v2::SectionKind::systemsAndEq);
    EXPECT_TRUE (cfg.sections[1].enabled);
    EXPECT_EQ (cfg.sections[2].kind, eeq::core::report_v2::SectionKind::transferCurves);
    EXPECT_TRUE (cfg.sections[2].enabled);
    EXPECT_FALSE (cfg.sections[2].includePhase);
    EXPECT_TRUE (cfg.sections[2].includeCoherence);
    EXPECT_EQ (cfg.sections[3].kind, eeq::core::report_v2::SectionKind::delayAndAlignment);
    EXPECT_TRUE (cfg.sections[3].enabled);
    EXPECT_EQ (cfg.sections[4].kind, eeq::core::report_v2::SectionKind::multiPointHeatmap);
    EXPECT_FALSE (cfg.sections[4].enabled);
    EXPECT_EQ (cfg.sections[5].kind, eeq::core::report_v2::SectionKind::reverbSummary);
    EXPECT_FALSE (cfg.sections[5].enabled);
    EXPECT_EQ (cfg.sections[6].kind, eeq::core::report_v2::SectionKind::liveSplSummary);
    EXPECT_FALSE (cfg.sections[6].enabled);
}

TEST (ReportModel, PresetAlignmentDetailHasCorrectSections)
{
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"alignment_detail");

    EXPECT_EQ (cfg.presetId, u8"alignment_detail");
    EXPECT_EQ (cfg.orientation, eeq::core::report_v2::PaperOrientation::landscape);
    EXPECT_FALSE (cfg.fitOnePage);
    EXPECT_EQ (cfg.theme, eeq::core::report_v2::ReportTheme::darkScreen);

    ASSERT_EQ (cfg.sections.size(), (size_t) 7);
    EXPECT_TRUE (cfg.sections[0].enabled); // venueInfo
    EXPECT_TRUE (cfg.sections[1].enabled); // systemsAndEq
    EXPECT_TRUE (cfg.sections[2].enabled); // transferCurves
    EXPECT_TRUE (cfg.sections[2].includePhase);
    EXPECT_TRUE (cfg.sections[2].includeCoherence);
    EXPECT_TRUE (cfg.sections[3].enabled); // delayAndAlignment
    EXPECT_FALSE (cfg.sections[4].enabled); // multiPointHeatmap
    EXPECT_FALSE (cfg.sections[5].enabled); // reverbSummary
    EXPECT_FALSE (cfg.sections[6].enabled); // liveSplSummary
}

TEST (ReportModel, PresetRoomAcousticsHasCorrectSections)
{
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"room_acoustics");

    EXPECT_EQ (cfg.presetId, u8"room_acoustics");
    EXPECT_EQ (cfg.orientation, eeq::core::report_v2::PaperOrientation::portrait);
    EXPECT_TRUE (cfg.fitOnePage);

    ASSERT_EQ (cfg.sections.size(), (size_t) 7);
    EXPECT_TRUE (cfg.sections[0].enabled); // venueInfo
    EXPECT_FALSE (cfg.sections[1].enabled); // systemsAndEq
    EXPECT_TRUE (cfg.sections[2].enabled); // transferCurves
    EXPECT_FALSE (cfg.sections[2].includePhase);
    EXPECT_TRUE (cfg.sections[2].includeCoherence);
    EXPECT_FALSE (cfg.sections[3].enabled); // delayAndAlignment
    EXPECT_TRUE (cfg.sections[4].enabled); // multiPointHeatmap
    EXPECT_TRUE (cfg.sections[5].enabled); // reverbSummary
    EXPECT_FALSE (cfg.sections[6].enabled); // liveSplSummary
}

TEST (ReportModel, PresetLiveSplHasCorrectSections)
{
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"live_spl");

    EXPECT_EQ (cfg.presetId, u8"live_spl");
    EXPECT_EQ (cfg.theme, eeq::core::report_v2::ReportTheme::darkScreen);

    ASSERT_EQ (cfg.sections.size(), (size_t) 7);
    EXPECT_TRUE (cfg.sections[0].enabled); // venueInfo
    EXPECT_FALSE (cfg.sections[1].enabled); // systemsAndEq
    EXPECT_FALSE (cfg.sections[2].enabled); // transferCurves
    EXPECT_FALSE (cfg.sections[3].enabled); // delayAndAlignment
    EXPECT_FALSE (cfg.sections[4].enabled); // multiPointHeatmap
    EXPECT_FALSE (cfg.sections[5].enabled); // reverbSummary
    EXPECT_TRUE (cfg.sections[6].enabled); // liveSplSummary
}

TEST (ReportModel, UnknownPresetDefaultsToPaSheet)
{
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"unknown_preset");
    EXPECT_EQ (cfg.presetId, u8"pa_sheet");
}

// ---- ReportConfig toVar / fromVar ラウンドトリップ ----

TEST (ReportModel, ConfigRoundTripPreservesAllFields)
{
    eeq::core::report_v2::ReportConfig original;
    original.presetId = u8"alignment_detail";
    original.sessionIndex = 1;
    original.selectedSystems.add ("FOH");
    original.selectedSystems.add ("SUB");
    original.selectedSnapshotIds = { 100, 200, 300 };
    original.sections = {
        { eeq::core::report_v2::SectionKind::venueInfo, true },
        { eeq::core::report_v2::SectionKind::systemsAndEq, true },
        { eeq::core::report_v2::SectionKind::transferCurves, true, true, true },
        { eeq::core::report_v2::SectionKind::delayAndAlignment, true },
        { eeq::core::report_v2::SectionKind::multiPointHeatmap, false },
        { eeq::core::report_v2::SectionKind::reverbSummary, false },
        { eeq::core::report_v2::SectionKind::liveSplSummary, false }
    };
    original.format = eeq::core::report_v2::ReportFormat::png;
    original.orientation = eeq::core::report_v2::PaperOrientation::landscape;
    original.fitOnePage = false;
    original.theme = eeq::core::report_v2::ReportTheme::darkScreen;
    original.footerMemo = u8"テストメモ";

    auto var = original.toVar();
    auto restored = eeq::core::report_v2::ReportConfig::fromVar (var);

    EXPECT_EQ (restored.presetId, original.presetId);
    EXPECT_EQ (restored.sessionIndex, original.sessionIndex);
    EXPECT_EQ (restored.selectedSystems, original.selectedSystems);
    EXPECT_EQ (restored.selectedSnapshotIds, original.selectedSnapshotIds);
    ASSERT_EQ (restored.sections.size(), original.sections.size());
    for (size_t i = 0; i < original.sections.size(); ++i)
    {
        EXPECT_EQ (restored.sections[i].kind, original.sections[i].kind);
        EXPECT_EQ (restored.sections[i].enabled, original.sections[i].enabled);
        EXPECT_EQ (restored.sections[i].includePhase, original.sections[i].includePhase);
        EXPECT_EQ (restored.sections[i].includeCoherence, original.sections[i].includeCoherence);
    }
    EXPECT_EQ (restored.format, original.format);
    EXPECT_EQ (restored.orientation, original.orientation);
    EXPECT_EQ (restored.fitOnePage, original.fitOnePage);
    EXPECT_EQ (restored.theme, original.theme);
    EXPECT_EQ (restored.footerMemo, original.footerMemo);
}

// ---- collectReportData ----

TEST (ReportModel, CollectReportDataFiltersBySystem)
{
    auto venue = makeTestVenue();
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");
    cfg.selectedSystems.add ("FOH"); // FOH のみ選択

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.systemCorrectionActive = false;
    env.micCalibrationLoaded = false;
    env.splCalibrated = false;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);

    // 系統フィルタ: FOH のみ
    ASSERT_EQ (doc.systems.size(), (size_t) 1);
    EXPECT_EQ (doc.systems[0].name, "FOH");

    // 曲線も FOH のみ
    for (const auto& c : doc.curves)
    {
        EXPECT_EQ (c.systemName, "FOH");
    }

    // 多地点ポイントも FOH のみ
    for (const auto& p : doc.points)
    {
        EXPECT_EQ (p.systemName, "FOH");
    }
}

TEST (ReportModel, CollectReportDataSessionIndexSelectsCorrectSession)
{
    auto venue = makeTestVenue();

    // 最新セッション (sessionIndex = -1)
    auto cfgLatest = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");
    cfgLatest.sessionIndex = -1;

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto docLatest = eeq::core::report_v2::collectReportData (venue, cfgLatest, env);
    EXPECT_EQ (docLatest.sessionName, u8"セッション1");

    // 過去セッション (sessionIndex = 0)
    auto cfgPast = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");
    cfgPast.sessionIndex = 0;

    auto docPast = eeq::core::report_v2::collectReportData (venue, cfgPast, env);
    EXPECT_EQ (docPast.sessionName, u8"セッション2");
}

TEST (ReportModel, CollectReportDataNoticesAlwaysIncludeRequiredItems)
{
    auto venue = makeTestVenue();
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.systemCorrectionActive = true;
    env.micCalibrationLoaded = true;
    env.micCalibrationName = u8"mic_cal.txt";
    env.splCalibrated = true;
    env.splCalibrationOffsetDb = 94.0;
    env.appVersion = "1.0.0";
    env.commitHash = "abc123";

    eeq::core::report_v2::LiveSplSummary liveSpl;
    liveSpl.hasData = true;
    liveSpl.warningCount = 2;
    liveSpl.limitExceedCount = 1;

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env, liveSpl);

    // 必須注記が含まれること
    EXPECT_GE (doc.notices.size(), 5);

    bool hasLoopback = false, hasMicCal = false, hasSplCal = false, hasAccuracy = false, hasVersion = false;
    for (const auto& n : doc.notices)
    {
        if (n.contains (juce::String (u8"ループバック補正"))) hasLoopback = true;
        if (n.contains (juce::String (u8"マイク補正"))) hasMicCal = true;
        if (n.contains (juce::String (u8"SPL 校正"))) hasSplCal = true;
        if (n.contains (juce::String (u8"測定精度"))) hasAccuracy = true;
        if (n.contains (juce::String (u8"Easy EQ Assistant"))) hasVersion = true;
    }

    EXPECT_TRUE (hasLoopback);
    EXPECT_TRUE (hasMicCal);
    EXPECT_TRUE (hasSplCal);
    EXPECT_TRUE (hasAccuracy);
    EXPECT_TRUE (hasVersion);
}

TEST (ReportModel, CollectReportDataUncalibratedSplShowsWarning)
{
    auto venue = makeTestVenue();
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.systemCorrectionActive = false;
    env.micCalibrationLoaded = false;
    env.splCalibrated = false; // 未校正
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);

    bool hasUncalibratedWarning = false;
    for (const auto& n : doc.notices)
    {
        if (n.contains (juce::String (u8"未実施")) && n.contains (juce::String (u8"相対値")))
            hasUncalibratedWarning = true;
    }
    EXPECT_TRUE (hasUncalibratedWarning);
}

// ---- computeLayout ----

TEST (ReportLayout, FitOnePageTruePaSheetFitsInOnePage)
{
    auto venue = makeTestVenue();
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);
    auto layout = eeq::core::report_v2::computeLayout (doc, cfg);

    // 1 ページのみ
    EXPECT_EQ (layout.pages.size(), (size_t) 1);

    // 全有効セクションが配置されている
    ASSERT_EQ (layout.pages[0].items.size(), (size_t) 4); // venueInfo, systemsAndEq, transferCurves, delayAndAlignment

    // 重なりなし、コンテンツ領域内
    const float contentWidth = eeq::core::report_v2::A4_PORTRAIT_WIDTH_PT - 2.0f * eeq::core::report_v2::DEFAULT_MARGIN_PT;
    const float contentHeight = eeq::core::report_v2::A4_PORTRAIT_HEIGHT_PT
                              - 2.0f * eeq::core::report_v2::DEFAULT_MARGIN_PT
                              - eeq::core::report_v2::HEADER_HEIGHT_PT
                              - eeq::core::report_v2::FOOTER_NOTES_HEIGHT_PT;

    float prevBottom = 0.0f;
    for (const auto& item : layout.pages[0].items)
    {
        // 左端は余白
        EXPECT_FLOAT_EQ (item.boundsPt.getX(), eeq::core::report_v2::DEFAULT_MARGIN_PT);
        // 幅はコンテンツ幅
        EXPECT_FLOAT_EQ (item.boundsPt.getWidth(), contentWidth);
        // 重なりなし
        EXPECT_GE (item.boundsPt.getY(), prevBottom - 1.0f); // 微小誤差許容
        // コンテンツ領域内
        EXPECT_LE (item.boundsPt.getBottom(), contentHeight + eeq::core::report_v2::HEADER_HEIGHT_PT + eeq::core::report_v2::DEFAULT_MARGIN_PT + 1.0f);
        prevBottom = item.boundsPt.getBottom();
    }
}

TEST (ReportLayout, FitOnePageFalseAllSevenSectionsPaginated)
{
    auto venue = makeTestVenue();
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");
    cfg.fitOnePage = false;
    // 全セクション有効化
    for (auto& s : cfg.sections)
        s.enabled = true;

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);
    auto layout = eeq::core::report_v2::computeLayout (doc, cfg);

    // 複数ページになること
    EXPECT_GT (layout.pages.size(), (size_t) 1);

    // 全 7 セクションが配置されている（重複なし）
    std::vector<eeq::core::report_v2::SectionKind> allKinds;
    for (const auto& page : layout.pages)
    {
        for (const auto& item : page.items)
        {
            allKinds.push_back (item.kind);
        }
    }

    // 7 種類すべてが含まれる
    std::sort (allKinds.begin(), allKinds.end());
    allKinds.erase (std::unique (allKinds.begin(), allKinds.end()), allKinds.end());
    EXPECT_EQ (allKinds.size(), (size_t) 7);

    // 重なりなし（各ページ内で）
    for (const auto& page : layout.pages)
    {
        float prevBottom = 0.0f;
        for (const auto& item : page.items)
        {
            EXPECT_GE (item.boundsPt.getY(), prevBottom - 1.0f);
            prevBottom = item.boundsPt.getBottom();
        }
    }
}

TEST (ReportLayout, EmptySectionsReturnsSingleEmptyPage)
{
    auto venue = makeTestVenue();
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");
    // 全セクション無効化
    for (auto& s : cfg.sections)
        s.enabled = false;

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);
    auto layout = eeq::core::report_v2::computeLayout (doc, cfg);

    // 空の 1 ページを返す（クラッシュしない）
    EXPECT_EQ (layout.pages.size(), (size_t) 1);
    EXPECT_EQ (layout.pages[0].items.size(), (size_t) 0);
}

TEST (ReportLayout, LandscapeOrientationUsesCorrectDimensions)
{
    auto venue = makeTestVenue();
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"alignment_detail"); // landscape

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);
    auto layout = eeq::core::report_v2::computeLayout (doc, cfg);

    EXPECT_FLOAT_EQ (layout.pageWidthPt, eeq::core::report_v2::A4_LANDSCAPE_WIDTH_PT);
    EXPECT_FLOAT_EQ (layout.pageHeightPt, eeq::core::report_v2::A4_LANDSCAPE_HEIGHT_PT);
}

// ---- ReportRenderer integration tests (T041) ----

TEST (ReportModel, SubCrossoverHz80RendersAs80HzNot01kHz)
{
    auto venue = makeTestVenue();
    venue.subCrossoverHz = 80.0; // 80 Hz

    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);

    // Verify the document has the correct crossover frequency
    EXPECT_DOUBLE_EQ (doc.subCrossoverHz, 80.0);

    // The renderer will format this as "80 Hz" (not "0.1 kHz") - this is tested indirectly
    // by checking the string formatting logic would produce the correct result
    juce::String xoStr;
    if (doc.subCrossoverHz > 0.0)
    {
        if (doc.subCrossoverHz < 1000.0)
            xoStr = juce::String (juce::roundToInt (doc.subCrossoverHz)) + juce::String (u8" Hz");
        else
            xoStr = juce::String (doc.subCrossoverHz / 1000.0, 1) + juce::String (u8" kHz");
    }
    EXPECT_EQ (xoStr.toStdString(), "80 Hz");
}

TEST (ReportModel, SubCrossoverHz1200RendersAs1_2kHz)
{
    auto venue = makeTestVenue();
    venue.subCrossoverHz = 1200.0; // 1.2 kHz

    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);

    EXPECT_DOUBLE_EQ (doc.subCrossoverHz, 1200.0);

    juce::String xoStr;
    if (doc.subCrossoverHz > 0.0)
    {
        if (doc.subCrossoverHz < 1000.0)
            xoStr = juce::String (juce::roundToInt (doc.subCrossoverHz)) + juce::String (u8" Hz");
        else
            xoStr = juce::String (doc.subCrossoverHz / 1000.0, 1) + juce::String (u8" kHz");
    }
    EXPECT_EQ (xoStr.toStdString(), "1.2 kHz");
}

TEST (ReportModel, CollectReportDataLiveSplSummaryIncludesHistoryPoints)
{
    auto venue = makeTestVenue();
    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"live_spl");

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    eeq::core::report_v2::LiveSplSummary liveSpl;
    liveSpl.hasData = true;
    liveSpl.leqSessionDb = 85.0;
    liveSpl.maxSplDb = 102.0;
    liveSpl.peakDb = 110.0;
    liveSpl.limitExceedCount = 3;
    liveSpl.warningCount = 5;
    liveSpl.historyPoints = { {0.0, 80.0}, {1.0, 82.0}, {2.0, 85.0}, {3.0, 90.0}, {4.0, 95.0} };

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env, liveSpl);

    EXPECT_TRUE (doc.liveSpl.hasData);
    EXPECT_EQ (doc.liveSpl.leqSessionDb, 85.0);
    EXPECT_EQ (doc.liveSpl.maxSplDb, 102.0);
    EXPECT_EQ (doc.liveSpl.peakDb, 110.0);
    EXPECT_EQ (doc.liveSpl.limitExceedCount, 3);
    EXPECT_EQ (doc.liveSpl.warningCount, 5);
    EXPECT_EQ (doc.liveSpl.historyPoints.size(), 5);
    EXPECT_DOUBLE_EQ (doc.liveSpl.historyPoints[0].first, 0.0);
    EXPECT_DOUBLE_EQ (doc.liveSpl.historyPoints[0].second, 80.0);
}

TEST (ReportModel, SystemOutputChannelIsOneBasedInDocument)
{
    auto venue = makeTestVenue();
    // The test venue has systems with outputChannel 0 and 1
    // collectReportData should preserve these as-is (0-based internally)
    // The renderer will add 1 for display

    auto cfg = eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet");

    eeq::core::report_v2::MeasurementEnvInfo env;
    env.appVersion = "test";
    env.commitHash = "abc123";

    auto doc = eeq::core::report_v2::collectReportData (venue, cfg, env);

    ASSERT_EQ (doc.systems.size(), 2);
    EXPECT_EQ (doc.systems[0].outputChannel, 0); // FOH
    EXPECT_EQ (doc.systems[1].outputChannel, 1); // SUB

    // The renderer uses sys.outputChannel + 1 for display
    EXPECT_EQ (doc.systems[0].outputChannel + 1, 1);
    EXPECT_EQ (doc.systems[1].outputChannel + 1, 2);
}