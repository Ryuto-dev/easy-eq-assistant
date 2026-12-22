#pragma once

#include "PEQ.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace eeq::dsp::geq
{

inline constexpr int kBandCount = 31;

/** ISO 266 / IEC 61260 準拠 31 バンド（1/3 オクターブ）中心周波数 [Hz] */
inline constexpr std::array<double, kBandCount> kFrequencies {
    20.0,   25.0,   31.5,   40.0,   50.0,   63.0,   80.0,   100.0,
    125.0,  160.0,  200.0,  250.0,  315.0,  400.0,  500.0,  630.0,
    800.0,  1000.0, 1250.0, 1600.0, 2000.0, 2500.0, 3150.0, 4000.0,
    5000.0, 6300.0, 8000.0, 10000.0, 12500.0, 16000.0, 20000.0
};

/** 31 バンド短縮表示ラベル */
inline constexpr std::array<const char*, kBandCount> kLabels {
    "20",   "25",   "31.5", "40",   "50",   "63",   "80",   "100",
    "125",  "160",  "200",  "250",  "315",  "400",  "500",  "630",
    "800",  "1k",   "1.25k","1.6k", "2k",   "2.5k", "3.15k","4k",
    "5k",   "6.3k", "8k",   "10k",  "12.5k","16k",  "20k"
};

/** ミキサー側 GEQ の Q 特性種別（Issue #182） */
enum class Topology : int
{
    constantQ = 0,
    proportionalQ = 1
};

/** 31 バンドミキサー GEQ の設定と各バンドゲイン */
struct Settings
{
    bool enabled = false;
    Topology topology = Topology::constantQ;
    double stepDb = 0.5;     // 0.0 = 連続値、0.5 / 1.0 dB = フェーダーステップ量子化
    double maxCutDb = 12.0;  // 最大カット幅 [dB]（正の値で指定）
    double maxBoostDb = 6.0; // 最大ブースト幅 [dB]
    std::array<double, kBandCount> gainsDb {};

    [[nodiscard]] bool hasActiveBands (double eps = 0.05) const noexcept
    {
        for (const auto g : gainsDb)
            if (std::abs (g) >= eps)
                return true;

        return false;
    }

    [[nodiscard]] int activeBandCount (double eps = 0.05) const noexcept
    {
        int count = 0;
        for (const auto g : gainsDb)
            if (std::abs (g) >= eps)
                ++count;

        return count;
    }

    void resetFlat() noexcept
    {
        gainsDb.fill (0.0);
        enabled = false;
    }

    [[nodiscard]] double quantizeGain (double gainDb, bool allowBoost = true) const noexcept
    {
        const double maxUp = allowBoost ? std::max (0.0, maxBoostDb) : 0.0;
        const double maxDown = std::max (0.0, maxCutDb);
        double clamped = std::clamp (gainDb, -maxDown, maxUp);

        if (stepDb > 0.0)
            clamped = std::round (clamped / stepDb) * stepDb;

        clamped = std::clamp (clamped, -maxDown, maxUp);
        if (std::abs (clamped) < 1.0e-6)
            clamped = 0.0;

        return clamped;
    }
};

/** Constant-Q / Proportional-Q に応じた 1/3 oct バンドの Q 値 */
[[nodiscard]] inline double qForBand (Topology topology, double gainDb) noexcept
{
    // 1/3 oct Constant-Q: 1 / (2^(1/6) - 2^(-1/6)) ≈ 4.3185
    constexpr double constantQValue = 4.318;
    if (topology == Topology::constantQ)
        return constantQValue;

    // 定番コンソール GEQ の Proportional-Q 近似（小振幅では広く、12 dB 付近で 1/3 oct 幅へ近づく）
    const double t = std::min (1.0, std::abs (gainDb) / 12.0);
    return 1.4 + 2.9 * t;
}

/** 有効な GEQ バンドを等価な PEQ ベルフィルタ列へ変換 */
[[nodiscard]] inline std::vector<peq::Band> toPeqBands (const Settings& settings)
{
    std::vector<peq::Band> bands;
    if (! settings.enabled)
        return bands;

    for (size_t i = 0; i < (size_t) kBandCount; ++i)
    {
        const double g = settings.gainsDb[i];
        if (std::abs (g) < 0.01)
            continue;

        peq::Band b;
        b.type = peq::Band::Type::bell;
        b.frequency = kFrequencies[i];
        b.gainDb = g;
        b.q = qForBand (settings.topology, g);
        b.enabled = true;
        bands.push_back (b);
    }

    return bands;
}

/** 指定周波数における 31 バンド GEQ の合成振幅応答 [dB] */
[[nodiscard]] inline double magnitudeDbAt (const Settings& settings, double frequency, double sampleRate)
{
    if (! settings.enabled || sampleRate <= 0.0)
        return 0.0;

    double totalDb = 0.0;
    for (size_t i = 0; i < (size_t) kBandCount; ++i)
    {
        const double g = settings.gainsDb[i];
        if (std::abs (g) < 0.01)
            continue;

        peq::Band b;
        b.type = peq::Band::Type::bell;
        b.frequency = kFrequencies[i];
        b.gainDb = g;
        b.q = qForBand (settings.topology, g);
        b.enabled = true;

        if (b.frequency < sampleRate * 0.49)
            totalDb += peq::magnitudeDb (peq::coeffsFor (b, sampleRate), frequency, sampleRate);
    }

    return totalDb;
}

/** 31 バンド GEQ 自動提案の条件 */
struct ProposalOptions
{
    Topology topology = Topology::constantQ;
    double stepDb = 0.5;
    double maxCutDb = 12.0;
    double maxBoostDb = 6.0;
    bool allowValleyBoost = false;
    double minFreqHz = 40.0;
    double maxFreqHz = 16000.0;
    double sampleRate = 48000.0;
    double l2Lambda = 0.02;
    int maxIterations = 8;
};

/** 残差（targetDb - currentCurveDb）[dB] に対する L2 正則化付き座標降下で 31 バンド GEQ を提案 */
[[nodiscard]] inline Settings propose (const std::vector<double>& gridFrequencies,
                                       const std::vector<double>& residualDb,
                                       const std::vector<double>& weights,
                                       const ProposalOptions& opt)
{
    Settings out;
    out.topology = opt.topology;
    out.stepDb = opt.stepDb;
    out.maxCutDb = std::max (0.0, opt.maxCutDb);
    out.maxBoostDb = std::max (0.0, opt.maxBoostDb);

    const size_t n = gridFrequencies.size();
    if (n == 0 || residualDb.size() != n || weights.size() != n || opt.sampleRate <= 0.0)
        return out;

    const double maxUp = opt.allowValleyBoost ? out.maxBoostDb : 0.0;
    const double maxDown = out.maxCutDb;
    const double nyquistLimit = opt.sampleRate * 0.45;

    std::vector<double> rem = residualDb;
    std::array<bool, kBandCount> active {};
    std::array<std::vector<double>, kBandCount> basis;

    // 1 dB の基底応答（重み付き最小二乗ステップ方向用）を前計算
    for (size_t b = 0; b < (size_t) kBandCount; ++b)
    {
        const double f = kFrequencies[b];
        if (f < opt.minFreqHz * 0.99 || f > opt.maxFreqHz * 1.01 || f >= nyquistLimit)
            continue;

        active[b] = true;
        basis[b].resize (n, 0.0);

        peq::Band unit;
        unit.type = peq::Band::Type::bell;
        unit.frequency = f;
        unit.gainDb = 1.0;
        unit.q = qForBand (opt.topology, 6.0);
        unit.enabled = true;
        const auto c = peq::coeffsFor (unit, opt.sampleRate);

        for (size_t i = 0; i < n; ++i)
            basis[b][i] = peq::magnitudeDb (c, gridFrequencies[i], opt.sampleRate);
    }

    auto bandResponseAtGain = [&] (size_t b, double gainDb, std::vector<double>& respOut)
    {
        respOut.assign (n, 0.0);
        if (std::abs (gainDb) < 1.0e-6)
            return;

        peq::Band band;
        band.type = peq::Band::Type::bell;
        band.frequency = kFrequencies[b];
        band.gainDb = gainDb;
        band.q = qForBand (opt.topology, gainDb);
        band.enabled = true;
        const auto c = peq::coeffsFor (band, opt.sampleRate);

        for (size_t i = 0; i < n; ++i)
            respOut[i] = peq::magnitudeDb (c, gridFrequencies[i], opt.sampleRate);
    };

    std::vector<double> oldResp (n, 0.0);
    std::vector<double> newResp (n, 0.0);

    for (int iter = 0; iter < std::max (1, opt.maxIterations); ++iter)
    {
        for (size_t b = 0; b < (size_t) kBandCount; ++b)
        {
            if (! active[b])
                continue;

            double num = 0.0;
            double den = 0.0;

            for (size_t i = 0; i < n; ++i)
            {
                const double w = std::max (0.0, weights[i]);
                if (w <= 0.0)
                    continue;

                const double ph = basis[b][i];
                num += w * ph * rem[i];
                den += w * ph * ph;
            }

            if (den <= 1.0e-6)
                continue;

            const double ridge = std::max (0.0, opt.l2Lambda) * std::max (1.0, den);
            const double delta = (num - ridge * out.gainsDb[b]) / (den + ridge);
            const double candidate = std::clamp (out.gainsDb[b] + delta, -maxDown, maxUp);

            if (std::abs (candidate - out.gainsDb[b]) < 1.0e-4)
                continue;

            bandResponseAtGain (b, out.gainsDb[b], oldResp);
            bandResponseAtGain (b, candidate, newResp);

            for (size_t i = 0; i < n; ++i)
                rem[i] += oldResp[i] - newResp[i];

            out.gainsDb[b] = candidate;
        }
    }

    const double deadzone = opt.stepDb > 0.0 ? opt.stepDb * 0.5 : 0.1;
    for (size_t b = 0; b < (size_t) kBandCount; ++b)
    {
        if (! active[b])
        {
            out.gainsDb[b] = 0.0;
            continue;
        }

        double q = out.quantizeGain (out.gainsDb[b], opt.allowValleyBoost);
        if (std::abs (q) < deadzone)
            q = 0.0;
        out.gainsDb[b] = q;
    }

    out.enabled = out.hasActiveBands();
    return out;
}

} // namespace eeq::dsp::geq
