#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <vector>

#include <juce_core/juce_core.h>

#include "../DSP/MeasurementEngine.h"
#include "Acoustics.h"

// 遅延の適用・解除・分解計算・ループバック妥当性検証の単一エントリポイント（P1-3 / H-1 / H-4）。
//
// UI（UiContext / DelayIrTab）に依存させないこと。Core/・DSP/・JUCE 基本型だけで完結させ、
// tests/DelayEstimatorTests.cpp から直接インクルードできるようにする。

namespace eeq::core
{

/** 遅延を「機器の（往復）遅延」と「空間伝播時間」に分解した結果（仕様 3.3.1 / 3.3.2）。 */
struct DelayDecomposition
{
    double totalMs = 0.0;            // 測定された全体の遅延 [ms]
    double systemMs = 0.0;           // うち機器の往復遅延 [ms]
    double acousticMs = 0.0;         // 空間を伝わった時間 [ms]
    double distanceMetres = 0.0;     // 空間伝播時間から換算した距離 [m]（気温で音速補正）
    bool hasMeasuredLoopback = false; // ループバック校正で実測した往復遅延を差し引いた
    bool osLatencyUncertain = false;  // OS 申告値しか無く、距離を確定できない
};

class DelayService
{
public:
    /** 状態更新の対象（任意の呼び出し元から使えるよう、すべて省略可能なポインタで持つ）。
        - measurement を渡すと、適用した遅延を Ref の遅延補償としても反映する */
    struct DelayTargets
    {
        std::atomic<double>* appliedDelaySamples = nullptr;
        std::atomic<double>* manualDelayMs = nullptr;
        std::atomic<double>* airTemperatureC = nullptr;
        bool* phaseMeasured = nullptr;
        double* tempAtApply = nullptr;
        eeq::dsp::MeasurementEngine* measurement = nullptr;
    };

    /** 遅延を「機器の遅延」と「空間伝播」に分解する（H-1）。
        - internalRef かつループバック校正が有効: 実測の往復遅延を差し引いて距離を出す。
        - internalRef かつループバック校正が無効: OS 申告値はバッファサイズ込みの安全側値であり、
          機器の往復遅延として差し引くと空間伝播時間を過小／負に見積もる。差し引かず、
          osLatencyUncertain = true を立てて距離を確定しない（systemMs は参考値）。
        - 外部参照: 機器の遅延を差し引かず、全体を空間伝播として扱う。 */
    [[nodiscard]] static DelayDecomposition decomposeDelay (double delaySamples,
                                                            double sampleRate,
                                                            double airTempC,
                                                            bool internalRef,
                                                            bool loopbackActiveAndEnabled,
                                                            double loopbackRoundtripSamples,
                                                            int reportedOsRoundtripSamples) noexcept
    {
        DelayDecomposition result;

        if (! std::isfinite (delaySamples) || ! std::isfinite (sampleRate) || sampleRate <= 0.0)
            return result;

        result.totalMs = eeq::acoustics::delayMsForSamples (delaySamples, sampleRate);

        if (! internalRef)
        {
            result.systemMs = 0.0;
            result.acousticMs = juce::jmax (0.0, result.totalMs);
            result.distanceMetres = eeq::acoustics::distanceMetresForDelay (result.acousticMs, airTempC);
            result.hasMeasuredLoopback = false;
            result.osLatencyUncertain = false;
            return result;
        }

        if (loopbackActiveAndEnabled)
        {
            result.systemMs = eeq::acoustics::delayMsForSamples (juce::jmax (0.0, loopbackRoundtripSamples),
                                                                 sampleRate);
            result.acousticMs = juce::jmax (0.0, result.totalMs - result.systemMs);
            result.distanceMetres = eeq::acoustics::distanceMetresForDelay (result.acousticMs, airTempC);
            result.hasMeasuredLoopback = true;
            result.osLatencyUncertain = false;
            return result;
        }

        // OS 申告値は参考表示に留める（距離算出には使わない）
        result.systemMs = eeq::acoustics::delayMsForSamples ((double) juce::jmax (0, reportedOsRoundtripSamples),
                                                             sampleRate);
        result.acousticMs = 0.0;
        result.distanceMetres = 0.0;
        result.hasMeasuredLoopback = false;
        result.osLatencyUncertain = true;
        return result;
    }

    /** ループバック測定に必要な平均回数。
        FIFO 容量が 16 未満のときはその上限で判定するが、コヒーレンス推定の統計的信頼性
        （単一フレームでは γ²≡1、2〜3 平均では推定分散・自由度バイアス 1/N が過大）を
        確保するため下限を 4（N >= 4）に固定している（#180）。FIFO capacity < 4 は開始前ガードで弾く */
    [[nodiscard]] static int loopbackRequiredAverages (int capacity) noexcept
    {
        return juce::jlimit (4, 16, capacity);
    }

    /** ループバック測定の妥当性検証の詳細（W5-1 / issue #163）。
        不合格理由だけでなく、実測の中央値 γ² や帯域内振幅レンジも返し、
        「部屋の音（低コヒーレンス）」なのか「振幅が非平坦」なのかを UI / ログで判別できるようにする。 */
    struct LoopbackValidationDetail
    {
        juce::String error;            // 空文字なら合格
        double medianCoherence = 0.0;  // 検証帯域（200 Hz〜5 kHz）内の γ² 中央値
        float bandRangeDb = 0.0f;      // 検証帯域内の振幅レンジ maxDb − minDb
        int averages = 0;              // 実際の平均回数
        int requiredAverages = 0;      // 要求した平均回数
        float bestMeasPowerDb = -300.0f; // 入力の最大実効パワー
        double bandLowHz = 0.0;        // 実際に検証した下限周波数
        double bandHighHz = 0.0;       // 実際に検証した上限周波数
    };

    /** ループバック測定の妥当性検証（詳細版）。不合格の理由を返す（error が空文字なら合格）。
        ケーブル直結の電気系統は「無音でなく・高コヒーレンス・平坦」であることを使って、
        部屋の測定結果を誤って補正として保存することを防ぐ。
        - 検証帯域: 200 Hz〜5 kHz（低域の部屋の影響を受けにくく、安価なインターフェースでも通る）
        - コヒーレンス ≥ 0.90 が帯域内 bin の 80% 以上
        - 振幅レンジ maxDb − minDb ≤ 12 dB（±6 dB 以内） */
    [[nodiscard]] static LoopbackValidationDetail validateLoopbackFrameDetailed (
        const eeq::dsp::SpectrumFrame& frame, int requiredAverages)
    {
        LoopbackValidationDetail detail;
        detail.averages = frame.averages;
        detail.requiredAverages = requiredAverages;

        if (frame.fftSize < 256 || frame.averages < requiredAverages)
        {
            detail.error = juce::String (u8"平均が不足しています（") + juce::String (requiredAverages)
                         + juce::String (u8"回以上の平均が必要です）");
            return detail;
        }

        // 無音でないこと: Meas 入力の実効レベルが -60 dBFS を超えること。
        // FFT は未正規化のため measPowerDb は窓種別・FFTサイズ依存の相対値。
        // 時間領域の真の dBFS（measRmsDb）があればそれを優先する（#184-1）
        float bestMeas = -300.0f;

        if (frame.hasMeasRmsDb)
        {
            bestMeas = frame.measRmsDb;
        }
        else
        {
            for (const auto power : frame.measPowerDb)
                bestMeas = std::max (bestMeas, power);
        }

        detail.bestMeasPowerDb = bestMeas;

        if (bestMeas < -60.0f)
        {
            detail.error = juce::String (u8"入力に信号がありません（出力→入力の接続と、入力chの割り当てを確認してください）");
            return detail;
        }

        const auto binWidth = frame.sampleRate / (double) frame.fftSize;

        if (! std::isfinite (binWidth) || binWidth <= 0.0)
        {
            detail.error = juce::String (u8"FFTサイズに対して検証帯域が取れません");
            return detail;
        }

        const auto maxBin = (int) std::min ({ frame.transfer.size(), frame.coherence.size(),
                                              frame.magnitudeDb.size() }) - 1;

        if (maxBin < 1)
        {
            detail.error = juce::String (u8"FFTサイズに対して検証帯域が取れません");
            return detail;
        }

        const auto kLo = juce::jlimit (1, maxBin, (int) std::ceil (200.0 / binWidth));
        const auto kHi = juce::jlimit (1, maxBin, (int) std::floor (5000.0 / binWidth));

        if (kHi <= kLo)
        {
            detail.error = juce::String (u8"FFTサイズに対して検証帯域が取れません");
            return detail;
        }

        detail.bandLowHz = (double) kLo * binWidth;
        detail.bandHighHz = (double) kHi * binWidth;

        int coherentCount = 0, totalCount = 0;
        auto minDb = 1.0e30f;
        auto maxDb = -1.0e30f;
        std::vector<float> coherenceInBand;
        coherenceInBand.reserve ((size_t) (kHi - kLo + 1));

        for (int k = kLo; k <= kHi; ++k)
        {
            ++totalCount;

            const auto coherence = frame.coherence[(size_t) k];
            coherenceInBand.push_back (coherence);

            if (coherence >= 0.90f)
                ++coherentCount;

            minDb = std::min (minDb, frame.magnitudeDb[(size_t) k]);
            maxDb = std::max (maxDb, frame.magnitudeDb[(size_t) k]);
        }

        detail.bandRangeDb = maxDb - minDb;

        if (! coherenceInBand.empty())
        {
            const auto mid = coherenceInBand.begin() + (std::ptrdiff_t) (coherenceInBand.size() / 2);
            std::nth_element (coherenceInBand.begin(), mid, coherenceInBand.end());
            detail.medianCoherence = (double) *mid;
        }

        if (totalCount == 0 || (double) coherentCount / (double) totalCount < 0.8)
        {
            // 誤断定（「通常測定を止めてから」等）を避け、実際の原因切り分け候補を案内する（#184-2）
            detail.error = juce::String (u8"ループバックになっていません（低コヒーレンス）。出力→入力のケーブルが接続されているか、入力chの割り当てが正しいか確認してください。それでも出ない場合は、周囲音・入出力デバイスのクロック差・S/N不足が原因の可能性があります");
            return detail;
        }

        if (detail.bandRangeDb > 12.0f)
        {
            detail.error = juce::String (u8"周波数特性が平坦ではありません（±6 dB以内が必要です。現在の差: ")
                         + juce::String (detail.bandRangeDb, 1) + juce::String (u8" dB）");
            return detail;
        }

        return detail;
    }

    /** ループバック測定の妥当性検証（issue #31 / H-4）。不合格の理由を返す（空文字なら合格）。
        詳細は validateLoopbackFrameDetailed() を参照（互換用の薄いラッパー）。 */
    [[nodiscard]] static juce::String validateLoopbackFrame (const eeq::dsp::SpectrumFrame& frame,
                                                             int requiredAverages)
    {
        return validateLoopbackFrameDetailed (frame, requiredAverages).error;
    }

    /** サンプル単位の遅延を適用し、温度基準・位相完了マーク・Ref 遅延補償を一括更新する */
    static void applyDelaySamples (double delaySamples, const DelayTargets& targets) noexcept
    {
        if (targets.appliedDelaySamples != nullptr)
            targets.appliedDelaySamples->store (delaySamples);

        if (targets.phaseMeasured != nullptr)
            *targets.phaseMeasured = true;

        if (targets.tempAtApply != nullptr && targets.airTemperatureC != nullptr)
            *targets.tempAtApply = targets.airTemperatureC->load();

        if (targets.measurement != nullptr)
        {
            // 参照遅延は 0..max に丸める（setReferenceDelaySamples 側でも丸めるが、ここでも安全側に）
            const auto samples = std::isfinite (delaySamples)
                                     ? juce::jlimit (0, eeq::dsp::MeasurementEngine::maxReferenceDelaySamples,
                                                     (int) std::lround (delaySamples))
                                     : 0;
            targets.measurement->setReferenceDelaySamples (samples);
        }
    }

    /** ms 単位の遅延を適用する（手動入力・記録値の適用）。サンプルレートが無効なら何もしない */
    static void applyDelayMs (double delayMs, double sampleRate, const DelayTargets& targets) noexcept
    {
        if (! std::isfinite (delayMs) || ! std::isfinite (sampleRate) || sampleRate <= 0.0)
            return;

        if (targets.manualDelayMs != nullptr)
            targets.manualDelayMs->store (delayMs);

        applyDelaySamples (eeq::acoustics::samplesForDelayMs (delayMs, sampleRate), targets);
    }

    /** 適用中の遅延を解除する（温度基準・位相完了マークには触れない） */
    static void clearDelay (const DelayTargets& targets) noexcept
    {
        if (targets.appliedDelaySamples != nullptr)
            targets.appliedDelaySamples->store (0.0);
    }

    /** 「遅延・位相」の完了マークを立てる（測定で有効な遅延が得られたとき） */
    static void markPhaseMeasured (bool& phaseMeasured) noexcept { phaseMeasured = true; }
};

} // namespace eeq::core
