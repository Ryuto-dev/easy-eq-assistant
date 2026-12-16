#pragma once

#include <optional>

#include "Core/JuceModules.h"

#include "../DSP/TransferFunctionAccumulator.h"
#include "../DSP/ImpulseResponseBuilder.h"
#include "UiContext.h"

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace eeq::ui
{

// 「上限測定」タブ（仕様 3.7 ヘッドルーム・歪み測定）。
// - レベルステップ測定: ピンクノイズを刻み上げ、SPLの伸びが足りない分を圧縮量として表示
// - 歪み測定: 対数スイープのインパルス応答から高調波（Farina法）を分離してTHDを表示
// - 熱圧縮: 同一レベルを連続出力してSPL低下を時間グラフで表示
// - 提案: 圧縮が1dBに達する手前のレベルをリミッターしきい値の目安に（dBFS / dBu / V）
// - 安全設計: 出力上限・測定時間上限・自動停止・Esc・開始前の警告確認（仕様 6.3）
class LimitTestTab : public juce::Component
{
public:
    explicit LimitTestTab (UiContext& context);
    ~LimitTestTab() override;

    void timerTick();
    void paint (juce::Graphics&) override;
    void resized() override;

    /** 実行中のテスト（ステップ/THD/熱圧縮）があれば安全に停止する（緊急停止の連動用）。
        天井の復元はフェードアウト完了後に timerTick が行う */
    void stopActiveTest();

    /** アプリ終了・破棄時に呼ぶ。実行中のテストを止め、フェード完了を待たずに
        出力レベルと一時天井を即座に元へ戻す（M-3: 通常終了時の saveSettings に
        テスト用の天井が残らないようにする） */
    void restoreForShutdown();

private:
    void startStepTest();
    void stopTest (bool automatic);
    void startThdTest();
    void startThermalTest();
    void updateControlState();
    void updateSuggestion();
    void updateCoherenceNote (const eeq::dsp::SpectrumFrame* frame);
    std::optional<double> tryReadSpl() const;
    /** テスト中だけ出力上限（ceiling）を掛け替え、終了時に元へ戻す（issue #29） */
    void overrideCeilingForTest();
    std::optional<double> readCeilingInput();
    void restoreCeilingAfterTest();
    [[nodiscard]] eeq::audio::AudioEngine::ExcitationSource selectedSignalSource() const noexcept;
    [[nodiscard]] bool isAes75Mode() const noexcept;

    // レベルステップの進行（メッセージスレッドのタイマー＝MainComponentの30Hzで進める）
    enum class Phase { idle, ambientCheck, settling, measuring };
    Phase stepPhase = Phase::idle;
    double stepLevel = -40.0;      // 現在のステップの出力レベル (dBFS)
    std::vector<double> stepLevels;
    std::vector<double> stepSpl;
    juce::Time phaseDeadline;
    juce::Time testStartTime;
    double ambientSplPowerSum = 0.0;
    int ambientSplCount = 0;
    double ambientSplDb = -100.0;
    bool hasAmbientSpl = false;
    bool lowSnrWarned = false;
    double stepSplPowerSum = 0.0;
    int stepSplCount = 0;
    std::vector<double> aes75BaselineBandDb;
    double aes75MaxDeviationDb = 0.0;
    double aes75MinMidCoherence = 1.0;
    juce::String aes75StopReason;

    // THD測定
    enum class ThdPhase { idle, playing, waiting };
    ThdPhase thdPhase = ThdPhase::idle;
    double thdLevel = -20.0;
    double thdSampleRate = 48000.0;
    juce::Time thdDeadline;
    std::uint64_t thdGeneration = 0;
    std::atomic<bool> thdAnalysisInFlight { false };
    std::thread thdAnalysisThread;

    // 熱圧縮
    bool thermalRunning = false;
    double thermalLevel = -20.0;
    juce::Time thermalDeadline;
    std::vector<std::pair<double, double>> thermalHistory; // (秒, SPL)
    juce::Time thermalStart;

    UiContext& ctx;

    juce::Label title, safetyTitle, warnLabel, progressLabel, suggestionLabel, thdLabel, coherenceNoteLabel;
    juce::Label ceilingLabel, stepLabel, durationLabel, ampGainLabel, speakerLabel;
    juce::Label signalLabel, modeLabel;
    juce::ComboBox signalCombo, modeCombo;
    juce::TextEditor ceilingEditor, stepEditor, durationEditor, ampGainEditor, speakerEditor;
    juce::ToggleButton acknowledgeToggle;
    juce::TextButton startButton, thdButton, thermalButton;

    class StepGraph : public juce::Component
    {
    public:
        std::vector<double> levels, spl;
        void paint (juce::Graphics& g) override;
    };

    class ThermalGraph : public juce::Component
    {
    public:
        std::vector<std::pair<double, double>> samples;
        void paint (juce::Graphics& g) override;
    };

    StepGraph stepGraph;
    ThermalGraph thermalGraph;

    double suggestedLimiterDbfs = 0.0;
    bool hasSuggestion = false;
    std::shared_ptr<const eeq::dsp::SpectrumFrame> lastCoherenceFrame;

    // #187-2: テスト前の励起ソースを退避・復元する
    eeq::audio::AudioEngine::ExcitationSource savedExcitationSource = eeq::audio::AudioEngine::ExcitationSource::pinkNoise;

    // #187-2: ステップテスト中の低域コヒーレンス監視用ローカルアキュムレータ
    eeq::dsp::TransferFunctionAccumulator limitCoherenceAcc;
    std::vector<float> limitCoherenceRefBuf, limitCoherenceMeasBuf;

    // テスト前の出力上限（issue #29: テスト終了後に通常測定へ戻す）
    bool ceilingOverridden = false;
    // 停止後、フェードアウトが完全に終わってから天井を戻すまで待つ（S-1: 停止時の大音量サージ防止）
    bool pendingCeilingRestore = false;
    float ceilingBeforeTestDb = 0.0f;
    float levelBeforeTestDb = -20.0f; // テスト前の出力レベル（issue #100）

    static constexpr double settleSeconds = 1.2;
    static constexpr double measureSeconds = 0.8;
    static constexpr double compressionLimitDb = 1.0; // 圧縮1 dB で自動停止（仕様 3.7）
};

} // namespace eeq::ui
