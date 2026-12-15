#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace eeq::audio
{

// 仕様 3.2: 校正されたピンクノイズ生成器（−3.01 dB/oct 傾き、出力 RMS 0 dB = 1.0）。
// 6段の matched-Z 極・零ペア（10 Hz..20.48 kHz を 2 oct 間隔でカバー）と 15 Hz 1次 HPF で構成し、
// 44.1 / 48 / 96 / 192 kHz のどのサンプルレートでも係数を再計算＋Parseval 正規化する（Issue #181-1）。
// オーディオスレッドでアロケーションゼロで動作する。
class PinkNoiseGenerator
{
public:
    PinkNoiseGenerator() noexcept { prepare (48000.0); }

    void prepare (double sampleRate) noexcept
    {
        const double fs = sampleRate > 8000.0 ? sampleRate : 48000.0;
        constexpr double twoPi = 6.283185307179586476925286766559;
        constexpr double pi = 3.1415926535897932384626433832795;

        // 10 -> 20 -> 40 -> 80 -> 160 -> 320 -> 640 -> 1280 -> 2560 -> 5120 -> 10240 -> 20480 Hz
        // 交互に極と零を 1 oct ずつ離して配置し、2 oct 当たり -6 dB (= -3.01 dB/oct) を得る
        constexpr std::array<double, kStages> poleHz { 10.0, 40.0, 160.0, 640.0, 2560.0, 10240.0 };
        constexpr std::array<double, kStages> zeroHz { 20.0, 80.0, 320.0, 1280.0, 5120.0, 20480.0 };

        for (size_t k = 0; k < kStages; ++k)
        {
            p[k] = std::exp (-twoPi * poleHz[k] / fs);
            z[k] = std::exp (-twoPi * zeroHz[k] / fs);
        }

        hpA = std::exp (-twoPi * 15.0 / fs);

        // Parseval 積分で連続一様ホワイトノイズ ([-1,1], 分散 = 1/3) に対する定常出力 RMS の逆数を厳密算出
        constexpr int bins = 2048;
        double sumMagSq = 0.0;

        for (int m = 0; m < bins; ++m)
        {
            const double w = pi * ((double) m + 0.5) / (double) bins;
            const double cosW = std::cos (w);

            // DC 除去 1次 HPF: (1 - e^-jw) / (1 - hpA e^-jw)
            const double hpNum = 2.0 - 2.0 * cosW;
            const double hpDen = std::max (1.0e-12, 1.0 + hpA * hpA - 2.0 * hpA * cosW);
            double magSq = hpNum / hpDen;

            for (size_t k = 0; k < kStages; ++k)
            {
                const double num = 1.0 + z[k] * z[k] - 2.0 * z[k] * cosW;
                const double den = std::max (1.0e-12, 1.0 + p[k] * p[k] - 2.0 * p[k] * cosW);
                magSq *= (num / den);
            }

            sumMagSq += magSq;
        }

        const double whiteVar = 1.0 / 3.0;
        const double outVar = whiteVar * (sumMagSq / (double) bins);
        unitRmsScale = outVar > 1.0e-18 ? (float) (1.0 / std::sqrt (outVar)) : 1.0f;

        reset();
    }

    void reset() noexcept
    {
        state = 0x1234567u;
        x1.fill (0.0);
        y1.fill (0.0);
        hpX1 = 0.0;
        hpY1 = 0.0;
    }

    [[nodiscard]] float nextSample() noexcept
    {
        double sig = (double) whiteNoise();

        for (size_t k = 0; k < kStages; ++k)
        {
            const double out = sig - z[k] * x1[k] + p[k] * y1[k];
            x1[k] = sig;
            y1[k] = out;
            sig = out;
        }

        const double hpOut = sig - hpX1 + hpA * hpY1;
        hpX1 = sig;
        hpY1 = hpOut;

        return (float) hpOut * unitRmsScale;
    }

private:
    static constexpr size_t kStages = 6;

    [[nodiscard]] float whiteNoise() noexcept
    {
        // xorshift32。決定的で軽い擬似ホワイトノイズ
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return (float) (int32_t) state * (1.0f / 2147483648.0f); // −1..1
    }

    uint32_t state = 0x1234567u; // 0 は不可
    std::array<double, kStages> p {};
    std::array<double, kStages> z {};
    std::array<double, kStages> x1 {};
    std::array<double, kStages> y1 {};
    double hpA = 0.998;
    double hpX1 = 0.0;
    double hpY1 = 0.0;
    float unitRmsScale = 1.0f;
};

} // namespace eeq::audio
