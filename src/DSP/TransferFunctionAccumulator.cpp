#include "TransferFunctionAccumulator.h"

#include <algorithm>
#include <cmath>

namespace eeq::dsp
{

TransferFunctionAccumulator::TransferFunctionAccumulator()
{
    configure (fftSize, sampleRate, config, juce::dsp::WindowingFunction<float>::hann);
}

void TransferFunctionAccumulator::configure (int fftSizePoints, double newSampleRate, const AveragingConfig& averaging,
                                             juce::dsp::WindowingFunction<float>::WindowingMethod windowMethod)
{
    const juce::ScopedLock sl (lock);

    auto points = juce::jlimit (256, 1 << 20, fftSizePoints);

    // FFTは2の冪のみ対応。冪でない値は直近の冪へ落とす（防御: UIは冪しか渡さない）
    {
        int pow2 = 256;

        while (pow2 * 2 <= points && pow2 < (1 << 20))
            pow2 *= 2;

        if (pow2 != points)
            points = pow2;
    }

    // 初回のconfigureは必ず初期化する（メンバーの既定fftSizeと同じ値を渡しても
    // バッファ確保がスキップされないようにする）
    const bool structural = ! configured || points != fftSize || std::abs (newSampleRate - sampleRate) > 0.5
                            || averaging.mode != config.mode || windowMethod != currentWindowMethod
                            || (averaging.mode == AveragingConfig::Mode::fifo
                                && averaging.maxAverages != config.maxAverages);
    configured = true;

    fftSize = points;
    sampleRate = newSampleRate;
    config = averaging;
    averageCapacity.store (averaging.mode == AveragingConfig::Mode::fifo
                               ? juce::jlimit (1, AveragingConfig::maxFifoFrames, averaging.maxAverages)
                               : std::numeric_limits<int>::max(),
                           std::memory_order_relaxed);

    if (structural)
    {
        auto order = 0;

        while ((1 << (order + 1)) <= points)
            ++order;

        // ここで order == log2(points)（例: points=32768 → order=15）
        fft = std::make_unique<juce::dsp::FFT> (order);
        rebuildWindowData (windowMethod);
        resetAveragesInternal();
    }
}

void TransferFunctionAccumulator::rebuildWindowData (juce::dsp::WindowingFunction<float>::WindowingMethod method)
{
    currentWindowMethod = method;
    windowData.assign ((size_t) fftSize, 1.0f);

    const auto n = (double) fftSize;

    for (int i = 0; i < fftSize; ++i)
    {
        const auto t = 2.0 * juce::MathConstants<double>::pi * (double) i / n;
        double w = 1.0;

        if (method == juce::dsp::WindowingFunction<float>::hann)
        {
            w = 0.5 * (1.0 - std::cos (t));
        }
        else if (method == juce::dsp::WindowingFunction<float>::blackmanHarris)
        {
            w = 0.35875 - 0.48829 * std::cos (t) + 0.14128 * std::cos (2.0 * t) - 0.01168 * std::cos (3.0 * t);
        }
        else if (method == juce::dsp::WindowingFunction<float>::flatTop)
        {
            w = 0.21557895 - 0.41663158 * std::cos (t) + 0.277263158 * std::cos (2.0 * t)
                - 0.083578947 * std::cos (3.0 * t) + 0.006947368 * std::cos (4.0 * t);
        }

        windowData[(size_t) i] = (float) w;
    }
}

void TransferFunctionAccumulator::resetAverages()
{
    const juce::ScopedLock sl (lock);
    resetAveragesInternal();
}

void TransferFunctionAccumulator::resetAveragesInternal()
{
    gxx.assign ((size_t) fftSize / 2 + 1, 0.0);
    gyy.assign ((size_t) fftSize / 2 + 1, 0.0);
    gxy.assign ((size_t) fftSize / 2 + 1, {});
    assemblyRef.assign ((size_t) fftSize, 0.0f);
    assemblyMeas.assign ((size_t) fftSize, 0.0f);
    fftBufRef.assign ((size_t) fftSize * 2, 0.0f);
    fftBufMeas.assign ((size_t) fftSize * 2, 0.0f);
    assemblyPos = 0;
    samplesSinceFrame = 0;
    totalFed = 0;
    averages = 0;
    publishedAverages.store (0, std::memory_order_relaxed);

    sumWeightSq = 1.0;
    avgMeasRawEnergy = 0.0;
    fifoSumMeasEnergy = 0.0;

    fifoWrite = 0;
    fifoCount = 0;
    framesSinceFifoRecompute = 0;

    if (config.mode == AveragingConfig::Mode::fifo)
    {
        const auto depth = juce::jlimit (1, AveragingConfig::maxFifoFrames, config.maxAverages);
        const auto bins = (size_t) fftSize / 2 + 1;
        fifoSlots.resize ((size_t) depth);

        for (auto& slot : fifoSlots)
        {
            slot.xx.assign (bins, 0.0f);
            slot.yy.assign (bins, 0.0f);
            slot.xy.assign (bins, {});
        }

        fifoSumXx.assign (bins, 0.0);
        fifoSumYy.assign (bins, 0.0);
        fifoSumXy.assign (bins, {});
    }
    else
    {
        fifoSlots.clear();
        fifoSlots.shrink_to_fit();
        fifoSumXx.clear();
        fifoSumYy.clear();
        fifoSumXy.clear();
    }

    result = {};
    result.fftSize = fftSize;
    result.sampleRate = sampleRate;
}

int TransferFunctionAccumulator::feedSamples (const float* refSamples, const float* measSamples, int numSamples)
{
    const juce::ScopedLock sl (lock);

    int framesDone = 0;
    const auto hop = std::max (1, hopSizeFor (fftSize, currentWindowMethod)); // Blackman-Harris / Flat-top は 75%、その他は 50%

    for (int i = 0; i < numSamples; ++i)
    {
        // 非有限値（NaN/Inf）は 0 にする。1サンプルでも Welch 平均に入ると
        // std::max / jlimit をすり抜けて、リセットするまで結果を汚染し続ける（#119）
        auto r = refSamples[i];
        auto m = measSamples[i];

        if (! std::isfinite (r) || ! std::isfinite (m))
        {
            nonFiniteSamples.fetch_add ((std::isfinite (r) ? 0 : 1) + (std::isfinite (m) ? 0 : 1),
                                        std::memory_order_relaxed);
            r = std::isfinite (r) ? r : 0.0f;
            m = std::isfinite (m) ? m : 0.0f;
        }

        assemblyRef[(size_t) assemblyPos] = r;
        assemblyMeas[(size_t) assemblyPos] = m;
        assemblyPos = (assemblyPos + 1) % fftSize;
        ++totalFed;

        // 最初の1フレームは fftSize サンプルがそろってから処理する
        // （それ以降は50%オーバーラップ = hopごとに処理: 仕様 3.1 の Welch法）
        if (++samplesSinceFrame >= hop && totalFed >= fftSize)
        {
            samplesSinceFrame = 0;
            processFrame();
            ++framesDone;
        }
    }

    return framesDone;
}

double TransferFunctionAccumulator::computeWeight() const
{
    if (config.mode == AveragingConfig::Mode::exponential)
        return 1.0 / (double) juce::jmax (1, config.maxAverages);

    const auto cappedCount = (long long) juce::jmax (1, config.maxAverages);
    return 1.0 / (double) std::min (cappedCount, averages + 1);
}

void TransferFunctionAccumulator::processFrame()
{
    const auto n = fftSize;
    const auto halfBins = (size_t) n / 2 + 1;

    std::fill (fftBufRef.begin(), fftBufRef.end(), 0.0f);
    std::fill (fftBufMeas.begin(), fftBufMeas.end(), 0.0f);

    // 循環バッファから直近 n サンプルを取り出し、窓掛けしてFFT入力へ。
    // performRealOnlyForwardTransform の契約: 生サンプルはバッファの先頭 n に連続で置く
    // （出力はインターリーブの複素ペアで bin 0..n/2 が有効）
    double refEnergy = 0.0;
    double measRawEnergy = 0.0;

    for (int i = 0; i < n; ++i)
    {
        auto idx = assemblyPos - n + i;

        while (idx < 0)
            idx += n;

        const auto rSample = assemblyRef[(size_t) idx];
        const auto mSample = assemblyMeas[(size_t) idx];

        fftBufRef[(size_t) i] = rSample * windowData[(size_t) i];
        fftBufMeas[(size_t) i] = mSample * windowData[(size_t) i];
        refEnergy += (double) fftBufRef[(size_t) i] * (double) fftBufRef[(size_t) i];
        // 窓掛け前の生信号レベル: FFT は未正規化のため measPowerDb は窓・サイズ依存の相対値。
        // 絶対レベル（dBFS）はここから求める（#184-1）
        measRawEnergy += (double) mSample * (double) mSample;
    }

    // Ref が鳴っていない（励起を止めた・無音の区間）フレームは平均に入れない。入れると Gxy は増えず
    // Gyy（部屋の騒音）だけが積もり、止めている間にコヒーレンスが 0 へ落ちて表示が消えていた。
    // 直前の結果をそのまま残す（−100 dBFS RMS 未満を無音とみなす）
    if (refEnergy / (double) n < 1.0e-10)
        return;

    fft->performRealOnlyForwardTransform (fftBufRef.data(), true);
    fft->performRealOnlyForwardTransform (fftBufMeas.data(), true);

    if (config.mode == AveragingConfig::Mode::fifo && ! fifoSlots.empty())
    {
        // 直近 N フレームの等重み平均: 最も古いスロットを差し引いて新しいフレームを足す
        auto& slot = fifoSlots[(size_t) fifoWrite];
        const bool full = fifoCount == (int) fifoSlots.size();

        if (full)
            fifoSumMeasEnergy -= (double) slot.measRawEnergy;

        slot.measRawEnergy = (float) measRawEnergy;
        fifoSumMeasEnergy += (double) slot.measRawEnergy;

        for (size_t k = 0; k < halfBins; ++k)
        {
            const std::complex<double> r (fftBufRef[k * 2], fftBufRef[k * 2 + 1]);
            const std::complex<double> m (fftBufMeas[k * 2], fftBufMeas[k * 2 + 1]);
            const auto xx = std::norm (r);
            const auto yy = std::norm (m);
            const auto xy = m * std::conj (r);

            if (full)
            {
                fifoSumXx[k] -= slot.xx[k];
                fifoSumYy[k] -= slot.yy[k];
                fifoSumXy[k] -= std::complex<double> (slot.xy[k]);
            }

            slot.xx[k] = (float) xx;
            slot.yy[k] = (float) yy;
            slot.xy[k] = std::complex<float> (xy);
            fifoSumXx[k] += slot.xx[k];
            fifoSumYy[k] += slot.yy[k];
            fifoSumXy[k] += std::complex<double> (slot.xy[k]);
        }

        fifoWrite = (fifoWrite + 1) % (int) fifoSlots.size();
        fifoCount = std::min (fifoCount + 1, (int) fifoSlots.size());

        // 引き算の丸め誤差が溜まらないよう、一巡ごとに総和を取り直す
        if (++framesSinceFifoRecompute >= (int) fifoSlots.size())
            recomputeFifoSums();

        const auto inv = 1.0 / (double) fifoCount;

        // updateResult() のコヒーレンス確定判定（hasReliableCoherence）は公開側の平均数に
        // 基づくため、avgMeasRawEnergy と result.averages を呼び出し前に確定する（#176-1 / #184-1）
        avgMeasRawEnergy = std::max (0.0, fifoSumMeasEnergy) * inv;

        for (size_t k = 0; k < halfBins; ++k)
        {
            gxx[k] = std::max (0.0, fifoSumXx[k]) * inv;
            gyy[k] = std::max (0.0, fifoSumYy[k]) * inv;
            gxy[k] = fifoSumXy[k] * inv;
        }

        ++averages;
        result.averages = fifoCount;
        result.effectiveAverages = (double) fifoCount;
        updateResult();

        if (fifoCount <= 1 || config.maxAverages <= 1)
        {
            // 深さ 1 の FIFO は毎フレーム上書き（実効平均 1）。γ² は定義上 1 になるため
            // 未確定のまま返す（#176-1）
            result.averages = 1;
            result.effectiveAverages = 1.0;
            std::fill (result.coherence.begin(), result.coherence.end(), 0.0f);
        }

        publishedAverages.store (result.averages, std::memory_order_relaxed);
        return;
    }

    const auto weight = computeWeight();

    for (size_t k = 0; k < halfBins; ++k)
    {
        const std::complex<double> r (fftBufRef[k * 2], fftBufRef[k * 2 + 1]);
        const std::complex<double> m (fftBufMeas[k * 2], fftBufMeas[k * 2 + 1]);

        const auto xx = std::norm (r); // |R|²
        const auto yy = std::norm (m); // |M|²
        const auto xy = m * std::conj (r);

        if (averages == 0)
        {
            gxx[k] = xx;
            gyy[k] = yy;
            gxy[k] = xy;
        }
        else
        {
            gxx[k] += (xx - gxx[k]) * weight;
            gyy[k] += (yy - gyy[k]) * weight;
            gxy[k] += (xy - gxy[k]) * weight;
        }
    }

    // 実効平均数 n_eff = 1 / Σw_i²（Kish）と生信号レベルの指数平均（#176-3 / #184-1）
    if (averages == 0)
    {
        sumWeightSq = 1.0;
        avgMeasRawEnergy = measRawEnergy;
    }
    else
    {
        sumWeightSq = (1.0 - weight) * (1.0 - weight) * sumWeightSq + weight * weight;
        avgMeasRawEnergy += (measRawEnergy - avgMeasRawEnergy) * weight;
    }

    ++averages;

    // 内部ループの averages == 0 分岐は壊さず、公開側の値で制御する。
    // コヒーレンス確定判定（hasReliableCoherence）はこの公開平均数に基づくため、
    // updateResult() の前に確定する（#176-1 / #176-3）
    if (config.maxAverages <= 1)
    {
        // maxAverages == 1 は毎回単一フレーム上書き（実効平均 1）。γ² は定義上 1 になるため
        // 未確定のまま返す
        result.averages = 1;
        result.effectiveAverages = 1.0;
    }
    else
    {
        result.averages = (int) std::min<long long> (averages, std::numeric_limits<int>::max());
        result.effectiveAverages = sumWeightSq > 0.0 ? (1.0 / sumWeightSq) : (double) result.averages;
    }

    updateResult();
    publishedAverages.store (result.averages, std::memory_order_relaxed);
}

void TransferFunctionAccumulator::updateResult()
{
    const auto halfBins = (size_t) fftSize / 2 + 1;

    result.fftSize = fftSize;
    result.sampleRate = sampleRate;
    // averages は processFrame() 側で FIFO の実フレーム数 / 実効平均数として確定済み。
    // ここで上書きすると FIFO 深さ 1 の未確定判定（#176-1）が壊れるため触らない

    result.transfer.resize (halfBins);
    result.magnitudeDb.resize (halfBins);
    result.phaseDeg.resize (halfBins);
    result.coherence.resize (halfBins);
    result.refPowerDb.resize (halfBins);
    result.measPowerDb.resize (halfBins);

    const auto coherenceDefined = result.hasReliableCoherence();

    for (size_t k = 0; k < halfBins; ++k)
    {
        const auto xx = std::max (gxx[k], 1e-30);
        const auto yy = std::max (gyy[k], 1e-30);
        const auto h = gxy[k] / xx;

        result.transfer[k] = { (float) h.real(), (float) h.imag() };
        result.magnitudeDb[k] = (float) (20.0 * std::log10 (std::max (std::abs (h), 1e-9)));

        auto phaseDeg = std::arg (h) * 180.0 / juce::MathConstants<double>::pi;
        phaseDeg = std::remainder (phaseDeg, 360.0); // −180..180 に折り返す（仕様 3.1）
        result.phaseDeg[k] = (float) phaseDeg;

        // 平均1回では |Gxy|² = Gxx·Gyy なので γ² は全 bin で 1 になる。未確定として 0 を返す（#119）
        result.coherence[k] = coherenceDefined ? (float) juce::jlimit (0.0, 1.0, std::norm (gxy[k]) / (xx * yy))
                                               : 0.0f;

        // 窓ゲインは補正していない相対値（S/N表示では差を見るため問題ない）
        result.refPowerDb[k] = (float) (10.0 * std::log10 (xx));
        result.measPowerDb[k] = (float) (10.0 * std::log10 (yy));
    }

    // 時間領域の真の実効レベル（dBFS）。未正規化 FFT のスケールや窓に依存しない（#184-1）
    result.measRmsDb = (float) (10.0 * std::log10 (std::max (avgMeasRawEnergy / (double) fftSize, 1.0e-30)));
    result.hasMeasRmsDb = true;
}

void TransferFunctionAccumulator::recomputeFifoSums()
{
    framesSinceFifoRecompute = 0;
    std::fill (fifoSumXx.begin(), fifoSumXx.end(), 0.0);
    std::fill (fifoSumYy.begin(), fifoSumYy.end(), 0.0);
    std::fill (fifoSumXy.begin(), fifoSumXy.end(), std::complex<double>());
    fifoSumMeasEnergy = 0.0;

    for (int s = 0; s < fifoCount; ++s)
    {
        const auto& slot = fifoSlots[(size_t) s];

        for (size_t k = 0; k < fifoSumXx.size(); ++k)
        {
            fifoSumXx[k] += slot.xx[k];
            fifoSumYy[k] += slot.yy[k];
            fifoSumXy[k] += std::complex<double> (slot.xy[k]);
        }

        fifoSumMeasEnergy += (double) slot.measRawEnergy;
    }
}

void TransferFunctionAccumulator::copyResult (SpectrumFrame& resultOut) const
{
    const juce::ScopedLock sl (lock);
    resultOut = result;
}

int TransferFunctionAccumulator::getAverages() const
{
    // UI表示だけの読み出しでFFT処理中のロックを待たせない。
    return publishedAverages.load (std::memory_order_relaxed);
}

} // namespace eeq::dsp
