#include <gtest/gtest.h>

#include "VirtualRig.h"
#include "Audio/AudioEngine.h"
#include "Automation/SplWebViewerServer.h"
#include "Core/TimerMacroRunner.h"
#include "DSP/MultiChannelSplMonitor.h"
#include "DSP/MultiMeasurementManager.h"

#include <array>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

namespace
{
class DummyTwoOutDevice final : public juce::AudioIODevice
{
public:
    DummyTwoOutDevice() : juce::AudioIODevice ("DummyTwoOut", "Dummy") {}
    juce::StringArray getOutputChannelNames() override { return { "Out 1", "Out 2" }; }
    juce::StringArray getInputChannelNames() override { return { "In 1" }; }
    juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 256 }; }
    int getDefaultBufferSize() override { return 256; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return true; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return 256; }
    double getCurrentSampleRate() override { return 48000.0; }
    int getCurrentBitDepth() override { return 24; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange (0, 2, true); return b; }
    juce::BigInteger getActiveInputChannels() const override { juce::BigInteger b; b.setBit (0); return b; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }
};

std::string sendHttpGet (int port, const std::string& rawRequest)
{
    juce::StreamingSocket sock;
    if (! sock.connect ("127.0.0.1", port, 1500))
        return {};

    sock.write (rawRequest.data(), (int) rawRequest.size());
    std::string response;
    char buf[1024];
    for (int i = 0; i < 32; ++i)
    {
        if (sock.waitUntilReady (true, 250) != 1)
            break;
        const int n = sock.read (buf, (int) sizeof (buf), false);
        if (n <= 0)
            break;
        response.append (buf, (size_t) n);
    }
    sock.close();
    return response;
}
} // namespace

// #77: 出力チャンネル別トリム・別名・ルーティングプリセットと安全天井クランプ
TEST (Wave2B2, PerOutputTrimNamePresetAndCeilingClamp)
{
    eeq::audio::AudioEngine engine { nullptr };
    DummyTwoOutDevice dev;
    eeq::audio::AudioEngineCallbackTestAccess::prepare (engine, dev);

    engine.setOutputChannelTrimDb (1, -6.0f);
    engine.setOutputChannelName (0, "Main L");
    engine.setOutputChannelName (1, "Sub");
    EXPECT_NEAR (engine.getOutputChannelTrimDb (1), -6.0f, 1.0e-5f);
    EXPECT_EQ (engine.getOutputChannelName (0), "Main L");
    EXPECT_EQ (engine.getOutputChannelName (1), "Sub");

    // プリセット往復シリアライズ
    eeq::audio::AudioEngine::OutputRoutingPreset preset;
    preset.name = "FOH + Sub";
    preset.routingMask = 0x3ull;
    preset.trimDb[0] = 0.0f;
    preset.trimDb[1] = -6.0f;
    preset.channelNames[0] = "Main L";
    preset.channelNames[1] = "Sub";
    const auto parsed = eeq::audio::AudioEngine::OutputRoutingPreset::fromVar (preset.toVar());
    EXPECT_EQ (parsed.name, "FOH + Sub");
    EXPECT_EQ (parsed.routingMask, 0x3ull);
    EXPECT_NEAR (parsed.trimDb[1], -6.0f, 1.0e-5f);
    EXPECT_EQ (parsed.channelNames[1], "Sub");

    engine.applyOutputRoutingPreset (parsed);
    engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::tone1k);
    engine.setOutputCeilingDb (-3.0f);
    engine.setNoiseLevelDb (-12.0f);
    engine.startExcitation();

    std::vector<float> out0 (256, 0.0f), out1 (256, 0.0f);
    std::vector<float> in0 (256, 0.0f);
    float* outs[2] { out0.data(), out1.data() };
    const float* ins[1] { in0.data() };

    // フェードイン通過後に出力比を比較（ch1 は ch0 より −6 dB ≒ 0.501 倍）
    for (int b = 0; b < 32; ++b)
    {
        engine.kickUiWatchdog();
        eeq::audio::AudioEngineCallbackTestAccess::renderWithInputs (engine, ins, 1, outs, 2, 256);
    }

    double sum0 = 0.0, sum1 = 0.0;
    for (int i = 0; i < 256; ++i)
    {
        sum0 += (double) out0[(size_t) i] * out0[(size_t) i];
        sum1 += (double) out1[(size_t) i] * out1[(size_t) i];
    }
    const double ratio = std::sqrt (sum1 / std::max (sum0, 1.0e-18));
    EXPECT_NEAR (ratio, std::pow (10.0, -6.0 / 20.0), 0.05);

    // +6 dB トリムを入れても天井 -3 dBFS を決して超えない
    engine.setOutputChannelTrimDb (0, +6.0f);
    engine.setNoiseLevelDb (-3.5f);
    engine.kickUiWatchdog();
    eeq::audio::AudioEngineCallbackTestAccess::renderWithInputs (engine, ins, 1, outs, 2, 256);
    const float ceilingLin = std::pow (10.0f, -3.0f / 20.0f) + 1.0e-4f;
    for (float s : out0)
        EXPECT_LE (std::abs (s), ceilingLin);

    engine.stopExcitation();
    eeq::audio::AudioEngineCallbackTestAccess::stopDevice (engine);
}

// #75: 多チャンネル SPL 監視のチャンネル分離・警報ヒステリシス・PDF 生成
TEST (Wave2B2, MultiChannelSplIsolationAlarmsAndPdfExport)
{
    eeq::dsp::MultiChannelSplMonitor monitor;

    eeq::dsp::MultiSplChannelConfig ch0;
    ch0.inputChannel = 0;
    ch0.label = "FOH-L";
    ch0.calibrationOffsetDb = 94.0;
    ch0.timeConstant = eeq::dsp::RtaSplAnalyzer::TimeConstant::fast;
    ch0.alarms.push_back ({ eeq::dsp::SplAlarmRule::Metric::current, 88.0, 82.0, juce::Colours::red, true });

    eeq::dsp::MultiSplChannelConfig ch1;
    ch1.inputChannel = 1;
    ch1.label = "Monitor";
    ch1.calibrationOffsetDb = 70.0;
    ch1.timeConstant = eeq::dsp::RtaSplAnalyzer::TimeConstant::fast;
    ch1.alarms.push_back ({ eeq::dsp::SplAlarmRule::Metric::current, 88.0, 82.0, juce::Colours::red, true });

    monitor.configure (48000.0, { ch0, ch1 });

    // ch0 へ 0 dBFS 近辺 (−4 dBFS -> 90 dB SPL: 警報発火)、ch1 へ −20 dBFS (50 dB SPL: 安全)
    constexpr int blk = 4096;
    std::vector<float> in0 (blk), in1 (blk);
    const float a0 = std::pow (10.0f, -4.0f / 20.0f);
    const float a1 = std::pow (10.0f, -20.0f / 20.0f);
    for (int i = 0; i < blk; ++i)
    {
        const float s = std::sin (2.0f * 3.14159265f * 1000.0f * (float) i / 48000.0f);
        in0[(size_t) i] = a0 * s;
        in1[(size_t) i] = a1 * s;
    }
    const float* ins[2] { in0.data(), in1.data() };
    for (int b = 0; b < 16; ++b)
        monitor.processBlock (ins, 2, blk);

    auto statuses = monitor.snapshotAll();
    ASSERT_EQ (statuses.size(), 2u);
    EXPECT_GT (statuses[0].spl.currentDb, 88.5);
    EXPECT_LT (statuses[1].spl.currentDb, 60.0);
    ASSERT_EQ (statuses[0].alarmActive.size(), 1u);
    EXPECT_TRUE (statuses[0].alarmActive[0]);
    EXPECT_FALSE (statuses[1].alarmActive[0]);

    // ヒステリシス検証: releaseDb (82) より上 (85 dB) ではまだ保持、下 (75 dB) で解除
    const float aHold = std::pow (10.0f, -9.0f / 20.0f); // ~85 dB
    for (int i = 0; i < blk; ++i)
        in0[(size_t) i] = aHold * std::sin (2.0f * 3.14159265f * 1000.0f * (float) i / 48000.0f);
    for (int b = 0; b < 16; ++b)
        monitor.processBlock (ins, 2, blk);
    EXPECT_TRUE (monitor.snapshotAll()[0].alarmActive[0]);

    const float aDrop = std::pow (10.0f, -19.0f / 20.0f); // ~75 dB
    for (int i = 0; i < blk; ++i)
        in0[(size_t) i] = aDrop * std::sin (2.0f * 3.14159265f * 1000.0f * (float) i / 48000.0f);
    for (int b = 0; b < 16; ++b)
        monitor.processBlock (ins, 2, blk);
    EXPECT_FALSE (monitor.snapshotAll()[0].alarmActive[0]);

    // PDF レポート生成
    juce::ScopedJuceInitialiser_GUI guiInit;
    const auto tmpPdf = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("eeq_multispl_" + juce::Uuid().toDashedString() + ".pdf");
    const auto err = monitor.exportPdfReport (tmpPdf, "MultiSPL Test");
    EXPECT_TRUE (err.isEmpty()) << err;
    EXPECT_TRUE (tmpPdf.existsAsFile());
    EXPECT_TRUE (tmpPdf.loadFileAsString().startsWith ("%PDF-1.4"));
    tmpPdf.deleteFile();
}

// #76: LAN 読み取り専用 SPL WebViewer（トークン認可・GET 限定・HTML/JSON）
TEST (Wave2B2, SplWebViewerServerServesReadOnlyWithTokenAuth)
{
    eeq::automation::SplWebViewerServer server;
    EXPECT_FALSE (server.isRunning());

    const int port = server.start (
        0,
        []
        {
            auto* obj = new juce::DynamicObject();
            obj->setProperty ("readOnly", true);
            obj->setProperty ("currentDb", 92.5);
            return juce::var (obj);
        },
        "secret123",
        "127.0.0.1");

    ASSERT_GT (port, 0);
    EXPECT_TRUE (server.isRunning());

    const std::string badAuth = sendHttpGet (port, "GET /api/spl HTTP/1.1\r\nHost: localhost\r\n\r\n");
    EXPECT_NE (badAuth.find ("401 Unauthorized"), std::string::npos);

    const std::string postDenied = sendHttpGet (port, "POST /api/spl?token=secret123 HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\n\r\n");
    EXPECT_NE (postDenied.find ("405 Method Not Allowed"), std::string::npos);

    const std::string htmlResp = sendHttpGet (port, "GET /?token=secret123 HTTP/1.1\r\nHost: localhost\r\n\r\n");
    EXPECT_NE (htmlResp.find ("200 OK"), std::string::npos);
    EXPECT_NE (htmlResp.find ("Easy EQ Assistant"), std::string::npos);

    const std::string jsonResp = sendHttpGet (port, "GET /api/spl HTTP/1.1\r\nHost: localhost\r\nX-EEQ-Token: secret123\r\n\r\n");
    EXPECT_NE (jsonResp.find ("200 OK"), std::string::npos);
    EXPECT_NE (jsonResp.find ("92.5"), std::string::npos);

    server.stop();
    EXPECT_FALSE (server.isRunning());
}

// #78: マルチ MeasurementEngine の独立同時測定・一括 Pause/Resume・永続化
TEST (Wave2B2, MultiMeasurementManagerRunsIndependentEnginesAndPersists)
{
    eeq::dsp::MultiMeasurementManager mgr;
    juce::String err;

    eeq::dsp::MultiEngineConfig e1 { "e1", "FOH", 0, 1, 512, { eeq::dsp::AveragingConfig::Mode::cumulative, 64 },
                                     juce::dsp::WindowingFunction<float>::hann, false };
    eeq::dsp::MultiEngineConfig e2 { "e2", "Delay", 0, 2, 1024, { eeq::dsp::AveragingConfig::Mode::cumulative, 64 },
                                     juce::dsp::WindowingFunction<float>::hann, false };

    ASSERT_TRUE (mgr.addEngine (e1, 48000.0, err)) << err;
    ASSERT_TRUE (mgr.addEngine (e2, 48000.0, err)) << err;
    EXPECT_EQ (mgr.engineCount(), 2);

    mgr.startAll();
    EXPECT_EQ (mgr.activeEngineCount(), 2);
    EXPECT_GT (mgr.estimatedCpuLoadPercent(), 0.0);

    // ch0 = Ref, ch1 = Ref*1.0 (0 dB), ch2 = Ref*0.25 (-12 dB)
    constexpr int blk = 512;
    std::vector<float> ch0 (blk), ch1 (blk), ch2 (blk);
    for (int i = 0; i < blk; ++i)
    {
        const float s = 0.25f * std::sin (2.0f * 3.14159265f * (float) (i * 11) / (float) blk)
                      + 0.15f * (float) ((i * 29) % 13 - 6) / 6.0f;
        ch0[(size_t) i] = s;
        ch1[(size_t) i] = s;
        ch2[(size_t) i] = s * 0.25f;
    }
    const float* ins[3] { ch0.data(), ch1.data(), ch2.data() };

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds (3);
    while ((mgr.getAverages ("e1") < 4 || mgr.getAverages ("e2") < 4)
           && std::chrono::steady_clock::now() < deadline)
    {
        mgr.routeAudioBlock (ins, 3, nullptr, blk);
        std::this_thread::sleep_for (std::chrono::milliseconds (4));
    }

    const auto f1 = mgr.getLatestFrame ("e1");
    const auto f2 = mgr.getLatestFrame ("e2");
    ASSERT_NE (f1, nullptr);
    ASSERT_NE (f2, nullptr);
    EXPECT_EQ (f1->fftSize, 512);
    EXPECT_EQ (f2->fftSize, 1024);

    // 1 kHz 付近の |H| が混線せず 0 dB vs -12 dB に分離する
    const size_t k1 = (size_t) std::lround (1000.0 / (48000.0 / 512.0));
    const size_t k2 = (size_t) std::lround (1000.0 / (48000.0 / 1024.0));
    EXPECT_NEAR (f1->magnitudeDb[k1], 0.0f, 1.5f);
    EXPECT_NEAR (f2->magnitudeDb[k2], -12.04f, 1.5f);

    mgr.pauseAll();
    EXPECT_EQ (mgr.activeEngineCount(), 0);
    mgr.resumeAll();
    EXPECT_EQ (mgr.activeEngineCount(), 2);

    const auto serialized = mgr.toVar();
    eeq::dsp::MultiMeasurementManager restored;
    restored.loadFromVar (serialized, 48000.0);
    EXPECT_EQ (restored.engineCount(), 2);
}

// #79: Timer Macro の順次実行・励起オプトイン保護・デバイス異常時の安全停止
TEST (Wave2B2, TimerMacroRunnerEnforcesExcitationOptInAndFailsSafely)
{
    eeq::core::MacroDefinition def;
    def.name = "Check";
    def.globalAllowExcitation = false; // 全体で不許可ならステップ側が true でも鳴らさない
    def.steps.push_back ({ "Step 1", eeq::core::MacroStep::Mode::transferFunction, 4.0, 8192, true, -24.0f, true });
    def.steps.push_back ({ "Step 2", eeq::core::MacroStep::Mode::rtaSpl, 2.0, 8192, false, -30.0f, false });

    const auto roundTrip = eeq::core::MacroDefinition::fromVar (def.toVar());
    ASSERT_EQ (roundTrip.steps.size(), 2u);
    EXPECT_FALSE (roundTrip.globalAllowExcitation);
    EXPECT_EQ (roundTrip.steps[0].name, "Step 1");

    int starts = 0, stops = 0, excStarts = 0, excStops = 0, snapshots = 0;
    bool deviceHealthy = true;
    eeq::core::TimerMacroRunner::Callbacks cb {
        [&] { return deviceHealthy; },
        [&] (const eeq::core::MacroStep&) { ++starts; },
        [&] { ++stops; },
        [&] (float) { ++excStarts; },
        [&] { ++excStops; },
        [&] (const eeq::core::MacroStep&) { ++snapshots; }
    };

    eeq::core::TimerMacroRunner runner;
    juce::String err;
    ASSERT_TRUE (runner.start (def, cb, err)) << err;
    EXPECT_EQ (excStarts, 0); // globalAllowExcitation=false のため開始されない

    runner.advance (4.0, cb);
    EXPECT_EQ (snapshots, 1);
    EXPECT_EQ (runner.currentStepIndex(), 1u);
    EXPECT_EQ (runner.state(), eeq::core::TimerMacroRunner::State::running);

    runner.pause (cb);
    EXPECT_EQ (runner.state(), eeq::core::TimerMacroRunner::State::paused);
    runner.resume (cb);
    EXPECT_EQ (runner.state(), eeq::core::TimerMacroRunner::State::running);

    runner.advance (2.0, cb);
    EXPECT_EQ (runner.state(), eeq::core::TimerMacroRunner::State::completed);
    EXPECT_DOUBLE_EQ (runner.progress(), 1.0);

    // globalAllowExcitation=true なら励起が鳴り、デバイス障害時は即停止する
    def.globalAllowExcitation = true;
    ASSERT_TRUE (runner.start (def, cb, err)) << err;
    EXPECT_EQ (excStarts, 1);
    deviceHealthy = false;
    runner.advance (0.5, cb);
    EXPECT_EQ (runner.state(), eeq::core::TimerMacroRunner::State::failed);
    EXPECT_FALSE (runner.failureReason().isEmpty());
    EXPECT_GT (excStops, 0);
}
