#pragma once

#include "TransferFunctionAccumulator.h"

#include <array>
#include <cmath>
#include <complex>
#include <memory>

namespace eeq::dsp
{

// MTW（Multi-Time-Window。ロードマップ B-2）。
// 単一の FFT は窓長が 1 つしかないので、低域の分解能を取ると高域が反射音で汚れ、
// 高域をきれいに取ると低域の分解能が足りない。帯域ごとに窓長を変えて（低域は長く、高域は短く）、
// どの帯域もおよそ 1/30 oct の分解能でつなぐ。Smaart の伝達関数が見やすい一番の理由。
//
// 低域はメインの平均（ユーザーの FFT サイズ）をそのまま使い、短い窓 3 つ（48 kHz で 8192 / 2048 / 512）を
// 並列に平均する。各帯域は「ビン間隔が f/30 以下になる最も短い窓」を使い、境目は 1/6 oct で
// クロスフェードする。合成した結果はメインと同じビン数の SpectrumFrame として返すので、
// 表示・スナップショット・EQ 案はそのまま使える（IR と遅延推定は単一 FFT のフレームを使う）。
//
// 短い窓は Ref/Meas の時間がずれていると成り立たない（ずれが窓長に近いと相関が消える）。
// 遅延を合わせてから使うこと（呼び出し側が判断する）。
class MultiTimeWindow
{
public:
    static constexpr int numShortWindows = 3;
    static constexpr double resolutionRatio = 30.0; // ビン間隔 ≤ f / 30（約 1/21 oct より細かい）

    /** メインの設定に合わせて短い窓を設定する。平均はメインと同じ時間幅になるよう指数平均の回数を決める */
    void configure (int mainFftSize, double sampleRate, const AveragingConfig& mainAveraging,
                    juce::dsp::WindowingFunction<float>::WindowingMethod windowMethod)
    {
        mainSize = mainFftSize;
        rate = sampleRate > 0.0 ? sampleRate : 48000.0;

        // 48 kHz 基準の窓長をレートに比例させる（96 kHz なら倍）
        const auto scale = juce::jmax (1, (int) std::lround (rate / 48000.0));
        const int baseSizes[numShortWindows] = { 8192, 2048, 512 };

        // メインの平均の時間幅（窓種別に応じたホップ幅: Blackman-Harris/Flat-top は N/4、その他は N/2）
        const auto mainFrames = juce::jlimit (1, 256, mainAveraging.maxAverages);
        const auto mainHop = std::max (1, TransferFunctionAccumulator::hopSizeFor (mainFftSize, windowMethod));
        const auto spanSamples = (double) mainFrames * (double) mainHop;

        for (int w = 0; w < numShortWindows; ++w)
        {
            sizes[(size_t) w] = juce::jmin (mainFftSize / 2, baseSizes[w] * scale);
            AveragingConfig config;
            // メインと同じ平均モードに揃える（cumulative / fifo / exponential）。上限を 4096 まで
            // 許し、短い窓でもメインと同じ時間幅ぶんの平均を確保する（D-4）。
            config.mode = mainAveraging.mode;
            const auto winHop = std::max (1, TransferFunctionAccumulator::hopSizeFor (sizes[(size_t) w], windowMethod));
            config.maxAverages = juce::jlimit (1, 4096, (int) std::lround (spanSamples / (double) winHop));
            accumulators[(size_t) w].configure (sizes[(size_t) w], rate, config, windowMethod);
        }
    }

    /** 短い窓の transfer を周波数 f で補間する。
        複素数のまま線形補間すると、隣接 bin の位相差で振幅が |cos(Δφ/2)| に落ちて
        偽のノッチになる（3 ms の残留遅延なら 512 点窓で約 101° ずれる → −3.9 dB）。
        振幅と、最短角でアンラップした位相を別々に補間して再構成する（D-4）。 */
    [[nodiscard]] static std::complex<double> interpolateTransfer (const SpectrumFrame& window, double f)
    {
        if (window.fftSize <= 0 || window.sampleRate <= 0.0 || window.transfer.size() < 2)
            return {};

        const auto pos = f / (window.sampleRate / (double) window.fftSize);
        const auto i0 = juce::jlimit<size_t> (0, window.transfer.size() - 2, (size_t) pos);
        const auto t = juce::jlimit (0.0, 1.0, pos - (double) i0);
        const std::complex<double> a (window.transfer[i0].real(), window.transfer[i0].imag());
        const std::complex<double> b (window.transfer[i0 + 1].real(), window.transfer[i0 + 1].imag());

        const auto magA = std::abs (a);
        const auto magB = std::abs (b);
        const auto mag = magA + (magB - magA) * t;

        double phase = 0.0;

        if (magA > 0.0 && magB > 0.0)
        {
            const auto delta = std::remainder (std::arg (b) - std::arg (a),
                                               2.0 * juce::MathConstants<double>::pi);
            phase = std::arg (a) + delta * t;
        }
        else if (magB > 0.0)
        {
            phase = std::arg (b);
        }
        else if (magA > 0.0)
        {
            phase = std::arg (a);
        }

        return std::polar (mag, phase);
    }

    void resetAverages()
    {
        for (auto& a : accumulators)
            a.resetAverages();
    }

    void feedSamples (const float* ref, const float* meas, int numSamples)
    {
        for (auto& a : accumulators)
            a.feedSamples (ref, meas, numSamples);
    }

    /** 窓 w が受け持ち始める周波数（これ以上はこの窓、以下はより長い窓） */
    double crossoverFor (int w) const noexcept
    {
        return resolutionRatio * rate / (double) sizes[(size_t) w];
    }

    /** メインの結果と短い窓の結果をつないだフレームを作る */
    void compose (const SpectrumFrame& main, SpectrumFrame& out)
    {
        out = main;

        if (main.fftSize <= 0 || main.transfer.empty())
            return;

        for (int w = 0; w < numShortWindows; ++w)
            accumulators[(size_t) w].copyResult (shortResults[(size_t) w]);

        const auto binHz = main.sampleRate / (double) main.fftSize;
        const auto bins = main.transfer.size();

        // メインが平均 1 回の間はコヒーレンスが確定しないので、短い窓も 1 回から使う。
        // 2 回以上になったら短い窓も 2 回以上を要求する（D-4）。
        const auto minShortAverages = main.averages >= 2 ? 2 : 1;

        for (size_t k = 1; k < bins; ++k)
        {
            const auto f = (double) k * binHz;

            // 各境目でのクロスフェード（その境目より上の割合）から、どの窓をどれだけ使うかを決める
            // 振幅（パワー）とアンラップ位相を別々に補間し、複素加算による偽ノッチを防ぐ
            double magSqSum = 0.0, phaseSum = 0.0, refPhase = 0.0;
            bool havePhase = false;
            double coherence = 0.0, refDb = 0.0, measDb = 0.0, used = 0.0;

            // weight[w+1] = 境目 w（短い窓 w の受け持ち開始）より上にある割合。1/6 oct で 0→1
            std::array<double, numShortWindows + 1> weight {};
            for (int w = 0; w < numShortWindows; ++w)
                weight[(size_t) w + 1] = juce::jlimit (0.0, 1.0, std::log2 (f / crossoverFor (w)) * 6.0 + 0.5);

            // weight[i]（i≥1）を「その窓以上の割合」として、各窓の取り分に直す
            std::array<double, numShortWindows + 1> share {};
            share[0] = 1.0 - weight[1];
            for (int w = 1; w <= numShortWindows; ++w)
                share[(size_t) w] = weight[(size_t) w] - (w < numShortWindows ? weight[(size_t) w + 1] : 0.0);

            for (int i = 0; i <= numShortWindows; ++i)
            {
                const auto s = share[(size_t) i];
                if (s <= 1.0e-6)
                    continue;

                std::complex<double> hi;
                double ci = 0.0, ri = 0.0, mi = 0.0;

                if (i == 0)
                {
                    hi = { main.transfer[k].real(), main.transfer[k].imag() };
                    ci = k < main.coherence.size() ? main.coherence[k] : 0.0;
                    ri = k < main.refPowerDb.size() ? main.refPowerDb[k] : 0.0;
                    mi = k < main.measPowerDb.size() ? main.measPowerDb[k] : 0.0;
                }
                else
                {
                    const auto& r = shortResults[(size_t) i - 1];
                    if (r.fftSize <= 0 || r.transfer.size() < 2 || r.averages < minShortAverages)
                        continue; // まだ溜まっていない窓は使わない（長い窓の値のまま）

                    hi = interpolateTransfer (r, f);

                    const auto pos = f / (r.sampleRate / (double) r.fftSize);
                    const auto i0 = juce::jlimit<size_t> (0, r.transfer.size() - 2, (size_t) pos);
                    const auto t = juce::jlimit (0.0, 1.0, pos - (double) i0);
                    auto lerp = [t, i0] (const std::vector<float>& v)
                    { return v.size() > i0 + 1 ? (double) v[i0] + ((double) v[i0 + 1] - (double) v[i0]) * t : 0.0; };
                    ci = lerp (r.coherence);
                    // パワーは窓長に比例するので、メインの窓長に換算する
                    const auto toMain = 10.0 * std::log10 ((double) main.fftSize / (double) r.fftSize);
                    ri = lerp (r.refPowerDb) + toMain;
                    mi = lerp (r.measPowerDb) + toMain;
                }

                magSqSum += std::norm (hi) * s;
                const auto p = std::arg (hi);
                if (! havePhase)
                {
                    refPhase = p;
                    havePhase = true;
                    phaseSum += p * s;
                }
                else
                {
                    const auto delta = std::remainder (p - refPhase, 2.0 * juce::MathConstants<double>::pi);
                    phaseSum += (refPhase + delta) * s;
                }
                coherence += ci * s;
                refDb += ri * s;
                measDb += mi * s;
                used += s;
            }

            if (used <= 1.0e-9)
                continue;

            const auto h = std::polar (std::sqrt (magSqSum / used), phaseSum / used);
            out.transfer[k] = { (float) h.real(), (float) h.imag() };
            if (k < out.magnitudeDb.size())
                out.magnitudeDb[k] = (float) (20.0 * std::log10 (std::max (std::abs (h), 1.0e-12)));
            if (k < out.phaseDeg.size())
                out.phaseDeg[k] = (float) (std::arg (h) * 180.0 / juce::MathConstants<double>::pi);
            if (k < out.coherence.size())
            {
                // 短い窓（2048/512点）は残響室で窓外の残響尾を無相関扱いして γ² が下がるため、
                // 振幅・位相は MTW で反射を除去しつつ、線形相関の指標である γ² は
                // メイン長窓の自由度バイアス補正後 γ² と比較して大きい方を採用する。
                const auto mtwCoh = coherence / used;
                double finalCoh = mtwCoh;
                // 自由度は実効平均フレーム数 n_eff = 1/Σw_i²（指数平均や立ち上がり過渡期では
                // 公称の averages より小さい。#176-3）
                const auto nEff = main.effectiveAverages > 0.0 ? main.effectiveAverages : (double) main.averages;
                if (nEff >= 4.0 && main.hasReliableCoherence() && k < main.coherence.size())
                {
                    const auto mainCohRaw = (double) main.coherence[k];
                    const auto mainCohUnbiased = juce::jlimit (0.0, 1.0, (nEff * mainCohRaw - 1.0) / std::max (1.0, nEff - 1.0));
                    finalCoh = std::max (mtwCoh, mainCohUnbiased);
                }
                out.coherence[k] = (float) finalCoh;
            }
            if (k < out.refPowerDb.size())
                out.refPowerDb[k] = (float) (refDb / used);
            if (k < out.measPowerDb.size())
                out.measPowerDb[k] = (float) (measDb / used);
        }
    }

    int getWindowSize (int w) const noexcept { return sizes[(size_t) w]; }
    int getAverages (int w) const { return accumulators[(size_t) w].getAverages(); }

private:
    std::array<TransferFunctionAccumulator, numShortWindows> accumulators;
    std::array<SpectrumFrame, numShortWindows> shortResults;
    std::array<int, numShortWindows> sizes { 8192, 2048, 512 };
    int mainSize = 16384;
    double rate = 48000.0;
};

} // namespace eeq::dsp
