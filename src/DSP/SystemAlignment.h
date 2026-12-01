#pragma once

#include "TransferFunctionAccumulator.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

// 系統合わせ（サブ↔メイン・メイン↔後方など、別々に測った 2 系統の合成を予測して合わせる）。
// すべて純粋関数（UI から切り離してテストできるように）。
//
// 時間の基準: SpectrumFrame の transfer は「Ref 遅延補償・システム補正で取り除いた遅延
// refDelaySamples」を含まない。2 つのスナップショットを測ったときの遅延補償は普通は違うので、
// ここでは両方を H_true = transfer · e^{-j2πf·refDelaySamples/fs}（出力から入力までの実時間）へ
// 戻してから比べる。これで「同じ出力から同時に鳴らしたときの到達」を同じ時間軸で扱える。
//
// 遅延の向き: relDelayMs = 「B に入れる遅延 − A に入れる遅延」。正なら B を遅らせ、
// 負なら A を |relDelayMs| 遅らせる（合成の形は差だけで決まる）。
namespace eeq::dsp::align
{

constexpr double pi = 3.14159265358979323846;

/** A の bin ごとに、A と B（同じ周波数の値）を実時間の基準でそろえた組 */
struct PairData
{
    std::vector<double> freq;                 // Hz（A の bin 周波数）
    std::vector<std::complex<double>> a, b;   // 実時間の H
    std::vector<double> weight;               // min(γ²A, γ²B)。コヒーレンスが未確定なら 1
};

/** frame の f における実時間の H（最寄りの bin の値を、正確な f で refDelay ぶん回す） */
inline std::complex<double> trueResponseAt (const SpectrumFrame& frame, double f, float* coherenceOut = nullptr)
{
    const auto bins = (int) frame.transfer.size();

    if (bins < 2 || frame.fftSize <= 0 || frame.sampleRate <= 0.0)
    {
        if (coherenceOut != nullptr) *coherenceOut = 0.0f;
        return {};
    }

    const auto binWidth = frame.sampleRate / (double) frame.fftSize;
    const auto k = std::clamp ((int) std::lround (f / binWidth), 0, bins - 1);
    const std::complex<double> h (frame.transfer[(size_t) k].real(), frame.transfer[(size_t) k].imag());

    if (coherenceOut != nullptr)
        *coherenceOut = ! frame.hasReliableCoherence() ? 1.0f
                      : (size_t) k < frame.coherence.size() ? frame.coherence[(size_t) k] : 0.0f;

    const auto tau = frame.refDelaySamples / frame.sampleRate;
    return tau != 0.0 ? h * std::polar (1.0, -2.0 * pi * f * tau) : h;
}

/** 2 つのフレームを fLo..fHi の A の bin でそろえる */
inline PairData makePair (const SpectrumFrame& frameA, const SpectrumFrame& frameB, double fLo = 15.0, double fHi = 20000.0)
{
    PairData pair;
    const auto bins = (int) frameA.transfer.size();

    if (bins < 2 || frameA.fftSize <= 0 || frameB.transfer.size() < 2)
        return pair;

    const auto binWidth = frameA.sampleRate / (double) frameA.fftSize;
    const auto nyquist = std::min (frameA.sampleRate, frameB.sampleRate) * 0.5;
    const auto kLo = std::max (1, (int) std::ceil (fLo / binWidth));
    const auto kHi = std::min (bins - 1, (int) std::floor (std::min (fHi, nyquist * 0.98) / binWidth));

    for (int k = kLo; k <= kHi; ++k)
    {
        const auto f = (double) k * binWidth;
        float cohA = 0.0f, cohB = 0.0f;
        const auto a = trueResponseAt (frameA, f, &cohA);
        const auto b = trueResponseAt (frameB, f, &cohB);
        pair.freq.push_back (f);
        pair.a.push_back (a);
        pair.b.push_back (b);
        pair.weight.push_back (std::max (0.0, (double) std::min (cohA, cohB)));
    }

    return pair;
}

/** 合成の条件。g = 10^(dB/20)、極性は B の反転、遅延は B − A */
struct SumParams
{
    double relDelayMs = 0.0;
    bool invertB = false;
    double trimADb = 0.0;
    double trimBDb = 0.0;
};

inline double dbToGain (double db) noexcept { return std::pow (10.0, db / 20.0); }
inline double gainToDb (double g) noexcept { return 20.0 * std::log10 (std::max (g, 1.0e-12)); }

/** 条件をかけた A と B（合成の各成分）。B の遅延が正なら B に、負なら A に遅延をかける */
inline void applyParams (double f, std::complex<double> a, std::complex<double> b, const SumParams& p,
                         std::complex<double>& aOut, std::complex<double>& bOut) noexcept
{
    const auto w = 2.0 * pi * f * p.relDelayMs * 0.001;
    aOut = a * dbToGain (p.trimADb);
    bOut = b * dbToGain (p.trimBDb) * (p.invertB ? -1.0 : 1.0) * std::polar (1.0, -w);
}

/** 予測した合成 H_sum(f) = gA·HA + gB·pB·HB·e^{-j2πfΔt}（bin ごと） */
inline std::vector<std::complex<double>> predictSum (const PairData& pair, const SumParams& p)
{
    std::vector<std::complex<double>> out (pair.freq.size());

    for (size_t i = 0; i < pair.freq.size(); ++i)
    {
        std::complex<double> a, b;
        applyParams (pair.freq[i], pair.a[i], pair.b[i], p, a, b);
        out[i] = a + b;
    }

    return out;
}

/** 表示用の分数オクターブ平滑（パワー平均）。gridFreqs の各点について dB を返す */
struct Traces
{
    std::vector<double> freq;
    std::vector<double> aDb, bDb, sumDb, idealDb; // ideal = |A|+|B|（位相が完全にそろったときの合成）
};

inline std::vector<double> logGrid (double fLo, double fHi, int pointsPerOctave)
{
    std::vector<double> grid;
    const auto step = std::pow (2.0, 1.0 / std::max (1, pointsPerOctave));

    for (auto f = fLo; f <= fHi * 1.0001; f *= step)
        grid.push_back (f);

    return grid;
}

inline Traces computeTraces (const PairData& pair, const SumParams& p, const std::vector<double>& grid, double smoothingOct = 1.0 / 12.0)
{
    Traces t;
    t.freq = grid;
    const auto half = std::pow (2.0, smoothingOct * 0.5);
    const auto n = pair.freq.size();

    for (const auto f : grid)
    {
        double pa = 0.0, pb = 0.0, ps = 0.0, pi2 = 0.0;
        int count = 0;

        // 帯域の bin（二分探索）。帯域に bin が無ければ最寄りの 1 点
        const auto lo = std::lower_bound (pair.freq.begin(), pair.freq.end(), f / half);
        const auto hi = std::upper_bound (pair.freq.begin(), pair.freq.end(), f * half);
        auto first = (size_t) (lo - pair.freq.begin());
        auto last = (size_t) (hi - pair.freq.begin());

        if (first >= last)
        {
            if (n == 0)
                break;
            first = std::min (first, n - 1);
            if (first > 0 && std::abs (pair.freq[first - 1] - f) < std::abs (pair.freq[first] - f))
                --first;
            last = first + 1;
        }

        for (auto i = first; i < last; ++i)
        {
            std::complex<double> a, b;
            applyParams (pair.freq[i], pair.a[i], pair.b[i], p, a, b);
            pa += std::norm (a);
            pb += std::norm (b);
            ps += std::norm (a + b);
            const auto ideal = std::abs (a) + std::abs (b);
            pi2 += ideal * ideal;
            ++count;
        }

        if (count == 0)
            continue;

        t.aDb.push_back (10.0 * std::log10 (std::max (pa / count, 1.0e-24)));
        t.bDb.push_back (10.0 * std::log10 (std::max (pb / count, 1.0e-24)));
        t.sumDb.push_back (10.0 * std::log10 (std::max (ps / count, 1.0e-24)));
        t.idealDb.push_back (10.0 * std::log10 (std::max (pi2 / count, 1.0e-24)));
    }

    t.freq.resize (t.aDb.size());
    return t;
}

/** 1 つのフレームの振幅（実測の「全体」の重ね描き用）。同じ平滑 */
inline std::vector<double> smoothedMagnitudeDb (const SpectrumFrame& frame, const std::vector<double>& grid, double smoothingOct = 1.0 / 12.0)
{
    std::vector<double> out;
    const auto bins = (int) frame.transfer.size();

    if (bins < 2 || frame.fftSize <= 0)
        return out;

    const auto binWidth = frame.sampleRate / (double) frame.fftSize;
    const auto half = std::pow (2.0, smoothingOct * 0.5);

    for (const auto f : grid)
    {
        auto k0 = std::max (1, (int) std::ceil (f / half / binWidth));
        auto k1 = std::min (bins - 1, (int) std::floor (f * half / binWidth));

        if (k1 < k0)
            k0 = k1 = std::clamp ((int) std::lround (f / binWidth), 1, bins - 1);

        double power = 0.0;
        for (int k = k0; k <= k1; ++k)
            power += std::norm (std::complex<double> (frame.transfer[(size_t) k].real(), frame.transfer[(size_t) k].imag()));

        out.push_back (10.0 * std::log10 (std::max (power / (k1 - k0 + 1), 1.0e-24)));
    }

    return out;
}

/** 帯域 [f/2^oct, f·2^oct] の bin（コヒーレンス ≥ minCoherence）。足りなければしきい値を外す */
inline std::vector<size_t> bandBins (const PairData& pair, double fLo, double fHi, double minCoherence, bool* lowCoherence = nullptr,
                                     int* usableBins = nullptr, int* totalBins = nullptr)
{
    std::vector<size_t> all, good;

    for (size_t i = 0; i < pair.freq.size(); ++i)
        if (pair.freq[i] >= fLo && pair.freq[i] <= fHi)
        {
            all.push_back (i);
            if (pair.weight[i] >= minCoherence)
                good.push_back (i);
        }

    const bool enough = good.size() >= 4 && good.size() * 4 >= all.size();
    if (usableBins != nullptr) *usableBins = (int) good.size();
    if (totalBins != nullptr) *totalBins = (int) all.size();

    if (lowCoherence != nullptr)
        *lowCoherence = ! enough;

    return enough ? good : all;
}

/** 合成の良さ（帯域内）。 */
struct SumQuality
{
    bool valid = false;
    double sumAtCrossoverDb = 0.0;   // クロスオーバー ±1/6 oct の合成レベル
    double idealAtCrossoverDb = 0.0; // 同じ帯域の |A|+|B|（位相が完全にそろったとき）
    double worstDipDb = 0.0;         // 帯域内で、合成が大きい方の単体より何 dB 下がるか（打ち消し。負の値）
    double worstDipHz = 0.0;
    double efficiency = 0.0;         // Σw|sum| / Σw(|A|+|B|)（1 = 完全にそろっている）
    bool lowCoherence = false;
};

inline SumQuality evaluateSum (const PairData& pair, const SumParams& p, double crossoverHz, double octaves = 1.0,
                               double minCoherence = 0.5)
{
    SumQuality q;

    if (crossoverHz <= 0.0 || pair.freq.empty())
        return q;

    const auto span = std::pow (2.0, octaves);
    const auto bins = bandBins (pair, crossoverHz / span, crossoverHz * span, minCoherence, &q.lowCoherence);

    if (bins.empty())
        return q;

    double num = 0.0, den = 0.0;
    double xs = 0.0, xi = 0.0;
    int xn = 0;
    const auto narrow = std::pow (2.0, 1.0 / 6.0);
    q.worstDipDb = 1.0e9;

    for (const auto i : bins)
    {
        std::complex<double> a, b;
        applyParams (pair.freq[i], pair.a[i], pair.b[i], p, a, b);
        const auto s = std::abs (a + b);
        const auto ideal = std::abs (a) + std::abs (b);
        const auto w = std::max (pair.weight[i], 0.05);
        num += w * s;
        den += w * ideal;

        const auto louder = std::max (std::abs (a), std::abs (b));
        const auto dip = gainToDb (s) - gainToDb (louder);

        if (dip < q.worstDipDb)
        {
            q.worstDipDb = dip;
            q.worstDipHz = pair.freq[i];
        }

        if (pair.freq[i] >= crossoverHz / narrow && pair.freq[i] <= crossoverHz * narrow)
        {
            xs += s * s;
            xi += ideal * ideal;
            ++xn;
        }
    }

    if (den <= 0.0)
        return q;

    q.efficiency = num / den;

    if (xn > 0)
    {
        q.sumAtCrossoverDb = 10.0 * std::log10 (std::max (xs / xn, 1.0e-24));
        q.idealAtCrossoverDb = 10.0 * std::log10 (std::max (xi / xn, 1.0e-24));
    }

    q.valid = true;
    return q;
}

/** 位相合わせの結果 */
struct AlignResult
{
    bool valid = false;
    double relDelayMs = 0.0;   // B − A
    bool invertB = false;
    double efficiency = 0.0;   // その条件での合成の良さ（0..1）
    bool lowCoherence = false;
    int candidates = 0;        // ほぼ同じ良さの候補（2π のあいまいさ）の数
    int usableBins = 0, totalBins = 0;
};

/** クロスオーバー付近の位相合わせ。centerMs（到達差を打ち消す追加遅延 B−A）の ±rangeMs で、
    両極性について合成のエネルギー（コヒーレンス重み付き）が最大になる遅延を探す。
    帯域が狭いと 1 周期（1/f）ずれた解もほぼ同じ良さになる（2π のあいまいさ）ので、
    最良の 99% 以内の候補のうち centerMs に最も近いものを選ぶ */
inline AlignResult alignByPhase (const PairData& pair, double crossoverHz, double centerMs, double rangeMs = 20.0,
                                 double octaves = 1.0, double minCoherence = 0.5, double trimADb = 0.0, double trimBDb = 0.0)
{
    AlignResult result;

    if (crossoverHz <= 0.0 || pair.freq.empty())
        return result;

    const auto span = std::pow (2.0, octaves);
    const auto bins = bandBins (pair, crossoverHz / span, crossoverHz * span, minCoherence,
                                &result.lowCoherence, &result.usableBins, &result.totalBins);

    if (bins.size() < 2)
        return result;

    const auto gA = dbToGain (trimADb), gB = dbToGain (trimBDb);

    // B の遅延 d に対する Σ w|A + pB e^{-jωd}|² を、正規化して返す
    double norm = 0.0;
    for (const auto i : bins)
    {
        const auto ideal = gA * std::abs (pair.a[i]) + gB * std::abs (pair.b[i]);
        norm += std::max (pair.weight[i], 0.05) * ideal * ideal;
    }

    if (norm <= 0.0)
        return result;

    auto score = [&] (double delayMs, bool invert)
    {
        double e = 0.0;
        for (const auto i : bins)
        {
            const auto b = pair.b[i] * gB * (invert ? -1.0 : 1.0) * std::polar (1.0, -2.0 * pi * pair.freq[i] * delayMs * 0.001);
            e += std::max (pair.weight[i], 0.05) * std::norm (pair.a[i] * gA + b);
        }
        return e / norm;
    };

    constexpr double step = 0.02;
    const auto steps = (int) std::round (2.0 * rangeMs / step);

    struct Peak { double delay; bool invert; double value; };
    std::vector<Peak> peaks;
    double best = 0.0;

    for (const bool invert : { false, true })
    {
        std::vector<double> values ((size_t) steps + 1);

        for (int s = 0; s <= steps; ++s)
            values[(size_t) s] = score (centerMs - rangeMs + s * step, invert);

        for (int s = 0; s <= steps; ++s)
        {
            const auto v = values[(size_t) s];
            const auto left = s > 0 ? values[(size_t) s - 1] : -1.0;
            const auto right = s < steps ? values[(size_t) s + 1] : -1.0;

            if (v >= left && v >= right)
            {
                // 放物線補間
                double offset = 0.0;
                if (s > 0 && s < steps)
                {
                    const auto denom = left - 2.0 * v + right;
                    if (std::abs (denom) > 1.0e-15)
                        offset = std::clamp (0.5 * (left - right) / denom, -0.5, 0.5);
                }

                peaks.push_back ({ centerMs - rangeMs + (s + offset) * step, invert, v });
                best = std::max (best, v);
            }
        }
    }

    if (peaks.empty() || best <= 0.0)
        return result;

    const Peak* chosen = nullptr;

    for (const auto& peak : peaks)
    {
        if (peak.value < best * 0.99)
            continue;

        ++result.candidates;

        if (chosen == nullptr || std::abs (peak.delay - centerMs) < std::abs (chosen->delay - centerMs))
            chosen = &peak;
    }

    result.valid = chosen != nullptr;

    if (chosen != nullptr)
    {
        result.relDelayMs = chosen->delay;
        result.invertB = chosen->invert;
        SumParams p;
        p.relDelayMs = chosen->delay;
        p.invertB = chosen->invert;
        p.trimADb = trimADb;
        p.trimBDb = trimBDb;
        result.efficiency = evaluateSum (pair, p, crossoverHz, octaves, minCoherence).efficiency;
    }

    return result;
}

/** 帯域レベル（パワー平均・コヒーレンス重み）。dB */
struct LevelResult
{
    bool valid = false;
    double levelADb = 0.0, levelBDb = 0.0;
    double differenceDb = 0.0;   // B − A
    double recommendedTrimBDb = 0.0; // B をこれだけ動かすと A と同じレベル
};

inline LevelResult levelDifference (const PairData& pair, double fLo, double fHi, double minCoherence = 0.5)
{
    LevelResult r;
    const auto bins = bandBins (pair, fLo, fHi, minCoherence);

    if (bins.empty())
        return r;

    double pa = 0.0, pb = 0.0, w = 0.0;
    for (const auto i : bins)
    {
        const auto wi = std::max (pair.weight[i], 0.05);
        pa += wi * std::norm (pair.a[i]);
        pb += wi * std::norm (pair.b[i]);
        w += wi;
    }

    if (w <= 0.0 || pa <= 0.0 || pb <= 0.0)
        return r;

    r.levelADb = 10.0 * std::log10 (pa / w);
    r.levelBDb = 10.0 * std::log10 (pb / w);
    r.differenceDb = r.levelBDb - r.levelADb;
    r.recommendedTrimBDb = -r.differenceDb;
    r.valid = true;
    return r;
}

/** 低域専用の系統（サブ）らしいか: 40–120 Hz に対して 400 Hz–4 kHz が 15 dB 以上低い */
inline bool looksLikeSubwoofer (const SpectrumFrame& frame)
{
    const auto bins = (int) frame.transfer.size();

    if (bins < 2 || frame.fftSize <= 0)
        return false;

    const auto binWidth = frame.sampleRate / (double) frame.fftSize;

    auto bandPower = [&] (double lo, double hi)
    {
        double p = 0.0;
        int n = 0;
        for (int k = std::max (1, (int) std::ceil (lo / binWidth)); k <= std::min (bins - 1, (int) std::floor (hi / binWidth)); ++k, ++n)
            p += std::norm (std::complex<double> (frame.transfer[(size_t) k].real(), frame.transfer[(size_t) k].imag()));
        return n > 0 ? p / n : 0.0;
    };

    const auto low = bandPower (40.0, 120.0);
    const auto mid = bandPower (400.0, 4000.0);
    return low > 0.0 && 10.0 * std::log10 (std::max (mid, 1.0e-30) / low) < -15.0;
}

/** 2 つの振幅が交わる周波数（40–500 Hz で差が 6 dB 以内のうち最も近い所）。見つからなければ 0 */
inline double estimateCrossover (const PairData& pair, double fLo = 40.0, double fHi = 500.0)
{
    // 1/6 oct で平滑してから比べる（bin ごとの凹凸で外れないように）
    const auto grid = logGrid (fLo, fHi, 24);
    const auto t = computeTraces (pair, {}, grid, 1.0 / 6.0);
    double bestDiff = 6.0, best = 0.0;

    for (size_t i = 0; i < t.freq.size(); ++i)
    {
        const auto diff = std::abs (t.aDb[i] - t.bDb[i]);
        if (diff < bestDiff)
        {
            bestDiff = diff;
            best = t.freq[i];
        }
    }

    return best;
}

/** 記録する遅延（各系統の「入れる値」）。基準 A にすでに記録した遅延 baseA を保ったまま、
    B − A = relDelayMs になるようにする。B を A より早くしなければならないときは A を遅らせる */
struct DelayAssignment
{
    double delayAMs = 0.0, delayBMs = 0.0;
    bool changesA = false; // A の値も変わる（A と合わせた他の系統も同じだけ遅らせる必要がある）
};

inline DelayAssignment assignDelays (double baseAMs, double relDelayMs) noexcept
{
    DelayAssignment d;
    const auto target = baseAMs + relDelayMs;

    if (target >= 0.0)
    {
        d.delayAMs = baseAMs;
        d.delayBMs = target;
    }
    else
    {
        d.delayAMs = baseAMs - target;
        d.delayBMs = 0.0;
        d.changesA = true;
    }

    return d;
}

} // namespace eeq::dsp::align
