#pragma once

#include "Core/JuceModules.h"
#include "UI/Theme.h"
#include "UI/Buttons.h"

#include <array>
#include <vector>
#include <memory>

namespace eeq::audio
{
    class AudioEngine;
}

namespace eeq::ui
{

class OutputRoutingDialogContent : public juce::Component,
                                   private juce::Button::Listener,
                                   private juce::ComboBox::Listener,
                                   private juce::Slider::Listener,
                                   private juce::TextEditor::Listener
{
public:
    explicit OutputRoutingDialogContent (eeq::audio::AudioEngine& engineIn, juce::PropertiesFile* settingsIn);
    ~OutputRoutingDialogContent() override;

    static void show (juce::Component* parent, eeq::audio::AudioEngine& engine, juce::PropertiesFile* settings);

    // juce::Component
    void paint (juce::Graphics& g) override;
    void resized() override;

    // juce::Button::Listener
    void buttonClicked (juce::Button* button) override;

    // juce::ComboBox::Listener
    void comboBoxChanged (juce::ComboBox* combo) override;

    // juce::Slider::Listener
    void sliderValueChanged (juce::Slider* slider) override;

    // juce::TextEditor::Listener
    void textEditorTextChanged (juce::TextEditor& editor) override;

private:
    // ---- UI 構築 ----
    void buildUI();
    void buildChannelList();
    void buildPresetBar();
    void rebuildChannelRows();

    // ---- データ操作 ----
    void loadPresetsFromSettings();
    void savePresetsToSettings();
    void refreshPresetCombo();
    void loadPreset (int index);
    void saveCurrentAsPreset();
    void deleteSelectedPreset();
    void resetTrimsToZero();

    // ---- UI 更新 ----
    void layoutChannelRows();
    void updateChannelRow (int rowIndex);
    void updateAllChannelRows();
    void updatePresetComboSelection (int index);

    // ---- ヘルパー ----
    int getChannelIndexForRow (int row) const;
    juce::String formatTrimValue (float trimDb) const;
    float parseTrimValue (const juce::String& text) const;
    void showError (const juce::String& message);
    void clearError();

    // ---- 構造体 ----
    struct ChannelRow
    {
        juce::ToggleButton enabledToggle;
        juce::Label channelLabel;
        juce::TextEditor nameEditor;
        juce::Slider trimSlider;
        juce::Label trimValueLabel;
        int channelIndex = -1; // AudioEngine のチャンネルインデックス (0-63)

        ChannelRow() = default;
        ChannelRow (const ChannelRow&) = delete;
        ChannelRow& operator= (const ChannelRow&) = delete;
    };

    // ---- メンバ ----
    eeq::audio::AudioEngine& engine;
    juce::PropertiesFile* settings = nullptr;

    // スクロール可能なチャンネルリスト
    std::unique_ptr<juce::Viewport> channelViewport;
    std::unique_ptr<juce::Component> channelListContent;
    juce::OwnedArray<ChannelRow> channelRows;
    juce::Array<int> openedChannelIndices;
    juce::StringArray openedChannelNames;

    // プリセットバー
    juce::ComboBox presetCombo;
    juce::TextEditor presetNameEditor;
    juce::TextButton savePresetButton;
    juce::TextButton loadPresetButton;
    juce::TextButton deletePresetButton;
    juce::TextButton resetTrimsButton;

    // プリセットデータ
    struct PresetData
    {
        juce::String name;
        juce::var data; // JSON var (OutputRoutingPreset::toVar() 互換)
    };
    std::vector<PresetData> presets;

    // エラー表示
    juce::Label errorLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OutputRoutingDialogContent)
};

} // namespace eeq::ui