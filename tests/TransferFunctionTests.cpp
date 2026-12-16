#include <gtest/gtest.h>

#include "DSP/TransferFunctionAccumulator.h"
#include "UI/TransferFunctionTab.h"
#include "UI/UiContext.h"

#include <cmath>
#include <limits>
#include <random>
#include <vector>

// 仕様 7.2「既知の応答で検証する」: 理論値が既知の信号（ゲインと遅延を持つ系）を
// 入力し、H1推定がそれを正しく復元できることを確認する。

TEST (TransferFunctionAccumulator, RecoversKnownGainDelayAndPhase)
{
    constexpr int fftSize = 4096;
    constexpr double sr = 48000.0;
    constexpr int delaySamples = 16;
    constexpr float gain = 0.5f;
    constexpr int bin = 100;
    constexpr int hop = fftSize / 2;
    constexpr int hops = 64;

    eeq::dsp::TransferFunctionAccumulator accumulator;
    accumulator.configure (fftSize, sr, { eeq::dsp::AveragingConfig::Mode::cumulative, 256 },
                           juce::dsp::WindowingFunction<float>::hann);

    std::vector<float> ref ((size_t) hop);
    std::vector<float> meas ((size_t) hop);
    std::vector<float> history ((size_t) hop * hops, 0.0f);

    // 基準信号: ビン100に正確に乗る正弦波（窓のリークが理論どおりになる）
    // 測定信号: 基準を16サンプル遅らせて 0.5 倍したもの → H = 0.5·e^(-jωτ)
    long long n = 0;

    for (int h = 0; h < hops; ++h)
    {
        for (int i = 0; i < hop; ++i, ++n)
        {
            const auto sample = (float) std::sin (2.0 * juce::MathConstants<double>::pi
                                                  * (double) bin * (double) n / (double) fftSize);
            history[(size_t) n] = sample;
            ref[(size_t) i] = sample;
            meas[(size_t) i] = n >= delaySamples ? gain * history[(size_t) n - delaySamples] : 0.0f;
        }

        accumulator.feedSamples (ref.data(), meas.data(), hop);
    }

    eeq::dsp::SpectrumFrame frame;
    accumulator.copyResult (frame);

    ASSERT_EQ (frame.fftSize, fftSize);
    EXPECT_EQ (frame.averages, hops - 1);

    // 理論値: 振幅 0.5 (=-6.02 dB)、位相 -360°·τ·f/fs = -140.625°
    const auto expectedPhaseDeg = -360.0 * (double) delaySamples * (double) bin / (double) fftSize;

    EXPECT_NEAR (frame.magnitudeDb[(size_t) bin], juce::Decibels::gainToDecibels (gain), 0.05);
    EXPECT_NEAR (frame.phaseDeg[(size_t) bin], expectedPhaseDeg, 0.5);
    EXPECT_GT (frame.coherence[(size_t) bin], 0.99f);

    // 基準信号のエネルギーがない帯域では H1 は不定（0/0）になるのが正しい挙動。
    // その領域は「Refパワーがピークより十分低い」ことで判別できる
    EXPECT_LT (frame.refPowerDb[(size_t) bin + 20], frame.refPowerDb[(size_t) bin] - 60.0f);
}

TEST (TransferFunctionAccumulator, SilentReferenceFramesAreNotAveraged)
{
    // 励起を止めた間（Ref が無音）のフレームを平均に入れると、部屋の騒音だけが積もってコヒーレンスが 0 へ落ちる
    constexpr int fftSize = 2048;
    eeq::dsp::TransferFunctionAccumulator accumulator;
    accumulator.configure (fftSize, 48000.0, { eeq::dsp::AveragingConfig::Mode::fifo, 8 },
                           juce::dsp::WindowingFunction<float>::hann);

    std::mt19937 rng (3);
    std::normal_distribution<float> noise (0.0f, 0.1f);
    std::vector<float> ref ((size_t) fftSize * 8), meas ((size_t) fftSize * 8);
    for (size_t i = 0; i < ref.size(); ++i)
        meas[i] = ref[i] = noise (rng);

    accumulator.feedSamples (ref.data(), meas.data(), (int) ref.size());
    const auto averagesWhilePlaying = accumulator.getAverages();
    ASSERT_GT (averagesWhilePlaying, 2);

    std::vector<float> silentRef (ref.size(), 0.0f), roomNoise (ref.size());
    for (auto& v : roomNoise)
        v = noise (rng);

    accumulator.feedSamples (silentRef.data(), roomNoise.data(), (int) silentRef.size());
    EXPECT_EQ (accumulator.getAverages(), averagesWhilePlaying);

    // 平均に入っていれば FIFO 8 枠がすべて無音フレームになり γ² ≈ 0。入るのは鳴り終わりをまたぐ数フレームだけ
    eeq::dsp::SpectrumFrame frame;
    accumulator.copyResult (frame);
    EXPECT_GT (frame.coherence[(size_t) fftSize / 8], 0.7f);
}

TEST (TransferFunctionAccumulator, ResetClearsAverages)
{
    constexpr int fftSize = 2048;

    eeq::dsp::TransferFunctionAccumulator accumulator;
    accumulator.configure (fftSize, 48000.0, { eeq::dsp::AveragingConfig::Mode::cumulative, 256 },
                           juce::dsp::WindowingFunction<float>::hann);

    std::vector<float> ref ((size_t) fftSize, 0.0f);
    std::vector<float> meas ((size_t) fftSize, 0.0f);
    for (int i = 0; i < fftSize; ++i)
        ref[(size_t) i] = meas[(size_t) i] = 0.5f * (float) std::sin (0.1 * i);

    accumulator.feedSamples (ref.data(), meas.data(), fftSize);
    EXPECT_GT (accumulator.getAverages(), 0);

    accumulator.resetAverages();
    EXPECT_EQ (accumulator.getAverages(), 0);

    eeq::dsp::SpectrumFrame frame;
    accumulator.copyResult (frame);
    EXPECT_EQ (frame.averages, 0);
}

// #119 (1): NaN / Inf が1サンプル入っても Welch 平均を汚染しない（0 に置き換える）
TEST (TransferFunctionAccumulator, NonFiniteInputIsSanitized)
{
    constexpr int fftSize = 2048;
    constexpr int bin = 64;

    eeq::dsp::TransferFunctionAccumulator accumulator;
    accumulator.configure (fftSize, 48000.0, { eeq::dsp::AveragingConfig::Mode::cumulative, 256 },
                           juce::dsp::WindowingFunction<float>::hann);

    const auto total = fftSize * 8;
    std::vector<float> ref ((size_t) total), meas ((size_t) total);

    for (int i = 0; i < total; ++i)
    {
        ref[(size_t) i] = (float) std::sin (2.0 * juce::MathConstants<double>::pi * bin * i / (double) fftSize);
        meas[(size_t) i] = 0.5f * ref[(size_t) i];
    }

    meas[(size_t) fftSize + 100] = std::numeric_limits<float>::quiet_NaN();
    ref[(size_t) fftSize * 3] = std::numeric_limits<float>::infinity();

    accumulator.feedSamples (ref.data(), meas.data(), total);

    eeq::dsp::SpectrumFrame frame;
    accumulator.copyResult (frame);

    EXPECT_EQ (accumulator.getNonFiniteSampleCount(), 2);

    for (size_t k = 0; k < frame.transfer.size(); ++k)
    {
        ASSERT_TRUE (std::isfinite (frame.magnitudeDb[k])) << k;
        ASSERT_TRUE (std::isfinite (frame.coherence[k])) << k;
        ASSERT_TRUE (std::isfinite (frame.transfer[k].real()) && std::isfinite (frame.transfer[k].imag())) << k;
    }

    // 1サンプルの欠落でも推定値はほぼ変わらない（−6.02 dB）
    EXPECT_NEAR (frame.magnitudeDb[(size_t) bin], -6.02f, 0.1f);
}

// #119 (2): 平均1回のコヒーレンスは定義上 1.0 になるので未確定（0）として返す
TEST (TransferFunctionAccumulator, CoherenceIsUndefinedWithSingleAverage)
{
    constexpr int fftSize = 2048;

    eeq::dsp::TransferFunctionAccumulator accumulator;
    accumulator.configure (fftSize, 48000.0, { eeq::dsp::AveragingConfig::Mode::cumulative, 256 },
                           juce::dsp::WindowingFunction<float>::hann);

    // 無相関なノイズ同士: 本来 γ² ≈ 0 だが、平均1回では全 bin 1.0 になっていた
    std::mt19937 rng (3);
    std::uniform_real_distribution<float> dist (-0.5f, 0.5f);
    std::vector<float> ref ((size_t) fftSize * 4), meas ((size_t) fftSize * 4);

    for (size_t i = 0; i < ref.size(); ++i)
    {
        ref[i] = dist (rng);
        meas[i] = dist (rng);
    }

    accumulator.feedSamples (ref.data(), meas.data(), fftSize); // ちょうど1フレーム

    eeq::dsp::SpectrumFrame frame;
    accumulator.copyResult (frame);

    ASSERT_EQ (frame.averages, 1);
    EXPECT_FALSE (frame.hasReliableCoherence());

    for (const auto c : frame.coherence)
        ASSERT_EQ (c, 0.0f);

    // 2回目以降は通常どおり計算する（無相関なので低い値になる）
    accumulator.feedSamples (ref.data() + fftSize, meas.data() + fftSize, fftSize * 3);
    accumulator.copyResult (frame);

    ASSERT_GE (frame.averages, 2);
    EXPECT_TRUE (frame.hasReliableCoherence());

    double mean = 0.0;

    for (const auto c : frame.coherence)
        mean += c;

    mean /= (double) frame.coherence.size();
    EXPECT_GT (mean, 0.0);
    EXPECT_LT (mean, 0.6);
}

// A-14: ピンクノイズ測定で厳しすぎる既定 0.8 を 0.5 に緩和（0.3, 0.4 も選べる）
TEST (TransferFunctionTab, DefaultCoherenceThresholdIsRelaxedToHalf)
{
    EXPECT_FLOAT_EQ (eeq::ui::tfDefaultCoherenceThreshold, 0.5f);
    EXPECT_EQ (eeq::ui::tfDefaultCoherenceThresholdId, 3); // 0.3, 0.4, 0.5 -> id 1, 2, 3
}

// A-14: 異クロック集約デバイス（入力≠出力かつ内部 Ref）とデュアル出力の注意判定
TEST (TransferFunctionTab, NoticeFlagsDetectCrossClockAggregateAndDualOutput)
{
    // 入力と出力が別デバイス・内部参照 → 異クロック集約として注意
    const auto crossClock = eeq::ui::transferFunctionNoticeFlags (true, true, 1);
    EXPECT_TRUE (crossClock.crossClockAggregate);
    EXPECT_FALSE (crossClock.dualOutput);

    // 外部参照なら Ref をアプリが作らないので注意しない
    const auto externalRef = eeq::ui::transferFunctionNoticeFlags (true, false, 1);
    EXPECT_FALSE (externalRef.crossClockAggregate);
    EXPECT_FALSE (externalRef.dualOutput);

    // 同一デバイス（内部参照）は注意しない
    const auto sameDevice = eeq::ui::transferFunctionNoticeFlags (false, true, 1);
    EXPECT_FALSE (sameDevice.crossClockAggregate);
    EXPECT_FALSE (sameDevice.dualOutput);

    // 2 系統以上の出力はデュアル出力として注意（異クロックとは独立）
    const auto dual = eeq::ui::transferFunctionNoticeFlags (false, true, 2);
    EXPECT_FALSE (dual.crossClockAggregate);
    EXPECT_TRUE (dual.dualOutput);

    const auto quad = eeq::ui::transferFunctionNoticeFlags (false, false, 4);
    EXPECT_FALSE (quad.crossClockAggregate);
    EXPECT_TRUE (quad.dualOutput);

    // 1 系統のみはデュアル出力ではない
    EXPECT_FALSE (eeq::ui::transferFunctionNoticeFlags (false, false, 1).dualOutput);
}

// #176-1: maxAverages == 1（FIFO / Exponential / Cumulative の全モード）では毎フレームが
// 単一フレーム上書き＝実効平均 1 のため γ² は定義上 1 になる。
// 2 フレーム目以降も未確定（coherence 全 bin 0・hasReliableCoherence() false）を保つ
TEST (TransferFunctionAccumulator, SingleAverageConfigKeepsCoherenceUndefinedInAllModes)
{
    constexpr int fftSize = 2048;
    constexpr int hop = fftSize / 2;
    constexpr int chunks = 11; // 1 フレーム目 + チェック用 10 フレーム
    const auto modes = { eeq::dsp::AveragingConfig::Mode::fifo,
                         eeq::dsp::AveragingConfig::Mode::exponential,
                         eeq::dsp::AveragingConfig::Mode::cumulative };

    for (const auto mode : modes)
    {
        eeq::dsp::TransferFunctionAccumulator accumulator;
        accumulator.configure (fftSize, 48000.0, { mode, 1 },
                               juce::dsp::WindowingFunction<float>::hann);

        std::mt19937 rng (7);
        std::normal_distribution<float> noise (0.0f, 0.2f);

        int framesProcessed = 0;

        for (int chunk = 0; chunk < chunks; ++chunk)
        {
            std::vector<float> ref ((size_t) hop), meas ((size_t) hop);

            for (int i = 0; i < hop; ++i)
            {
                ref[(size_t) i] = noise (rng);
                meas[(size_t) i] = noise (rng);
            }

            framesProcessed += accumulator.feedSamples (ref.data(), meas.data(), hop);

            if (framesProcessed == 0)
                continue; // 最初の fftSize サンプルがそろうまでは 1 フレームも処理されない

            eeq::dsp::SpectrumFrame frameResult;
            accumulator.copyResult (frameResult);

            EXPECT_EQ (frameResult.averages, 1) << "mode=" << (int) mode << " frame=" << framesProcessed;
            EXPECT_DOUBLE_EQ (frameResult.effectiveAverages, 1.0) << "mode=" << (int) mode;
            EXPECT_FALSE (frameResult.hasReliableCoherence()) << "mode=" << (int) mode;

            for (const auto c : frameResult.coherence)
                ASSERT_EQ (c, 0.0f) << "mode=" << (int) mode << " frame=" << framesProcessed;
        }

        ASSERT_EQ (framesProcessed, chunks - 1) << "mode=" << (int) mode;
    }
}

// #184-1: measRmsDb は時間領域の真の RMS (dBFS)。JUCE の未正規化 FFT スケール
// （約 +38 dB、トーンでは +75 dB）や窓種別・FFTサイズに依存しない
TEST (TransferFunctionAccumulator, MeasRmsDbMatchesTrueRmsAcrossWindowsAndSizes)
{
    constexpr double sr = 48000.0;
    constexpr float amplitude = 0.25f;
    constexpr float measGain = 0.8f;

    const auto windows = { juce::dsp::WindowingFunction<float>::hann,
                           juce::dsp::WindowingFunction<float>::blackmanHarris,
                           juce::dsp::WindowingFunction<float>::flatTop };
    const auto sizes = { 1024, 4096 };

    for (const auto window : windows)
    {
        for (const auto fftSize : sizes)
        {
            eeq::dsp::TransferFunctionAccumulator accumulator;
            accumulator.configure (fftSize, sr, { eeq::dsp::AveragingConfig::Mode::cumulative, 256 }, window);

            // ビンに正確に乗る正弦波（RMS = amplitude·gain/√2）。窓・FFTサイズに依らず一定
            const int bin = fftSize / 8;
            const auto total = fftSize * 4;
            std::vector<float> ref ((size_t) total), meas ((size_t) total);

            for (int i = 0; i < total; ++i)
            {
                const auto s = amplitude * (float) std::sin (2.0 * juce::MathConstants<double>::pi
                                                              * (double) bin * (double) i / (double) fftSize);
                ref[(size_t) i] = s;
                meas[(size_t) i] = measGain * s;
            }

            accumulator.feedSamples (ref.data(), meas.data(), total);

            eeq::dsp::SpectrumFrame frame;
            accumulator.copyResult (frame);

            const auto trueRmsDb = (float) (20.0 * std::log10 ((double) measGain * (double) amplitude / std::sqrt (2.0)));
            ASSERT_TRUE (frame.hasMeasRmsDb) << "window=" << (int) window << " size=" << fftSize;
            EXPECT_NEAR (frame.measRmsDb, trueRmsDb, 0.5)
                << "window=" << (int) window << " size=" << fftSize;

            // FFT スケールの measPowerDb は真の RMS より大きく離れたまま（変更していないことの確認）
            EXPECT_GT (frame.measPowerDb[(size_t) bin], frame.measRmsDb + 20.0f);
        }
    }
}

// H-2: 振幅（補正済み）の点列に完全な生位相を合成しても、振幅・コヒーレンス・有効点数は
// 元のまま残り、位相だけが生位相側に差し替わること
TEST (TransferFunction, MergeMagnitudeWithRawPhaseReplacesOnlyPhase)
{
    std::vector<eeq::dsp::GridPoint> magPoints (3);
    std::vector<eeq::dsp::GridPoint> rawPhasePoints (3);

    const double magDb[3] = { -6.0, 0.0, 3.0 };
    const float magPhase[3] = { 10.0f, -20.0f, 30.0f };
    const float rawPhase[3] = { -90.0f, 45.0f, 180.0f };

    for (size_t i = 0; i < 3; ++i)
    {
        magPoints[i].freq = 100.0 * std::pow (2.0, (double) i);
        magPoints[i].count = 4;
        magPoints[i].coherence = 0.9f;
        magPoints[i].magnitudeDb = (float) magDb[i];
        magPoints[i].phaseDeg = magPhase[i];
        magPoints[i].h = std::polar (std::pow (10.0, magDb[i] / 20.0),
                                     (double) magPhase[i] * juce::MathConstants<double>::pi / 180.0);

        rawPhasePoints[i].freq = magPoints[i].freq;
        rawPhasePoints[i].count = 4;
        rawPhasePoints[i].phaseDeg = rawPhase[i];
    }

    const auto merged = eeq::ui::mergeMagnitudeWithRawPhase (magPoints, rawPhasePoints);

    ASSERT_EQ (merged.size(), magPoints.size());

    for (size_t i = 0; i < merged.size(); ++i)
    {
        // 振幅・コヒーレンス・有効点数は補正済みの値のまま
        EXPECT_FLOAT_EQ (merged[i].magnitudeDb, magPoints[i].magnitudeDb);
        EXPECT_FLOAT_EQ (merged[i].coherence, magPoints[i].coherence);
        EXPECT_EQ (merged[i].count, magPoints[i].count);
        EXPECT_DOUBLE_EQ (merged[i].freq, magPoints[i].freq);

        // 位相だけ生位相に差し替わる
        EXPECT_NEAR (merged[i].phaseDeg, rawPhase[i], 1.0e-4f);

        // 複素 H も同じ振幅・差し替えた位相から再構成される
        EXPECT_NEAR (std::abs (merged[i].h), std::pow (10.0, magDb[i] / 20.0), 1.0e-9);
        EXPECT_NEAR (std::arg (merged[i].h) * 180.0 / juce::MathConstants<double>::pi,
                     (double) rawPhase[i], 1.0e-4);
    }
}

TEST (TransferFunction, OverlapUses75PercentForBlackmanHarrisAndFlatTop)
{
    using Acc = eeq::dsp::TransferFunctionAccumulator;
    using W = juce::dsp::WindowingFunction<float>;

    constexpr int fftSize = 1024;
    EXPECT_EQ (Acc::hopSizeFor (fftSize, W::hann), 512);
    EXPECT_EQ (Acc::hopSizeFor (fftSize, W::blackmanHarris), 256);
    EXPECT_EQ (Acc::hopSizeFor (fftSize, W::flatTop), 256);

    const std::vector<float> sig ((size_t) (2 * fftSize), 0.25f);

    Acc hannAcc;
    hannAcc.configure (fftSize, 48000.0, { eeq::dsp::AveragingConfig::Mode::cumulative, 64 }, W::hann);
    EXPECT_EQ (hannAcc.feedSamples (sig.data(), sig.data(), (int) sig.size()), 3);

    Acc bhAcc;
    bhAcc.configure (fftSize, 48000.0, { eeq::dsp::AveragingConfig::Mode::cumulative, 64 }, W::blackmanHarris);
    EXPECT_EQ (bhAcc.feedSamples (sig.data(), sig.data(), (int) sig.size()), 5);

    Acc ftAcc;
    ftAcc.configure (fftSize, 48000.0, { eeq::dsp::AveragingConfig::Mode::cumulative, 64 }, W::flatTop);
    EXPECT_EQ (ftAcc.feedSamples (sig.data(), sig.data(), (int) sig.size()), 5);
}
