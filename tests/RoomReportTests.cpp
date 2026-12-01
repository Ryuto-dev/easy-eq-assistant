#include <gtest/gtest.h>

#include "Core/Idw.h"
#include "Core/ProjectStore.h"
#include "Core/RoomReport.h"

#include <cmath>

// 部屋レポート（issue #99）: 多地点の集計・3D/平面図・A4 HTML・CSV。
namespace
{
eeq::dsp::SpectrumFrame flatFrame (int fftSize = 16384, double rate = 48000.0)
{
    eeq::dsp::SpectrumFrame frame;
    frame.fftSize = fftSize;
    frame.sampleRate = rate;
    frame.averages = 8;
    const auto bins = (size_t) (fftSize / 2);
    frame.magnitudeDb.assign (bins, 0.0f);
    frame.transfer.assign (bins, { 1.0f, 0.0f });
    frame.coherence.assign (bins, 1.0f);
    return frame;
}

juce::File tempDir()
{
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("eeq_report_test_" + juce::String (juce::Random::getSystemRandom().nextInt64()));
    dir.createDirectory();
    return dir;
}
} // namespace

// IDW は測った点の上ではその値、等しい値の間では同じ値になる
TEST (RoomReport, IdwInterpolatesExactAtSamples)
{
    const std::vector<eeq::core::idw::Sample> samples { { 0.0, 0.0, 3.0 }, { 4.0, 0.0, 3.0 } };

    EXPECT_DOUBLE_EQ (eeq::core::idw::interpolate (samples, 0.0, 0.0), 3.0);
    EXPECT_NEAR (eeq::core::idw::interpolate (samples, 2.0, 0.0), 3.0, 1.0e-9);

    // 値が違えば近い側へ寄る
    const std::vector<eeq::core::idw::Sample> varied { { 0.0, 0.0, 0.0 }, { 4.0, 0.0, 10.0 } };
    EXPECT_LT (eeq::core::idw::interpolate (varied, 1.0, 0.0), 5.0);
    EXPECT_GT (eeq::core::idw::interpolate (varied, 3.0, 0.0), 5.0);

    // 有限でない値は無視する
    const std::vector<eeq::core::idw::Sample> withNan { { 0.0, 0.0, std::nan ("") }, { 4.0, 0.0, 7.0 } };
    EXPECT_DOUBLE_EQ (eeq::core::idw::interpolate (withNan, 0.0, 0.0), 7.0);
}

// 平坦な特性はどのオクターブ帯域でも 0 dB になる
TEST (RoomReport, OctaveBandLevelsOfFlatResponseAreZero)
{
    const auto levels = eeq::core::report::octaveBandLevels (flatFrame());

    ASSERT_EQ (levels.size(), (size_t) eeq::core::report::numOctaveBands);
    for (const auto level : levels)
        EXPECT_NEAR (level, 0.0, 1.0e-6);
}

// 空間平均との差は、対称な 2 点なら符号が逆で大きさが等しい
TEST (RoomReport, DeviationsAreRelativeToSpatialMean)
{
    std::vector<eeq::core::report::PointData> points (2);
    points[0].bandLevelDb.assign ((size_t) eeq::core::report::numOctaveBands, 80.0);
    points[1].bandLevelDb.assign ((size_t) eeq::core::report::numOctaveBands, 90.0);

    eeq::core::report::computeDeviations (points);

    for (int b = 0; b < eeq::core::report::numOctaveBands; ++b)
    {
        EXPECT_NEAR (points[0].bandDeviationDb[(size_t) b], -5.0, 1.0e-9);
        EXPECT_NEAR (points[1].bandDeviationDb[(size_t) b], +5.0, 1.0e-9);
    }
}

// 会場データから、系統・ポイント・残響の材料を集める
TEST (RoomReport, CollectMapsVenueData)
{
    eeq::core::ProjectStore store;
    auto& venue = store.venues()[0];
    venue.name = u8"テストホール";
    venue.roomWidthM = 12.0;
    venue.roomDepthM = 18.0;
    venue.roomHeightM = 5.0;

    eeq::core::SpeakerSystemInfo system;
    system.name = "FOH";
    system.outputChannel = 2;
    system.positionSet = true;
    system.x = 1.5; system.y = 0.5; system.z = 3.0;
    venue.systems.push_back (system);

    eeq::core::MicPoint point;
    point.name = u8"中央";
    point.positionSet = true;
    point.x = 6.0; point.y = 9.0; point.z = 1.2;
    venue.micPoints.push_back (point);

    eeq::dsp::ReverbResult reverb;
    reverb.stepSeconds = 0.001;
    eeq::dsp::ReverbBand band;
    band.centreHz = 1000.0;
    band.t30 = 0.8;
    reverb.bands.push_back (band);
    venue.reverbRecords.push_back (eeq::core::ReverbRecord::fromResult (reverb, point.name, 48000.0, juce::Time::getCurrentTime()));

    const auto data = eeq::core::report::collect (venue, "test", "abc123");

    EXPECT_EQ (data.venueName, venue.name);
    EXPECT_DOUBLE_EQ (data.roomWidthM, 12.0);
    ASSERT_EQ (data.systems.size(), (size_t) 1);
    EXPECT_EQ (data.systems[0].name, "FOH");
    EXPECT_TRUE (data.systems[0].hasPosition);
    ASSERT_EQ (data.points.size(), (size_t) 1);
    EXPECT_EQ (data.points[0].name, point.name);
    EXPECT_TRUE (data.points[0].hasPosition);
    EXPECT_DOUBLE_EQ (data.points[0].x, 6.0);
    ASSERT_EQ (data.reverbRecords.size(), (size_t) 1);
    EXPECT_EQ (data.reverbRecords[0].micPoint, point.name);
    EXPECT_DOUBLE_EQ (data.reverbRecords[0].result.bands[0].t30, 0.8);
}

// A4 1 枚の HTML は単体で開ける（外部参照なし）で、会場名と 3D/平面図を含む
TEST (RoomReport, HtmlIsSelfContainedAndHasVenue)
{
    eeq::core::ProjectStore store;
    auto& venue = store.venues()[0];
    venue.name = u8"ホールA";
    venue.roomWidthM = 10.0;
    venue.roomDepthM = 14.0;
    venue.roomHeightM = 4.0;

    eeq::core::MicPoint point;
    point.name = u8"客席中央";
    point.positionSet = true;
    point.x = 5.0; point.y = 7.0; point.z = 1.2;
    venue.micPoints.push_back (point);

    const auto html = eeq::core::report::buildHtml (eeq::core::report::collect (venue, "test", "abc"));

    EXPECT_NE (html.indexOf (juce::String (u8"ホールA")), -1);
    EXPECT_NE (html.indexOf ("<svg"), -1);
    // 外部から読み込む参照（画像・スクリプト・スタイル）が無いこと。
    // SVG の xmlns は名前空間の識別子で、読み込みは起きない
    EXPECT_EQ (html.indexOf ("<img src=\"http"), -1);
    EXPECT_EQ (html.indexOf ("<script src="), -1);
    EXPECT_EQ (html.indexOf ("<link href=\"http"), -1);
    EXPECT_NE (html.indexOf ("@page"), -1); // 印刷で A4 にする指定
}

// 測定データ入りのサンプルを書き出す（描画の確認用。出力先は固定）
TEST (RoomReport, WritesSampleWithData)
{
    eeq::core::ProjectStore store;
    auto& venue = store.venues()[0];
    venue.name = u8"サンプルホール";
    venue.roomWidthM = 14.0;
    venue.roomDepthM = 20.0;
    venue.roomHeightM = 6.0;
    venue.temperatureC = 22.5;
    venue.humidityPercent = 55.0;

    eeq::core::SpeakerSystemInfo foh;
    foh.name = "FOH";
    foh.outputChannel = 0;
    foh.positionSet = true;
    foh.x = 2.0; foh.y = 1.0; foh.z = 3.2;
    venue.systems.push_back (foh);

    eeq::core::SpeakerSystemInfo sub;
    sub.name = "SUB";
    sub.outputChannel = 1;
    sub.positionSet = true;
    sub.x = 7.0; sub.y = 1.0; sub.z = 0.6;
    venue.systems.push_back (sub);

    const juce::String names[] = { juce::String (u8"中央"), juce::String (u8"左"), juce::String (u8"右"), juce::String (u8"後方") };
    const double positions[][2] = { { 7.0, 10.0 }, { 2.0, 10.0 }, { 12.0, 10.0 }, { 7.0, 17.0 } };
    const double tilts[] = { 0.0, 2.5, -2.0, -4.0 };

    for (int i = 0; i < 4; ++i)
    {
        eeq::core::MicPoint point;
        point.name = names[i];
        point.positionSet = true;
        point.x = positions[i][0]; point.y = positions[i][1]; point.z = 1.2;
        venue.micPoints.push_back (point);

        eeq::core::Session session;
        session.name = "sample";
        eeq::core::Snapshot snapshot;
        snapshot.name = juce::String (u8"測定 ") + names[i];
        snapshot.micPoint = point.name;
        snapshot.systemName = "FOH";
        snapshot.timestamp = juce::Time::getCurrentTime();
        auto frame = flatFrame();
        const auto binHz = frame.sampleRate / frame.fftSize;
        for (size_t k = 0; k < frame.magnitudeDb.size(); ++k)
        {
            const auto f = (double) k * binHz;
            const auto db = tilts[i] + 2.0 * std::sin (std::log2 (std::max (20.0, f)) * 1.7) - 3.0 * std::exp (-std::pow ((std::log2 (f) - std::log2 (120.0)) / 0.4, 2.0));
            frame.magnitudeDb[k] = (float) db;
        }
        snapshot.frame = frame;
        session.snapshots.push_back (snapshot);
        venue.sessions.push_back (session);

        eeq::dsp::ReverbResult reverb;
        reverb.stepSeconds = 0.001;
        reverb.sti = 0.52 + 0.02 * i;
        for (double hz : { 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 })
        {
            eeq::dsp::ReverbBand band;
            band.centreHz = hz;
            band.edt = 1.1 - 0.05 * i;
            band.t20 = band.t30 = 1.0 - 0.04 * i;
            band.dynamicRangeDb = 50.0;
            band.hasClarity = true;
            band.c50 = 4.0 - 0.5 * i;
            band.c80 = 8.0 - 0.5 * i;
            band.d50 = 0.7;
            band.centreTimeMs = 60.0;
            reverb.bands.push_back (band);
        }
        venue.reverbRecords.push_back (eeq::core::ReverbRecord::fromResult (reverb, point.name, 48000.0, juce::Time::getCurrentTime()));
    }

    const auto data = eeq::core::report::collect (venue, "sample", "sample");
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("eeq_room_report_test_" + juce::String (juce::Random::getSystemRandom().nextInt64()));
    dir.createDirectory();
    ASSERT_EQ (eeq::core::report::writeReport (data, dir), juce::String());
    EXPECT_TRUE (dir.getChildFile ("report.html").existsAsFile());
    dir.deleteRecursively();
}

// CSV と書き出し: report.html / points.csv / reverb.csv ができる
TEST (RoomReport, WritesReportFiles)
{
    eeq::core::ProjectStore store;
    store.venues()[0].name = u8"書き出しテスト";
    const auto data = eeq::core::report::collect (store.venues()[0], "test", "abc");

    EXPECT_NE (eeq::core::report::pointsCsv (data).indexOf ("point,"), -1);
    EXPECT_NE (eeq::core::report::reverbCsv (data.reverbRecords).indexOf ("record_id"), -1);

    const auto dir = tempDir().getChildFile ("out");
    ASSERT_EQ (eeq::core::report::writeReport (data, dir), juce::String());
    EXPECT_TRUE (dir.getChildFile ("report.html").existsAsFile());
    EXPECT_TRUE (dir.getChildFile ("summary.html").existsAsFile());
    EXPECT_TRUE (dir.getChildFile ("points.csv").existsAsFile());
    EXPECT_TRUE (dir.getChildFile ("reverb.csv").existsAsFile());

    // 書き出した CSV は BOM 付き（Excel で文字化けしない）
    juce::MemoryBlock bytes;
    dir.getChildFile ("points.csv").loadFileAsData (bytes);
    ASSERT_GE (bytes.getSize(), (size_t) 3);
    const auto* raw = static_cast<const unsigned char*> (bytes.getData());
    EXPECT_EQ (raw[0], 0xEF);
    EXPECT_EQ (raw[1], 0xBB);
    EXPECT_EQ (raw[2], 0xBF);
}
