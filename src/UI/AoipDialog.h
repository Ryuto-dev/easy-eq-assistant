#pragma once

#include "Core/JuceModules.h"
#include "UI/Theme.h"
#include "UI/Buttons.h"
#include "Audio/AoipTransport.h"
#include "Audio/DanteTransport.h"
#include "Audio/NetInterfaceUtils.h"

#include <functional>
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
    explicit AoipDialogContent (eeq::audio::AudioEngine& engineIn,
                                juce::PropertiesFile* settingsIn = nullptr);
    ~AoipDialogContent() override;

    static void show (juce::Component* parent,
                      eeq::audio::AudioEngine& engine,
                      juce::PropertiesFile* settings = nullptr);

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
    static constexpr const char* kSettingsKey = "aoipRoutingConfigJson";

    // タブ内のカード背景などを描く軽量コンテナ
    struct TabPage : public juce::Component
    {
        std::function<void (juce::Graphics&)> onPaint;
        std::function<void()> onResized;

        void paint (juce::Graphics& g) override
        {
            g.fillAll (theme::get (theme::ColourId::panelBackground));
            if (onPaint)
                onPaint (g);
        }

        void resized() override
        {
            if (onResized)
                onResized();
        }
    };

    // ローカル RX チャンネル購読状態の一覧表示
    class RxSubscriptionList : public juce::Component
    {
    public:
        RxSubscriptionList() = default;
        void setSubscriptions (const std::vector<eeq::audio::DanteRxChannelStatus>& subs, int numChannels);
        void paint (juce::Graphics& g) override;

    private:
        std::vector<eeq::audio::DanteRxChannelStatus> items;
        int channelCount = 2;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RxSubscriptionList)
    };

    // ---- UI 構築 ----
    void buildUI();
    void buildHeaderBar();
    void buildNetworkTab();
    void buildPatchTab();
    void buildAes67Tab();
    void buildDiagnosticsPanel();
    void buildFooterBar();

    // ---- データ反映 ----
    void populateNetworkInterfaces();
    void loadInitialConfig();
    void applyConfigToEngine();

    // ---- 動的更新 ----
    void updateModeDependentUi();
    void refreshLocalRxChannelCombo (int numChannels);
    void refreshDiscoveredDevices();
    void refreshRemoteTxChannelsForSelectedDevice();
    void refreshDiscoveredStreams();
    void updateDiagnosticsDisplay();
    void applySelectedSapStreamToRx();

    // ---- ヘルパー ----
    eeq::audio::AoipMode selectedMode() const noexcept;
    int selectedSampleRate() const noexcept;
    int selectedLatencyMs() const noexcept;
    int selectedChannelCount (const juce::ComboBox& combo, int fallback) const noexcept;
    void selectChannelCount (juce::ComboBox& combo, int count);
    static juce::String formatSampleFormat (eeq::audio::AoipSampleFormat format);
    static juce::String formatSubscriptionStatus (const eeq::audio::DanteRxChannelStatus& status,
                                                  theme::ColourId& colourOut);
    void showError (const juce::String& message);
    void clearError();

    // ---- 依存 ----
    eeq::audio::AudioEngine& engine;
    juce::PropertiesFile* settings = nullptr;

    // ---- レイアウトキャッシュ ----
    juce::Rectangle<int> headerBounds;
    juce::Rectangle<int> statusBadgeBounds;
    juce::Rectangle<int> diagnosticsCardBounds;
    juce::Rectangle<int> aes67TxCardBounds;
    juce::Rectangle<int> aes67RxCardBounds;
    juce::Rectangle<int> aes67SapCardBounds;

    // ---- ヘッダー / モードバー ----
    juce::Label modeLabel;
    juce::ComboBox modeCombo;
    juce::Label statusBadgeLabel;

    // ---- タブコンテナ ----
    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    TabPage networkTab;
    TabPage patchTab;
    TabPage aes67Tab;

    // ---- Tab 1: ネットワーク・デバイス設定 ----
    juce::Label nicLabel;
    juce::ComboBox nicCombo;
    juce::Label deviceNameLabel;
    juce::TextEditor deviceNameEditor;
    juce::Label deviceNameHintLabel;
    juce::Label sampleRateLabel;
    juce::ComboBox sampleRateCombo;
    juce::Label sampleRateNoteLabel;
    juce::Label danteTxChannelsLabel;
    juce::ComboBox danteTxChannelsCombo;
    juce::Label danteRxChannelsLabel;
    juce::ComboBox danteRxChannelsCombo;
    juce::Label latencyLabel;
    juce::ComboBox latencyCombo;
    juce::ToggleButton altPortsToggle;
    juce::ToggleButton independentClockToggle;
    juce::ToggleButton mutePhysicalOutputsToggle;
    juce::Label networkHintLabel;

    // ---- Tab 2: Dante パッチ / 検出デバイス ----
    juce::Label discoveredDeviceLabel;
    juce::ComboBox discoveredDeviceCombo;
    juce::TextButton refreshDiscoveryButton;
    juce::Label remoteTxChLabel;
    juce::ComboBox remoteTxChCombo;
    juce::Label localRxChLabel;
    juce::ComboBox localRxChCombo;
    juce::TextButton subscribeButton;
    juce::TextButton unsubscribeButton;
    juce::Label rxSubHeaderLabel;
    RxSubscriptionList rxSubList;
    juce::Label patchHintLabel;

    // ---- Tab 3: AES67 互換設定 ----
    juce::Label aes67ModeNoticeLabel;

    // AES67 TX
    juce::ToggleButton txEnabledToggle;
    juce::Label txStreamNameLabel;
    juce::TextEditor txStreamNameEditor;
    juce::ToggleButton txSapAnnounceToggle;
    juce::Label txMulticastIpLabel;
    juce::TextEditor txMulticastIpEditor;
    juce::Label txPortLabel;
    juce::TextEditor txPortEditor;
    juce::Label txFormatLabel;
    juce::ComboBox txFormatCombo;
    juce::Label txChannelsLabel;
    juce::TextEditor txChannelsEditor;

    // AES67 RX
    juce::ToggleButton rxEnabledToggle;
    juce::Label rxMulticastIpLabel;
    juce::TextEditor rxMulticastIpEditor;
    juce::Label rxPortLabel;
    juce::TextEditor rxPortEditor;
    juce::Label rxPayloadTypeLabel;
    juce::TextEditor rxPayloadTypeEditor;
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
    juce::Label rxAppliedRateLabel;

    // SAP 検出
    juce::ToggleButton sapEnabledToggle;
    juce::Label sapDiscoveredStreamsLabel;
    juce::ComboBox sapDiscoveredStreamsCombo;
    juce::TextButton sapApplyToRxButton;

    // ---- 下部ライブ診断パネル (5 Hz) ----
    juce::Label diagTitleLabel;
    juce::Label diagRunningLabel;
    juce::Label diagPtpStateLabel;
    juce::Label diagPtpMasterLabel;
    juce::Label diagPtpOffsetLabel;
    juce::Label diagDantePortsLabel;
    juce::Label diagDanteFlowsLabel;
    juce::Label diagTxStatsLabel;
    juce::Label diagRxStatsLabel;
    juce::Label diagRxOrderLabel;
    juce::Label diagRxErrLabel;
    juce::Label diagLastErrorLabel;
    juce::Label diagPtpNoticeLabel;

    // ---- エラー表示・フッターボタン ----
    juce::Label errorLabel;
    juce::TextButton stopButton;
    juce::TextButton applyButton;

    // ---- 状態キャッシュ ----
    std::vector<eeq::audio::net::NetworkInterfaceInfo> networkInterfaces;
    std::vector<eeq::audio::DanteDiscoveredDevice> discoveredDevices;
    std::vector<eeq::audio::AoipStreamInfo> discoveredStreams;
    int pendingRxSampleRate = 48000;
    int lastLocalRxComboCount = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AoipDialogContent)
};

} // namespace eeq::ui
