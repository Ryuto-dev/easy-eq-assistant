#pragma once

#include "../Audio/AudioEngine.h"
#include "../Core/MicCalibration.h"
#include "../Core/ProjectStore.h"
#include "../Core/SystemCorrection.h"
#include "../DSP/GEQ.h"
#include "../DSP/OctaveSmoother.h"
#include "../DSP/PEQ.h"
#include "Theme.h"

#include "Core/JuceModules.h"

#include <algorithm>
#include <atomic>
#include <vector>

namespace eeq::ui
{

class SweepSession;

/** 振幅（補正済み）の点列に、完全な生位相（補正なし）の位相だけを差し替えて返す（H-2）。
    振幅・コヒーレンス・有効点数は magPoints を保持し、位相 phaseDeg と複素 H だけを
    rawPhasePoints 側の値にする。どちらかの点が無効（count == 0）なら magPoints のまま残す。

    EasyEQTests が追加リンクなしで呼べるよう、ヘッダオンリーのインライン関数にしている。 */
[[nodiscard]] inline std::vector<eeq::dsp::GridPoint> mergeMagnitudeWithRawPhase (
    const std::vector<eeq::dsp::GridPoint>& magPoints,
    const std::vector<eeq::dsp::GridPoint>& rawPhasePoints)
{
    auto merged = magPoints;
    const auto n = std::min (merged.size(), rawPhasePoints.size());

    for (size_t i = 0; i < n; ++i)
    {
        if (merged[i].count == 0 || rawPhasePoints[i].count == 0)
            continue;

        merged[i].phaseDeg = rawPhasePoints[i].phaseDeg;
        merged[i].h = std::polar (std::pow (10.0, (double) merged[i].magnitudeDb / 20.0),
                                  (double) merged[i].phaseDeg * juce::MathConstants<double>::pi / 180.0);
    }

    return merged;
}

// タブ間で共有するUI側の状態（位相の遅延補正値など。測定そのものは AudioEngine が持つ）
struct UiState
{
    std::atomic<double> appliedDelaySamples { 0.0 }; // 位相表示の遅延補正（仕様 3.3）
    std::atomic<bool> showRawPhase { false };        // 補正前の生位相に切り替え（仕様 3.1）
    // 完全な生位相（遅延・ループバック・マイクの位相補正をすべてバイパス。振幅は補正を維持）（H-2）
    std::atomic<bool> showUncorrectedRawPhase { false };
    std::atomic<double> manualDelayMs { 0.0 };       // 手動入力の遅延（ms。仕様 3.3.2）
    std::atomic<double> airTemperatureC { 20.0 };    // 気温（既定 20 ℃。仕様 3.3.2）
    std::atomic<bool> loopbackEnabled { true };      // システム補正のON/OFF（仕様 6.1）
    std::atomic<uint32_t> snapshotVersion { 0 };     // スナップショット一覧の更新カウンタ
    std::atomic<uint32_t> eqVersion { 0 };           // ターゲット/予測カーブの更新カウンタ
    // Ref 遅延補償を一時的に 0 にする（ループバック校正中。往復遅延だけの系を測るため: issue #106）
    std::atomic<bool> suspendReferenceDelay { false };
    // ループバック校正中に自動推定したハードウェア往復遅延（仮の Ref 遅延。issue #163 / W5-1）。
    // MainComponent の Ref 遅延同期は suspendReferenceDelay 中にこの値を優先して使う
    std::atomic<double> loopbackTempRefDelaySamples { 0.0 };
    // ゲイン設定の完了ラッチ（一度設定・確認したら、閾値付近の揺れで「1 準備」の✓をちらつかせない）
    std::atomic<bool> gainConfigured { false };
    std::atomic<float> smoothedMeasPeakDb { -100.0f };

    // 以下はメッセージスレッドだけから触る
    int smoothingDenom = 6;                          // 測定パネルのスムージング
    juce::String currentSystemName;                  // 励起対象の系統名（スナップショットに自動で付く）
    std::vector<eeq::dsp::GridPoint> targetPoints;    // ターゲット曲線（EQ案タブが更新）
    std::vector<eeq::dsp::GridPoint> predictionPoints; // EQ予測（補正後）カーブ
    std::vector<eeq::dsp::peq::Band> proposedBands;   // 補正EQ案（EQ案タブが更新）
    eeq::dsp::geq::Settings proposedGeq;              // ミキサー側 31バンド GEQ 案（issue #182）
    double targetLevelOffsetDb = 0.0;

    // 測定マイクの補正（ロードマップ B-5）。読み込んだら Meas 側から差し引く（表示・スナップショット・EQ 案）。
    // 不変オブジェクトなので、解析ワーカーへは shared_ptr のコピーで渡す
    std::shared_ptr<const eeq::core::MicCalibration> micCalibration;

    /** 測定結果に、表示と同じ補正（ループバック補正 → マイク補正）をかける */
    void applyMicCalibration (eeq::dsp::SpectrumFrame& frame) const
    {
        if (micCalibration != nullptr)
            micCalibration->applyTo (frame);
    }                 // ターゲットを測定の全体レベルへ合わせた量（issue #109）
};

// タブに渡す共有コンテキスト
struct UiContext
{
    eeq::audio::AudioEngine& engine;
    juce::PropertiesFile& settings;
    eeq::core::ProjectStore& project;
    eeq::core::SystemCorrection& correction;
    UiState& state;
    SweepSession* sweep = nullptr; // スイープ測定（MainComponent が持つ。構築後に設定する）

    /** 表示・スナップショット・EQ 案に使う最新の結果。MTW が有効で遅延を合わせているときは
        帯域ごとに窓長を変えたフレーム、そうでなければ単一 FFT のフレーム（ロードマップ B-2）。
        短い窓は Ref/Meas の時間がずれていると成り立たないので、遅延が未設定なら使わない */
    std::shared_ptr<const eeq::dsp::SpectrumFrame> latestDisplayFrame() const
    {
        auto& measurement = engine.getMeasurement();
        const bool aligned = std::abs (state.appliedDelaySamples.load()) >= 0.5 && ! state.suspendReferenceDelay.load();
        return measurement.isMtwEnabled() && aligned ? measurement.getLatestMtwFrame() : measurement.getLatestFrame();
    }

    eeq::core::SystemCorrection::ReferenceMode currentReferenceMode() const noexcept
    {
        return engine.isRefInternal() ? eeq::core::SystemCorrection::ReferenceMode::internal
                                      : eeq::core::SystemCorrection::ReferenceMode::external;
    }
};

} // namespace eeq::ui
