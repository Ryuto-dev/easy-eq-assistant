#pragma once

#include "../Audio/AudioEngine.h"
#include "../Core/Log.h"
#include "../DSP/DelayEstimator.h"
#include "../DSP/SweepAnalysis.h"
#include "../DSP/SweepGenerator.h"

#include "Core/JuceModules.h"

#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace eeq::ui
{

// スイープ測定の流れ（2026-11）。どこから鳴らしても（下のバーの「スイープ」＋発振 / 残響ページのボタン）
// 鳴り終わったら残響ぶん待ってから、取り込んだ Ref/Meas 全体を一度に割って IR を作る。
//   - 伝達関数: MeasurementEngine の「保持した結果」として出す（伝達関数・EQ 案・IR ページがそのまま使う）
//   - 残響時間: オクターブごとの EDT / T20 / T30（残響ページ）
// 解析は別スレッド（2^20 点の FFT を何度かするので 0.5 秒ほどかかる）。
class SweepSession
{
public:
    enum class Phase { idle, playing, tail, analysing, done, failed };

    explicit SweepSession (eeq::audio::AudioEngine& engineToUse) : engine (engineToUse) {}

    ~SweepSession()
    {
        if (worker.joinable())
            worker.join();
    }

    /** 残響ページのボタン: 指定の長さのスイープを作って鳴らす */
    void startSweep (double seconds)
    {
        const auto rate = engine.getCurrentSampleRate();
        auto sweep = eeq::dsp::LogSweepGenerator::generate (rate, juce::jlimit (2.0, 30.0, seconds), 20.0, 20000.0, 1.0f);
        engine.setSweep (std::move (sweep));
        engine.startExcitation();
    }

    /** スイープの再生が最後まで行った（MainComponent が AudioEngine の通知を回す） */
    void notifyPlaybackFinished()
    {
        if (phase == Phase::playing)
        {
            phase = Phase::tail;
            tailUntilMs = juce::Time::getMillisecondCounter() + (juce::uint32) (tailSeconds * 1000.0);
        }
    }

    /** メッセージスレッドのタイマーから（30 Hz） */
    void timerTick()
    {
        using Source = eeq::audio::AudioEngine::ExcitationSource;
        const auto isSweep = engine.getExcitationSource() == Source::sweep;
        // 実際にオーディオスレッドでスイープへ切り替わり、再生を開始した世代（A-5 / W6-3）。
        // ピンクノイズ停止のフェードアウト中は applied がまだ pinkNoise のままで、audible でも
        // sweep ではないので、ここを見ないとスイープ開始と誤認してしまう
        const auto appliedIsSweep = engine.getAppliedExcitationSource() == Source::sweep;
        const auto sweepGeneration = engine.getSweepStartGeneration();
        const auto audible = engine.isExcitationAudible();

        // スイープ再生中や残響待ち・解析中は狭帯域の群遅延がドリフト観測を汚染するため一時停止する
        engine.getMeasurement().setDriftObservationPaused (
            isSweep && (audible || phase == Phase::playing || phase == Phase::tail || phase == Phase::analysing));

        // スイープ以外に切り替えたら、保持していたスイープの結果は外す（ノイズの平均を表示に戻す）。
        // 外部テスト（上限測定のステップ / THD / 熱圧縮）中は、その間だけ表示を保持したままにする（#187-2）
        if (! isSweep && heldPublished && ! externalTestActive)
        {
            engine.getMeasurement().setHeldResult (nullptr);
            heldPublished = false;
        }

        switch (phase)
        {
            case Phase::idle:
            case Phase::done:
            case Phase::failed:
                if (appliedIsSweep && audible && sweepGeneration != lastSweepGeneration)
                {
                    lastSweepGeneration = sweepGeneration;

                    // 外部テスト中に流れたスイープは解析対象にしない（世代だけ進めて無視する）
                    if (! externalTestActive)
                    {
                        phase = Phase::playing;
                        sweepSamples = engine.getExcitationLengthSamples();
                        eeq::log::write ("sweep measurement: started (" + juce::String (sweepSamples) + " samples)");
                    }
                }
                break;

            case Phase::playing:
                if (! audible && engine.getExcitationProgress() < 0.98 && ! isSweep)
                {
                    stoppedSinceMs = 0.0;
                    phase = Phase::idle; // 途中で止めた / 別の信号にした
                }
                else if (! audible && engine.getExcitationProgress() < 0.98)
                {
                    // 途中で止めた（最後まで鳴らしていない）: 実時間 0.2 s 以上で確定
                    const auto nowMs = juce::Time::getMillisecondCounterHiRes();
                    if (stoppedSinceMs <= 0.0)
                        stoppedSinceMs = nowMs;
                    else if ((nowMs - stoppedSinceMs) * 0.001 > 0.2)
                    {
                        phase = Phase::idle;
                        stoppedSinceMs = 0.0;
                        eeq::log::write ("sweep measurement: cancelled (stopped before the end)");
                    }
                }
                else
                {
                    stoppedSinceMs = 0.0;
                }
                break;

            case Phase::tail:
                if ((juce::int32) (juce::Time::getMillisecondCounter() - tailUntilMs) >= 0)
                    beginAnalysis();
                break;

            case Phase::analysing:
                collectResult();
                break;
        }
    }

    Phase getPhase() const noexcept { return phase; }
    /** 再生中 / 残響待ちの進み具合（0..1） */
    double getProgress() const
    {
        if (phase == Phase::playing)
            return engine.getExcitationProgress() * 0.9;
        if (phase == Phase::tail)
            return 0.9 + 0.1 * juce::jlimit (0.0, 1.0, 1.0 - (double) (juce::int32) (tailUntilMs - juce::Time::getMillisecondCounter())
                                                             / (tailSeconds * 1000.0));
        return phase == Phase::analysing ? 1.0 : 0.0;
    }

    std::shared_ptr<const eeq::dsp::ReverbResult> getReverb() const { return reverb; }
    std::shared_ptr<const eeq::dsp::SweepImpulse> getImpulse() const { return impulse; }
    juce::Time getResultTime() const noexcept { return resultTime; }
    int getResultVersion() const noexcept { return resultVersion; }
    juce::String getFailureText() const { return failureText; }
    bool isShowingResult() const noexcept { return heldPublished; }

    /** 外部テスト（上限測定のステップ / THD / 熱圧縮）が動いている間 true にする（#187-2）。
        この間は、スイープ以外の信号に切り替わっても保持したスイープ結果を消さず、
        外部テストが流したスイープを測定として横取りしない（メッセージスレッドから呼ぶ） */
    void setExternalTestActive (bool active) noexcept { externalTestActive = active; }

    /** スイープ解析で直接音ピーク（サブサンプル補間済み・サンプル単位）が確定したときに呼ばれる。
        遅延の自動適用などに使う（メッセージスレッドで呼ばれる） */
    std::function<void (double peakSamples)> onSweepDelayDetected;

    /** 表示中のスイープ・残響結果を一括クリアする（保存済み会場データには触れない） */
    void clearResult()
    {
        if (phase == Phase::playing || phase == Phase::tail)
            engine.stopExcitation();

        if (worker.joinable())
            worker.join();

        {
            const std::lock_guard<std::mutex> lock (outputMutex);
            output.reset();
        }

        impulse.reset();
        reverb.reset();
        heldPublished = false;
        phase = Phase::idle;
        sweepSamples = 0;
        stoppedSinceMs = 0.0;
        failureText.clear();
        ++resultVersion;
        engine.getMeasurement().setHeldResult (nullptr);
        engine.getMeasurement().setDriftObservationPaused (false);
    }

    /** 残響を待つ時間（秒）を設定する（W7-3）。
        captureCapacity 全体から 1.0 秒の直接音ピーク・プリトリガ・バッファ端マージンを引いた上限（最大 10 秒）へクランプする */
    double tailSeconds = 2.0; // 残響待ち時間の初期値（UI/ReverbTab から 2〜10 秒へ変更可能）

    /** 残響を待つ時間（秒）を設定する（W7-3）。取り込み容量と上限（10 秒）に収まる範囲へクランプする */
    void setTailSeconds (double sec)
    {
        const auto rate = juce::jmax (1.0, engine.getCurrentSampleRate());
        const auto capacitySeconds = (double) eeq::dsp::MeasurementEngine::captureCapacity / rate;
        // 1.0 s マージン: スイープ直接音ピーク・プリトリガ (0.3 s)・バッファ端の安全余裕
        const auto maxTail = juce::jlimit (1.0, 10.0, capacitySeconds - 1.0);
        tailSeconds = std::isfinite (sec) ? juce::jlimit (1.0, maxTail, sec) : 2.0;
    }

private:
    struct Output
    {
        std::shared_ptr<eeq::dsp::SweepImpulse> impulse;
        std::shared_ptr<eeq::dsp::SpectrumFrame> frame;
        std::shared_ptr<eeq::dsp::ReverbResult> reverb;
        juce::String error;
    };

    void beginAnalysis()
    {
        auto& measurement = engine.getMeasurement();
        const auto rate = measurement.getSampleRate();
        const auto pre = (int) (rate * 0.3);
        const auto total = juce::jmin (eeq::dsp::MeasurementEngine::captureCapacity,
                                       sweepSamples + (int) (rate * tailSeconds) + pre);

        std::vector<float> ref, meas;
        if (sweepSamples <= 0 || ! measurement.copyRecentSamplesExact (total, ref, meas) || (int) ref.size() < total / 2)
        {
            fail (juce::String (u8"録音が足りません（入力が止まっていないか確認してください）"));
            return;
        }

        const auto fftSize = measurement.getFftSize();

        if (worker.joinable())
            worker.join();

        phase = Phase::analysing;
        worker = std::thread ([this, ref = std::move (ref), meas = std::move (meas), rate, fftSize]
        {
            Output out;
            out.impulse = std::make_shared<eeq::dsp::SweepImpulse>();

            double refEnergy = 0.0;
            for (auto v : ref)
                refEnergy += (double) v * v;

            if (refEnergy / (double) ref.size() < 1.0e-9)
                out.error = juce::String (u8"Ref が無音でした（Ref ch の割り当てを確認してください）");
            else if (! eeq::dsp::deconvolveSweep (ref, meas, rate, *out.impulse))
                out.error = juce::String (u8"インパルス応答を求められませんでした");
            else
            {
                // 参照遅延が未設定（0）でも、デコンボリューションで求めた直接音ピークを切り出し位置に使う（W5-3）。
                // 古い参照遅延で切ると FDW 窓が直接音からずれるため、常に実測ピークを中心にする（#186-1）
                out.frame = std::make_shared<eeq::dsp::SpectrumFrame>();
                eeq::dsp::frameFromSweep (*out.impulse, fftSize, out.impulse->peakIndex, *out.frame);
                out.reverb = std::make_shared<eeq::dsp::ReverbResult> (eeq::dsp::analyseReverb (*out.impulse));
            }

            const std::lock_guard<std::mutex> lock (outputMutex);
            output = std::make_unique<Output> (std::move (out));
        });
    }

    void collectResult()
    {
        std::unique_ptr<Output> result;
        {
            const std::lock_guard<std::mutex> lock (outputMutex);
            result = std::move (output);
        }

        if (result == nullptr)
            return;

        if (worker.joinable())
            worker.join();

        if (result->error.isNotEmpty())
        {
            fail (result->error);
            return;
        }

        impulse = result->impulse;
        reverb = result->reverb;
        resultTime = juce::Time::getCurrentTime();
        ++resultVersion;
        engine.getMeasurement().setHeldResult (result->frame);
        heldPublished = true;
        phase = Phase::done;

        // 直接音ピーク（サブサンプル補間済み）を通知する（W5-3: 遅延の自動適用に使う）
        if (onSweepDelayDetected != nullptr && impulse->ir.size() >= 3)
        {
            const auto peakPosition = (double) impulse->peakIndex
                                      + eeq::dsp::subsamplePeakOffset (impulse->ir.data(), (int) impulse->ir.size(),
                                                                       impulse->peakIndex);
            onSweepDelayDetected (peakPosition);
        }

        juce::String summary;
        double minDr = 999.0;
        for (const auto& band : reverb->bands)
        {
            summary << (band.centreHz > 0 ? juce::String (juce::roundToInt (band.centreHz)) : juce::String ("all")) << "="
                    << juce::String (band.t20 > 0 ? band.t20 : band.edt, 2) << "s ";
            if (band.centreHz > 0)
                minDr = std::min (minDr, band.dynamicRangeDb);
        }
        eeq::log::write ("sweep measurement: done, IR peak at " + juce::String (impulse->peakIndex)
                         + " samples; RT " + summary + (minDr < 999.0 ? "DR_min=" + juce::String (minDr, 1) + "dB" : juce::String()));
    }

    void fail (const juce::String& text)
    {
        failureText = text;
        phase = Phase::failed;
        eeq::log::write ("sweep measurement: failed: " + text);
    }

    eeq::audio::AudioEngine& engine;
    Phase phase = Phase::idle;
    int sweepSamples = 0, resultVersion = 0;
    double stoppedSinceMs = 0.0;
    juce::uint32 tailUntilMs = 0;
    bool heldPublished = false;
    bool externalTestActive = false;
    std::uint64_t lastSweepGeneration = 0;
    juce::Time resultTime;
    juce::String failureText;

    std::shared_ptr<const eeq::dsp::SweepImpulse> impulse;
    std::shared_ptr<const eeq::dsp::ReverbResult> reverb;

    std::thread worker;
    std::mutex outputMutex;
    std::unique_ptr<Output> output;
};

} // namespace eeq::ui
