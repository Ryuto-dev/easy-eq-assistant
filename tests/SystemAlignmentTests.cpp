#include <gtest/gtest.h>

#include "DSP/SystemAlignment.h"
#include "DSP/ImpulseResponseBuilder.h"

#include <cmath>

// 系統合わせ（サブ↔メインなど、別々に測った 2 系統の合成を予測して合わせる）。
// 合成の正しさは「位相がそろったとき足し算になる」ことと、「2π のあいまいさの範囲で
// 遅延が求まる」ことで確かめる。
namespace
{
// 単一の正弦波だけを持つフレーム（f の bin に振幅 gain・位相 phaseDeg を置く）
eeq::dsp::SpectrumFrame toneFrame (double rate, double f, double gain, double phaseDeg, int fftSize = 4096)
{
    eeq::dsp::SpectrumFrame frame;
    frame.fftSize = fftSize;
    frame.sampleRate = rate;
    frame.averages = 8;
    const auto bins = (size_t) (fftSize / 2 + 1);
    frame.transfer.assign (bins, {});
    frame.coherence.assign (bins, 1.0f);
    frame.magnitudeDb.assign (bins, -200.0f);

    const auto binHz = rate / (double) fftSize;
    const auto k = (size_t) std::lround (f / binHz);

    if (k < bins)
    {
        const auto phase = phaseDeg * juce::MathConstants<double>::pi / 180.0;
        frame.transfer[k] = { (float) (gain * std::cos (phase)), (float) (gain * std::sin (phase)) };
        frame.magnitudeDb[k] = (float) eeq::dsp::align::gainToDb (gain);
    }

    return frame;
}
// 全帯域で振幅 1・遅延 delayMs のフレーム（P-5: 200 Hz の単一トーンだけだと
// centerMs に答えを渡すトートロジーになってしまうため、広帯域で実際に遅らせて検証する）
eeq::dsp::SpectrumFrame broadbandFrame (double rate, int fftSize, double delayMs)
{
    eeq::dsp::SpectrumFrame frame;
    frame.fftSize = fftSize;
    frame.sampleRate = rate;
    frame.averages = 8;
    const auto bins = (size_t) (fftSize / 2 + 1);
    frame.transfer.assign (bins, {});
    frame.coherence.assign (bins, 1.0f);
    frame.magnitudeDb.assign (bins, 0.0f);

    const auto binHz = rate / (double) fftSize;

    for (size_t k = 1; k < bins; ++k)
    {
        const auto f = (double) k * binHz;
        const auto phase = -2.0 * juce::MathConstants<double>::pi * f * delayMs * 0.001;
        frame.transfer[k] = { (float) std::cos (phase), (float) std::sin (phase) };
    }

    return frame;
}
} // namespace

// Ref で到達差を取り除いた単体測定でも、合成では早い A 側にだけ遅延を足す。
TEST (SystemAlignment, CompensatesDifferentReferenceDelaysOnce)
{
    auto a = toneFrame (48000, 125, 1.0, 0.0);
    std::fill (a.transfer.begin(), a.transfer.end(), std::complex<float> { 1, 0 });
    auto b = a;
    a.refDelaySamples = 480;
    b.refDelaySamples = 720;
    const auto arrival = eeq::dsp::buildImpulseResponse (b).peakTimeMs()
                       - eeq::dsp::buildImpulseResponse (a).peakTimeMs();
    ASSERT_NEAR (arrival, 5.0, 0.01);
    const auto pair = eeq::dsp::align::makePair (a, b);
    const auto result = eeq::dsp::align::alignByPhase (pair, 125, -arrival, 1.0);
    ASSERT_TRUE (result.valid);
    EXPECT_NEAR (result.relDelayMs, -5.0, 0.02);
    EXPECT_FALSE (result.invertB);
    EXPECT_GT (result.usableBins, 0);
    EXPECT_EQ (result.usableBins, result.totalBins);
    const auto assignment = eeq::dsp::align::assignDelays (0, result.relDelayMs);
    EXPECT_NEAR (assignment.delayAMs, 5.0, 0.02);
    EXPECT_EQ (assignment.delayBMs, 0);
}

// B を実際に 5 ms 遅らせた広帯域フレームでは、位相合わせは符号規約どおり
// relDelayMs ≈ −5 ms（B を 5 ms 進める = A を 5 ms 遅らせる）を推定する。
// centerMs に答えを渡さず（0 ms）、探索範囲だけで見つけられることを確かめる
TEST (SystemAlignment, AlignsBroadbandDelayedSystemWithoutAssumingTheAnswer)
{
    const double rate = 48000.0;
    const int fftSize = 16384;
    auto a = broadbandFrame (rate, fftSize, 0.0);
    auto b = broadbandFrame (rate, fftSize, 5.0); // B が 5 ms 遅れて届く

    auto pair = eeq::dsp::align::makePair (a, b, 100.0, 2000.0);
    const auto result = eeq::dsp::align::alignByPhase (pair, /*crossoverHz*/ 200.0, /*centerMs*/ 0.0,
                                                       /*rangeMs*/ 20.0, /*octaves*/ 1.0, /*minCoherence*/ 0.5);

    ASSERT_TRUE (result.valid);
    EXPECT_NEAR (result.relDelayMs, -5.0, 0.05);
    EXPECT_FALSE (result.invertB);
    EXPECT_GT (result.efficiency, 0.9);

    // 合成の割り当てでは A に 5 ms を足す（B はそのまま）
    const auto assignment = eeq::dsp::align::assignDelays (0.0, result.relDelayMs);
    EXPECT_NEAR (assignment.delayAMs, 5.0, 0.05);
    EXPECT_EQ (assignment.delayBMs, 0.0);
}

// B を極性反転して繋いだ系では、反転を勧める
TEST (SystemAlignment, DetectsPolarityInversion)
{
    const double rate = 48000.0;
    const auto f = 200.0;
    auto a = toneFrame (rate, f, 1.0, 0.0);
    auto b = toneFrame (rate, f, 1.0, 180.0); // 反転して繋がっている

    auto pair = eeq::dsp::align::makePair (a, b, f * 0.5, f * 2.0);
    const auto result = eeq::dsp::align::alignByPhase (pair, f, 0.0, 20.0, 1.0, 0.5);

    EXPECT_TRUE (result.valid);
    EXPECT_TRUE (result.invertB);
    EXPECT_NEAR (result.relDelayMs, 0.0, 0.05);
}

// レベル差: B が +6 dB なら、B を −6 dB してそろう
TEST (SystemAlignment, LevelDifferenceRecommendsTrim)
{
    const double rate = 48000.0;
    auto a = toneFrame (rate, 500.0, 1.0, 0.0);
    auto b = toneFrame (rate, 500.0, 2.0, 0.0); // +6 dB

    auto pair = eeq::dsp::align::makePair (a, b, 200.0, 2000.0);
    const auto level = eeq::dsp::align::levelDifference (pair, 200.0, 2000.0, 0.5);

    EXPECT_TRUE (level.valid);
    EXPECT_NEAR (level.differenceDb, 6.0, 0.1);
    EXPECT_NEAR (level.recommendedTrimBDb, -6.0, 0.1);
}

// 同位相で合成すると |A+B| = |A|+|B|（完全にそろう）になり、逆位相だと打ち消しになる
TEST (SystemAlignment, SumAddsInPhaseAndCancelsOutOfPhase)
{
    const double rate = 48000.0;
    auto a = toneFrame (rate, 500.0, 1.0, 0.0);
    auto b = toneFrame (rate, 500.0, 1.0, 0.0);
    auto pair = eeq::dsp::align::makePair (a, b, 200.0, 2000.0);

    eeq::dsp::align::SumParams inPhase;
    inPhase.relDelayMs = 0.0;
    const auto good = eeq::dsp::align::evaluateSum (pair, inPhase, 500.0, 1.0, 0.5);
    EXPECT_TRUE (good.valid);
    EXPECT_NEAR (good.efficiency, 1.0, 0.01);

    eeq::dsp::align::SumParams inverted;
    inverted.invertB = true;
    const auto bad = eeq::dsp::align::evaluateSum (pair, inverted, 500.0, 1.0, 0.5);
    EXPECT_TRUE (bad.valid);
    EXPECT_NEAR (bad.efficiency, 0.0, 0.01);
}

// サブらしい（低域だけ持ち上げた）特性を見分ける
TEST (SystemAlignment, DetectsSubwooferLikeResponse)
{
    const double rate = 48000.0;
    const int fftSize = 8192;
    const auto binHz = rate / fftSize;
    const auto bins = (size_t) (fftSize / 2);

    eeq::dsp::SpectrumFrame sub;
    sub.fftSize = fftSize;
    sub.sampleRate = rate;
    sub.transfer.assign (bins, {});

    for (size_t k = 1; k < bins; ++k)
    {
        const auto f = (double) k * binHz;
        const auto gain = f < 120.0 ? 1.0 : 0.05; // 低域は 0 dB、中高域は −26 dB
        sub.transfer[k] = { (float) gain, 0.0f };
    }

    EXPECT_TRUE (eeq::dsp::align::looksLikeSubwoofer (sub));
}

// 遅延の割り当て: B を遅らせるだけで済むときは A を動かさない
TEST (SystemAlignment, DelayAssignmentMovesOnlyBWhenPossible)
{
    const auto onlyB = eeq::dsp::align::assignDelays (10.0, 5.0);
    EXPECT_NEAR (onlyB.delayAMs, 10.0, 1.0e-9);
    EXPECT_NEAR (onlyB.delayBMs, 15.0, 1.0e-9);
    EXPECT_FALSE (onlyB.changesA);

    // B を早くしなければならないときは、基準 A を遅らせる（A=20, B=0 で B−A=−20）
    const auto needsA = eeq::dsp::align::assignDelays (10.0, -20.0);
    EXPECT_NEAR (needsA.delayAMs, 20.0, 1.0e-9);
    EXPECT_NEAR (needsA.delayBMs, 0.0, 1.0e-9);
    EXPECT_TRUE (needsA.changesA);
}
