#include "ImpulseResponseBuilder.h"

#include "DelayEstimator.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>

namespace eeq::dsp
{

namespace
{
// bin ごとの重み（0..1）。無効な bin は 0、有効 bin は無効 bin からの距離に応じて余弦テーパー
std::vector<float> binWeights (const SpectrumFrame& frame, const ImpulseResponseOptions& options)
{
    const auto halfBins = frame.transfer.size();
    std::vector<bool> valid (halfBins, true);

    if (frame.refPowerDb.size() == halfBins)
    {
        float refPeak = -1.0e30f;

        for (const auto level : frame.refPowerDb)
            if (std::isfinite (level))
                refPeak = std::max (refPeak, level);

        for (size_t k = 0; k < halfBins; ++k)
            if (! std::isfinite (frame.refPowerDb[k]) || frame.refPowerDb[k] < refPeak - options.refFloorDbBelowPeak)
                valid[k] = false;
    }

    // 平均1回ではコヒーレンスが確定しないので判定しない（#119）
    if (frame.averages >= 2 && frame.coherence.size() == halfBins)
        for (size_t k = 0; k < halfBins; ++k)
            if (! (frame.coherence[k] >= options.minCoherence))
                valid[k] = false;

    for (size_t k = 0; k < halfBins; ++k)
    {
        const auto& h = frame.transfer[k];

        if (! std::isfinite (h.real()) || ! std::isfinite (h.imag()))
            valid[k] = false;
    }

    // 無効 bin までの距離（両方向）を求めてテーパーをかける
    const auto taper = options.taperBins > 0 ? options.taperBins
                                             : std::max (4, frame.fftSize / 1024);
    std::vector<int> distance (halfBins, std::numeric_limits<int>::max() / 2);
    int last = -1;

    for (size_t k = 0; k < halfBins; ++k)
    {
        if (! valid[k])
            last = (int) k;

        if (last >= 0)
            distance[k] = (int) k - last;
    }

    last = -1;

    for (size_t k = halfBins; k-- > 0;)
    {
        if (! valid[k])
            last = (int) k;

        if (last >= 0)
            distance[k] = std::min (distance[k], last - (int) k);
    }

    std::vector<float> weights (halfBins, 1.0f);

    for (size_t k = 0; k < halfBins; ++k)
    {
        if (! valid[k])
            weights[k] = 0.0f;
        else if (distance[k] < taper)
            weights[k] = (float) (0.5 * (1.0 - std::cos (juce::MathConstants<double>::pi
                                                         * (double) distance[k] / (double) taper)));
    }

    return weights;
}
} // namespace

ImpulseResponse buildImpulseResponse (const SpectrumFrame& frame, const ImpulseResponseOptions& options)
{
    ImpulseResponse out;
    out.sampleRate = frame.sampleRate;

    const auto halfBins = (int) frame.transfer.size();

    if (halfBins < 2 || frame.fftSize <= 0)
        return out;

    const auto n = frame.fftSize;
    out.fftSize = n;

    if (halfBins != n / 2 + 1)
        return out; // SpectrumFrame とサイズが整合していない

    juce::dsp::FFT fft ([n] { int order = 0; while ((1 << (order + 1)) <= n) ++order; return order; }());

    // エルミート対称なフルスペクトルを組み立てて実数逆FFTへ
    // Ref にエネルギーが無い bin・γ² が低い bin は 0 にしてテーパーをかける（#115）
    const auto weights = binWeights (frame, options);
    std::vector<float> buffer ((size_t) n * 2, 0.0f);

    // フレームに織り込み済みの遅延（Ref 遅延補償・システム補正: issue #106 / #108）を戻して、
    // IR を実時間（出力から入力まで）の位置に置く。
    //
    // embedded 全体を長さ n の循環 IFFT の位相に折り込むと、embedded >= n/2 で mod n の
    // 循環エリアシングが起き、負の遅延は n-1 に化ける（D-2）。そこで整数部は IFFT の後で
    // 線形シフト（表示波形用。末尾のはみ出しは捨て、循環折り返しを起こさない）、
    // 小数部だけを位相回転として IFFT に掛け、ピーク位置は相対 IR のピークを [-n/2, n/2) に折り返してから embedded を足して求める。
    const auto embedded = frame.refDelaySamples;
    const auto intDelay = std::round (embedded);
    const auto fracDelay = embedded - intDelay;

    for (int k = 0; k <= n / 2; ++k)
    {
        const auto w = weights[(size_t) k];

        if (w <= 0.0f)
            continue;

        auto h = std::complex<double> (frame.transfer[(size_t) k].real(), frame.transfer[(size_t) k].imag()) * (double) w;

        if (fracDelay != 0.0)
            h *= std::polar (1.0, -2.0 * juce::MathConstants<double>::pi * (double) k * fracDelay / (double) n);

        buffer[(size_t) k * 2] = (float) h.real();
        buffer[(size_t) k * 2 + 1] = (float) h.imag();
    }

    for (int k = n / 2 + 1; k < n; ++k)
    {
        buffer[(size_t) k * 2] = buffer[(size_t) (n - k) * 2];
        buffer[(size_t) k * 2 + 1] = -buffer[(size_t) (n - k) * 2 + 1];
    }

    fft.performRealOnlyInverseTransform (buffer.data());

    // JUCE の実数逆FFTは 1/N 正規化済み（H=1 が単位インパルスになる）。
    // buffer は embedded を含まない相対 IR（小数部の遅延だけが掛かっている）。
    // ピーク位置は相対 IR から求め、[-n/2, n/2) に折り返してから embedded を足す。
    // 長さ n の循環列のピークをそのまま使うと、負の遅延が n-1 に化け、
    // embedded >= n/2 で mod n エリアシングが起きる（D-2）。
    int peakIndex = 0;
    double peakAbs = 0.0;

    for (int i = 0; i < n; ++i)
    {
        const auto a = std::abs ((double) buffer[(size_t) i]);

        if (a > peakAbs)
        {
            peakAbs = a;
            peakIndex = i;
        }
    }

    // 符号付きの値でサブサンプル補間する（#118）
    const auto fractional = subsamplePeakOffset (buffer.data(), n, peakIndex);
    auto relPeak = (double) peakIndex + fractional;

    if (relPeak > 0.5 * (double) n)
        relPeak -= (double) n;

    // 表示波形は embedded の整数部だけ線形シフトした位置に置く（DelayIrTab は out.samples を
    // 0..n-1 で描画する）。循環シフトにすると、長い窓に含まれる後期残響（末尾側）が先頭へ
    // 折り返り、物理音の存在しない 5.8 ms 付近に偽ピークが立つ（A-3 / W6-2）。
    // 末尾からはみ出す分は捨て、負の相対時間（プリリンギング）は先頭前へは折り返さない。
    const auto intShift = std::llround (intDelay);
    // preGuard = n / 16（#180）:
    // 直接音付近の負の相対時間（帯域制限・最小位相外成分によるプリリンギング）を intShift の手前側に
    // 収めつつ、後半側 [n/16, n - n/16) に位置する後期残響が循環 IFFT の負時間側へ折り返して
    // 偽ピークを作らないよう切り分ける保護幅。前提: 実測遅延 < IR長 (n) / 2。
    const auto preGuard = n / 16;
    out.samples.assign ((size_t) n, 0.0f);

    for (int i = 0; i < n - preGuard; ++i)
    {
        const auto dest = intShift + (long long) i;

        if (dest >= 0 && dest < (long long) n)
            out.samples[(size_t) dest] = buffer[(size_t) i];
    }

    for (int i = n - preGuard; i < n; ++i)
    {
        const auto dest = intShift - (long long) (n - i);

        if (dest >= 0 && dest < (long long) n)
            out.samples[(size_t) dest] = buffer[(size_t) i];
    }

    out.peakTimeSamples = relPeak + intDelay;
    out.peakValue = buffer[(size_t) peakIndex];

    return out;
}

} // namespace eeq::dsp
