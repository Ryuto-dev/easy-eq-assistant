#pragma once

#include "Theme.h"
#include "Buttons.h"

#include "Core/JuceModules.h"
#include "Core/TimerMacroRunner.h"
#include "DSP/RtaSplAnalyzer.h"

#include <functional>
#include <memory>
#include <vector>

namespace eeq::audio { class AudioEngine; }
namespace eeq::dsp  { class MultiMeasurementManager; }
namespace eeq::core { class TimerMacroRunner; struct MacroDefinition; }

namespace eeq::ui
{

/** マルチポイント同時測定管理＋タイマーマクロ実行ダイアログ（Issue #78 & #79） */
class MultiMeasureMacroDialogContent final : public juce::Component,
                                              private juce::Timer
{
public:
    explicit MultiMeasureMacroDialogContent (eeq::audio::AudioEngine& engine,
                                             eeq::dsp::MultiMeasurementManager& manager,
                                             eeq::core::TimerMacroRunner& runner,
                                             eeq::core::MacroDefinition& macroDef,
                                             std::function<eeq::core::TimerMacroRunner::Callbacks()> makeCallbacks,
                                             juce::PropertiesFile* settings);
    ~MultiMeasureMacroDialogContent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** モーダルダイアログとして表示する（約 760×620） */
    static void show (juce::Component* parent,
                      eeq::audio::AudioEngine& engine,
                      eeq::dsp::MultiMeasurementManager& manager,
                      eeq::core::TimerMacroRunner& runner,
                      eeq::core::MacroDefinition& macroDef,
                      std::function<eeq::core::TimerMacroRunner::Callbacks()> makeCallbacks,
                      juce::PropertiesFile* settings);

private:
    // ==== UI 構築 ====
    void buildTab1_MultiMeasure (juce::TabbedComponent& tabs);
    void buildTab2_TimerMacro (juce::TabbedComponent& tabs);
    void rebuildEngineList();
    void rebuildMacroStepsList();

    // ==== タイマー（10 Hz）====
    void timerCallback() override;

    // ==== タブ1: マルチ測定 イベント ====
    void onAddEngine();
    void onStartAll();
    void onStopAll();
    void onEngineStart (const juce::String& id);
    void onEngineStop (const juce::String& id);
    void onEnginePause (const juce::String& id);
    void onEngineResume (const juce::String& id);
    void onEngineDelete (const juce::String& id);

    // ==== タブ2: タイマーマクロ イベント ====
    void onGlobalAllowExcitationChanged();
    void onAddMacroStep();
    void onDeleteSelectedOrLastStep();
    void onStartMacro();
    void onPauseResumeMacro();
    void onAbortMacro();
    void onSaveMacroSettings();

    // ==== ヘルパー ====
    juce::String formatSplSnapshot (const std::optional<eeq::dsp::RtaSplAnalyzer::SplSnapshot>& snap) const;
    void refreshUrlDisplay(); // 互換用（空実装）

    // ==== メンバ ====
    eeq::audio::AudioEngine& engine;
    eeq::dsp::MultiMeasurementManager& manager;
    eeq::core::TimerMacroRunner& runner;
    eeq::core::MacroDefinition& macroDef;
    std::function<eeq::core::TimerMacroRunner::Callbacks()> makeCallbacks;
    juce::PropertiesFile* settings;

    // TabbedComponent
    std::unique_ptr<juce::TabbedComponent> tabbedComponent;

    // ==== タブ1: マルチ測定ウィジェット ====
    // 上部サマリ
    juce::Label summaryLabel;

    // 追加フォーム
    juce::TextEditor engineNameEdit;
    juce::ComboBox refChCombo;
    juce::ComboBox measChCombo;
    juce::ComboBox fftSizeCombo;
    juce::ToggleButton mtwToggle;
    juce::TextButton addEngineButton;
    juce::TextButton startAllButton;
    juce::TextButton stopAllButton;

    // タブ1で使用するラベル（スタック上で生成・破棄されないようにメンバ化）
    juce::Label tab1NameLabel;
    juce::Label tab1RefChLabel;
    juce::Label tab1MeasChLabel;
    juce::Label tab1FftLabel;
    juce::Label tab1MtLabel;

    // スロット一覧
    std::unique_ptr<juce::Viewport> engineViewport;
    std::unique_ptr<juce::Component> engineContainer;
    struct EngineRowWidgets
    {
        juce::String engineId;
        juce::Label nameLabel;
        juce::Label refMeasLabel;
        juce::Label averagesLabel;
        juce::Label splLabel;
        juce::TextButton startButton;
        juce::TextButton stopButton;
        juce::TextButton pauseResumeButton;
        juce::TextButton deleteButton;
        bool isRunning = false;
        bool isPaused = false;
    };
    juce::OwnedArray<EngineRowWidgets> engineRows;

    // ==== タブ2: タイマーマクロウィジェット ====
    // 安全確認付き全体オプトイン
    juce::ToggleButton globalAllowExcitationToggle;
    juce::Label globalAllowNoteLabel;

    // ステップ追加・編集フォーム
    juce::TextEditor stepNameEdit;
    juce::ComboBox stepModeCombo;
    juce::TextEditor stepDurationEdit;
    juce::ComboBox stepFftCombo;
    juce::ToggleButton stepAllowExcitationToggle;
    juce::Label stepAllowNoteLabel;
    juce::TextEditor stepLevelEdit;
    juce::ToggleButton stepSaveSnapshotToggle;
    juce::TextButton addStepButton;
    juce::TextButton deleteStepButton;

    // タブ2で使用するラベル（スタック上で生成・破棄されないようにメンバ化）
    juce::Label tab2StepNameLabel;
    juce::Label tab2ModeLabel;
    juce::Label tab2DurationLabel;
    juce::Label tab2FftLabel;
    juce::Label tab2LevelLabel;

    // ステップ一覧
    std::unique_ptr<juce::Viewport> stepViewport;
    std::unique_ptr<juce::Component> stepContainer;
    struct StepRowWidgets
    {
        juce::Label indexLabel;
        juce::Label nameLabel;
        juce::Label modeLabel;
        juce::Label durationLabel;
        juce::Label fftLabel;
        juce::ToggleButton allowExcitationToggle;
        juce::Label levelLabel;
        juce::ToggleButton saveSnapshotToggle;
    };
    juce::OwnedArray<StepRowWidgets> stepRows;

    // 操作バー
    juce::TextButton startMacroButton;
    juce::TextButton pauseResumeMacroButton;
    juce::TextButton abortMacroButton;
    juce::TextButton saveSettingsButton;

    // 進行表示
    juce::Label stateLabel;
    juce::Label stepProgressLabel;
    juce::Label remainingLabel;
    std::unique_ptr<juce::ProgressBar> progressBar;
    double macroProgressValue = 0.0; // ProgressBar の値を保持（寿命を ProgressBar より長くする）
    juce::Label failureLabel;

    // 進行表示で使用するラベル（スタック上で生成・破棄されないようにメンバ化）
    juce::Label stateTitleLabel;
    juce::Label stepTitleLabel;
    juce::Label remTitleLabel;
    juce::Label progTitleLabel;
    juce::Label failTitleLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MultiMeasureMacroDialogContent)
};

} // namespace eeq::ui