#include <gtest/gtest.h>

#include "DSP/MultiTimeWindow.h"
#include "DSP/SweepAnalysis.h"

#include <cmath>
#include <random>
#include <vector>

// MTW（ロードマップ B-2）: 直接音の 15 ms 後に −6 dB の反射がある系。
// 単一の長い窓（16384 = 341 ms）は反射を含むので高域にコムフィルタの凹凸（±3.5 dB）が出る。
// 高域を短い窓（512 = 10.7 ms）で見る MTW では反射が窓の外に出て、凹凸が小さくなる。
namespace
{
double rippleDb (const eeq::dsp::SpectrumFrame& frame, double lowHz, double highHz)
{
    const auto binHz = frame.sampleRate / frame.fftSize;
    double sum = 0.0, sumSq = 0.0;
    int n = 0;

    for (size_t k = 1; k < frame.magnitudeDb.size(); ++k)
    {
        const auto f = (double) k * binHz;
        if (f < lowHz || f >= highHz)
            continue;
        sum += frame.magnitudeDb[k];
        sumSq += (double) frame.magnitudeDb[k] * frame.magnitudeDb[k];
        ++n;
    }

    const auto mean = sum / n;
    return std::sqrt (std::max (0.0, sumSq / n - mean * mean));
}
} // namespace

TEST (MultiTimeWindow, ShortWindowsRemoveTheLateReflectionRippleAtHighFrequencies)
{
    constexpr double rate = 48000.0;
    constexpr int mainSize = 16384;
    constexpr int reflection = 720; // 15 ms
    const auto total = (int) (rate * 8.0);

    std::mt19937 rng (5);
    std::normal_distribution<float> noise (0.0f, 0.2f);
    std::vector<float> ref ((size_t) total), meas ((size_t) total);
    for (auto& v : ref)
        v = noise (rng);
    for (int i = 0; i < total; ++i)
        meas[(size_t) i] = ref[(size_t) i] + (i >= reflection ? 0.5f * ref[(size_t) (i - reflection)] : 0.0f);

    eeq::dsp::AveragingConfig averaging;
    averaging.mode = eeq::dsp::AveragingConfig::Mode::fifo;
    averaging.maxAverages = 16;

    eeq::dsp::TransferFunctionAccumulator main;
    main.configure (mainSize, rate, averaging, juce::dsp::WindowingFunction<float>::hann);
    eeq::dsp::MultiTimeWindow mtw;
    mtw.configure (mainSize, rate, averaging, juce::dsp::WindowingFunction<float>::hann);

    for (int start = 0; start + 512 <= total; start += 512)
    {
        main.feedSamples (&ref[(size_t) start], &meas[(size_t) start], 512);
        mtw.feedSamples (&ref[(size_t) start], &meas[(size_t) start], 512);
    }

    eeq::dsp::SpectrumFrame single, composite;
    main.copyResult (single);
    mtw.compose (single, composite);

    const auto singleRipple = rippleDb (single, 4000.0, 16000.0);
    const auto mtwRipple = rippleDb (composite, 4000.0, 16000.0);

    EXPECT_GT (singleRipple, 2.0) << "the long window should see the comb filter";
    EXPECT_LT (mtwRipple, singleRipple * 0.5) << "single " << singleRipple << " dB, MTW " << mtwRipple << " dB";

    // 低域（メインの窓が受け持つ）はそのまま
    const auto binHz = rate / mainSize;
    for (size_t k = (size_t) (40.0 / binHz); k < (size_t) (120.0 / binHz); ++k)
        EXPECT_NEAR (composite.magnitudeDb[k], single.magnitudeDb[k], 1.0e-4f);

    // 境目は 176 / 703 / 2812 Hz 付近（48 kHz）
    EXPECT_NEAR (mtw.crossoverFor (0), 175.8, 0.5);
    EXPECT_NEAR (mtw.crossoverFor (2), 2812.5, 0.5);
}

// D-4: 残留遅延 3 ms のフラット応答（|H| = 1）を MTW に通しても、短い窓の
// 複素線形補間による偽ノッチが出ない（旧実装は 512 点窓で隣接 bin が約 101° ずれ、
// 補間点の振幅が |cos(50.6°)| ≈ −3.9 dB まで落ちていた）。
TEST (MultiTimeWindow, ResidualDelayDoesNotCreateFalseNotches)
{
    constexpr double rate = 48000.0;
    constexpr int mainSize = 16384;
    constexpr int delay = 144; // 3 ms
    const auto total = (int) (rate * 8.0);

    std::mt19937 rng (11);
    std::normal_distribution<float> noise (0.0f, 0.2f);
    std::vector<float> ref ((size_t) total), meas ((size_t) total, 0.0f);

    for (auto& v : ref)
        v = noise (rng);

    for (int i = delay; i < total; ++i)
        meas[(size_t) i] = ref[(size_t) (i - delay)];

    eeq::dsp::AveragingConfig averaging;
    averaging.mode = eeq::dsp::AveragingConfig::Mode::cumulative;
    averaging.maxAverages = 256;

    eeq::dsp::TransferFunctionAccumulator main;
    main.configure (mainSize, rate, averaging, juce::dsp::WindowingFunction<float>::hann);
    eeq::dsp::MultiTimeWindow mtw;
    mtw.configure (mainSize, rate, averaging, juce::dsp::WindowingFunction<float>::hann);

    for (int start = 0; start + 512 <= total; start += 512)
    {
        main.feedSamples (&ref[(size_t) start], &meas[(size_t) start], 512);
        mtw.feedSamples (&ref[(size_t) start], &meas[(size_t) start], 512);
    }

    eeq::dsp::SpectrumFrame single, composite;
    main.copyResult (single);
    mtw.compose (single, composite);

    // 3 ms のストリーム遅延があると、512 点窓の H1 は窓の重なりで帯域全体が約 −4.6 dB に
    // なる（これは推定器の特性で偽ノッチではない）。ここでは MTW が帯域内で作る
    // 「局所的な落ち込み」（補間による偽ノッチ）だけを、中央値からの偏差で評価する。
    const auto binHz = rate / mainSize;
    std::vector<double> magnitudes;

    for (size_t k = (size_t) (5000.0 / binHz);
         k < composite.magnitudeDb.size() && (double) k * binHz < 15000.0; ++k)
        magnitudes.push_back ((double) composite.magnitudeDb[k]);

    ASSERT_GT (magnitudes.size(), (size_t) 100);

    std::sort (magnitudes.begin(), magnitudes.end());
    const auto median = magnitudes[magnitudes.size() / 2];

    for (const auto v : magnitudes)
        EXPECT_LT (std::abs (v - median), 1.0) << "median " << median << " value " << v;
}

// D-4（直接検証）: フラット振幅（|H| = 1）で 3 ms の残留遅延（512 点窓で隣接 bin が 101°）を
// 持つ短窓でも、補間点の振幅が 1（0 dB）から 1 dB 以上落ちない。
// 旧実装の複素線形補間は |cos(50.6°)| ≈ −3.9 dB になっていた。
TEST (MultiTimeWindow, InterpolateTransferKeepsFlatMagnitudeUnderResidualDelay)
{
    eeq::dsp::SpectrumFrame window;
    window.fftSize = 512;
    window.sampleRate = 48000.0;
    window.transfer.resize ((size_t) window.fftSize / 2 + 1);
    window.averages = 16;

    const auto delay = 144.0; // 3 ms @ 48 kHz

    for (size_t k = 0; k < window.transfer.size(); ++k)
    {
        const auto phase = -2.0 * juce::MathConstants<double>::pi * (double) k * delay / (double) window.fftSize;
        window.transfer[k] = std::polar (1.0f, (float) phase);
    }

    const auto binHz = window.sampleRate / (double) window.fftSize;

    for (const auto i0 : { 20.0, 60.0, 100.0, 140.0, 180.0, 220.0 })
    {
        for (const auto t : { 0.25, 0.5, 0.75 })
        {
            const auto h = eeq::dsp::MultiTimeWindow::interpolateTransfer (window, (i0 + t) * binHz);
            const auto db = 20.0 * std::log10 (std::max (std::abs (h), 1.0e-12));
            EXPECT_LT (std::abs (db), 1.0) << "i0=" << i0 << " t=" << t;
        }
    }
}

TEST (MultiTimeWindow, ReverberantRoomKeepsHighCoherenceWhileNoiseLowersIt)
{
    constexpr double rate = 48000.0;
    constexpr int mainSize = 16384;
    const auto total = (int) (rate * 8.0);
    const auto irLen = (int) (rate * 0.8);

    std::mt19937 rng (19);
    std::normal_distribution<float> gauss (0.0f, 1.0f);
    std::vector<float> ref ((size_t) total);
    for (auto& v : ref)
        v = 0.2f * gauss (rng);

    std::vector<float> ir ((size_t) irLen, 0.0f);
    ir[0] = 1.0f;
    const double decay = std::log (1000.0) / 0.5; // RT60 = 0.5 s
    for (int i = (int) (rate * 0.005); i < irLen; ++i)
        ir[(size_t) i] = 0.02f * gauss (rng) * (float) std::exp (-decay * (double) i / rate);

    const int nConv = eeq::dsp::sweepdetail::nextPow2 (total + irLen);
    auto X = eeq::dsp::sweepdetail::forward (ref, nConv);
    const auto H = eeq::dsp::sweepdetail::forward (ir, nConv);
    for (size_t k = 0; k < X.size(); ++k)
        X[k] *= H[k];
    const auto conv = eeq::dsp::sweepdetail::inverse (X, nConv);

    auto measureCoherence = [&] (float noiseStd)
    {
        std::vector<float> meas ((size_t) total);
        for (int i = 0; i < total; ++i)
            meas[(size_t) i] = conv[(size_t) i] + (noiseStd > 0.0f ? noiseStd * gauss (rng) : 0.0f);

        eeq::dsp::AveragingConfig averaging;
        averaging.mode = eeq::dsp::AveragingConfig::Mode::fifo;
        averaging.maxAverages = 16;

        eeq::dsp::TransferFunctionAccumulator main;
        main.configure (mainSize, rate, averaging, juce::dsp::WindowingFunction<float>::hann);
        eeq::dsp::MultiTimeWindow mtw;
        mtw.configure (mainSize, rate, averaging, juce::dsp::WindowingFunction<float>::hann);

        for (int start = 0; start + 512 <= total; start += 512)
        {
            main.feedSamples (&ref[(size_t) start], &meas[(size_t) start], 512);
            mtw.feedSamples (&ref[(size_t) start], &meas[(size_t) start], 512);
        }

        eeq::dsp::SpectrumFrame single, composite;
        main.copyResult (single);
        mtw.compose (single, composite);

        const auto binHz = rate / mainSize;
        double sum = 0.0;
        int count = 0;
        for (size_t k = (size_t) (1000.0 / binHz); k <= (size_t) (8000.0 / binHz) && k < composite.coherence.size(); ++k)
        {
            sum += composite.coherence[k];
            ++count;
        }
        return count > 0 ? sum / count : 0.0;
    };

    const auto cleanCoh = measureCoherence (0.0f);
    const auto noisyCoh = measureCoherence (0.35f);
    EXPECT_GT (cleanCoh, 0.85);
    EXPECT_LT (noisyCoh, 0.5);
}
