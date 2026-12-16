#include <gtest/gtest.h>

#include <limits>

#include "Core/ProjectStore.h"

// ファイル形式のバージョン管理（ロードマップ A-7）
namespace
{
juce::File tempProject()
{
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("eeq_format_test_" + juce::String (juce::Random::getSystemRandom().nextInt64()));
    dir.createDirectory();
    return dir.getChildFile ("project.eea");
}
}

// 保存 → 読込 → 保存 で中身が変わらない
TEST (ProjectFormat, RoundTripIsStable)
{
    const auto file = tempProject();
    eeq::core::ProjectStore store;
    store.venues()[0].name = u8"テスト会場";
    store.venues()[0].temperatureC = 23.5;
    ASSERT_TRUE (store.saveToFile (file).isEmpty());
    const auto first = file.loadFileAsString();

    eeq::core::ProjectStore loaded;
    ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
    EXPECT_EQ (loaded.getLoadedVersion(), eeq::core::ProjectStore::formatVersion);
    ASSERT_TRUE (loaded.saveToFile (file).isEmpty());
    EXPECT_EQ (file.loadFileAsString(), first);
    file.getParentDirectory().deleteRecursively();
}

TEST (ProjectFormat, PhaseMeasurementSurvivesStopAndReloadOnlyInItsSession)
{
    const auto file = tempProject();
    eeq::core::ProjectStore store;
    auto& session = store.currentSession();
    eeq::dsp::SpectrumFrame frame;
    frame.averages = 16;
    frame.transfer = { { 1, 0 }, { 0, 0 } }; // DC のみ
    session.notePhaseFrame (frame);
    EXPECT_FALSE (session.phaseMeasured);
    frame.transfer[1] = { 1, 0 }; // 位相・遅延ともにゼロでも実測
    session.notePhaseFrame (frame);
    EXPECT_TRUE (session.phaseMeasured);
    store.currentVenue().sessions.emplace_back();
    ASSERT_TRUE (store.saveToFile (file).isEmpty());
    eeq::core::ProjectStore loaded;
    ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
    ASSERT_EQ (loaded.currentVenue().sessions.size(), 2u);
    EXPECT_TRUE (loaded.currentVenue().sessions.front().phaseMeasured);
    EXPECT_FALSE (loaded.currentSession().phaseMeasured);
    file.getParentDirectory().deleteRecursively();
}

// notePhaseFrame の境界条件: 空・ゼロ・非有限（NaN/Inf）の応答では点灯しない
TEST (ProjectFormat, NotePhaseFrameIgnoresEmptyZeroAndNonFiniteResponses)
{
    eeq::core::Session session;

    // 空フレーム（平均 0）
    eeq::dsp::SpectrumFrame empty;
    session.notePhaseFrame (empty);
    EXPECT_FALSE (session.phaseMeasured);

    // 平均はあるが複素応答が空
    eeq::dsp::SpectrumFrame noBins;
    noBins.averages = 8;
    session.notePhaseFrame (noBins);
    EXPECT_FALSE (session.phaseMeasured);

    // DC だけ（k >= 1 を評価しない）
    eeq::dsp::SpectrumFrame dcOnly;
    dcOnly.averages = 8;
    dcOnly.transfer = { { 1.0f, 0.0f } };
    session.notePhaseFrame (dcOnly);
    EXPECT_FALSE (session.phaseMeasured);

    // NaN / Inf しかない複素応答
    eeq::dsp::SpectrumFrame nonFinite;
    nonFinite.averages = 8;
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto inf = std::numeric_limits<float>::infinity();
    nonFinite.transfer = { { 1.0f, 0.0f }, { nan, 0.0f }, { 0.0f, inf } };
    session.notePhaseFrame (nonFinite);
    EXPECT_FALSE (session.phaseMeasured);

    // 有限で非ゼロの応答が 1 つでもあれば点灯する
    eeq::dsp::SpectrumFrame valid;
    valid.averages = 8;
    valid.transfer = { { 1.0f, 0.0f }, { nan, 0.0f }, { 0.5f, -0.25f } };
    session.notePhaseFrame (valid);
    EXPECT_TRUE (session.phaseMeasured);
}

// 旧形式（phaseMeasured 未保存）の .eea でも、スナップショットの実測フレームから復元する
TEST (ProjectFormat, PhaseMeasurementRestoredFromSnapshotInOldFile)
{
    const auto file = tempProject();
    eeq::core::ProjectStore store;
    auto& session = store.currentSession();

    eeq::core::Snapshot snapshot;
    snapshot.name = "s";
    snapshot.frame.fftSize = 256;
    snapshot.frame.sampleRate = 48000.0;
    snapshot.frame.averages = 8;
    snapshot.frame.transfer.assign (256 / 2 + 1, { 0.0f, 0.0f });
    snapshot.frame.transfer[1] = { 1.0f, 0.0f };
    session.snapshots.push_back (snapshot);
    ASSERT_TRUE (store.saveToFile (file).isEmpty());

    // 旧形式を再現する: 保存データから phaseMeasured を取り除く
    auto json = juce::JSON::parse (file.loadFileAsString());
    auto* sessionObj = json["venues"][0]["sessions"][0].getDynamicObject();
    ASSERT_NE (sessionObj, nullptr);
    ASSERT_TRUE (sessionObj->hasProperty ("phaseMeasured"));
    sessionObj->removeProperty ("phaseMeasured");
    ASSERT_TRUE (file.replaceWithText (juce::JSON::toString (json)));

    eeq::core::ProjectStore loaded;
    ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
    EXPECT_TRUE (loaded.currentVenue().sessions.front().phaseMeasured);
    file.getParentDirectory().deleteRecursively();
}

// v1（版の管理を始める前）のファイルを読める
TEST (ProjectFormat, ReadsVersionOne)
{
    const auto file = tempProject();
    file.replaceWithText (R"({"format":"eea-project","version":1,"venues":[{"name":"old","temperatureC":18.0}],"currentVenueIndex":0})");
    eeq::core::ProjectStore store;
    ASSERT_TRUE (store.loadFromFile (file).isEmpty());
    EXPECT_EQ (store.venues()[0].name, "old");
    EXPECT_DOUBLE_EQ (store.venues()[0].temperatureC, 18.0);

    juce::DynamicObject root;
    eeq::core::ProjectStore::migrate (root, 1);
    EXPECT_EQ ((int) root.getProperty ("version"), eeq::core::ProjectStore::formatVersion);
    file.getParentDirectory().deleteRecursively();
}

// 新しい版で保存したファイルを開いて保存し直しても、知らない項目と版を消さない（自動保存の静的版でも）
TEST (ProjectFormat, KeepsUnknownFieldsFromNewerVersions)
{
    const auto file = tempProject();
    file.replaceWithText (R"({"format":"eea-project","version":9,"futureRoot":{"a":1},)"
                          R"("venues":[{"name":"v","futureVenueField":[1,2,3]}],"currentVenueIndex":0})");

    eeq::core::ProjectStore store;
    ASSERT_TRUE (store.loadFromFile (file).isEmpty());
    EXPECT_EQ (store.getLoadedVersion(), 9);

    for (int pass = 0; pass < 2; ++pass)
    {
        const auto error = pass == 0 ? store.saveToFile (file)
                                     : eeq::core::ProjectStore::saveVenuesToFile (store.venues(), 0, file, store.getUnknownRootProperties());
        ASSERT_TRUE (error.isEmpty());
        const auto saved = juce::JSON::parse (file.loadFileAsString());
        SCOPED_TRACE (pass);
        EXPECT_EQ ((int) saved["version"], 9);
        EXPECT_FALSE (saved.getDynamicObject()->hasProperty ("_loadedVersion"));
        EXPECT_EQ ((int) saved["futureRoot"]["a"], 1);
        EXPECT_EQ (saved["venues"][0]["futureVenueField"].size(), 3);
        EXPECT_EQ (saved["venues"][0]["name"].toString(), "v");
    }
    file.getParentDirectory().deleteRecursively();
}

// 世代バックアップ: 上書きのたびに増えすぎず（10 分に 1 個）、上限を超えたら古いものから消す
TEST (ProjectFormat, GenerationBackupsAreRateLimitedAndPruned)
{
    const auto file = tempProject();
    eeq::core::ProjectStore store;
    ASSERT_TRUE (store.saveToFile (file).isEmpty()); // 初回は元ファイルが無いのでバックアップなし
    ASSERT_TRUE (store.saveToFile (file).isEmpty());
    ASSERT_TRUE (store.saveToFile (file).isEmpty());

    const auto dir = eeq::core::ProjectStore::backupDirectoryFor (file);
    EXPECT_EQ (dir.findChildFiles (juce::File::findFiles, false, "project_*.eea").size(), 1); // 10 分以内は 1 個

    // 古いバックアップを上限より多く置いておくと、次のバックアップで上限まで減る
    for (int i = 0; i < eeq::core::ProjectStore::maxBackups + 5; ++i)
    {
        const auto old = dir.getChildFile ("project_2000010" + juce::String (i % 9 + 1) + "_0000" + juce::String (i).paddedLeft ('0', 2) + ".eea");
        old.replaceWithText ("{}");
        old.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::hours (5));
    }
    // 現在の年をハードコードせず、この実行で増えたバックアップ（直近 1 時間前扱い）だけを調整する
    const auto currentYearPattern = "project_" + juce::String (juce::Time::getCurrentTime().getYear()) + "*.eea";
    for (auto& f : dir.findChildFiles (juce::File::findFiles, false, currentYearPattern))
        f.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::hours (1));

    ASSERT_TRUE (store.saveToFile (file).isEmpty());
    const auto backups = dir.findChildFiles (juce::File::findFiles, false, "project_*.eea");
    EXPECT_EQ (backups.size(), eeq::core::ProjectStore::maxBackups);
    file.getParentDirectory().deleteRecursively();
}

// ターゲット曲線設定（issue #177-2 / P2-4）: Flat / Tilt（傾斜・周波数範囲）/ CSV 点列の
// 保存 → 読み込み往復で値が変わらない
TEST (ProjectFormat, TargetCurveRoundTrip)
{
    const auto file = tempProject();
    eeq::core::ProjectStore store;

    // Flat（既定値のまま）
    store.venues()[0].targetCurve = {};
    ASSERT_TRUE (store.saveToFile (file).isEmpty());
    {
        eeq::core::ProjectStore loaded;
        ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
        const auto& curve = loaded.currentVenue().targetCurve;
        EXPECT_EQ (curve.type, 0);
        EXPECT_DOUBLE_EQ (curve.tiltDbPerOct, -1.0);
        EXPECT_DOUBLE_EQ (curve.minFreqHz, 40.0);
        EXPECT_DOUBLE_EQ (curve.maxFreqHz, 16000.0);
        EXPECT_TRUE (curve.csvPoints.empty());
    }

    // Tilt（傾斜と周波数範囲）
    store.venues()[0].targetCurve.type = 1;
    store.venues()[0].targetCurve.tiltDbPerOct = -2.5;
    store.venues()[0].targetCurve.minFreqHz = 50.0;
    store.venues()[0].targetCurve.maxFreqHz = 18000.0;
    ASSERT_TRUE (store.saveToFile (file).isEmpty());
    {
        eeq::core::ProjectStore loaded;
        ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
        const auto& curve = loaded.currentVenue().targetCurve;
        EXPECT_EQ (curve.type, 1);
        EXPECT_DOUBLE_EQ (curve.tiltDbPerOct, -2.5);
        EXPECT_DOUBLE_EQ (curve.minFreqHz, 50.0);
        EXPECT_DOUBLE_EQ (curve.maxFreqHz, 18000.0);
        EXPECT_TRUE (curve.csvPoints.empty());
    }

    // CSV 点列
    store.venues()[0].targetCurve.type = 2;
    store.venues()[0].targetCurve.csvPoints = { { 40.0, 1.5 }, { 1000.0, 0.0 }, { 16000.0, -3.25 } };
    ASSERT_TRUE (store.saveToFile (file).isEmpty());
    {
        eeq::core::ProjectStore loaded;
        ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
        const auto& curve = loaded.currentVenue().targetCurve;
        EXPECT_EQ (curve.type, 2);
        ASSERT_EQ (curve.csvPoints.size(), 3u);
        EXPECT_DOUBLE_EQ (curve.csvPoints[0].first, 40.0);
        EXPECT_DOUBLE_EQ (curve.csvPoints[0].second, 1.5);
        EXPECT_DOUBLE_EQ (curve.csvPoints[1].first, 1000.0);
        EXPECT_DOUBLE_EQ (curve.csvPoints[1].second, 0.0);
        EXPECT_DOUBLE_EQ (curve.csvPoints[2].first, 16000.0);
        EXPECT_DOUBLE_EQ (curve.csvPoints[2].second, -3.25);
    }
    file.getParentDirectory().deleteRecursively();
}

// 旧形式（"targetCurve" を含まない .eea）でも既定値のまま安全に読める。
// 知らない項目（unknownProperties）には漏れず、再保存でも復活しない
TEST (ProjectFormat, ReadsOldFileWithoutTargetCurve)
{
    const auto file = tempProject();

    // 現在の版で保存してから targetCurve を取り除き、旧版のファイルを再現する
    {
        eeq::core::ProjectStore store;
        store.venues()[0].targetCurve.type = 1;
        store.venues()[0].targetCurve.tiltDbPerOct = -1.5;
        ASSERT_TRUE (store.saveToFile (file).isEmpty());
    }

    auto json = juce::JSON::parse (file.loadFileAsString());
    auto* venue = json["venues"][0].getDynamicObject();
    ASSERT_NE (venue, nullptr);
    ASSERT_TRUE (venue->hasProperty ("targetCurve"));
    venue->removeProperty ("targetCurve");
    ASSERT_TRUE (file.replaceWithText (juce::JSON::toString (json)));

    eeq::core::ProjectStore loaded;
    ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
    const auto& curve = loaded.currentVenue().targetCurve;
    EXPECT_EQ (curve.type, 0); // 既定値
    EXPECT_DOUBLE_EQ (curve.tiltDbPerOct, -1.0);
    EXPECT_DOUBLE_EQ (curve.minFreqHz, 40.0);
    EXPECT_DOUBLE_EQ (curve.maxFreqHz, 16000.0);
    EXPECT_TRUE (curve.csvPoints.empty());
    // 知らない項目として覚え直さない（保存時に復活させない）
    EXPECT_TRUE (loaded.currentVenue().unknownProperties.isEmpty());

    // 再保存しても targetCurve は既定値で、旧データのゴミが入らない
    ASSERT_TRUE (loaded.saveToFile (file).isEmpty());
    const auto saved = juce::JSON::parse (file.loadFileAsString());
    const auto* savedVenue = saved["venues"][0].getDynamicObject();
    ASSERT_NE (savedVenue, nullptr);
    ASSERT_TRUE (savedVenue->hasProperty ("targetCurve"));
    EXPECT_EQ ((int) savedVenue->getProperty ("type"), 0);
    file.getParentDirectory().deleteRecursively();
}

// #182: 系統ごとのミキサー 31 バンド GEQ 設定の往復保存と、旧 .eea ファイルの後方互換読み込み
TEST (ProjectFormat, RoundTripsMixerGeqSettingsAndReadsOldFilesSafely)
{
    const auto file = tempProject();

    {
        eeq::core::ProjectStore store;
        eeq::core::SpeakerSystemInfo sys;
        sys.name = "FOH";
        sys.geqSet = true;
        sys.geqSettings.enabled = true;
        sys.geqSettings.topology = eeq::dsp::geq::Topology::proportionalQ;
        sys.geqSettings.stepDb = 1.0;
        sys.geqSettings.gainsDb[11] = -3.0; // 250 Hz
        sys.geqSettings.gainsDb[17] = -2.0; // 1 kHz
        store.venues()[0].systems.push_back (sys);
        ASSERT_TRUE (store.saveToFile (file).isEmpty());
    }

    {
        eeq::core::ProjectStore loaded;
        ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
        ASSERT_EQ (loaded.currentVenue().systems.size(), 1u);
        const auto& sys = loaded.currentVenue().systems[0];
        EXPECT_TRUE (sys.geqSet);
        EXPECT_TRUE (sys.geqSettings.enabled);
        EXPECT_EQ (sys.geqSettings.topology, eeq::dsp::geq::Topology::proportionalQ);
        EXPECT_DOUBLE_EQ (sys.geqSettings.stepDb, 1.0);
        EXPECT_DOUBLE_EQ (sys.geqSettings.gainsDb[11], -3.0);
        EXPECT_DOUBLE_EQ (sys.geqSettings.gainsDb[17], -2.0);
    }

    // geqSet / geqSettings を持たない旧形式 .eea を再現
    auto json = juce::JSON::parse (file.loadFileAsString());
    auto* sysObj = json["venues"][0]["systems"][0].getDynamicObject();
    ASSERT_NE (sysObj, nullptr);
    sysObj->removeProperty ("geqSet");
    sysObj->removeProperty ("geqSettings");
    ASSERT_TRUE (file.replaceWithText (juce::JSON::toString (json)));

    {
        eeq::core::ProjectStore loaded;
        ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
        ASSERT_EQ (loaded.currentVenue().systems.size(), 1u);
        const auto& sys = loaded.currentVenue().systems[0];
        EXPECT_FALSE (sys.geqSet);
        EXPECT_FALSE (sys.geqSettings.hasActiveBands());
    }

    file.getParentDirectory().deleteRecursively();
}
