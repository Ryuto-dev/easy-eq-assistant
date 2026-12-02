#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <vector>

#include <juce_dsp/juce_dsp.h>

#include "Audio/AudioEngine.h"
#include "Audio/PinkNoiseGenerator.h"
#include "Core/SplCalibrationStore.h"
#include "DSP/SweepGenerator.h"

#include "VirtualRig.h" // AudioEngineCallbackTestAccess（コールバックの入口）はハーネスと共通

namespace
{

double rmsOf (const std::vector<float>& samples, size_t skip)
{
    double sumSquares = 0.0;
    const auto count = samples.size() > skip ? samples.size() - skip : 0;

    for (size_t i = 0; i < count; ++i)
        sumSquares += (double) samples[i + skip] * (double) samples[i + skip];

    return count > 0 ? std::sqrt (sumSquares / (double) count) : 0.0;
}

// 出力レベルの統一定義（issue #29）: 設定値 = dBFS RMS（ピンクノイズ）。
// 生成器が実効RMS 1.0 になるよう正規化されていることを回帰として固定する
TEST (Audio, PinkNoiseGeneratorIsUnitRms)
{
    eeq::audio::PinkNoiseGenerator generator;
    constexpr int count = 1 << 20;
    std::vector<float> samples ((size_t) count);

    for (int i = 0; i < count; ++i)
        samples[(size_t) i] = generator.nextSample();

    // 立ち上がり（フィルタの初期状態）を捨てて定常RMSを評価する
    const auto rms = rmsOf (samples, 4096);
    EXPECT_NEAR (rms, 1.0, 0.05);
}

// スイープはピーク1.0で生成され、オーディオスレッドが √2 を掛けて実効RMS基準に揃える。
// ピーク1.0の対数スイープの実効RMSが 1/√2 であることを固定する（sin²の時間平均 = 1/2）
TEST (Audio, LogSweepAtUnitPeakHasSineRms)
{
    const auto sweep = eeq::dsp::LogSweepGenerator::generate (48000.0, 4.0, 20.0, 20000.0, 1.0f);
    ASSERT_FALSE (sweep.empty());

    float peak = 0.0f;

    for (const auto sample : sweep)
        peak = std::max (peak, std::abs (sample));

    EXPECT_NEAR (peak, 1.0f, 0.01f);
    EXPECT_NEAR (rmsOf (sweep, 0), 0.70710678, 0.01);
}

// issue #51: 全励起ソースの実効RMSが「設定レベル」に揃うこと。
// 生成/波形のRMS × rmsNormaliseFor(ソース) = 1.0 が定義
TEST (Audio, RmsNormaliseMatchesEachSourceRms)
{
    using S = eeq::audio::AudioEngine::ExcitationSource;

    // ピンクノイズ: 生成器が実効RMS 1.0
    EXPECT_NEAR (eeq::audio::AudioEngine::rmsNormaliseFor (S::pinkNoise), 1.0f, 1e-6);

    // スイープ: ピーク1.0 → 実効RMS 0.7071 → 係数 √2 で RMS 1.0
    EXPECT_NEAR (0.70710678 * eeq::audio::AudioEngine::rmsNormaliseFor (S::sweep), 1.0f, 1e-4);

    // 1kHzトーン: 正弦波の実効RMS 0.7071 → 係数 √2
    EXPECT_NEAR (0.70710678 * eeq::audio::AudioEngine::rmsNormaliseFor (S::tone1k), 1.0f, 1e-4);

    // 1kHz帯域ノイズ: 実装と同じフィルタを通した実測RMS（約0.314）と係数の整合
    eeq::audio::PinkNoiseGenerator generator;
    const auto sampleRate = 48000.0;
    const auto w0 = 2.0 * juce::MathConstants<double>::pi * 1000.0 / sampleRate;
    const auto alpha = std::sin (w0) / (2.0 * 1.414);
    const auto b0 = alpha / (1.0 + alpha);
    const auto b2 = -alpha / (1.0 + alpha);
    const auto a1 = -2.0 * std::cos (w0) / (1.0 + alpha);
    const auto a2 = (1.0 - alpha) / (1.0 + alpha);

    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
    double sumSquares = 0.0;
    constexpr int count = 1 << 20;

    for (int i = 0; i < count; ++i)
    {
        const auto pink = generator.nextSample();
        const auto out = b0 * pink + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = pink; y2 = y1; y1 = out;

        if (i > 4096) // 立ち上がりを捨てる
            sumSquares += out * out;
    }

    const auto measuredRms = std::sqrt (sumSquares / (double) (count - 4096));
    EXPECT_NEAR (measuredRms * eeq::audio::AudioEngine::rmsNormaliseFor (S::bandNoise1k), 1.0, 0.2);
}

// issue #52: スライダー上限の根拠。ユニットRMSピンクのクレストは 12〜16 dB に収まる
TEST (Audio, PinkNoiseCrestIsInExpectedRange)
{
    eeq::audio::PinkNoiseGenerator generator;
    constexpr int count = 1 << 20;
    double sumSquares = 0.0;
    float peak = 0.0f;

    for (int i = 0; i < count; ++i)
    {
        const auto sample = generator.nextSample();
        sumSquares += (double) sample * (double) sample;
        peak = std::max (peak, std::abs (sample));
    }

    const auto rms = std::sqrt (sumSquares / (double) count);
    const auto crestDb = 20.0 * std::log10 ((double) peak / rms);
    EXPECT_GE (crestDb, 12.0);
    EXPECT_LE (crestDb, 16.0);
}

// issue #53: フェードイン中に停止しても包絡が連続する（フルレベルへ跳ねない）
TEST (Audio, StoppingDuringFadeInKeepsEnvelopeContinuous)
{
    using eeq::audio::AudioEngine;
    constexpr int fadeInLength = 300;
    constexpr int fadeOutLength = 150;

    // フェードイン 20% の位置で停止 → その包絡からフェードアウトが始まる
    const auto atStop = AudioEngine::fadeEnvelopeAt (1, (int) (0.2 * fadeInLength), fadeInLength, 0.0f);
    EXPECT_NEAR (atStop, 0.2f, 1e-4);

    const auto fadeOutStart = AudioEngine::fadeEnvelopeAt (3, 0, fadeOutLength, atStop);
    EXPECT_NEAR (fadeOutStart, atStop, 1e-4); // 不連続ゼロ

    // フェードアウト中に再開した場合も現在値からフェードインが続く
    const auto midFadeOut = AudioEngine::fadeEnvelopeAt (3, fadeOutLength / 2, fadeOutLength, atStop);
    const auto resumed = AudioEngine::fadeEnvelopeAt (1, 0, fadeInLength, midFadeOut);
    EXPECT_NEAR (resumed, midFadeOut, 1e-4);

    // 定常からの停止は 1.0 からフェードアウト（従来どおり）
    EXPECT_NEAR (AudioEngine::fadeEnvelopeAt (3, 0, fadeOutLength, 1.0f), 1.0f, 1e-4);
}

TEST (Audio, UiWatchdogReservesFadeAndOneAudioBlockWithin500Ms)
{
    using eeq::audio::AudioEngine;

    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto budget = (std::uint64_t) (sampleRate * AudioEngine::uiWatchdogSilenceBudgetSeconds);
        const auto fade = (std::uint64_t) (sampleRate * AudioEngine::fadeOutSeconds);

        for (const auto bufferSize : { 64, 512, 2048, 8192 })
        {
            const auto timeout = AudioEngine::uiWatchdogTimeoutSamplesFor (sampleRate, bufferSize);
            EXPECT_GT (timeout, 0u);
            EXPECT_LE (timeout + fade + (std::uint64_t) bufferSize, budget)
                << "sampleRate=" << sampleRate << " bufferSize=" << bufferSize;
        }
    }
}

class WatchdogTestDevice final : public juce::AudioIODevice
{
public:
    WatchdogTestDevice() : AudioIODevice ("Watchdog test", "Test") {}

    static constexpr int blockSize = 8192;
    static constexpr double sampleRate = 44100.0;

    juce::StringArray getOutputChannelNames() override { return { "Out" }; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { sampleRate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { blockSize }; }
    int getDefaultBufferSize() override { return blockSize; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return false; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return blockSize; }
    double getCurrentSampleRate() override { return sampleRate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return juce::BigInteger (1); }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }
};

TEST (Audio, UiWatchdogAcceptsFreshHeartbeatBefore8192SampleCallbackAt44100Hz)
{
    using eeq::audio::AudioEngine;
    using eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    WatchdogTestDevice device;
    std::vector<float> output (WatchdogTestDevice::blockSize);

    for (const auto calibration : { false, true })
    {
        SCOPED_TRACE (calibration ? "calibration signal" : "excitation");
        AudioEngine engine (nullptr);
        AudioEngineCallbackTestAccess::prepare (engine, device);

        if (calibration)
            engine.startCalibrationSignal (AudioEngine::CalibrationSignal::tone1k);
        else
            engine.startExcitation();

        const auto render = [&]
        { AudioEngineCallbackTestAccess::render (engine, output.data(), (int) output.size()); };

        for (int i = 0; i < 2; ++i)
        {
            engine.kickUiWatchdog();
            render();
            EXPECT_FALSE (engine.consumeUiWatchdogStop());
            EXPECT_TRUE (engine.isExcitationAudible());
            EXPECT_GT (rmsOf (output, 0), 0.0);
        }

        render(); // No heartbeat: expire, fade out, and reach silence within this block.
        EXPECT_TRUE (engine.consumeUiWatchdogStop());
        EXPECT_FALSE (engine.isExcitationAudible());
        EXPECT_FLOAT_EQ (output.back(), 0.0f);

        engine.kickUiWatchdog();
        render();
        EXPECT_FLOAT_EQ (rmsOf (output, 0), 0.0f);
        EXPECT_FALSE (engine.consumeUiWatchdogStop());
    }
}


class TwoOutputTestDevice final : public juce::AudioIODevice
{
public:
    TwoOutputTestDevice() : AudioIODevice ("Two outputs", "Test") {}

    static constexpr int blockSize = 256;
    static constexpr double sampleRate = 48000.0;

    juce::StringArray getOutputChannelNames() override { return { "Out 1", "Out 2" }; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { sampleRate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { blockSize }; }
    int getDefaultBufferSize() override { return blockSize; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return false; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return blockSize; }
    double getCurrentSampleRate() override { return sampleRate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return juce::BigInteger (3); }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }
};

// issue #102: デバイス停止中に止めた励起は、再オープンしても鳴り出さない
TEST (Audio, StopDuringDeviceRestartIsNotUndoneOnReopen)
{
    using eeq::audio::AudioEngine;
    using Access = eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    TwoOutputTestDevice device;
    AudioEngine engine (nullptr);
    std::vector<float> a (TwoOutputTestDevice::blockSize), b (TwoOutputTestDevice::blockSize);

    Access::prepare (engine, device);
    engine.startExcitation();

    for (int i = 0; i < 200; ++i) // フェードイン完了まで
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
    }

    ASSERT_TRUE (engine.isExcitationAudible());

    // デバイスが止まる → その間に Esc → 再オープン
    Access::stopDevice (engine);
    engine.emergencyStop();
    Access::prepare (engine, device);

    for (int i = 0; i < 20; ++i)
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
        EXPECT_FLOAT_EQ (rmsOf (a, 0), 0.0f) << "block " << i;
    }

    EXPECT_FALSE (engine.isExcitationAudible());
    EXPECT_TRUE (engine.consumeStoppedByDeviceRestart());

    // 停止を押していなくても、デバイスが止まったら自動では再開しない（安全側）
    engine.startExcitation();

    for (int i = 0; i < 200; ++i)
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
    }

    Access::stopDevice (engine);
    Access::prepare (engine, device);
    engine.kickUiWatchdog();
    Access::render2 (engine, a.data(), b.data(), (int) a.size());
    EXPECT_FLOAT_EQ (rmsOf (a, 0), 0.0f);
}

// issue #104: 鳴っている最中のルーティング切替は、旧chをフェードアウト → 新chを 0 からフェードイン
TEST (Audio, RoutingChangeWhileAudibleFadesInsteadOfJumping)
{
    using eeq::audio::AudioEngine;
    using Access = eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    TwoOutputTestDevice device;
    AudioEngine engine (nullptr);
    engine.setOutputRoutingMask (1); // ch1 だけ
    Access::prepare (engine, device);
    engine.setNoiseLevelDb (-20.0f);
    engine.startExcitation();

    std::vector<float> a (TwoOutputTestDevice::blockSize), b (TwoOutputTestDevice::blockSize);

    for (int i = 0; i < 200; ++i)
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
    }

    const auto steadyRms = rmsOf (a, 0);
    ASSERT_GT (steadyRms, 0.05);

    // ch2 へ切替
    engine.setOutputRoutingMask (2);
    std::vector<float> allA, allB;

    for (int i = 0; i < 200; ++i)
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
        allA.insert (allA.end(), a.begin(), a.end());
        allB.insert (allB.end(), b.begin(), b.end());
    }

    // ch2 の最初の 10 ms はまだ小さい（いきなりフルレベルにならない）
    const auto firstMsRms = [] (const std::vector<float>& v, size_t start, size_t count)
    {
        double sum = 0.0;
        for (size_t i = start; i < start + count; ++i)
            sum += (double) v[i] * v[i];
        return std::sqrt (sum / (double) count);
    };

    size_t firstNonZero = 0;
    while (firstNonZero < allB.size() && allB[firstNonZero] == 0.0f)
        ++firstNonZero;

    ASSERT_LT (firstNonZero, allB.size());
    EXPECT_LT (firstMsRms (allB, firstNonZero, 480), steadyRms * 0.2);

    // ch2 が鳴り始めた時点では ch1 はもう無音（同時に両方から出ない）
    for (size_t i = firstNonZero; i < allA.size(); ++i)
        ASSERT_EQ (allA[i], 0.0f) << i;

    // 最終的には ch2 だけが定常レベル
    EXPECT_NEAR (rmsOf (b, 0), steadyRms, steadyRms * 0.25);
    EXPECT_FLOAT_EQ (rmsOf (a, 0), 0.0f);
}

// issue #126: 64ch でもマスクの計算が未定義動作にならない
TEST (Audio, ChannelMaskHandles64Channels)
{
    using eeq::audio::AudioEngine;
    EXPECT_EQ (AudioEngine::channelMaskFor (0), 0ull);
    EXPECT_EQ (AudioEngine::channelMaskFor (2), 3ull);
    EXPECT_EQ (AudioEngine::channelMaskFor (63), 0x7fffffffffffffffull);
    EXPECT_EQ (AudioEngine::channelMaskFor (64), ~0ull);
    EXPECT_EQ (AudioEngine::channelMaskFor (128), ~0ull);
}

// S-8: 64ch 以上の指定で UB や ch0 への漏洩が起きない
TEST (Audio, SetOutputChannelOutsideRangeDoesNotLeakToChannelZero)
{
    eeq::audio::AudioEngine engine (nullptr);

    engine.setOutputChannel (1);
    EXPECT_EQ (engine.getOutputChannel(), 1);
    EXPECT_EQ (engine.getOutputRoutingMask(), 2ull);

    engine.setOutputChannel (64);
    EXPECT_EQ (engine.getOutputRoutingMask(), 0ull);
    EXPECT_NE (engine.getOutputChannel(), 0);

    engine.setOutputChannel (1000);
    EXPECT_EQ (engine.getOutputRoutingMask(), 0ull);

    engine.setOutputChannel (-5);
    EXPECT_EQ (engine.getOutputRoutingMask(), 0ull);

    engine.setOutputChannel (0);
    EXPECT_EQ (engine.getOutputRoutingMask(), 1ull);
}

// S-8: NaN / Inf の天井がそのまま保存されず、安全な範囲へクランプされる
TEST (Audio, SetOutputCeilingDbRejectsNonFiniteAndClamps)
{
    eeq::audio::AudioEngine engine (nullptr);

    engine.setOutputCeilingDb (std::numeric_limits<float>::quiet_NaN());
    auto ceiling = engine.getOutputCeilingDb();
    EXPECT_TRUE (std::isfinite (ceiling));
    EXPECT_GE (ceiling, -60.0f);
    EXPECT_LE (ceiling, 0.0f);

    engine.setOutputCeilingDb (std::numeric_limits<float>::infinity());
    ceiling = engine.getOutputCeilingDb();
    EXPECT_TRUE (std::isfinite (ceiling));
    EXPECT_GE (ceiling, -60.0f);
    EXPECT_LE (ceiling, 0.0f);

    engine.setOutputCeilingDb (12.0f);
    EXPECT_FLOAT_EQ (engine.getOutputCeilingDb(), 0.0f);

    engine.setOutputCeilingDb (-120.0f);
    EXPECT_FLOAT_EQ (engine.getOutputCeilingDb(), -60.0f);

    engine.setOutputCeilingDb (-6.0f);
    EXPECT_FLOAT_EQ (engine.getOutputCeilingDb(), -6.0f);
}

// S-4: 構成切替フェード中に緊急停止しても包絡が上向きにジャンプせず、
// 50 ms 以内に idle になる
TEST (Audio, EmergencyStopDuringSwitchFadeIsMonotonicAndQuick)
{
    using Engine = eeq::audio::AudioEngine;
    using Access = eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    TwoOutputTestDevice device;
    Engine engine (nullptr);
    Access::prepare (engine, device);
    engine.setOutputRoutingMask (1);
    engine.setExcitationSource (Engine::ExcitationSource::tone1k);
    engine.setNoiseLevelDb (-20.0f);
    engine.startExcitation();

    std::vector<float> a (TwoOutputTestDevice::blockSize), b (TwoOutputTestDevice::blockSize);

    for (int i = 0; i < 200; ++i)
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
    }

    ASSERT_TRUE (engine.isExcitationAudible());
    ASSERT_GT (rmsOf (a, 0), 0.01);

    // 構成切替を要求し、切替フェードの途中まで進める
    engine.setOutputRoutingMask (2);

    for (int i = 0; i < 3; ++i)
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
    }

    const auto beforeStopRms = rmsOf (a, 0) + rmsOf (b, 0);

    engine.emergencyStop();

    double previous = beforeStopRms;
    int samplesRendered = 0;
    bool reachedIdle = false;

    for (int i = 0; i < 100; ++i)
    {
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
        samplesRendered += (int) a.size();

        const auto current = rmsOf (a, 0) + rmsOf (b, 0);
        EXPECT_LE (current, previous * 1.05 + 1.0e-4) << "block " << i; // 上向きジャンプなし
        previous = current;

        if (engine.isExcitationIdle())
        {
            reachedIdle = true;
            break;
        }
    }

    EXPECT_TRUE (reachedIdle);
    EXPECT_LE (samplesRendered, (int) (Engine::emergencyFadeOutSeconds * TwoOutputTestDevice::sampleRate)
                                    + TwoOutputTestDevice::blockSize);
}

TEST (Audio, DualOutput12RoutesBothChannelsAndFormatsLabel)
{
    using Engine = eeq::audio::AudioEngine;
    using Access = eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    TwoOutputTestDevice device;
    Engine engine (nullptr);
    Access::prepare (engine, device);

    engine.setOutputDual12();
    EXPECT_TRUE (engine.isOutputDual12());
    EXPECT_EQ (engine.getOutputRoutingMask(), Engine::dualChannel12Mask);
    EXPECT_EQ (Engine::formatOutputChannels (engine.getOutputRoutingMask()), "ch1+2");

    engine.setExcitationSource (Engine::ExcitationSource::tone1k);
    engine.setNoiseLevelDb (-20.0f);
    engine.startExcitation();

    std::vector<float> a (TwoOutputTestDevice::blockSize), b (TwoOutputTestDevice::blockSize);
    for (int i = 0; i < 60; ++i)
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, a.data(), b.data(), (int) a.size());
    }

    EXPECT_GT (rmsOf (a, 0), 0.01);
    EXPECT_NEAR (rmsOf (a, 0), rmsOf (b, 0), 1.0e-5);
    for (size_t i = 0; i < a.size(); ++i)
        EXPECT_FLOAT_EQ (a[i], b[i]);
}

TEST (Audio, SplCalibrationStorePersistsPerInputDevice)
{
    const auto tempFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("eeq_spl_cal_test_" + juce::Uuid().toDashedString() + ".xml");
    juce::PropertiesFile::Options opts;
    opts.storageFormat = juce::PropertiesFile::storeAsXML;
    juce::PropertiesFile props (tempFile, opts);

    // 旧グローバルキーから一致するデバイスへだけ安全マイグレーション
    props.setValue ("inputDeviceName", "MR18");
    props.setValue ("splCalibrationOffsetDb", 117.96);
    props.setValue ("splCalibrationSavedAt", "2026-12-02 08:25");

    const auto mr18 = eeq::core::SplCalibrationStore::load (props, "MR18");
    EXPECT_TRUE (mr18.isCalibrated());
    EXPECT_NEAR (mr18.offsetDb, 117.96, 1.0e-4);

    // 別デバイス（内蔵マイク等）は未校正として扱われ、MR18 の校正値は流用されない
    const auto builtin = eeq::core::SplCalibrationStore::load (props, "MacBook Pro Mic");
    EXPECT_FALSE (builtin.isCalibrated());
    EXPECT_DOUBLE_EQ (builtin.offsetDb, 0.0);

    // 内蔵マイク用に別の値を保存しても MR18 とは独立に保持される
    eeq::core::SplCalibrationStore::save (props, "MacBook Pro Mic", 104.5, "2026-12-02 10:00");
    EXPECT_NEAR (eeq::core::SplCalibrationStore::load (props, "MacBook Pro Mic").offsetDb, 104.5, 1.0e-4);
    EXPECT_NEAR (eeq::core::SplCalibrationStore::load (props, "MR18").offsetDb, 117.96, 1.0e-4);

    // 内蔵マイクをクリアしても MR18 は残る
    eeq::core::SplCalibrationStore::clear (props, "MacBook Pro Mic");
    EXPECT_FALSE (eeq::core::SplCalibrationStore::load (props, "MacBook Pro Mic").isCalibrated());
    EXPECT_TRUE (eeq::core::SplCalibrationStore::load (props, "MR18").isCalibrated());

    tempFile.deleteFile();
}

} // namespace
