#pragma once

#include "ImpulseResponseBuilder.h"
#include "PEQ.h"
#include "TransferFunctionAccumulator.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace eeq::dsp::acoustics
{

/** 検出された空間共振・ハウリング要因ピーク（Issue #156 / #158） */
struct ResonanceMode
{
    double frequencyHz = 0.0;
    double prominenceDb = 0.0;
    double q = 0.0;
    double decaySeconds = 0.0;
    bool highRingRisk = false;
};

/** 測定伝達関数（および任意の IR）から空間共振モードを検出する（Issue #156） */
[[nodiscard]] inline std::vector<ResonanceMode> detectResonances (const SpectrumFrame& tf,
                                                                    const ImpulseResponse* ir = nullptr,
                                                                    double fMin = 40.0,
                                                                    double fMax = 8000.0,
                                                                    double minProminenceDb = 3.5)
{
    std::vector<ResonanceMode> modes;
    if (tf.fftSize <= 0 || tf.sampleRate <= 0.0 || tf.magnitudeDb.size() < 8)
        return modes;

    const int maxBin = (int) tf.magnitudeDb.size() - 1;
    const double binHz = tf.sampleRate / (double) tf.fftSize;
    const double lo = std::max (20.0, fMin);
    const double hi = std::min (tf.sampleRate * 0.45, fMax);
    if (! (hi > lo * 1.1))
        return modes;

    const bool checkCoh = tf.hasReliableCoherence() && tf.coherence.size() == tf.magnitudeDb.size();
    const double octSpan = std::pow (2.0, 0.65);

    std::vector<double> scratch;
    scratch.reserve (64);

    auto localMedian = [&] (int centerK) -> double
    {
        const double fc = (double) centerK * binHz;
        const int kLo = std::clamp ((int) std::floor ((fc / octSpan) / binHz), 1, maxBin);
        const int kHi = std::clamp ((int) std::ceil ((fc * octSpan) / binHz), kLo, maxBin);
        scratch.clear();
        for (int k = kLo; k <= kHi; ++k)
        {
            const float mag = tf.magnitudeDb[(size_t) k];
            if (std::isfinite (mag))
                scratch.push_back ((double) mag);
        }
        if (scratch.empty())
            return 0.0;
        const size_t mid = scratch.size() / 2;
        std::nth_element (scratch.begin(), scratch.begin() + (ptrdiff_t) mid, scratch.end());
        return scratch[mid];
    };

    auto estimateIrDecaySec = [&] (double targetHz) -> double
    {
        if (ir == nullptr || ir->samples.size() < 64 || ir->sampleRate <= 0.0 || targetHz <= 0.0)
            return 0.0;

        // 対象周波数に同調した Q≈8 バイクアッドで狭帯域抽出し、後半と前半のエンベロープ減衰から T60 を推定
        const double fs = ir->sampleRate;
        const double fc = std::clamp (targetHz, 20.0, fs * 0.45);
        constexpr double twoPi = 6.283185307179586476925286766559;
        const double w0 = twoPi * fc / fs;
        const double alpha = std::sin (w0) / (2.0 * 8.0);
        const double a0 = 1.0 + alpha;
        const double b0 = alpha / a0;
        const double b2 = -alpha / a0;
        const double a1 = (-2.0 * std::cos (w0)) / a0;
        const double a2 = (1.0 - alpha) / a0;

        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
        const size_t n = ir->samples.size();
        const int blocks = 12;
        const size_t blockLen = std::max<size_t> (1, n / (size_t) blocks);
        std::vector<double> blockDb ((size_t) blocks, -160.0);

        for (int b = 0; b < blocks; ++b)
        {
            const size_t start = (size_t) b * blockLen;
            const size_t end = (b == blocks - 1) ? n : std::min (n, start + blockLen);
            double eSum = 0.0;
            size_t count = 0;
            for (size_t i = start; i < end; ++i)
            {
                const double x = (double) ir->samples[i];
                const double y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1;
                x1 = x;
                y2 = y1;
                y1 = y;
                eSum += y * y;
                ++count;
            }
            const double meanE = count > 0 ? (eSum / (double) count) : 1.0e-16;
            blockDb[(size_t) b] = 10.0 * std::log10 (std::max (meanE, 1.0e-16));
        }

        const double earlyDb = blockDb[0];
        for (int b = 1; b < blocks; ++b)
        {
            if (earlyDb - blockDb[(size_t) b] >= 15.0)
            {
                const double dt = ((double) b * (double) blockLen) / fs;
                const double drop = std::max (1.0, earlyDb - blockDb[(size_t) b]);
                return std::clamp (dt * (60.0 / drop), 0.05, 8.0);
            }
        }
        return std::clamp (((double) n / fs) * 1.5, 0.1, 8.0);
    };

    const int kStart = std::clamp ((int) std::ceil (lo / binHz), 2, maxBin - 1);
    const int kEnd = std::clamp ((int) std::floor (hi / binHz), kStart, maxBin - 1);

    for (int k = kStart; k <= kEnd; ++k)
    {
        if (checkCoh && tf.coherence[(size_t) k] < 0.4f)
            continue;

        const double v = (double) tf.magnitudeDb[(size_t) k];
        if (! std::isfinite (v))
            continue;
        if (v < (double) tf.magnitudeDb[(size_t) (k - 1)] || v < (double) tf.magnitudeDb[(size_t) (k + 1)])
            continue;

        const double base = localMedian (k);
        const double prom = v - base;
        if (prom < minProminenceDb)
            continue;

        // −3 dB 帯域幅から Q を推定
        const double halfPowerDb = v - 3.0;
        int kl = k;
        while (kl > 1 && (double) tf.magnitudeDb[(size_t) kl] > halfPowerDb && (k - kl) < 64)
            --kl;
        int kh = k;
        while (kh < maxBin && (double) tf.magnitudeDb[(size_t) kh] > halfPowerDb && (kh - k) < 64)
            ++kh;

        const double f0 = (double) k * binHz;
        const double bw = std::max (binHz, (double) (kh - kl) * binHz);
        const double estQ = std::clamp (f0 / bw, 1.0, 24.0);
        const double decaySec = estimateIrDecaySec (f0);

        ResonanceMode m;
        m.frequencyHz = f0;
        m.prominenceDb = prom;
        m.q = estQ;
        m.decaySeconds = decaySec;
        m.highRingRisk = (estQ >= 5.0) || (prom >= 6.0) || (decaySec >= 1.2);

        // 1/12 oct 以内の重複ピークをまとめる
        const double mergeRatio = std::pow (2.0, 1.0 / 12.0);
        bool merged = false;
        for (auto& existing : modes)
        {
            const double ratio = std::max (existing.frequencyHz, m.frequencyHz)
                                 / std::max (1.0, std::min (existing.frequencyHz, m.frequencyHz));
            if (ratio <= mergeRatio)
            {
                if (m.prominenceDb > existing.prominenceDb)
                    existing = m;
                merged = true;
                break;
            }
        }
        if (! merged)
            modes.push_back (m);
    }

    std::sort (modes.begin(), modes.end(),
               [] (const ResonanceMode& a, const ResonanceMode& b) { return a.prominenceDb > b.prominenceDb; });
    return modes;
}

/** 観客入り伝達関数変化予測の入力条件（Issue #157） */
struct AudiencePredictionInput
{
    double roomVolumeM3 = 500.0;
    int audienceCount = 200;
    double emptyRtMidSec = 1.4;
    double temperatureC = 20.0;
    double humidityPercent = 50.0;
    double directToReverbRatioDb = 0.0;
};

namespace detail
{
[[nodiscard]] inline double personAbsorptionM2At (double freqHz) noexcept
{
    // Beranek / Meyer 標準値: 人体 1 名あたりの吸音面積 [m²] (1/1 oct 格子)
    struct Node { double hz; double alpha; };
    static constexpr Node table[9] {
        { 63.0,    0.10 },
        { 125.0,   0.16 },
        { 250.0,   0.28 },
        { 500.0,   0.44 },
        { 1000.0,  0.52 },
        { 2000.0,  0.55 },
        { 4000.0,  0.54 },
        { 8000.0,  0.50 },
        { 16000.0, 0.46 }
    };

    if (freqHz <= table[0].hz)
        return table[0].alpha;
    if (freqHz >= table[8].hz)
        return table[8].alpha;

    const double lf = std::log2 (freqHz);
    for (int i = 0; i < 8; ++i)
    {
        if (freqHz <= table[i + 1].hz)
        {
            const double l0 = std::log2 (table[i].hz);
            const double l1 = std::log2 (table[i + 1].hz);
            const double t = (lf - l0) / std::max (1.0e-9, l1 - l0);
            return table[i].alpha + (table[i + 1].alpha - table[i].alpha) * t;
        }
    }
    return table[8].alpha;
}

/** ISO 9613-1 準拠の簡易空気吸収減衰係数 [dB/m] */
[[nodiscard]] inline double airAbsorptionDbPerM (double freqHz, double tempC, double rhPct) noexcept
{
    const double tK = std::clamp (tempC + 273.15, 240.0, 330.0);
    const double t0 = 293.15;
    const double h = std::clamp (rhPct, 5.0, 100.0);
    const double f = std::max (20.0, freqHz);

    const double frO = 24.0 + 4.04e4 * (h * 0.01 * (0.02 + h * 0.01) / (0.391 + h * 0.01));
    const double frN = std::pow (tK / t0, -0.5)
                       * (9.0 + 280.0 * (h * 0.01) * std::exp (-4.17 * (std::pow (tK / t0, -1.0 / 3.0) - 1.0)));

    const double fSq = f * f;
    const double alphaNp = 8.686 * fSq
                           * (1.84e-11 * std::sqrt (tK / t0)
                              + std::pow (tK / t0, -2.5)
                                    * (0.01275 * std::exp (-2239.1 / tK) / (frO + fSq / frO)
                                       + 0.1068 * std::exp (-3352.0 / tK) / (frN + fSq / frN)));
    return std::max (0.0, alphaNp);
}
} // namespace detail

/** 空席測定から満席（audienceCount 人）時の周波数別レベル変化予測 [dB]（通常は負値）を返す（Issue #157） */
[[nodiscard]] inline std::vector<double> predictAudienceDeltaDb (const std::vector<double>& freqsHz,
                                                                 const AudiencePredictionInput& in)
{
    std::vector<double> delta (freqsHz.size(), 0.0);
    if (freqsHz.empty() || in.audienceCount <= 0)
        return delta;

    const double volume = std::max (40.0, in.roomVolumeM3);
    const double rtEmpty = std::max (0.2, in.emptyRtMidSec);
    const double aEmpty = 0.161 * volume / rtEmpty;
    const double drRatio = std::pow (10.0, std::clamp (in.directToReverbRatioDb, -12.0, 12.0) / 10.0);
    const double meanPathM = 0.65 * std::cbrt (volume);

    for (size_t i = 0; i < freqsHz.size(); ++i)
    {
        const double f = freqsHz[i];
        const double dA = (double) in.audienceCount * detail::personAbsorptionM2At (f);
        const double reverbRatio = aEmpty / std::max (1.0e-6, aEmpty + dA);
        const double totalRatio = (drRatio + reverbRatio) / (drRatio + 1.0);
        const double absorbDeltaDb = 10.0 * std::log10 (std::max (totalRatio, 0.05));

        const double airEmpty = detail::airAbsorptionDbPerM (f, in.temperatureC, in.humidityPercent);
        const double airCrowd = detail::airAbsorptionDbPerM (f, in.temperatureC + 2.0,
                                                           std::min (95.0, in.humidityPercent + 10.0));
        const double airDeltaDb = (airEmpty - airCrowd) * meanPathM * 0.25;

        delta[i] = std::clamp (absorbDeltaDb + airDeltaDb, -12.0, 1.5);
    }

    return delta;
}

/** 検出された空間共振付近（±0.15 oct）の重みを増やし、EQ で優先カットさせる（Issue #158） */
[[nodiscard]] inline std::vector<double> buildResonanceAwareWeights (const std::vector<double>& freqsHz,
                                                                     const std::vector<double>& baseWeights,
                                                                     const std::vector<ResonanceMode>& modes,
                                                                     double boostFactor = 2.5)
{
    std::vector<double> weights = baseWeights.size() == freqsHz.size()
                                      ? baseWeights
                                      : std::vector<double> (freqsHz.size(), 1.0);
    if (modes.empty() || freqsHz.empty())
        return weights;

    const double factor = std::max (1.0, boostFactor);
    const double spanOct = 0.15;

    for (size_t i = 0; i < freqsHz.size(); ++i)
    {
        if (weights[i] <= 0.0 || freqsHz[i] <= 0.0)
            continue;

        for (const auto& m : modes)
        {
            if (m.frequencyHz <= 0.0)
                continue;
            const double octDist = std::abs (std::log2 (freqsHz[i] / m.frequencyHz));
            if (octDist <= spanOct)
            {
                weights[i] *= factor;
                break;
            }
        }
    }

    return weights;
}

/** ハウリングリスクが高い（highRingRisk == true）モードへの狭帯域カット PEQ バンド候補を生成（Issue #158） */
[[nodiscard]] inline std::vector<peq::Band> suggestFeedbackNotches (const std::vector<ResonanceMode>& modes,
                                                                  int maxNotches = 3)
{
    std::vector<peq::Band> bands;
    if (maxNotches <= 0)
        return bands;

    for (const auto& m : modes)
    {
        if (! m.highRingRisk)
            continue;

        peq::Band b;
        b.type = peq::Band::Type::bell;
        b.frequency = m.frequencyHz;
        b.gainDb = -std::clamp (m.prominenceDb * 0.75, 2.0, 9.0);
        b.q = std::clamp (m.q, 5.0, 14.0);
        b.enabled = true;
        bands.push_back (b);

        if ((int) bands.size() >= maxNotches)
            break;
    }

    return bands;
}

} // namespace eeq::dsp::acoustics
