#include "UI/OutputRoutingDialog.h"
#include "Audio/AudioEngine.h"

#include <algorithm>

namespace eeq::ui
{

//==============================================================================
// OutputRoutingDialogContent 実装
//==============================================================================

OutputRoutingDialogContent::OutputRoutingDialogContent (eeq::audio::AudioEngine& engineIn, juce::PropertiesFile* settingsIn)
    : engine (engineIn), settings (settingsIn)
{
    setSize (720, 600);
    buildUI();
    loadPresetsFromSettings();
    rebuildChannelRows();
    updateAllChannelRows();
    refreshPresetCombo();
}

OutputRoutingDialogContent::~OutputRoutingDialogContent()
{
}

void OutputRoutingDialogContent::show (juce::Component* parent, eeq::audio::AudioEngine& engine, juce::PropertiesFile* settings)
{
    auto* content = new OutputRoutingDialogContent (engine, settings);

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (content);
    options.dialogTitle = juce::String (u8"出力ルーティング / トリム / プリセット");
    options.dialogBackgroundColour = theme::get (theme::ColourId::windowBackground);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = true;
    options.componentToCentreAround = parent;

    options.launchAsync();
}

void OutputRoutingDialogContent::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    // ヘッダー区切り線
    g.setColour (theme::get (theme::ColourId::gridMajor));
    g.drawHorizontalLine (44, 12, getWidth() - 12);
}

void OutputRoutingDialogContent::resized()
{
    auto bounds = getLocalBounds().reduced (12);

    // プリセットバー (上部)
    auto presetArea = bounds.removeFromTop (40);
    presetCombo.setBounds (presetArea.removeFromLeft (220));
    presetArea.removeFromLeft (12);
    presetNameEditor.setBounds (presetArea.removeFromLeft (180));
    presetArea.removeFromLeft (12);
    savePresetButton.setBounds (presetArea.removeFromLeft (80));
    presetArea.removeFromLeft (8);
    loadPresetButton.setBounds (presetArea.removeFromLeft (80));
    presetArea.removeFromLeft (8);
    deletePresetButton.setBounds (presetArea.removeFromLeft (80));
    presetArea.removeFromLeft (8);
    resetTrimsButton.setBounds (presetArea.removeFromLeft (100));

    // エラー表示
    errorLabel.setBounds (bounds.removeFromTop (24));

    // チャンネルリスト (残り全部)
    if (channelViewport == nullptr)
        return;

    channelViewport->setBounds (bounds);
    layoutChannelRows();
}

void OutputRoutingDialogContent::layoutChannelRows()
{
    if (channelViewport == nullptr || channelListContent == nullptr)
        return;

    constexpr int rowHeight = 36;
    constexpr int contentBottomPadding = 8;

    const int contentWidth = juce::jmax (1, channelViewport->getMaximumVisibleWidth());
    const int contentHeight = juce::jmax (rowHeight, channelRows.size() * rowHeight + contentBottomPadding);
    channelListContent->setSize (contentWidth, contentHeight);

    for (int i = 0; i < channelRows.size(); ++i)
    {
        auto* row = channelRows[i];
        if (row == nullptr)
            continue;

        auto rowArea = juce::Rectangle<int> (0, i * rowHeight, contentWidth, rowHeight).reduced (4, 6);
        row->enabledToggle.setBounds (rowArea.removeFromLeft (28));
        rowArea.removeFromLeft (4);
        row->channelLabel.setBounds (rowArea.removeFromLeft (150));
        rowArea.removeFromLeft (6);
        row->nameEditor.setBounds (rowArea.removeFromLeft (140));
        rowArea.removeFromLeft (6);
        row->trimValueLabel.setBounds (rowArea.removeFromRight (70));
        rowArea.removeFromRight (6);
        row->trimSlider.setBounds (rowArea);
    }
}

void OutputRoutingDialogContent::buildUI()
{
    // プリセットバー
    styleCombo (presetCombo);
    presetCombo.setEditableText (false);
    presetCombo.addItem (juce::String (u8"--- プリセット選択 ---"), 1);
    presetCombo.addListener (this);
    addAndMakeVisible (presetCombo);

    styleTextEditor (presetNameEditor);
    setPlaceholderText (presetNameEditor, juce::String (u8"新規プリセット名"));
    addAndMakeVisible (presetNameEditor);

    savePresetButton.setButtonText (juce::String (u8"保存"));
    styleAccentButton (savePresetButton);
    savePresetButton.addListener (this);
    addAndMakeVisible (savePresetButton);

    loadPresetButton.setButtonText (juce::String (u8"読込"));
    styleButton (loadPresetButton);
    loadPresetButton.addListener (this);
    addAndMakeVisible (loadPresetButton);

    deletePresetButton.setButtonText (juce::String (u8"削除"));
    styleDangerButton (deletePresetButton);
    deletePresetButton.addListener (this);
    addAndMakeVisible (deletePresetButton);

    resetTrimsButton.setButtonText (juce::String (u8"トリム初期化 (0 dB)"));
    styleButton (resetTrimsButton);
    resetTrimsButton.addListener (this);
    addAndMakeVisible (resetTrimsButton);

    // チャンネルリスト用 Viewport
    channelViewport = std::make_unique<juce::Viewport>();
    channelViewport->setScrollBarsShown (true, false);
    channelViewport->setScrollBarThickness (8);
    addAndMakeVisible (*channelViewport);

    channelListContent = std::make_unique<juce::Component>();
    channelViewport->setViewedComponent (channelListContent.get(), false);

    // エラー表示
    styleLabelWithColour (errorLabel, theme::ColourId::danger, 11.0f, true);
    errorLabel.setJustificationType (juce::Justification::centredLeft);
    errorLabel.setVisible (false);
    addAndMakeVisible (errorLabel);
}

void OutputRoutingDialogContent::rebuildChannelRows()
{
    // 開いている出力チャンネルを取得
    engine.getOpenedOutputChannels (openedChannelIndices, openedChannelNames);

    // 表示する行数: 開いているch数以上、最小8、最大64
    const int numRows = juce::jmax (8, juce::jmin (eeq::audio::AudioEngine::maxOutputTrimChannels, openedChannelIndices.size()));

    // 既存の行をクリア
    channelListContent->removeAllChildren();
    channelRows.clear();
    channelRows.ensureStorageAllocated (numRows);

    // 行を作成
    for (int row = 0; row < numRows; ++row)
    {
        auto* chRow = channelRows.add (new ChannelRow());
        chRow->channelIndex = (row < openedChannelIndices.size()) ? openedChannelIndices[row] : row;

        // 有効トグル (routingMask ビット)
        chRow->enabledToggle.setButtonText (juce::String());
        chRow->enabledToggle.onClick = [this, row]()
        {
            if (row < 0 || row >= channelRows.size())
                return;

            auto* rowPtr = channelRows[row];
            if (rowPtr == nullptr)
                return;

            const int ch = getChannelIndexForRow (row);
            if (ch >= 0)
            {
                const uint64_t mask = engine.getOutputRoutingMask();
                const uint64_t newMask = rowPtr->enabledToggle.getToggleState()
                    ? (mask | (1ull << ch))
                    : (mask & ~(1ull << ch));
                engine.setOutputRoutingMask (newMask);
            }
        };
        styleToggle (chRow->enabledToggle);
        channelListContent->addAndMakeVisible (chRow->enabledToggle);

        // CH ラベル
        juce::String labelText;
        if (row < openedChannelNames.size())
            labelText = juce::String (u8"CH ") + juce::String (row + 1) + juce::String (u8": ") + openedChannelNames[row];
        else
            labelText = juce::String (u8"CH ") + juce::String (row + 1);
        chRow->channelLabel.setText (labelText, juce::dontSendNotification);
        styleLabel (chRow->channelLabel, 12.0f, false);
        channelListContent->addAndMakeVisible (chRow->channelLabel);

        // 別名エディタ
        chRow->nameEditor.onTextChange = [this, row]()
        {
            if (row < 0 || row >= channelRows.size())
                return;

            auto* rowPtr = channelRows[row];
            if (rowPtr == nullptr)
                return;

            const int ch = getChannelIndexForRow (row);
            if (ch >= 0)
                engine.setOutputChannelName (ch, rowPtr->nameEditor.getText());
        };
        styleTextEditor (chRow->nameEditor);
        setPlaceholderText (chRow->nameEditor, juce::String (u8"別名"));
        channelListContent->addAndMakeVisible (chRow->nameEditor);

        // トリムスライダー (-24.0..+6.0 dB, 0.1 dB 刻み)
        chRow->trimSlider.setRange (-24.0, 6.0, 0.1);
        chRow->trimSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        chRow->trimSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        chRow->trimSlider.addListener (this);
        chRow->trimSlider.setComponentID (juce::String (row)); // 行インデックスをIDに
        styleSlider (chRow->trimSlider);
        channelListContent->addAndMakeVisible (chRow->trimSlider);

        // トリム値ラベル
        chRow->trimValueLabel.setText (juce::String (u8"0.0 dB"), juce::dontSendNotification);
        styleLabel (chRow->trimValueLabel, 11.0f, true);
        chRow->trimValueLabel.setJustificationType (juce::Justification::centredRight);
        channelListContent->addAndMakeVisible (chRow->trimValueLabel);
    }

    // レイアウト再計算（channelListContent のサイズ更新も resized 内で行う）
    resized();
}

void OutputRoutingDialogContent::buildChannelList()
{
    // rebuildChannelRows で実装済み
}

void OutputRoutingDialogContent::buildPresetBar()
{
    // buildUI で実装済み
}

void OutputRoutingDialogContent::loadPresetsFromSettings()
{
    presets.clear();

    if (settings != nullptr)
    {
        const juce::String json = settings->getValue ("outputRoutingPresetsJson", juce::String());
        if (json.isNotEmpty())
        {
            auto parsed = juce::JSON::parse (json);
            if (auto* arr = parsed.getArray())
            {
                for (const auto& v : *arr)
                {
                    if (auto* obj = v.getDynamicObject())
                    {
                        PresetData pd;
                        pd.name = obj->getProperty ("name").toString();
                        pd.data = v;
                        presets.push_back (std::move (pd));
                    }
                }
            }
        }
    }
}

void OutputRoutingDialogContent::savePresetsToSettings()
{
    if (settings == nullptr)
        return;

    juce::Array<juce::var> arr;
    for (const auto& p : presets)
        arr.add (p.data);

    settings->setValue ("outputRoutingPresetsJson", juce::JSON::toString (arr));
    settings->saveIfNeeded();
}

void OutputRoutingDialogContent::refreshPresetCombo()
{
    const int currentIdx = presetCombo.getSelectedItemIndex();
    presetCombo.clear (juce::dontSendNotification);
    presetCombo.addItem (juce::String (u8"--- プリセット選択 ---"), 1);

    for (size_t i = 0; i < presets.size(); ++i)
        presetCombo.addItem (presets[i].name, (int) i + 2);

    if (currentIdx >= 0 && currentIdx < presetCombo.getNumItems())
        presetCombo.setSelectedItemIndex (currentIdx, juce::dontSendNotification);
    else
        presetCombo.setSelectedItemIndex (0, juce::dontSendNotification);
}

void OutputRoutingDialogContent::loadPreset (int index)
{
    if (index < 1 || index > (int) presets.size())
        return;

    const auto& presetData = presets[(size_t) index - 1];
    auto preset = eeq::audio::AudioEngine::OutputRoutingPreset::fromVar (presetData.data);
    engine.applyOutputRoutingPreset (preset);
    updateAllChannelRows();
    clearError();
}

void OutputRoutingDialogContent::saveCurrentAsPreset()
{
    const juce::String name = presetNameEditor.getText().trim();
    if (name.isEmpty())
    {
        showError (juce::String (u8"プリセット名を入力してください"));
        return;
    }

    // 現在の状態を OutputRoutingPreset にまとめる
    eeq::audio::AudioEngine::OutputRoutingPreset preset;
    preset.name = name;
    preset.routingMask = engine.getOutputRoutingMask();

    for (int ch = 0; ch < eeq::audio::AudioEngine::maxOutputTrimChannels; ++ch)
    {
        preset.trimDb[(size_t) ch] = engine.getOutputChannelTrimDb (ch);
        preset.channelNames[(size_t) ch] = engine.getOutputChannelName (ch);
    }

    // 既存同名があれば置換、なければ追加
    bool replaced = false;
    for (auto& p : presets)
    {
        if (p.name == name)
        {
            p.data = preset.toVar();
            replaced = true;
            break;
        }
    }

    if (!replaced)
    {
        PresetData pd;
        pd.name = name;
        pd.data = preset.toVar();
        presets.push_back (std::move (pd));
    }

    savePresetsToSettings();
    refreshPresetCombo();
    presetNameEditor.clear();
    clearError();
}

void OutputRoutingDialogContent::deleteSelectedPreset()
{
    const int idx = presetCombo.getSelectedItemIndex();
    if (idx < 1 || idx > (int) presets.size())
    {
        showError (juce::String (u8"削除するプリセットを選択してください"));
        return;
    }

    presets.erase (presets.begin() + (idx - 1));
    savePresetsToSettings();
    refreshPresetCombo();
    clearError();
}

void OutputRoutingDialogContent::resetTrimsToZero()
{
    for (int ch = 0; ch < eeq::audio::AudioEngine::maxOutputTrimChannels; ++ch)
        engine.setOutputChannelTrimDb (ch, 0.0f);

    updateAllChannelRows();
    clearError();
}

void OutputRoutingDialogContent::updateChannelRow (int rowIndex)
{
    if (rowIndex < 0 || rowIndex >= (int) channelRows.size())
        return;

    auto* row = channelRows[rowIndex];
    if (row == nullptr)
        return;

    const int ch = row->channelIndex;

    if (ch < 0 || ch >= eeq::audio::AudioEngine::maxOutputTrimChannels)
        return;

    // 有効トグル (routingMask ビット)
    const uint64_t mask = engine.getOutputRoutingMask();
    row->enabledToggle.setToggleState ((mask & (1ull << ch)) != 0, juce::dontSendNotification);

    // 別名
    row->nameEditor.setText (engine.getOutputChannelName (ch), juce::dontSendNotification);

    // トリムスライダー
    const float trimDb = engine.getOutputChannelTrimDb (ch);
    row->trimSlider.setValue (trimDb, juce::dontSendNotification);
    row->trimValueLabel.setText (formatTrimValue (trimDb), juce::dontSendNotification);
}

void OutputRoutingDialogContent::updateAllChannelRows()
{
    for (int i = 0; i < (int) channelRows.size(); ++i)
        updateChannelRow (i);
}

void OutputRoutingDialogContent::updatePresetComboSelection (int index)
{
    presetCombo.setSelectedItemIndex (index, juce::dontSendNotification);
}

int OutputRoutingDialogContent::getChannelIndexForRow (int row) const
{
    if (row >= 0 && row < channelRows.size())
    {
        if (auto* channelRow = channelRows[row])
            return channelRow->channelIndex;
    }
    return -1;
}

juce::String OutputRoutingDialogContent::formatTrimValue (float trimDb) const
{
    return juce::String (trimDb, 1) + juce::String (u8" dB");
}

float OutputRoutingDialogContent::parseTrimValue (const juce::String& text) const
{
    return text.replace (juce::String (u8" dB"), juce::String()).getFloatValue();
}

void OutputRoutingDialogContent::showError (const juce::String& message)
{
    errorLabel.setText (message, juce::dontSendNotification);
    errorLabel.setVisible (true);
}

void OutputRoutingDialogContent::clearError()
{
    errorLabel.setText (juce::String(), juce::dontSendNotification);
    errorLabel.setVisible (false);
}

//==============================================================================
// リスナー実装
//==============================================================================

void OutputRoutingDialogContent::buttonClicked (juce::Button* button)
{
    if (button == &savePresetButton)
    {
        saveCurrentAsPreset();
    }
    else if (button == &loadPresetButton)
    {
        const int idx = presetCombo.getSelectedItemIndex();
        if (idx >= 1)
            loadPreset (idx);
        else
            showError (juce::String (u8"読み込むプリセットを選択してください"));
    }
    else if (button == &deletePresetButton)
    {
        deleteSelectedPreset();
    }
    else if (button == &resetTrimsButton)
    {
        resetTrimsToZero();
    }
}

void OutputRoutingDialogContent::comboBoxChanged (juce::ComboBox* combo)
{
    if (combo == &presetCombo)
    {
        const int idx = presetCombo.getSelectedItemIndex();
        if (idx >= 1)
        {
            // 選択変更のみ（読込は「読込」ボタンで行う）
            clearError();
        }
    }
}

void OutputRoutingDialogContent::sliderValueChanged (juce::Slider* slider)
{
    const int row = slider->getComponentID().getIntValue();
    if (row >= 0 && row < channelRows.size())
    {
        auto* rowPtr = channelRows[row];
        if (rowPtr == nullptr)
            return;

        const int ch = getChannelIndexForRow (row);
        if (ch >= 0)
        {
            const float value = (float) slider->getValue();
            engine.setOutputChannelTrimDb (ch, value);
            rowPtr->trimValueLabel.setText (formatTrimValue (value), juce::dontSendNotification);
        }
    }
}

void OutputRoutingDialogContent::textEditorTextChanged (juce::TextEditor& editor)
{
    // nameEditor の変更はラムダで処理済み
}

} // namespace eeq::ui