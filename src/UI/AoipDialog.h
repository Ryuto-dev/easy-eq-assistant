#pragma once

#include "Core/JuceModules.h"
#include "UI/Theme.h"
#include "UI/Buttons.h"
#include "Audio/AoipTransport.h"

#include <vector>

namespace eeq::audio
{
    class AudioEngine;
}

namespace eeq::ui
{

class AoipDialogContent : public juce::Component,
                          private juce::Timer,
                          private juce::Button::Listener,
                          private juce::ComboBox::Listener
{
public:
    explicit AoipDialogContent (eeq::audio::AudioEngine& engineIn);
    ~AoipDialogContent() override;

    static void show (juce::Component* parent, eeq::audio::AudioEngine& engine);

    // juce::Component
    void paint (juce::Graphics& g) override;
    void resized() override;

    // juce::Timer
    void timerCallback() override;

    // juce::Button::Listener
    void buttonClicked (juce::Button* button) override;

    // juce::ComboBox::Listener
    void comboBoxChanged (juce::ComboBox* combo) override;

private:
    // ---- UI 構築 ----
    void buildUI();
    void buildTxSection();
    void buildRxSection();
    void buildSapSection();
    void buildStatsSection();
    void buildActionButtons();

    // ---- データ反映 ----
    void loadConfigFromEngine();
    void applyConfigToEngine();
    void refreshDiscoveredStreams();
    void updateStatsDisplay();

    // ---- ヘルパー ----
    juce::String formatSampleFormat (eeq::audio::AoipSampleFormat format) const;
    eeq::audio::AoipSampleFormat parseSampleFormat (const juce::String& text) const;
    void showError (const juce::String& message);
    void clearError();

    // ---- UI コンポーネント ----
    eeq::audio::AudioEngine& engine;

    // TX 設定
    juce::ToggleButton txEnabledToggle;
    juce::Label txStreamNameLabel;
    juce::TextEditor txStreamNameEditor;
    juce::Label txMulticastIpLabel;
    juce::TextEditor txMulticastIpEditor;
    juce::Label txPortLabel;
    juce::TextEditor txPortEditor;
    juce::Label txFormatLabel;
    juce::ComboBox txFormatCombo;
    juce::Label txChannelsLabel;
    juce::TextEditor txChannelsEditor;
    juce::ToggleButton txSapAnnounceToggle;

    // RX 設定
    juce::ToggleButton rxEnabledToggle;
    juce::Label rxMulticastIpLabel;
    juce::TextEditor rxMulticastIpEditor;
    juce::Label rxPortLabel;
    juce::TextEditor rxPortEditor;
    juce::Label rxFormatLabel;
    juce::ComboBox rxFormatCombo;
    juce::Label rxChannelsLabel;
    juce::TextEditor rxChannelsEditor;
    juce::Label rxLoopChannelLabel;
    juce::TextEditor rxLoopChannelEditor;
    juce::Label rxMeasChannelLabel;
    juce::TextEditor rxMeasChannelEditor;
    juce::ToggleButton rxUseForRefToggle;
    juce::ToggleButton rxUseForMeasToggle;
    juce::Label rxJitterMsLabel;
    juce::TextEditor rxJitterMsEditor;

    // SAP 検出
    juce::ToggleButton sapEnabledToggle;
    juce::Label sapDiscoveredStreamsLabel;
    juce::ComboBox sapDiscoveredStreamsCombo;
    juce::TextButton sapApplyToRxButton;

    // 統計表示
    juce::Label statsBackendLabel;
    juce::Label statsTxPacketsLabel;
    juce::Label statsRxPacketsLabel;
    juce::Label statsRxLostLabel;
    juce::Label statsRxOutOfOrderLabel;
    juce::Label statsRxUnderrunsLabel;
    juce::Label statsRxOverrunsLabel;
    juce::Label statsJitterFillLabel;
    juce::Label statsTxRunningLabel;
    juce::Label statsRxRunningLabel;
    juce::Label statsSapListeningLabel;
    juce::Label statsLastErrorLabel;

    // アクションボタン
    juce::TextButton applyButton;
    juce::TextButton stopButton;

    // エラー表示用
    juce::Label errorLabel;

    // SAP ストリームキャッシュ
    std::vector<eeq::audio::AoipStreamInfo> discoveredStreams;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AoipDialogContent)
};

} // namespace eeq::ui