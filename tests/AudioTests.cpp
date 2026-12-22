#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <vector>

#include <juce_dsp/juce_dsp.h>

#include "Audio/AudioEngine.h"
#include "Audio/PinkNoiseGenerator.h"
#include "Audio/ProgramNoiseGenerator.h"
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

TEST (Audio, UiWatchdogReservesFadeAndOneAudioBlockWithin3Seconds)
{
    using eeq::audio::AudioEngine;

    // W5-4 / A-9: 0.5 s は macOS の WAV 選択ダイアログ等で誤発動したため 3.0 s に延長した
    EXPECT_DOUBLE_EQ (AudioEngine::uiWatchdogSilenceBudgetSeconds, 3.0);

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

        // 3 s 予算ぶんハートビートを送らずにレンダーし続けると停止する
        // （8192 サンプル @44100 Hz ≒ 185.8 ms/ブロック。17 ブロック ≒ 3.16 s）
        for (int i = 0; i < 17; ++i)
            render();

        EXPECT_TRUE (engine.consumeUiWatchdogStop());
        EXPECT_FALSE (engine.isExcitationAudible());
        EXPECT_FLOAT_EQ (output.back(), 0.0f);

        engine.kickUiWatchdog();
        render();
        EXPECT_FLOAT_EQ (rmsOf (output, 0), 0.0f);
        EXPECT_FALSE (engine.consumeUiWatchdogStop());
    }
}

// W5-4 / A-9: 2.5 s 程度の UI 遅延（WAV 選択ダイアログ等）では誤停止せず、
// 3.0 s を超える停止が続いたときだけ UI watchdog が励起を止める
TEST (Audio, UiWatchdogToleratesTwoAndHalfSecondStallButStopsAfterThreeSeconds)
{
    using eeq::audio::AudioEngine;
    using eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    WatchdogTestDevice device;
    std::vector<float> output (WatchdogTestDevice::blockSize);

    AudioEngine engine (nullptr);
    AudioEngineCallbackTestAccess::prepare (engine, device);
    engine.setNoiseLevelDb (-20.0f);
    engine.startExcitation();

    const auto render = [&]
    { AudioEngineCallbackTestAccess::render (engine, output.data(), (int) output.size()); };

    // 2.5 s 未満（13 ブロック ≒ 2.41 s）ハートビートを送らなくても止まらない
    for (int i = 0; i < 13; ++i)
        render();

    EXPECT_FALSE (engine.consumeUiWatchdogStop());
    EXPECT_TRUE (engine.isExcitationAudible());

    // ここで UI タイマーが復帰し、さらに 3.0 s 超（17 ブロック ≒ 3.16 s）停止したら止まる
    engine.kickUiWatchdog();
    render();
    EXPECT_FALSE (engine.consumeUiWatchdogStop());

    for (int i = 0; i < 17; ++i)
        render();

    EXPECT_TRUE (engine.consumeUiWatchdogStop());
    EXPECT_FALSE (engine.isExcitationAudible());
    EXPECT_TRUE (engine.isExcitationIdle());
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

// W6-3 / A-5: ピンクノイズ発振中に setSweep() を呼んでも、フェードアウト中は
// appliedSource が sweep にならず、スイープ開始世代も増えない
TEST (Audio, SetSweepDuringPinkFadeOutDoesNotAdvanceSweepStartGeneration)
{
    using Engine = eeq::audio::AudioEngine;
    using Access = eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    TwoOutputTestDevice device;
    Engine engine (nullptr);
    Access::prepare (engine, device);
    engine.setOutputRoutingMask (1);
    engine.setNoiseLevelDb (-20.0f);
    engine.startExcitation();

    std::vector<float> a (TwoOutputTestDevice::blockSize), b (TwoOutputTestDevice::blockSize);
    const auto render = [&] { Access::render2 (engine, a.data(), b.data(), (int) a.size()); };

    for (int i = 0; i < 200; ++i) // フェードイン完了まで
    {
        engine.kickUiWatchdog();
        render();
    }

    ASSERT_TRUE (engine.isExcitationAudible());
    ASSERT_EQ (engine.getAppliedExcitationSource(), Engine::ExcitationSource::pinkNoise);
    const auto generationBefore = engine.getSweepStartGeneration();

    auto sweep = eeq::dsp::LogSweepGenerator::generate (TwoOutputTestDevice::sampleRate,
                                                        4.0, 20.0, 20000.0, 1.0f);
    engine.setSweep (std::move (sweep));

    // フェードアウト中（0.15 s = 28 ブロック）は実効ソースがまだピンクのままで、世代も増えない
    for (int i = 0; i < 10; ++i)
        render();

    EXPECT_EQ (engine.getAppliedExcitationSource(), Engine::ExcitationSource::pinkNoise);
    EXPECT_EQ (engine.getSweepStartGeneration(), generationBefore);
    EXPECT_FALSE (engine.isExcitationIdle()); // まだフェードアウト中

    // フェードアウトが終わって idle になると実効ソースは sweep へ確定するが、
    // まだ再生は始まっていないので世代は増えない
    for (int i = 0; i < 120; ++i)
        render();

    EXPECT_EQ (engine.getAppliedExcitationSource(), Engine::ExcitationSource::sweep);
    EXPECT_EQ (engine.getSweepStartGeneration(), generationBefore);
    EXPECT_TRUE (engine.isExcitationIdle());

    // 実際に鳴らし始めたときにだけ世代が進む
    engine.kickUiWatchdog();
    engine.startExcitation();
    render();

    EXPECT_EQ (engine.getAppliedExcitationSource(), Engine::ExcitationSource::sweep);
    EXPECT_EQ (engine.getSweepStartGeneration(), generationBefore + 1);
    EXPECT_TRUE (engine.isExcitationAudible());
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

// W6-4 / A-12: 集約デバイス除外前の既定インデックスを除外後の添字に使わず、
// 名前でフォールバック先を解決する。仮想無音ケーブルは他に物理デバイスがあれば後回し
TEST (Audio, SelectFallbackDeviceNameAvoidsAggregateIndexShiftAndVirtualDevices)
{
    using Engine = eeq::audio::AudioEngine;

    EXPECT_TRUE (Engine::isVirtualSilentDeviceName ("VB-Cable"));
    EXPECT_TRUE (Engine::isVirtualSilentDeviceName ("BlackHole 2ch"));
    EXPECT_TRUE (Engine::isVirtualSilentDeviceName ("Loopback Audio"));
    EXPECT_TRUE (Engine::isVirtualSilentDeviceName ("EShareAudio"));
    EXPECT_TRUE (Engine::isVirtualSilentDeviceName ("Soundflower (2ch)"));
    EXPECT_FALSE (Engine::isVirtualSilentDeviceName ("MR18"));
    EXPECT_FALSE (Engine::isVirtualSilentDeviceName ("MacBook Proのマイク"));

    // 集約デバイスが既定インデックスの位置にある。名前で照合しないと除外後の添字がずれる
    {
        const juce::StringArray raw { "VB-Cable", "EasyEQ I/O 4", "MR18" };
        const juce::StringArray physical { "VB-Cable", "MR18" };
        EXPECT_EQ (Engine::selectFallbackDeviceName (raw, 1, physical), "MR18");
    }

    // 既定インデックスが指す物理デバイスを、除外で位置がずれても名前で追従する
    // （旧実装は physical[1] = "VB-Cable" を選んでしまう）
    {
        const juce::StringArray raw { "EasyEQ I/O 4", "MR18", "VB-Cable" };
        const juce::StringArray physical { "MR18", "VB-Cable" };
        EXPECT_EQ (Engine::selectFallbackDeviceName (raw, 1, physical), "MR18");
    }

    // システム既定が仮想無音ケーブルでも、物理デバイスがあればそちらを選ぶ
    {
        const juce::StringArray raw { "VB-Cable", "MR18" };
        const juce::StringArray physical { "VB-Cable", "MR18" };
        EXPECT_EQ (Engine::selectFallbackDeviceName (raw, 0, physical), "MR18");
    }

    // 既定が物理デバイスならそのまま
    {
        const juce::StringArray raw { "MR18", "EasyEQ I/O 4" };
        const juce::StringArray physical { "MR18" };
        EXPECT_EQ (Engine::selectFallbackDeviceName (raw, 0, physical), "MR18");
    }

    // 物理デバイスが無く仮想デバイスだけなら、システム既定（先頭）へ妥協する
    {
        const juce::StringArray raw { "VB-Cable", "BlackHole 2ch" };
        const juce::StringArray physical { "VB-Cable", "BlackHole 2ch" };
        EXPECT_EQ (Engine::selectFallbackDeviceName (raw, 0, physical), "VB-Cable");
        EXPECT_EQ (Engine::selectFallbackDeviceName (raw, 5, physical), "VB-Cable");
    }

    // 一覧が空なら空文字
    EXPECT_TRUE (Engine::selectFallbackDeviceName (juce::StringArray(), 0, juce::StringArray()).isEmpty());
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

// M-3 / P0-4: テスト中だけの一時天井は保存されず、ベースラインの天井だけが永続化される
TEST (Audio, TemporaryCeilingIsNotPersistedBySaveSettings)
{
    const auto tempFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("eeq_temp_ceiling_test_" + juce::Uuid().toDashedString() + ".xml");
    juce::PropertiesFile::Options opts;
    opts.storageFormat = juce::PropertiesFile::storeAsXML;
    juce::PropertiesFile props (tempFile, opts);

    {
        eeq::audio::AudioEngine engine (&props);
        engine.setOutputCeilingDb (-9.0f);
        engine.setTemporaryOutputCeilingDb (-3.0f);

        // 有効な天井は一時天井が優先される
        EXPECT_TRUE (engine.hasTemporaryOutputCeiling());
        EXPECT_FLOAT_EQ (engine.getOutputCeilingDb(), -3.0f);

        // 保存はベースラインのみ（一時天井は書き込まれない）
        engine.saveSettings();
        EXPECT_NEAR (props.getDoubleValue ("outputCeilingDb", 999.0), -9.0, 1.0e-6);

        engine.clearTemporaryOutputCeilingDb();
        EXPECT_FALSE (engine.hasTemporaryOutputCeiling());
        EXPECT_FLOAT_EQ (engine.getOutputCeilingDb(), -9.0f);
    }

    tempFile.deleteFile();
}

// C-2: 天井からクレストファクタぶん下げた安全レベルを返し、-60 dBFS を下回らない
TEST (Audio, MaxSafeNoiseLevelRespectsCeilingAndCrest)
{
    using Engine = eeq::audio::AudioEngine;
    constexpr auto crest = Engine::excitationCrestDb;

    EXPECT_NEAR (Engine::maxSafeNoiseLevelDbForCeiling (0.0f), -crest, 1.0e-5);
    EXPECT_NEAR (Engine::maxSafeNoiseLevelDbForCeiling (-6.0f), -6.0f - crest, 1.0e-5);
    EXPECT_FLOAT_EQ (Engine::maxSafeNoiseLevelDbForCeiling (-60.0f), -60.0f);
    EXPECT_FLOAT_EQ (Engine::maxSafeNoiseLevelDbForCeiling (-120.0f), -60.0f);
}

// M-1: デバイスが無い/停止しているときは、エラーが滞留していなくても
// 発振状態（noiseState）を idle に戻し、UI に「発振中」を残さない
TEST (Audio, DeviceErrorWithoutRunningDeviceClearsAudibleState)
{
    using Engine = eeq::audio::AudioEngine;
    using Access = eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    WatchdogTestDevice device; // isPlaying() == false / deviceManager には未登録
    Engine engine (nullptr);
    Access::prepare (engine, device);
    engine.setNoiseLevelDb (-20.0f);
    engine.startExcitation();

    std::vector<float> output (WatchdogTestDevice::blockSize);

    for (int i = 0; i < 3; ++i) // フェードインを完了させる
    {
        engine.kickUiWatchdog();
        Access::render (engine, output.data(), (int) output.size());
    }

    ASSERT_TRUE (engine.isExcitationAudible());

    juce::String message;
    EXPECT_FALSE (engine.consumeDeviceError (message)); // エラー自体は無い
    EXPECT_FALSE (engine.isExcitationAudible());
    EXPECT_TRUE (engine.isExcitationIdle());
}

// #187 残件: THD テスト等が setSweep() を呼んでも、ロード済みの WAV バッファが上書き消失しないこと
TEST (Audio, SetSweepPreservesPreviouslyLoadedWavBuffer)
{
    using Engine = eeq::audio::AudioEngine;
    using Access = eeq::audio::AudioEngineCallbackTestAccess;

    juce::ScopedJuceInitialiser_GUI juceInit;
    TwoOutputTestDevice device;
    Engine engine (nullptr);
    Access::prepare (engine, device);

    std::vector<float> wavSamples (1024, 0.25f);
    engine.publishWavExcitation (std::move (wavSamples), "test.wav");
    ASSERT_EQ (engine.getExcitationSource(), Engine::ExcitationSource::wavFile);
    ASSERT_EQ (engine.getExcitationLengthSamples(), 1024);

    std::vector<float> sweepSamples (4096, 0.5f);
    engine.setSweep (std::move (sweepSamples));
    ASSERT_EQ (engine.getExcitationSource(), Engine::ExcitationSource::sweep);
    ASSERT_EQ (engine.getExcitationLengthSamples(), 4096);

    // WAV に戻しても元の 1024 サンプル・0.25f 振幅が保たれている
    engine.setExcitationSource (Engine::ExcitationSource::wavFile);
    EXPECT_EQ (engine.getExcitationLengthSamples(), 1024);

    engine.setNoiseLevelDb (0.0f);
    engine.setOutputRoutingMask (1);
    engine.startExcitation();

    std::vector<float> outA (TwoOutputTestDevice::blockSize), outB (TwoOutputTestDevice::blockSize);
    float peak = 0.0f;
    for (int i = 0; i < 64; ++i)
    {
        engine.kickUiWatchdog();
        Access::render2 (engine, outA.data(), outB.data(), (int) outA.size());
        for (float s : outA)
            peak = std::max (peak, std::abs (s));
    }
    EXPECT_NEAR (peak, 0.25f, 0.03f);
}

TEST (Audio, ProgramNoiseAndMNoiseAreUnitRmsAndSafe)
{
    using Engine = eeq::audio::AudioEngine;
    EXPECT_FLOAT_EQ (Engine::maxSafeNoiseLevelDbForCeiling (0.0f, Engine::ExcitationSource::mNoise), -18.0f);
    EXPECT_FLOAT_EQ (Engine::rmsNormaliseFor (Engine::ExcitationSource::mNoise), 1.0f);
    EXPECT_FLOAT_EQ (Engine::rmsNormaliseFor (Engine::ExcitationSource::iecProgramNoise), 1.0f);

    for (const double fs : { 44100.0, 48000.0, 96000.0 })
    {
        const int count = std::max (1 << 18, (int) std::lround (fs * 8.0));
        eeq::audio::IecProgramNoiseGenerator iec;
        iec.prepare (fs);
        std::vector<float> iecBuf ((size_t) count);
        for (int i = 0; i < count; ++i)
        {
            const float s = iec.nextSample();
            ASSERT_TRUE (std::isfinite (s));
            iecBuf[(size_t) i] = s;
        }
        EXPECT_NEAR (rmsOf (iecBuf, 4096), 1.0, 0.12) << "fs=" << fs;

        eeq::audio::MNoiseGenerator mn;
        mn.prepare (fs);
        std::vector<float> mnBuf ((size_t) count);
        float peak = 0.0f;
        for (int i = 0; i < count; ++i)
        {
            const float s = mn.nextSample();
            ASSERT_TRUE (std::isfinite (s));
            mnBuf[(size_t) i] = s;
            peak = std::max (peak, std::abs (s));
        }
        const double mnRms = rmsOf (mnBuf, 4096);
        EXPECT_NEAR (mnRms, 1.0, 0.12) << "fs=" << fs;
        const double crestDb = 20.0 * std::log10 ((double) peak / std::max (mnRms, 1.0e-9));
        EXPECT_GE (crestDb, 15.0) << "fs=" << fs;
    }
}

} // namespace
