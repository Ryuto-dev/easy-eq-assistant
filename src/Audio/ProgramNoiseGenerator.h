#pragma once

#include "PinkNoiseGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace eeq::audio
{

namespace detail
{
struct Biquad
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

    void setLowPass (double cutoffHz, double q, double sampleRate) noexcept
    {
        const double fs = sampleRate > 8000.0 ? sampleRate : 48000.0;
        const double fc = std::clamp (cutoffHz, 5.0, fs * 0.45);
        constexpr double twoPi = 6.283185307179586476925286766559;
        const double w0 = twoPi * fc / fs;
        const double cosW0 = std::cos (w0);
        const double alpha = std::sin (w0) / (2.0 * std::max (0.1, q));
        const double a0 = 1.0 + alpha;

        b0 = ((1.0 - cosW0) * 0.5) / a0;
        b1 = (1.0 - cosW0) / a0;
        b2 = b0;
        a1 = (-2.0 * cosW0) / a0;
        a2 = (1.0 - alpha) / a0;
    }

    void setHighPass (double cutoffHz, double q, double sampleRate) noexcept
    {
        const double fs = sampleRate > 8000.0 ? sampleRate : 48000.0;
        const double fc = std::clamp (cutoffHz, 5.0, fs * 0.45);
        constexpr double twoPi = 6.283185307179586476925286766559;
        const double w0 = twoPi * fc / fs;
        const double cosW0 = std::cos (w0);
        const double alpha = std::sin (w0) / (2.0 * std::max (0.1, q));
        const double a0 = 1.0 + alpha;

        b0 = ((1.0 + cosW0) * 0.5) / a0;
        b1 = -(1.0 + cosW0) / a0;
        b2 = b0;
        a1 = (-2.0 * cosW0) / a0;
        a2 = (1.0 - alpha) / a0;
    }

    void reset() noexcept { x1 = x2 = y1 = y2 = 0.0; }

    [[nodiscard]] double process (double x) noexcept
    {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
};
} // namespace detail

/** IEC 60268-1 準拠プログラムノイズ（擬似音楽番組スペクトル: 40 Hz HPF + 1.8 kHz LPF on pink, Unit RMS） */
class IecProgramNoiseGenerator
{
public:
    IecProgramNoiseGenerator() noexcept { prepare (48000.0); }

    void prepare (double sampleRate) noexcept
    {
        constexpr double butterworthQ = 0.7071067811865475;
        pink.prepare (sampleRate);
        hpf.setHighPass (40.0, butterworthQ, sampleRate);
        lpf.setLowPass (1800.0, butterworthQ, sampleRate);
        gainScale = 1.0f;
        reset();

        // 決定的な定常 RMS 校正（実サンプルでの 2 次フィルタカスケードのゲイン吸収）
        constexpr int warm = 2048;
        constexpr int measure = 32768;
        double sumSq = 0.0;
        for (int i = 0; i < warm + measure; ++i)
        {
            const float s = nextRaw();
            if (i >= warm)
                sumSq += (double) s * (double) s;
        }
        const double rms = std::sqrt (sumSq / (double) measure);
        gainScale = rms > 1.0e-9 ? (float) (1.0 / rms) : 1.0f;
        reset();
    }

    void reset() noexcept
    {
        pink.reset();
        hpf.reset();
        lpf.reset();
    }

    [[nodiscard]] float nextSample() noexcept { return nextRaw() * gainScale; }

private:
    [[nodiscard]] float nextRaw() noexcept
    {
        const double p = (double) pink.nextSample();
        return (float) lpf.process (hpf.process (p));
    }

    PinkNoiseGenerator pink;
    detail::Biquad hpf;
    detail::Biquad lpf;
    float gainScale = 1.0f;
};

/** AES75 準拠 M-noise 風励起信号（低域は定常ピンク、中高域は音楽的バースト包絡で 16〜18 dB クレストファクターを再現。Unit RMS） */
class MNoiseGenerator
{
public:
    MNoiseGenerator() noexcept { prepare (48000.0); }

    void prepare (double sampleRate) noexcept
    {
        const double fs = sampleRate > 8000.0 ? sampleRate : 48000.0;
        constexpr double butterworthQ = 0.7071067811865475;
        pink.prepare (fs);
        lowSplit.setLowPass (250.0, butterworthQ, fs);

        hopSamples = std::max (1, (int) std::lround (fs / 18.0));
        attackCoeff = 1.0 - std::exp (-1.0 / (0.004 * fs));  // 約 4 ms アタック
        releaseCoeff = 1.0 - std::exp (-1.0 / (0.045 * fs)); // 約 45 ms リリース

        gainScale = 1.0f;
        reset();

        const int warm = std::max (4096, (int) std::lround (fs * 0.25));
        const int measure = std::max (65536, (int) std::lround (fs * 8.0));
        double sumSq = 0.0;
        for (int i = 0; i < warm + measure; ++i)
        {
            const float s = nextRaw();
            if (i >= warm)
                sumSq += (double) s * (double) s;
        }
        const double rms = std::sqrt (sumSq / (double) measure);
        gainScale = rms > 1.0e-9 ? (float) (1.0 / rms) : 1.0f;
        reset();
    }

    void reset() noexcept
    {
        pink.reset();
        lowSplit.reset();
        envState = 0x9E3779B9u;
        envCounter = 0;
        envTarget = 0.55;
        envCurrent = 0.55;
    }

    [[nodiscard]] float nextSample() noexcept
    {
        const float out = nextRaw() * gainScale;
        return std::clamp (out, -12.0f, 12.0f);
    }

private:
    [[nodiscard]] double nextEnvUniform() noexcept
    {
        envState ^= envState << 13;
        envState ^= envState >> 17;
        envState ^= envState << 5;
        return (double) envState * (1.0 / 4294967296.0); // [0, 1)
    }

    [[nodiscard]] float nextRaw() noexcept
    {
        if (envCounter <= 0)
        {
            envCounter = hopSamples;
            const double u = nextEnvUniform();
            const double v = nextEnvUniform();
            // 大半の区間は低〜中ゲイン、約 8% で高エネルギーのトランジェントバーストを発生させる
            envTarget = (u < 0.08) ? (5.5 + 3.0 * v) : (0.30 + 0.45 * v);
        }
        --envCounter;

        const double coeff = envTarget > envCurrent ? attackCoeff : releaseCoeff;
        envCurrent += coeff * (envTarget - envCurrent);

        const double p = (double) pink.nextSample();
        const double low = lowSplit.process (p);
        const double high = p - low;
        return (float) (low + high * envCurrent);
    }

    PinkNoiseGenerator pink;
    detail::Biquad lowSplit;
    uint32_t envState = 0x9E3779B9u;
    int hopSamples = 2667;
    int envCounter = 0;
    double attackCoeff = 0.005;
    double releaseCoeff = 0.0005;
    double envTarget = 0.55;
    double envCurrent = 0.55;
    float gainScale = 1.0f;
};

} // namespace eeq::audio
