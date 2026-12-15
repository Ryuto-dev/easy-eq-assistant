#include <gtest/gtest.h>

#include <juce_dsp/juce_dsp.h>

#include "Core/DelayService.h"
#include "DSP/DelayEstimator.h"
#include "DSP/SweepGenerator.h"

#include <cmath>
#include <complex>
#include <random>
#include <vector>

namespace
{
// 分数遅延つきの信号を作る（線形補間）
std::vector<float> delayed (const std::vector<float>& reference, double delaySamples, float noiseLevel, unsigned seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> noise (-noiseLevel, noiseLevel);

    std::vector<float> result (reference.size(), 0.0f);

    for (size_t i = 0; i < reference.size(); ++i)
    {
        const auto pos = (double) i - delaySamples;

        if (pos < 0.0)
            continue;

        const auto i0 = (size_t) pos;
        const auto frac = pos - (double) i0;
        const auto i1 = std::min (i0 + 1, reference.size() - 1);
        result[i] = reference[i0] * (1.0f - (float) frac) + reference[i1] * (float) frac + noise (rng);
    }

    return result;
}

std::vector<float> makeExcitation (int count)
{
    // 遅延推定が決まるよう、広帯域の疑似ランダム信号を使う
    std::mt19937 rng { 12345 };
    std::uniform_real_distribution<float> dist (-1.0f, 1.0f);

    std::vector<float> signal ((size_t) count);

    for (auto& sample : signal)
        sample = dist (rng) * 0.5f;

    return signal;
}
} // namespace

TEST (DelayEstimator, RecoversIntegerDelay)
{
    const auto count = 16384;
    const auto reference = makeExcitation (count);
    const auto meas = delayed (reference, 37.0, 0.001f, 7);

    const auto result = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, false);

    EXPECT_TRUE (result.valid);
    EXPECT_NEAR (result.delaySamples, 37.0, 0.15);
}

TEST (DelayEstimator, RecoversDelayWithDcOffsets)
{
    constexpr int count = 16384;
    auto reference = makeExcitation (count);
    auto meas = delayed (reference, 53.0, 0.005f, 19);

    for (int i = 0; i < count; ++i)
    {
        reference[(size_t) i] += 0.35f;
        meas[(size_t) i] -= 0.20f;
    }

    const auto result = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, false);
    EXPECT_TRUE (result.valid);
    EXPECT_NEAR (result.delaySamples, 53.0, 0.2);
}

TEST (DelayEstimator, RecoversSubSampleDelay)
{
    const auto count = 16384;
    const auto reference = makeExcitation (count);
    const auto meas = delayed (reference, 137.5, 0.001f, 11);

    const auto result = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, false);

    EXPECT_TRUE (result.valid);
    EXPECT_NEAR (result.delaySamples, 137.5, 0.25);
}

TEST (DelayEstimator, WorksWithPhatAndNoise)
{
    const auto count = 16384;
    const auto reference = makeExcitation (count);
    const auto meas = delayed (reference, 64.0, 0.05f, 23);

    const auto result = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, true);

    EXPECT_TRUE (result.valid);
    EXPECT_NEAR (result.delaySamples, 64.0, 0.3);
}

TEST (DelayEstimator, NegativeDelayDetected)
{
    const auto count = 16384;
    const auto reference = makeExcitation (count);
    // Meas の方が 12 サンプル早い → ref = delayed(meas, 12)
    const auto meas = makeExcitation (count);
    const auto ref = delayed (meas, 12.0, 0.001f, 31);

    const auto result = eeq::dsp::estimateDelay (ref.data(), meas.data(), count, false);

    EXPECT_TRUE (result.valid);
    EXPECT_NEAR (result.delaySamples, -12.0, 0.2);
}

TEST (DelayEstimator, SilenceIsInvalid)
{
    const auto count = 4096;
    const std::vector<float> reference ((size_t) count, 0.0f);
    const std::vector<float> meas ((size_t) count, 0.0f);

    const auto result = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, false);

    EXPECT_FALSE (result.valid);
}

TEST (DelayEstimator, PeakToSidelobeRatioReported)
{
    const auto count = 16384;
    const auto reference = makeExcitation (count);
    const auto meas = delayed (reference, 100.0, 0.001f, 99);

    const auto result = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, false);

    EXPECT_TRUE (result.valid);
    EXPECT_GT (result.peakToSidelobe, 10.0); // クリーンな信号ならサイドローブは十分低い
}

TEST (DelayEstimator, MinConfidenceCannotBypassNoiseRejection)
{
    // 純粋なノイズ同士の相関は低く、呼び出し側の閾値を下げても安全条件で棄却する
    const auto count = 4096;
    std::mt19937 rng1 (1), rng2 (2);
    std::uniform_real_distribution<float> dist (-1.0f, 1.0f);

    std::vector<float> noise1 ((size_t) count), noise2 ((size_t) count);
    for (size_t i = 0; i < (size_t) count; ++i)
    {
        noise1[i] = dist (rng1) * 0.1f;
        noise2[i] = dist (rng2) * 0.1f;
    }

    // ノイズ同士の相関は低い（confidence ≈ 1）
    const auto resultNoise = eeq::dsp::estimateDelay (noise1.data(), noise2.data(), count, false);

    // 閾値 5.0 では invalid になる
    EXPECT_FALSE (resultNoise.valid);

    // 呼び出し側が閾値を下げても、無相関ノイズを有効な遅延として扱わない
    const auto resultLowThresh = eeq::dsp::estimateDelay (noise1.data(), noise2.data(), count, false, 0.5);
    EXPECT_FALSE (resultLowThresh.valid);
}

TEST (DelayEstimator, RejectsUncorrelatedNoiseAtMeasurementSize)
{
    constexpr int count = 32768;

    for (unsigned seed = 0; seed < 20; ++seed)
    {
        std::mt19937 rng1 (1000u + seed), rng2 (2000u + seed);
        std::uniform_real_distribution<float> dist (-0.5f, 0.5f);
        std::vector<float> ref ((size_t) count), meas ((size_t) count);

        for (int i = 0; i < count; ++i)
        {
            ref[(size_t) i] = dist (rng1);
            meas[(size_t) i] = dist (rng2);
        }

        const auto result = eeq::dsp::estimateDelay (ref.data(), meas.data(), count, false);
        EXPECT_FALSE (result.valid) << "seed=" << seed << ", confidence=" << result.confidence
                                    << ", peakToSidelobe=" << result.peakToSidelobe;
    }
}

TEST (DelayEstimator, ConstantSignalIsInvalidEvenWithLowThreshold)
{
    constexpr int count = 4096;
    const std::vector<float> ref ((size_t) count, 0.35f);
    const std::vector<float> meas ((size_t) count, -0.20f);

    const auto result = eeq::dsp::estimateDelay (ref.data(), meas.data(), count, false, 0.5);
    EXPECT_FALSE (result.valid);
}

TEST (DelayEstimator, PhatImprovesPeakSharpness)
{
    const auto count = 16384;
    const auto reference = makeExcitation (count);
    const auto meas = delayed (reference, 200.0, 0.05f, 17);

    const auto resultNormal = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, false);
    const auto resultPhat = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, true);

    EXPECT_TRUE (resultPhat.valid);
    // PHAT はピークを鋭くするため peakToSidelobe が向上することが多い
    EXPECT_GE (resultPhat.peakToSidelobe, resultNormal.peakToSidelobe * 0.8);
}

namespace
{
// 周波数領域で厳密な分数遅延（循環）をかける: X(k)·e^{−j2πkd/N}。Nyquist bin は 0 にする
std::vector<float> circularFractionalDelay (const std::vector<float>& input, double delaySamples)
{
    const auto n = (int) input.size();
    int order = 0;

    while ((1 << order) < n)
        ++order;

    juce::dsp::FFT fft (order);
    std::vector<float> buffer ((size_t) n * 2, 0.0f);
    std::copy (input.begin(), input.end(), buffer.begin());
    fft.performRealOnlyForwardTransform (buffer.data(), true);

    for (int k = 0; k <= n / 2; ++k)
    {
        const std::complex<double> x (buffer[(size_t) k * 2], buffer[(size_t) k * 2 + 1]);
        const auto phase = -2.0 * juce::MathConstants<double>::pi * (double) k * delaySamples / (double) n;
        const auto y = k == n / 2 ? std::complex<double> (0.0, 0.0) : x * std::polar (1.0, phase);
        buffer[(size_t) k * 2] = (float) y.real();
        buffer[(size_t) k * 2 + 1] = (float) y.imag();
    }

    for (int k = n / 2 + 1; k < n; ++k)
    {
        buffer[(size_t) k * 2] = buffer[(size_t) (n - k) * 2];
        buffer[(size_t) k * 2 + 1] = -buffer[(size_t) (n - k) * 2 + 1];
    }

    fft.performRealOnlyInverseTransform (buffer.data());
    return { buffer.begin(), buffer.begin() + n };
}
} // namespace

// #118: 相関（PHAT では sinc 形）の小数部を、符号付きの値で補間する。
// |r| に放物線補間していた旧実装は、真の 0.3 に対して 0.074（誤差 0.23 サンプル）だった
TEST (DelayEstimator, RecoversFractionalDelaysAsymmetric)
{
    constexpr int count = 16384;
    const auto reference = makeExcitation (count);

    for (const auto fraction : { 0.1, 0.3, 0.7 })
    {
        const auto trueDelay = 100.0 + fraction;
        const auto meas = circularFractionalDelay (reference, trueDelay);

        for (const auto phat : { true, false })
        {
            const auto result = eeq::dsp::estimateDelay (reference.data(), meas.data(), count, phat);

            EXPECT_TRUE (result.valid);
            EXPECT_NEAR (result.delaySamples, trueDelay, 0.02) << "fraction=" << fraction << " phat=" << phat;
        }
    }
}

// 負のピーク（極性反転）でも符号を反転して同じ精度で補間する
TEST (DelayEstimator, SubsamplePeakOffsetHandlesNegativePeak)
{
    constexpr int size = 256;
    constexpr double pi = juce::MathConstants<double>::pi;

    for (const auto fraction : { 0.1, 0.3, -0.3 })
    {
        for (const auto polarity : { 1.0, -1.0 })
        {
            std::vector<float> data ((size_t) size);

            for (int i = 0; i < size; ++i)
            {
                const auto x = (double) (i - 50) - fraction;
                data[(size_t) i] = (float) (polarity * (std::abs (x) < 1e-12 ? 1.0 : std::sin (pi * x) / (pi * x)));
            }

            const auto offset = eeq::dsp::subsamplePeakOffset (data.data(), size, 50);
            EXPECT_NEAR (offset, fraction, 0.01) << "fraction=" << fraction << " polarity=" << polarity;
        }
    }
}

TEST (DelayEstimator, PhatFindsTheTrueDelayInsideASweep)
{
    // 10 秒のログスイープの途中を 32768 サンプルで切り出す（狭帯域）。矩形窓のままだと端の段差の漏れが
    // ゼロラグで一致し、PHAT が 0 サンプルを返していた（実機: 真の遅延 2000 に対して 0）
    const auto sweep = eeq::dsp::LogSweepGenerator::generate (48000.0, 10.0, 20.0, 20000.0, 1.0f);
    constexpr int window = 32768;
    constexpr int delay = 2000;
    std::mt19937 rng (11);
    std::normal_distribution<float> noise (0.0f, 0.002f);

    for (const auto startSecond : { 1.5, 4.0, 6.0, 8.0 })
    {
        const auto start = (int) (startSecond * 48000.0);
        std::vector<float> ref (window), meas (window);

        for (int i = 0; i < window; ++i)
        {
            ref[(size_t) i] = 0.1f * sweep[(size_t) (start + i)];
            meas[(size_t) i] = 0.03f * sweep[(size_t) (start + i - delay)] + 0.01f + noise (rng);
        }

        const auto e = eeq::dsp::estimateDelay (ref.data(), meas.data(), window, true, 1.0);

        // 1.5 秒（約 60 Hz）は周期が長く相関の山が鈍いので精度は問わない。ゼロラグに張り付かないことだけ見る
        if (startSecond < 2.0)
            EXPECT_GT (std::abs (e.delaySamples), 100.0) << "sweep window at " << startSecond << " s";
        else
            EXPECT_NEAR (e.delaySamples, (double) delay, 2.0) << "sweep window at " << startSecond << " s";
    }
}

namespace
{
// ループバック相当の周波数応答フレームを作る（検証帯域 200 Hz〜5 kHz にリップルを乗せる）
eeq::dsp::SpectrumFrame makeLoopbackFrame (float coherenceValue, float amplitudeRippleDb, float measPowerDb)
{
    eeq::dsp::SpectrumFrame frame;
    frame.fftSize = 4096;
    frame.sampleRate = 48000.0;
    frame.averages = 8;

    const auto bins = (size_t) (frame.fftSize / 2 + 1);
    frame.transfer.assign (bins, { 1.0f, 0.0f });
    frame.magnitudeDb.assign (bins, 0.0f);
    frame.phaseDeg.assign (bins, 0.0f);
    frame.coherence.assign (bins, coherenceValue);
    frame.refPowerDb.assign (bins, measPowerDb);
    frame.measPowerDb.assign (bins, measPowerDb);

    const auto binWidth = frame.sampleRate / (double) frame.fftSize;

    for (size_t k = 0; k < bins; ++k)
    {
        const auto frequency = (double) k * binWidth;

        if (frequency >= 200.0 && frequency <= 5000.0)
            frame.magnitudeDb[k] = amplitudeRippleDb * std::sin ((float) k * 0.3f);
    }

    return frame;
}
} // namespace

// H-4: 安価なオーディオインターフェースでも通るよう検証を緩和する
// （200 Hz〜5 kHz、コヒーレンス ≥ 0.90 が 80% 以上、振幅レンジ ≤ 12 dB）。
// 部屋の音が入った測定は従来どおり不合格になる。
TEST (DelayService, ValidateLoopbackAcceptsBudgetInterfaceAndRejectsRoom)
{
    EXPECT_EQ (eeq::core::DelayService::loopbackRequiredAverages (16), 16);
    EXPECT_EQ (eeq::core::DelayService::loopbackRequiredAverages (2), 4);

    // コヒーレンス 0.92（旧 0.95 基準では落ちる）・振幅 ±5 dB（旧 ±3 dB 基準では落ちる）でも合格
    const auto budgetInterface = makeLoopbackFrame (0.92f, 5.0f, -20.0f);
    EXPECT_TRUE (eeq::core::DelayService::validateLoopbackFrame (budgetInterface, 8).isEmpty());

    // 部屋の音（低コヒーレンス）は不合格
    const auto room = makeLoopbackFrame (0.60f, 5.0f, -20.0f);
    EXPECT_FALSE (eeq::core::DelayService::validateLoopbackFrame (room, 8).isEmpty());

    // 振幅レンジが ±6 dB を超えるものは不合格（±8 dB → 16 dB）
    const auto notFlat = makeLoopbackFrame (0.95f, 8.0f, -20.0f);
    EXPECT_FALSE (eeq::core::DelayService::validateLoopbackFrame (notFlat, 8).isEmpty());
}

// W5-1 / #163: 往復遅延 2400 サンプルの純電気系で、仮遅延（frame.refDelaySamples = D_hw）を
// 合わせた検証が合格し、合算した往復遅延が 2400 ± 0.1 サンプルとして復元できること
TEST (DelayService, LoopbackRangingCompensatesHardwareRoundtrip)
{
    constexpr int fftSize = 16384;
    constexpr double sampleRate = 48000.0;
    constexpr double roundtripSamples = 2400.0;

    const auto reference = makeExcitation (fftSize * 24);
    const auto meas = delayed (reference, roundtripSamples, 0.0005f, 41);

    // MeasurementEngine の仮遅延適用（Ref を D_hw 遅らせてから平均）を模擬する
    std::vector<float> delayedRef (reference.size(), 0.0f);

    for (size_t i = (size_t) std::lround (roundtripSamples); i < reference.size(); ++i)
        delayedRef[i] = reference[i - (size_t) std::lround (roundtripSamples)];

    eeq::dsp::TransferFunctionAccumulator accumulator;
    accumulator.configure (fftSize, sampleRate, { eeq::dsp::AveragingConfig::Mode::cumulative, 256 },
                           juce::dsp::WindowingFunction<float>::hann);

    for (int offset = 0; offset + fftSize <= (int) reference.size(); offset += fftSize / 2)
        accumulator.feedSamples (delayedRef.data() + offset, meas.data() + offset, fftSize);

    eeq::dsp::SpectrumFrame frame;
    accumulator.copyResult (frame);
    frame.refDelaySamples = roundtripSamples; // 仮遅延として適用した量（= 推定した D_hw）

    ASSERT_GT (frame.averages, 8);
    EXPECT_TRUE (eeq::core::DelayService::validateLoopbackFrame (frame, 8).isEmpty());

    // 生の Ref/Meas から測った全体の往復遅延から、frame.refDelaySamples を差し引いた残差を合算する
    const auto estimate = eeq::dsp::estimateDelay (reference.data() + fftSize, meas.data() + fftSize,
                                                   fftSize, true, 1.0);
    ASSERT_TRUE (estimate.valid);

    const auto residual = std::max (0.0, estimate.delaySamples - frame.refDelaySamples);
    EXPECT_NEAR (frame.refDelaySamples + residual, roundtripSamples, 0.1);
}

// W5-1: 実部屋相当（拡散残響でコヒーレンスが低い）フレームは不合格のまま。
// 詳細版は実測の中央値 γ² と帯域レンジを診断用に返すこと
TEST (DelayService, ValidateLoopbackDetailedRejectsDiffuseRoomAndReportsMetrics)
{
    const auto room = makeLoopbackFrame (0.45f, 6.0f, -20.0f);
    const auto detail = eeq::core::DelayService::validateLoopbackFrameDetailed (room, 8);

    EXPECT_FALSE (detail.error.isEmpty());
    EXPECT_NEAR (detail.medianCoherence, 0.45, 0.01);
    EXPECT_NEAR (detail.bandRangeDb, 12.0f, 0.5f); // ±6 dB のリップル → 約 12 dB
    EXPECT_EQ (detail.averages, 8);
    EXPECT_EQ (detail.requiredAverages, 8);
    EXPECT_GT (detail.bandHighHz, detail.bandLowHz);

    // 合格フレームでは error が空で、中央値 γ² が高い
    const auto loopback = makeLoopbackFrame (0.95f, 2.0f, -20.0f);
    const auto okDetail = eeq::core::DelayService::validateLoopbackFrameDetailed (loopback, 8);
    EXPECT_TRUE (okDetail.error.isEmpty());
    EXPECT_GT (okDetail.medianCoherence, 0.9);
    EXPECT_LT (okDetail.bandRangeDb, 6.0f);
}

// #184-1: 無音判定は時間領域の実効レベル（measRmsDb）を優先する。
// FFT スケールの measPowerDb が -40 dB でも、真の入力レベルが -80 dBFS なら無音として不合格
TEST (DelayService, SilenceCheckPrefersTimeDomainRmsOverFftScalePower)
{
    auto silentInput = makeLoopbackFrame (0.95f, 2.0f, -40.0f); // FFT スケールのパワーは -40 dB
    silentInput.hasMeasRmsDb = true;
    silentInput.measRmsDb = -80.0f; // 時間領域の真の実効入力レベルは無音

    const auto detail = eeq::core::DelayService::validateLoopbackFrameDetailed (silentInput, 8);

    EXPECT_FALSE (detail.error.isEmpty());
    EXPECT_TRUE (detail.error.contains (juce::String (u8"信号がありません")))
        << detail.error.toRawUTF8();
    EXPECT_FLOAT_EQ (detail.bestMeasPowerDb, -80.0f);

    // hasMeasRmsDb が立っていない旧形式のフレームは従来どおり measPowerDb へフォールバックする
    auto legacyFrame = makeLoopbackFrame (0.95f, 2.0f, -40.0f);
    EXPECT_FALSE (legacyFrame.hasMeasRmsDb);

    const auto legacyDetail = eeq::core::DelayService::validateLoopbackFrameDetailed (legacyFrame, 8);
    EXPECT_TRUE (legacyDetail.error.isEmpty());
    EXPECT_FLOAT_EQ (legacyDetail.bestMeasPowerDb, -40.0f);
}

// #184-2: 低コヒーレンス時のエラー文言は「通常測定を止めてから」のような誤断定ではなく、
// 実際の原因切り分け候補（ケーブル接続・入力ch・周囲音・クロック差・S/N）を案内する
TEST (DelayService, LowCoherenceLoopbackErrorGuidesCauseIsolation)
{
    const auto room = makeLoopbackFrame (0.60f, 5.0f, -20.0f);
    const auto detail = eeq::core::DelayService::validateLoopbackFrameDetailed (room, 8);

    EXPECT_FALSE (detail.error.isEmpty());
    EXPECT_FALSE (detail.error.contains (juce::String (u8"通常測定を止めて")))
        << detail.error.toRawUTF8();
    EXPECT_TRUE (detail.error.contains (juce::String (u8"ケーブル"))) << detail.error.toRawUTF8();
    EXPECT_TRUE (detail.error.contains (juce::String (u8"入力ch"))) << detail.error.toRawUTF8();
    EXPECT_TRUE (detail.error.contains (juce::String (u8"周囲音"))) << detail.error.toRawUTF8();
    EXPECT_TRUE (detail.error.contains (juce::String (u8"クロック"))) << detail.error.toRawUTF8();
}

// H-1: 内部参照でループバック補正が無いとき、OS 申告値（バッファ込みの安全側値）を
// 差し引いて距離を過小／負にしない。距離は確定せず、注意フラグを立てる。
TEST (DelayService, DecomposeInternalRefWithoutLoopbackFlagsUncertainInsteadOfNegativeDistance)
{
    constexpr double sampleRate = 48000.0;

    // 測定値 2400 サンプル（50 ms）に対し OS 申告 4800 サンプル（100 ms）。
    // 旧実装は 50 − 100 を 0 に丸めて距離 0 m と表示していた
    const auto decomposition = eeq::core::DelayService::decomposeDelay (
        2400.0, sampleRate, 20.0, /*internalRef*/ true, /*loopbackActiveAndEnabled*/ false,
        /*loopbackRoundtripSamples*/ 0.0, /*reportedOsRoundtripSamples*/ 4800);

    EXPECT_TRUE (decomposition.osLatencyUncertain);
    EXPECT_FALSE (decomposition.hasMeasuredLoopback);
    EXPECT_NEAR (decomposition.totalMs, 50.0, 1.0e-9);
    EXPECT_NEAR (decomposition.systemMs, 100.0, 1.0e-9); // 参考値としてのみ保持
    EXPECT_DOUBLE_EQ (decomposition.acousticMs, 0.0);
    EXPECT_DOUBLE_EQ (decomposition.distanceMetres, 0.0);
}

// P1-3: ループバック校正があるときは、実測の往復遅延だけを差し引く（OS 申告値は使わない）
TEST (DelayService, DecomposeInternalRefWithLoopbackSubtractsMeasuredRoundtrip)
{
    constexpr double sampleRate = 48000.0;

    const auto decomposition = eeq::core::DelayService::decomposeDelay (
        7200.0, sampleRate, 20.0, /*internalRef*/ true, /*loopbackActiveAndEnabled*/ true,
        /*loopbackRoundtripSamples*/ 2400.0, /*reportedOsRoundtripSamples*/ 999999);

    EXPECT_TRUE (decomposition.hasMeasuredLoopback);
    EXPECT_FALSE (decomposition.osLatencyUncertain);
    EXPECT_NEAR (decomposition.totalMs, 150.0, 1.0e-9);
    EXPECT_NEAR (decomposition.systemMs, 50.0, 1.0e-9);
    EXPECT_NEAR (decomposition.acousticMs, 100.0, 1.0e-9);
    // 20 ℃ の音速 343.42 m/s × 0.1 s
    EXPECT_NEAR (decomposition.distanceMetres, 34.342, 0.01);
}
