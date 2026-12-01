#pragma once

#include "TransferFunctionAccumulator.h"

#include <cmath>
#include <complex>
#include <vector>

namespace eeq::dsp
{

// 対数グリッド上の1点ぶんのスムージング結果。
struct GridPoint
{
    double freq = 0.0;
    std::complex<double> h;   // 振幅（パワー平均）と位相（円平均）から再構成した複素H
    float coherence = 0.0f;   // 帯域内の平均コヒーレンス
    int count = 0;            // 帯域に入った bin 数
    float magnitudeDb = -300.0f; // 帯域内のパワー平均振幅 (dB)。遅延があっても崩れない
    float phaseDeg = 0.0f;       // 帯域内の円平均位相 (deg, −180..180)
};

/** SpectrumFrame を対数グリッドへ再サンプルしつつ、1/(2·denom) オクターブ半幅の
    スムージング（仕様 3.1）を適用する。

    - 振幅は帯域内の「パワー平均」|H|² を平均する。遅延を含む測定では帯域内で位相が
      回転するため、複素平均すると振幅が打ち消されて崩れる（従来の実装の欠陥）。
      パワー平均なら遅延の有無に依存しない。
    - 位相は帯域内の bin を先頭から局所的にアンラップし、その算術平均を取って
      −180..180 に折り返す。円平均だけでは帯域内で 360°〜720° 回ったときに位相が
      180° 反転するため（D-5）。返る位相は −180..180 の範囲になる
      （連続的なアンラップ位相ではないので、利用側で必要なら改めてアンラップすること）。

    Ref パワーがピークより floorDbBelowPeak 以上低い bin は H1 が不定のため除外する
    （計算値は呼び出し元が保持し、表示/提案にのみ使う。仕様 3.1）。

    octaveDenom: 0 = スムージングなし（bin をそのままグリッドへ）

    delayCompensationSamples: 位相の遅延補正（サンプル）。各 bin の H に e^{+j2πfτ/fs} を掛けて
    から帯域平均する（issue #107）。平均後に中心周波数だけ回すと、帯域内で位相が回転して
    円平均が崩れるため、必ず平均の「前」に補正する。返る位相は補正済み。

    count == 0（有効な bin がない）の点は h = 0 になる。描画側は count で除外すること。 */
[[nodiscard]] inline std::vector<GridPoint> smoothToLogGrid (const SpectrumFrame& frame, int octaveDenom,
                                                             double fMin, double fMax, int numPoints,
                                                             float floorDbBelowPeak = 80.0f,
                                                             double delayCompensationSamples = 0.0)
{
    std::vector<GridPoint> points;
    points.resize ((size_t) juce::jmax (1, numPoints));

    if (frame.fftSize == 0 || frame.sampleRate <= 0.0 || frame.magnitudeDb.empty()
        || frame.transfer.size() != frame.magnitudeDb.size()
        || frame.refPowerDb.size() != frame.magnitudeDb.size()
        || frame.coherence.size() != frame.magnitudeDb.size())
        return points;

    const auto nBins = (int) frame.magnitudeDb.size();
    const auto effectiveMax = std::min (fMax, frame.sampleRate * 0.5);

    if (! (effectiveMax > fMin))
        return points;

    const auto binWidth = frame.sampleRate / (double) frame.fftSize;
    const auto factor = octaveDenom > 0 ? std::pow (2.0, 1.0 / (2.0 * octaveDenom)) : 1.0;

    float refPeakDb = -300.0f;

    for (const auto level : frame.refPowerDb)
        refPeakDb = std::max (refPeakDb, level);

    const auto w = (int) points.size();

    for (int px = 0; px < w; ++px)
    {
        const auto f0 = fMin * std::pow (effectiveMax / fMin, px / (double) w);
        const auto f1 = fMin * std::pow (effectiveMax / fMin, (px + 1) / (double) w);
        const auto fc = std::sqrt (f0 * f1);

        const auto lo = octaveDenom > 0 ? fc / factor : f0;
        const auto hi = octaveDenom > 0 ? fc * factor : f1;

        auto kLo = juce::jlimit (1, nBins - 1, (int) std::ceil (lo / binWidth));
        auto kHi = juce::jlimit (1, nBins - 1, (int) std::floor (hi / binWidth));

        // 帯域が 1 bin より狭いときは中心に最も近い bin を使う（上側へ寄せない: issue #119）
        if (kHi < kLo)
            kLo = kHi = juce::jlimit (1, nBins - 1, (int) std::lround (fc / binWidth));

        double sumPower = 0.0;       // Σ|H|²
        double sumPhaseWeighted = 0.0; // コヒーレンス重み付き局所アンラップ位相
        double sumPhaseWeight = 0.0;
        double previousPhase = 0.0;
        bool havePreviousPhase = false;
        double sumCoherence = 0.0;
        int count = 0;
        const bool useCohWeight = frame.hasReliableCoherence();

        for (int k = kLo; k <= kHi; ++k)
        {
            if (frame.refPowerDb[(size_t) k] < refPeakDb - floorDbBelowPeak)
                continue;

            auto h = std::complex<double> (frame.transfer[(size_t) k].real(),
                                           frame.transfer[(size_t) k].imag());

            if (delayCompensationSamples != 0.0)
                h *= std::polar (1.0, 2.0 * juce::MathConstants<double>::pi * (double) k
                                          * delayCompensationSamples / (double) frame.fftSize);

            const auto phaseDeg = std::arg (h) * 180.0 / juce::MathConstants<double>::pi;
            const auto coh = (double) frame.coherence[(size_t) k];

            // 帯域内の前の信頼できる bin から局所的にアンラップする。
            // 低コヒーレンス bin（ディップ等）のランダムな位相跳びでアンラップ基準が
            // 引きずられないよう、基準位相は coh >= 0.4 の bin でのみ更新し、重みも coh² とする
            auto unwrapped = phaseDeg;

            if (havePreviousPhase)
            {
                while (unwrapped - previousPhase > 180.0)
                    unwrapped -= 360.0;

                while (unwrapped - previousPhase < -180.0)
                    unwrapped += 360.0;
            }

            if (! useCohWeight || coh >= 0.4 || ! havePreviousPhase)
            {
                previousPhase = unwrapped;
                havePreviousPhase = true;
            }

            const auto pw = useCohWeight ? std::max (1.0e-3, coh * coh) : 1.0;
            sumPower += std::norm (h);
            sumPhaseWeighted += unwrapped * pw;
            sumPhaseWeight += pw;
            sumCoherence += coh;
            ++count;
        }

        auto& point = points[(size_t) px];
        point.freq = fc;
        point.count = count;
        point.coherence = count > 0 ? (float) (sumCoherence / (double) count) : 0.0f;

        if (count > 0)
        {
            // 振幅: パワー平均（遅延に依存しない）
            point.magnitudeDb = (float) (10.0 * std::log10 (std::max (sumPower / (double) count, 1.0e-30)));

            // 位相: コヒーレンス重み付き局所アンラップ位相の算術平均を [-180, 180] に折り返す
            const auto meanPhaseDeg = std::remainder (sumPhaseWeighted / std::max (1.0e-12, sumPhaseWeight), 360.0);
            point.phaseDeg = (float) meanPhaseDeg;

            point.h = std::polar (std::pow (10.0, point.magnitudeDb / 20.0),
                                  point.phaseDeg * juce::MathConstants<double>::pi / 180.0);
        }
        else
        {
            point.magnitudeDb = -300.0f;
            point.phaseDeg = 0.0f;
            point.h = {};
        }
    }

    return points;
}

} // namespace eeq::dsp
