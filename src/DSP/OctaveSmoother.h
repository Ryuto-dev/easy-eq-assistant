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
    - 位相は「局所位相傾きデローテーション＋コヒーレンス重み付き円平均」で求める。
      1) 帯域内の有効 bin から遅延補償済み複素数 h, phaseRad, coh, 重み pw を収集
      2) 有効 bin が 2 個以上なら隣接ペアから局所傾き slopeRadPerBin を推定
         （useCohWeight 時は coh>=0.4 のペア優先、なければ全有効ペア）
      3) 重み付き平均 bin 位置 kMean を計算
      4) 各 bin をデローテーション psi = phaseRad - slopeRadPerBin * (k - kMean) し、
         コヒーレンス重み付き円平均 meanRad = atan2(sum(pw*sin), sum(pw*cos)) を求め、
         remainder(meanRad*180/pi, 360) を phaseDeg とする。
      単純な円平均では帯域内に 360°〜720° の線形回転がある場合に 180° 反転するため（D-5）。

    - コヒーレンスは measPowerDb（出力パワー G_yy）重み付き平均に変更。
      measPowerDb が未設定・サイズ不一致のテスト用フレームでは単純平均へフォールバック。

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
    const bool useCohWeight = frame.hasReliableCoherence();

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

        // 有効 bin のデータを収集
        struct ValidBin
        {
            int k;
            std::complex<double> h;
            double phaseRad;
            double coh;
            double pw;
        };
        std::vector<ValidBin> validBins;
        validBins.reserve ((size_t) (kHi - kLo + 1));

        double sumPower = 0.0;

        for (int k = kLo; k <= kHi; ++k)
        {
            if (frame.refPowerDb[(size_t) k] < refPeakDb - floorDbBelowPeak)
                continue;

            auto h = std::complex<double> (frame.transfer[(size_t) k].real(),
                                           frame.transfer[(size_t) k].imag());

            if (delayCompensationSamples != 0.0)
                h *= std::polar (1.0, 2.0 * juce::MathConstants<double>::pi * (double) k
                                          * delayCompensationSamples / (double) frame.fftSize);

            const auto phaseRad = std::arg (h);
            const auto coh = (double) frame.coherence[(size_t) k];
            const auto pw = useCohWeight ? std::max (1.0e-3, coh * coh) : 1.0;

            validBins.push_back ({ k, h, phaseRad, coh, pw });
            sumPower += std::norm (h);
        }

        const int count = (int) validBins.size();
        auto& point = points[(size_t) px];
        point.freq = fc;
        point.count = count;

        // コヒーレンス計算: measPowerDb 重み付き平均（フォールバック付き）
        if (count > 0 && frame.measPowerDb.size() == frame.magnitudeDb.size())
        {
            double maxMeasDb = -300.0;
            for (const auto& vb : validBins)
                maxMeasDb = std::max (maxMeasDb, (double) frame.measPowerDb[(size_t) vb.k]);

            double sumWMeas = 0.0;
            double sumWMeasCoh = 0.0;
            for (const auto& vb : validBins)
            {
                const double measDb = (double) frame.measPowerDb[(size_t) vb.k];
                const double diffDb = juce::jlimit (-120.0, 0.0, measDb - maxMeasDb);
                const double wMeas = std::pow (10.0, diffDb / 10.0);
                sumWMeas += wMeas;
                sumWMeasCoh += wMeas * vb.coh;
            }

            if (std::isfinite (maxMeasDb) && sumWMeas > 1.0e-30)
                point.coherence = (float) (sumWMeasCoh / sumWMeas);
            else
                point.coherence = (float) (std::accumulate (validBins.begin(), validBins.end(), 0.0,
                                                            [](double s, const ValidBin& vb) { return s + vb.coh; }) / count);
        }
        else if (count > 0)
        {
            // フォールバック: 単純平均
            double sumCoherence = 0.0;
            for (const auto& vb : validBins)
                sumCoherence += vb.coh;
            point.coherence = (float) (sumCoherence / count);
        }
        else
        {
            point.coherence = 0.0f;
        }

        if (count > 0)
        {
            // 振幅: パワー平均（遅延に依存しない）
            point.magnitudeDb = (float) (10.0 * std::log10 (std::max (sumPower / (double) count, 1.0e-30)));

            // 位相: 局所位相傾きデローテーション＋コヒーレンス重み付き円平均
            double slopeRadPerBin = 0.0;

            if (count >= 2)
            {
                // 隣接有効 bin ペアから局所傾きを推定
                std::complex<double> slopeSum (0.0, 0.0);
                int pairCount = 0;

                // まず coh >= 0.4 のペアを試す
                for (size_t i = 1; i < validBins.size(); ++i)
                {
                    const auto& prev = validBins[i - 1];
                    const auto& curr = validBins[i];
                    if (useCohWeight && (prev.coh < 0.4 || curr.coh < 0.4))
                        continue;

                    const double dphi = std::arg (curr.h * std::conj (prev.h));
                    const double slope = dphi / (double) (curr.k - prev.k);
                    const double wPair = useCohWeight ? std::sqrt (prev.pw * curr.pw) : 1.0;
                    slopeSum += std::polar (wPair, slope);
                    ++pairCount;
                }

                // ペアが 1 組もなければ全有効ペアを使う
                if (pairCount == 0)
                {
                    for (size_t i = 1; i < validBins.size(); ++i)
                    {
                        const auto& prev = validBins[i - 1];
                        const auto& curr = validBins[i];
                        const double dphi = std::arg (curr.h * std::conj (prev.h));
                        const double slope = dphi / (double) (curr.k - prev.k);
                        const double wPair = useCohWeight ? std::sqrt (prev.pw * curr.pw) : 1.0;
                        slopeSum += std::polar (wPair, slope);
                        ++pairCount;
                    }
                }

                if (pairCount > 0)
                    slopeRadPerBin = std::arg (slopeSum);
            }

            // 重み付き平均 bin 位置 kMean
            double sumPw = 0.0;
            double sumPwK = 0.0;
            for (const auto& vb : validBins)
            {
                sumPw += vb.pw;
                sumPwK += vb.pw * (double) vb.k;
            }
            const double kMean = sumPw > 0.0 ? sumPwK / sumPw : 0.0;

            // デローテーション＋円平均
            double sumSin = 0.0;
            double sumCos = 0.0;
            for (const auto& vb : validBins)
            {
                const double psi = vb.phaseRad - slopeRadPerBin * ((double) vb.k - kMean);
                sumSin += vb.pw * std::sin (psi);
                sumCos += vb.pw * std::cos (psi);
            }
            const double meanRad = std::atan2 (sumSin, sumCos);
            point.phaseDeg = (float) std::remainder (meanRad * 180.0 / juce::MathConstants<double>::pi, 360.0);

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
