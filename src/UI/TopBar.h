#pragma once

#include "Core/JuceModules.h"

#include "../Audio/AudioEngine.h"
#include "LevelMeter.h"

#include <vector>

namespace eeq::ui
{

// 上部バー（仕様 5.1）: 入力/出力デバイス（別々に選択可）、サンプルレート、バッファ、
// 入出力チャンネル割当（Ref / Meas / 出力）、レベルメーター、テーマ切替と本番モードへのボタン。
class TopBar : public juce::Component, private juce::ComboBox::Listener
{
public:
    explicit TopBar (eeq::audio::AudioEngine& engine);

    /** 30Hz程度のタイマーから呼ぶ。メーター更新と、デバイス変化の検出を行う */
    void timerTick();

    /** デバイス適用などで失敗したときの通知先 */
    std::function<void (const juce::String&)> onError;

    /** 本番モード（5.4）への切替要求 */
    std::function<void()> onLiveModeRequested;

    /** テーマ切替の要求 */
    std::function<void()> onThemeToggleRequested;

    /** 出力トリム（OutputRoutingDialog）の表示要求 */
    std::function<void()> onOutputRoutingRequested;

    /** マルチ測定・マクロ（MultiMeasureMacroDialog）の表示要求 */
    std::function<void()> onMultiMeasureMacroRequested;

    /** AoIP ダイアログ（AoipDialogContent）の表示要求 */
    std::function<void()> onAoipRequested;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int preferredHeight = 232;

private:
    void comboBoxChanged (juce::ComboBox*) override;

    void rebuildAll();
    void rebuildRateCombo();
    void rebuildBufferCombo();
    void rebuildChannelCombo (juce::ComboBox& combo, bool allowInternal, const juce::Array<int>& indices,
                              const juce::StringArray& names, int selected);
    void fillDeviceCombo (juce::ComboBox& combo, const juce::StringArray& names, const juce::String& selectedName);

    eeq::audio::AudioEngine& engine;

    juce::Label inputDeviceTitle, outputDeviceTitle, rateTitle, bufferTitle, refTitle, measTitle, outTitle;
    juce::ComboBox inputDeviceCombo, outputDeviceCombo, rateCombo, bufferCombo, refCombo, measCombo, outCombo;
    juce::TextButton liveModeButton, themeButton, rescanButton;

    // AoIP ボタン（channels 列 4 行目）
    juce::Label aoipTitle;
    juce::TextButton aoipButton;

    // チャンネル列右端: 出力トリムボタン
    juce::TextButton outputRoutingButton;

    // レベル列右端: マルチ/マクロボタン
    juce::TextButton multiMacroButton;

    LevelMeter refMeter, measMeter, outMeter;

    uint32_t lastGeneration = 0;
    uint32_t lastListGeneration = 0;
    std::uint64_t lastOutputMask = 0;
    int lastAoipUiState = -1;
    juce::Rectangle<int> devicesTitleArea, channelsTitleArea, levelsTitleArea;
    std::vector<int> dividerX;
    bool updating = false; // コンボ再構築中のイベントを無視するためのフラグ

    static constexpr int dual12ComboId = 1000;

    // Ref コンボには「内部参照」を先頭に置く: id 1 = 内部参照(-2), id 2 = なし(-1), id 3+ = チャンネル 0..
    // それ以外のコンボ: id 1 = なし(-1), id 2+ = チャンネル 0..
    static int comboIdForChannel (int channelIndex, bool withInternalOption) noexcept
    {
        if (withInternalOption)
            return channelIndex == eeq::audio::AudioEngine::internalRefChannel ? 1
                 : channelIndex < 0 ? 2 : channelIndex + 3;

        return channelIndex < 0 ? 1 : channelIndex + 2;
    }

    static int channelForComboId (int comboId, bool withInternalOption) noexcept
    {
        if (withInternalOption)
            return comboId <= 1 ? (comboId == 1 ? eeq::audio::AudioEngine::internalRefChannel
                                                : eeq::audio::AudioEngine::noChannel)
                                : comboId - 3;

        return comboId <= 1 ? eeq::audio::AudioEngine::noChannel : comboId - 2;
    }
};

} // namespace eeq::ui
