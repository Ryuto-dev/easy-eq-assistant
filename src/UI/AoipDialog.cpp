#include "UI/AoipDialog.h"
#include "Audio/AudioEngine.h"
#include "Audio/AoipTransport.h"

#include <algorithm>

namespace eeq::ui
{

namespace
{
    constexpr int kDialogMargin = 12;
    constexpr int kRowHeight = 22;
    constexpr int kRowGap = 3;
    constexpr int kSectionBottomGap = 4;

    constexpr int kTxContentHeight = 5 * kRowHeight + 4 * kRowGap; // 122
    constexpr int kTxSectionHeight = kTxContentHeight + kSectionBottomGap; // 126
    constexpr int kRxContentHeight = 6 * kRowHeight + 5 * kRowGap; // 147
    constexpr int kRxSectionHeight = kRxContentHeight + kSectionBottomGap; // 151
    constexpr int kSapContentHeight = 3 * kRowHeight + 2 * kRowGap; // 72
    constexpr int kSapSectionHeight = kSapContentHeight + kSectionBottomGap; // 76
    constexpr int kButtonHeight = 32;
    constexpr int kButtonGap = 4;
    constexpr int kStatsRowHeight = 18;
}

//==============================================================================
// AoipDialogContent 実装
//==============================================================================

AoipDialogContent::AoipDialogContent (eeq::audio::AudioEngine& engineIn)
    : engine (engineIn)
{
    setSize (640, 560);
    buildUI();
    loadConfigFromEngine();
    refreshDiscoveredStreams();
    updateStatsDisplay();

    // 10 Hz (100 ms) で統計を更新
    startTimerHz (10);
}

AoipDialogContent::~AoipDialogContent()
{
    stopTimer();
}

void AoipDialogContent::show (juce::Component* parent, eeq::audio::AudioEngine& engine)
{
    auto* content = new AoipDialogContent (engine);

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (content);
    options.dialogTitle = juce::String (u8"Dante / AES67 設定 (AoIP)");
    options.dialogBackgroundColour = theme::get (theme::ColourId::windowBackground);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.componentToCentreAround = parent;

    options.launchAsync();
}

void AoipDialogContent::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    // セクション区切り線（640x560 レイアウト内に収める）
    const int lineLeft = kDialogMargin;
    const int lineRight = getWidth() - kDialogMargin;
    g.setColour (theme::get (theme::ColourId::gridMajor));
    g.drawHorizontalLine (kDialogMargin + kTxContentHeight + 1, lineLeft, lineRight);
    g.drawHorizontalLine (kDialogMargin + kTxSectionHeight + kRxContentHeight + 1, lineLeft, lineRight);
    g.drawHorizontalLine (kDialogMargin + kTxSectionHeight + kRxSectionHeight + kSapContentHeight + 1, lineLeft, lineRight);
}

void AoipDialogContent::resized()
{
    auto bounds = getLocalBounds().reduced (kDialogMargin);

    // TX セクション (上部)
    auto txBounds = bounds.removeFromTop (kTxSectionHeight);
    txEnabledToggle.setBounds (txBounds.removeFromTop (kRowHeight));
    txBounds.removeFromTop (kRowGap);
    {
        auto row = txBounds.removeFromTop (kRowHeight);
        txStreamNameLabel.setBounds (row.removeFromLeft (100));
        txStreamNameEditor.setBounds (row.removeFromLeft (260));
    }
    txBounds.removeFromTop (kRowGap);
    {
        auto row = txBounds.removeFromTop (kRowHeight);
        txMulticastIpLabel.setBounds (row.removeFromLeft (100));
        txMulticastIpEditor.setBounds (row.removeFromLeft (160));
        row.removeFromLeft (12);
        txPortLabel.setBounds (row.removeFromLeft (40));
        txPortEditor.setBounds (row.removeFromLeft (80));
    }
    txBounds.removeFromTop (kRowGap);
    {
        auto row = txBounds.removeFromTop (kRowHeight);
        txFormatLabel.setBounds (row.removeFromLeft (100));
        txFormatCombo.setBounds (row.removeFromLeft (120));
        row.removeFromLeft (12);
        txChannelsLabel.setBounds (row.removeFromLeft (36));
        txChannelsEditor.setBounds (row.removeFromLeft (60));
    }
    txBounds.removeFromTop (kRowGap);
    txSapAnnounceToggle.setBounds (txBounds.removeFromTop (kRowHeight));

    // RX セクション
    auto rxBounds = bounds.removeFromTop (kRxSectionHeight);
    rxEnabledToggle.setBounds (rxBounds.removeFromTop (kRowHeight));
    rxBounds.removeFromTop (kRowGap);
    {
        auto row = rxBounds.removeFromTop (kRowHeight);
        rxMulticastIpLabel.setBounds (row.removeFromLeft (100));
        rxMulticastIpEditor.setBounds (row.removeFromLeft (160));
        row.removeFromLeft (12);
        rxPortLabel.setBounds (row.removeFromLeft (40));
        rxPortEditor.setBounds (row.removeFromLeft (80));
    }
    rxBounds.removeFromTop (kRowGap);
    {
        auto row = rxBounds.removeFromTop (kRowHeight);
        rxFormatLabel.setBounds (row.removeFromLeft (100));
        rxFormatCombo.setBounds (row.removeFromLeft (120));
        row.removeFromLeft (12);
        rxChannelsLabel.setBounds (row.removeFromLeft (36));
        rxChannelsEditor.setBounds (row.removeFromLeft (60));
    }
    rxBounds.removeFromTop (kRowGap);
    {
        auto row = rxBounds.removeFromTop (kRowHeight);
        rxLoopChannelLabel.setBounds (row.removeFromLeft (100));
        rxLoopChannelEditor.setBounds (row.removeFromLeft (60));
        row.removeFromLeft (12);
        rxMeasChannelLabel.setBounds (row.removeFromLeft (90));
        rxMeasChannelEditor.setBounds (row.removeFromLeft (60));
    }
    rxBounds.removeFromTop (kRowGap);
    {
        auto row = rxBounds.removeFromTop (kRowHeight);
        rxUseForRefToggle.setBounds (row.removeFromLeft (140));
        row.removeFromLeft (12);
        rxUseForMeasToggle.setBounds (row.removeFromLeft (140));
    }
    rxBounds.removeFromTop (kRowGap);
    {
        auto row = rxBounds.removeFromTop (kRowHeight);
        rxJitterMsLabel.setBounds (row.removeFromLeft (100));
        rxJitterMsEditor.setBounds (row.removeFromLeft (80));
    }

    // SAP 検出セクション
    auto sapBounds = bounds.removeFromTop (kSapSectionHeight);
    sapEnabledToggle.setBounds (sapBounds.removeFromTop (kRowHeight));
    sapBounds.removeFromTop (kRowGap);
    {
        auto row = sapBounds.removeFromTop (kRowHeight);
        sapDiscoveredStreamsLabel.setBounds (row.removeFromLeft (100));
        sapDiscoveredStreamsCombo.setBounds (row.removeFromLeft (300));
        row.removeFromLeft (12);
        sapApplyToRxButton.setBounds (row.removeFromLeft (120));
    }
    sapBounds.removeFromTop (kRowGap);
    errorLabel.setBounds (sapBounds.removeFromTop (kRowHeight));

    // アクションボタン (下部)
    auto buttonArea = bounds.removeFromBottom (kButtonHeight);
    stopButton.setBounds (buttonArea.removeFromLeft (100));
    buttonArea.removeFromLeft (12);
    applyButton.setBounds (buttonArea.removeFromRight (100));
    bounds.removeFromBottom (kButtonGap);

    // 統計表示セクション (残り)
    auto statsBounds = bounds;
    auto leftCol = statsBounds.removeFromLeft (310);
    auto rightCol = statsBounds;

    auto placeStat = [] (juce::Label& label, juce::Rectangle<int>& area)
    {
        if (area.getHeight() <= 0)
            return;
        label.setBounds (area.removeFromTop (kStatsRowHeight));
    };

    placeStat (statsBackendLabel,      leftCol);
    placeStat (statsTxPacketsLabel,    leftCol);
    placeStat (statsRxPacketsLabel,    leftCol);
    placeStat (statsRxLostLabel,       leftCol);
    placeStat (statsRxOutOfOrderLabel, leftCol);
    placeStat (statsRxUnderrunsLabel,  leftCol);
    placeStat (statsRxOverrunsLabel,   leftCol);
    placeStat (statsJitterFillLabel,   leftCol);

    placeStat (statsTxRunningLabel,    rightCol);
    placeStat (statsRxRunningLabel,    rightCol);
    placeStat (statsSapListeningLabel, rightCol);
    placeStat (statsLastErrorLabel,    rightCol);
}

void AoipDialogContent::timerCallback()
{
    updateStatsDisplay();
    refreshDiscoveredStreams();
}

void AoipDialogContent::buttonClicked (juce::Button* button)
{
    if (button == &applyButton)
    {
        applyConfigToEngine();
    }
    else if (button == &stopButton)
    {
        engine.stopAoip();
        clearError();
        loadConfigFromEngine(); // UI を現在のエンジン状態に同期
        updateStatsDisplay();
    }
    else if (button == &sapApplyToRxButton)
    {
        const int idx = sapDiscoveredStreamsCombo.getSelectedItemIndex();
        if (idx >= 0 && idx < (int) discoveredStreams.size())
        {
            const auto& stream = discoveredStreams[(size_t) idx];

            // 選択ストリームの IP / port / format / numChannels を RX 設定へ整合させて反映する
            rxMulticastIpEditor.setText (stream.multicastAddress);
            rxPortEditor.setText (juce::String (stream.port));
            rxFormatCombo.setSelectedId (stream.format == eeq::audio::AoipSampleFormat::pcm24Be ? 1 : 2,
                                         juce::dontSendNotification);
            rxChannelsEditor.setText (juce::String (juce::jlimit (1, 8, stream.numChannels)));
            rxEnabledToggle.setToggleState (true, juce::dontSendNotification);
            clearError();
        }
        else
        {
            showError (juce::String (u8"ストリームが選択されていません"));
        }
    }
}

void AoipDialogContent::comboBoxChanged (juce::ComboBox* combo)
{
    if (combo == &sapDiscoveredStreamsCombo)
    {
        clearError();
    }
}

void AoipDialogContent::buildUI()
{
    auto setupFieldLabel = [this] (juce::Label& label, const juce::String& text)
    {
        label.setText (text, juce::dontSendNotification);
        label.setJustificationType (juce::Justification::centredLeft);
        styleLabel (label, 12.0f, false);
        addAndMakeVisible (label);
    };

    // TX 設定
    txEnabledToggle.setButtonText (juce::String (u8"TX 有効"));
    styleToggle (txEnabledToggle);
    addAndMakeVisible (txEnabledToggle);

    setupFieldLabel (txStreamNameLabel, juce::String (u8"ストリーム名"));
    styleTextEditor (txStreamNameEditor);
    txStreamNameEditor.setText (juce::String (u8"EasyEQ Stream"));
    addAndMakeVisible (txStreamNameEditor);

    setupFieldLabel (txMulticastIpLabel, juce::String (u8"マルチキャスト IP"));
    styleTextEditor (txMulticastIpEditor);
    txMulticastIpEditor.setText (juce::String (u8"239.69.255.1"));
    addAndMakeVisible (txMulticastIpEditor);

    setupFieldLabel (txPortLabel, juce::String (u8"ポート"));
    styleTextEditor (txPortEditor);
    txPortEditor.setText (juce::String (5004));
    addAndMakeVisible (txPortEditor);

    setupFieldLabel (txFormatLabel, juce::String (u8"フォーマット"));
    txFormatCombo.addItem (juce::String (u8"L24 (24-bit BE)"), 1);
    txFormatCombo.addItem (juce::String (u8"L16 (16-bit BE)"), 2);
    styleCombo (txFormatCombo);
    addAndMakeVisible (txFormatCombo);

    setupFieldLabel (txChannelsLabel, juce::String (u8"ch数"));
    styleTextEditor (txChannelsEditor);
    txChannelsEditor.setText (juce::String (2));
    addAndMakeVisible (txChannelsEditor);

    txSapAnnounceToggle.setButtonText (juce::String (u8"SAP アナウンス有効"));
    styleToggle (txSapAnnounceToggle);
    addAndMakeVisible (txSapAnnounceToggle);

    // RX 設定
    rxEnabledToggle.setButtonText (juce::String (u8"RX 有効"));
    styleToggle (rxEnabledToggle);
    addAndMakeVisible (rxEnabledToggle);

    setupFieldLabel (rxMulticastIpLabel, juce::String (u8"マルチキャスト IP"));
    styleTextEditor (rxMulticastIpEditor);
    rxMulticastIpEditor.setText (juce::String (u8"239.69.255.1"));
    addAndMakeVisible (rxMulticastIpEditor);

    setupFieldLabel (rxPortLabel, juce::String (u8"ポート"));
    styleTextEditor (rxPortEditor);
    rxPortEditor.setText (juce::String (5004));
    addAndMakeVisible (rxPortEditor);

    setupFieldLabel (rxFormatLabel, juce::String (u8"フォーマット"));
    rxFormatCombo.addItem (juce::String (u8"L24 (24-bit BE)"), 1);
    rxFormatCombo.addItem (juce::String (u8"L16 (16-bit BE)"), 2);
    styleCombo (rxFormatCombo);
    addAndMakeVisible (rxFormatCombo);

    setupFieldLabel (rxChannelsLabel, juce::String (u8"ch数"));
    styleTextEditor (rxChannelsEditor);
    rxChannelsEditor.setText (juce::String (2));
    addAndMakeVisible (rxChannelsEditor);

    setupFieldLabel (rxLoopChannelLabel, juce::String (u8"Loop ch (0-7)"));
    styleTextEditor (rxLoopChannelEditor);
    rxLoopChannelEditor.setText (juce::String (0));
    addAndMakeVisible (rxLoopChannelEditor);

    setupFieldLabel (rxMeasChannelLabel, juce::String (u8"Meas ch (0-7)"));
    styleTextEditor (rxMeasChannelEditor);
    rxMeasChannelEditor.setText (juce::String (1));
    addAndMakeVisible (rxMeasChannelEditor);

    rxUseForRefToggle.setButtonText (juce::String (u8"Ref に使用"));
    styleToggle (rxUseForRefToggle);
    addAndMakeVisible (rxUseForRefToggle);

    rxUseForMeasToggle.setButtonText (juce::String (u8"Meas に使用"));
    styleToggle (rxUseForMeasToggle);
    addAndMakeVisible (rxUseForMeasToggle);

    setupFieldLabel (rxJitterMsLabel, juce::String (u8"Jitter (ms)"));
    styleTextEditor (rxJitterMsEditor);
    rxJitterMsEditor.setText (juce::String (5));
    addAndMakeVisible (rxJitterMsEditor);

    // SAP 検出
    sapEnabledToggle.setButtonText (juce::String (u8"SAP 検出有効"));
    styleToggle (sapEnabledToggle);
    addAndMakeVisible (sapEnabledToggle);

    setupFieldLabel (sapDiscoveredStreamsLabel, juce::String (u8"検出ストリーム"));
    styleCombo (sapDiscoveredStreamsCombo);
    addAndMakeVisible (sapDiscoveredStreamsCombo);

    sapApplyToRxButton.setButtonText (juce::String (u8"RX に反映"));
    styleAccentButton (sapApplyToRxButton);
    addAndMakeVisible (sapApplyToRxButton);

    // 統計表示ラベル
    auto setupStatLabel = [this] (juce::Label& label)
    {
        styleLabel (label, 11.0f, true);
        label.setJustificationType (juce::Justification::centredLeft);
        addAndMakeVisible (label);
    };

    setupStatLabel (statsBackendLabel);
    setupStatLabel (statsTxPacketsLabel);
    setupStatLabel (statsRxPacketsLabel);
    setupStatLabel (statsRxLostLabel);
    setupStatLabel (statsRxOutOfOrderLabel);
    setupStatLabel (statsRxUnderrunsLabel);
    setupStatLabel (statsRxOverrunsLabel);
    setupStatLabel (statsJitterFillLabel);
    setupStatLabel (statsTxRunningLabel);
    setupStatLabel (statsRxRunningLabel);
    setupStatLabel (statsSapListeningLabel);

    styleLabelWithColour (statsLastErrorLabel, theme::ColourId::textDim, 11.0f);
    statsLastErrorLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (statsLastErrorLabel);

    // エラー表示
    styleLabelWithColour (errorLabel, theme::ColourId::danger, 11.0f, true);
    errorLabel.setJustificationType (juce::Justification::centredLeft);
    errorLabel.setVisible (false);
    addAndMakeVisible (errorLabel);

    // アクションボタン
    applyButton.setButtonText (juce::String (u8"適用"));
    styleAccentButton (applyButton);
    applyButton.addListener (this);
    addAndMakeVisible (applyButton);

    stopButton.setButtonText (juce::String (u8"停止"));
    styleDangerButton (stopButton);
    stopButton.addListener (this);
    addAndMakeVisible (stopButton);

    // リスナー接続
    sapApplyToRxButton.addListener (this);
    sapDiscoveredStreamsCombo.addListener (this);
}

void AoipDialogContent::loadConfigFromEngine()
{
    const auto config = engine.getAoipConfig();

    // TX
    txEnabledToggle.setToggleState (config.tx.enabled, juce::dontSendNotification);
    txStreamNameEditor.setText (config.tx.streamName);
    txMulticastIpEditor.setText (config.tx.multicastAddress);
    txPortEditor.setText (juce::String (config.tx.port));
    txFormatCombo.setSelectedId (config.tx.format == eeq::audio::AoipSampleFormat::pcm24Be ? 1 : 2);
    txChannelsEditor.setText (juce::String (config.tx.numChannels));
    txSapAnnounceToggle.setToggleState (config.tx.sapAnnounceEnabled, juce::dontSendNotification);

    // RX
    rxEnabledToggle.setToggleState (config.rx.enabled, juce::dontSendNotification);
    rxMulticastIpEditor.setText (config.rx.multicastAddress);
    rxPortEditor.setText (juce::String (config.rx.port));
    rxFormatCombo.setSelectedId (config.rx.format == eeq::audio::AoipSampleFormat::pcm24Be ? 1 : 2,
                                 juce::dontSendNotification);
    rxChannelsEditor.setText (juce::String (config.rx.numChannels));
    rxLoopChannelEditor.setText (juce::String (config.rx.loopChannelIndex));
    rxMeasChannelEditor.setText (juce::String (config.rx.measChannelIndex));
    rxUseForRefToggle.setToggleState (config.rx.useForRef, juce::dontSendNotification);
    rxUseForMeasToggle.setToggleState (config.rx.useForMeas, juce::dontSendNotification);
    rxJitterMsEditor.setText (juce::String (config.rx.jitterBufferMs));

    // SAP
    sapEnabledToggle.setToggleState (config.sapDiscoveryEnabled, juce::dontSendNotification);
}

void AoipDialogContent::applyConfigToEngine()
{
    eeq::audio::AudioEngine::AoipRoutingConfig config;

    // TX
    config.tx.enabled = txEnabledToggle.getToggleState();
    config.tx.streamName = txStreamNameEditor.getText();
    config.tx.multicastAddress = txMulticastIpEditor.getText();
    config.tx.port = txPortEditor.getText().getIntValue();
    config.tx.format = (txFormatCombo.getSelectedId() == 1) ? eeq::audio::AoipSampleFormat::pcm24Be
                                                            : eeq::audio::AoipSampleFormat::pcm16Be;
    config.tx.numChannels = juce::jlimit (1, 8, txChannelsEditor.getText().getIntValue());
    config.tx.sampleRate = engine.getAoipConfig().tx.sampleRate; // 現在の設定を維持
    config.tx.payloadType = engine.getAoipConfig().tx.payloadType;
    config.tx.samplesPerPacket = engine.getAoipConfig().tx.samplesPerPacket;
    config.tx.ttl = engine.getAoipConfig().tx.ttl;
    config.tx.bindInterfaceIp = engine.getAoipConfig().tx.bindInterfaceIp;
    config.tx.sapAnnounceEnabled = txSapAnnounceToggle.getToggleState();
    config.tx.sapPort = engine.getAoipConfig().tx.sapPort;
    config.tx.sapAddress = engine.getAoipConfig().tx.sapAddress;

    // RX
    config.rx.enabled = rxEnabledToggle.getToggleState();
    config.rx.multicastAddress = rxMulticastIpEditor.getText();
    config.rx.port = rxPortEditor.getText().getIntValue();
    config.rx.format = (rxFormatCombo.getSelectedId() == 2) ? eeq::audio::AoipSampleFormat::pcm16Be
                                                             : eeq::audio::AoipSampleFormat::pcm24Be;
    config.rx.numChannels = juce::jlimit (1, 8, rxChannelsEditor.getText().getIntValue());
    config.rx.loopChannelIndex = juce::jlimit (0, 7, rxLoopChannelEditor.getText().getIntValue());
    config.rx.measChannelIndex = juce::jlimit (0, 7, rxMeasChannelEditor.getText().getIntValue());
    config.rx.useForRef = rxUseForRefToggle.getToggleState();
    config.rx.useForMeas = rxUseForMeasToggle.getToggleState();
    config.rx.jitterBufferMs = juce::jlimit (0, 60, rxJitterMsEditor.getText().getIntValue());
    config.rx.sampleRate = engine.getAoipConfig().rx.sampleRate;
    config.rx.payloadType = engine.getAoipConfig().rx.payloadType;
    config.rx.bindInterfaceIp = engine.getAoipConfig().rx.bindInterfaceIp;

    // SAP
    config.sapDiscoveryEnabled = sapEnabledToggle.getToggleState();

    juce::String error;
    if (engine.configureAoip (config, error))
    {
        clearError();
        loadConfigFromEngine(); // 成功時はエンジンの最新設定を UI に反映
    }
    else
    {
        showError (error.isEmpty() ? juce::String (u8"設定の適用に失敗しました") : error);
    }
}

void AoipDialogContent::refreshDiscoveredStreams()
{
    const auto streams = engine.getDiscoveredAoipStreams();

    // 変化があったときだけ UI 更新（チラつき防止）
    if (streams.size() != discoveredStreams.size())
    {
        discoveredStreams = streams;
        sapDiscoveredStreamsCombo.clear (juce::dontSendNotification);
        for (const auto& s : discoveredStreams)
        {
            juce::String item = s.name.isNotEmpty() ? s.name : s.id;
            item += juce::String (u8" @ ") + s.multicastAddress + juce::String (u8":") + juce::String (s.port);
            item += juce::String (u8" (") + formatSampleFormat (s.format) + juce::String (u8", ") + juce::String (s.numChannels) + juce::String (u8"ch)");
            sapDiscoveredStreamsCombo.addItem (item, sapDiscoveredStreamsCombo.getNumItems() + 1);
        }
    }
    else
    {
        bool changed = false;
        for (size_t i = 0; i < streams.size(); ++i)
        {
            if (streams[i].id != discoveredStreams[i].id ||
                streams[i].lastSeenMs != discoveredStreams[i].lastSeenMs)
            {
                changed = true;
                break;
            }
        }
        if (changed)
        {
            discoveredStreams = streams;
            const int currentIdx = sapDiscoveredStreamsCombo.getSelectedItemIndex();
            sapDiscoveredStreamsCombo.clear (juce::dontSendNotification);
            for (const auto& s : discoveredStreams)
            {
                juce::String item = s.name.isNotEmpty() ? s.name : s.id;
                item += juce::String (u8" @ ") + s.multicastAddress + juce::String (u8":") + juce::String (s.port);
                item += juce::String (u8" (") + formatSampleFormat (s.format) + juce::String (u8", ") + juce::String (s.numChannels) + juce::String (u8"ch)");
                sapDiscoveredStreamsCombo.addItem (item, sapDiscoveredStreamsCombo.getNumItems() + 1);
            }
            if (currentIdx >= 0 && currentIdx < sapDiscoveredStreamsCombo.getNumItems())
                sapDiscoveredStreamsCombo.setSelectedItemIndex (currentIdx, juce::dontSendNotification);
        }
    }
}

void AoipDialogContent::updateStatsDisplay()
{
    const auto stats = engine.getAoipStats();
    const auto backendName = engine.getAoipBackendName();

    statsBackendLabel.setText (juce::String (u8"バックエンド: ") + backendName, juce::dontSendNotification);
    statsTxPacketsLabel.setText (juce::String (u8"TX 送信パケット: ") + juce::String (stats.txPacketsSent), juce::dontSendNotification);
    statsRxPacketsLabel.setText (juce::String (u8"RX 受信パケット: ") + juce::String (stats.rxPacketsReceived), juce::dontSendNotification);
    statsRxLostLabel.setText (juce::String (u8"RX ロス: ") + juce::String (stats.rxPacketsLost), juce::dontSendNotification);
    statsRxOutOfOrderLabel.setText (juce::String (u8"RX 並び替え: ") + juce::String (stats.rxOutOfOrder), juce::dontSendNotification);
    statsRxUnderrunsLabel.setText (juce::String (u8"RX アンダーラン: ") + juce::String (stats.rxUnderruns), juce::dontSendNotification);
    statsRxOverrunsLabel.setText (juce::String (u8"RX オーバーラン: ") + juce::String (stats.rxOverruns), juce::dontSendNotification);
    statsJitterFillLabel.setText (juce::String (u8"ジッター充填 (smp): ") + juce::String (stats.jitterFillSamples), juce::dontSendNotification);

    statsTxRunningLabel.setText (juce::String (u8"TX 稼働: ") + (stats.txRunning ? juce::String (u8"はい") : juce::String (u8"いいえ")), juce::dontSendNotification);
    statsRxRunningLabel.setText (juce::String (u8"RX 稼働: ") + (stats.rxRunning ? juce::String (u8"はい") : juce::String (u8"いいえ")), juce::dontSendNotification);
    statsSapListeningLabel.setText (juce::String (u8"SAP 監視中: ") + (stats.sapListening ? juce::String (u8"はい") : juce::String (u8"いいえ")), juce::dontSendNotification);

    if (stats.lastError.isNotEmpty())
    {
        statsLastErrorLabel.setText (juce::String (u8"最終エラー: ") + stats.lastError, juce::dontSendNotification);
        styleLabelWithColour (statsLastErrorLabel, theme::ColourId::danger, 11.0f, true);
    }
    else
    {
        statsLastErrorLabel.setText (juce::String (u8"最終エラー: (なし)"), juce::dontSendNotification);
        styleLabelWithColour (statsLastErrorLabel, theme::ColourId::textDim, 11.0f);
    }
}

juce::String AoipDialogContent::formatSampleFormat (eeq::audio::AoipSampleFormat format) const
{
    return format == eeq::audio::AoipSampleFormat::pcm24Be ? juce::String (u8"L24") : juce::String (u8"L16");
}

eeq::audio::AoipSampleFormat AoipDialogContent::parseSampleFormat (const juce::String& text) const
{
    return text.containsIgnoreCase ("L24") ? eeq::audio::AoipSampleFormat::pcm24Be
                                           : eeq::audio::AoipSampleFormat::pcm16Be;
}

void AoipDialogContent::showError (const juce::String& message)
{
    errorLabel.setText (message, juce::dontSendNotification);
    errorLabel.setVisible (true);
}

void AoipDialogContent::clearError()
{
    errorLabel.setText (juce::String(), juce::dontSendNotification);
    errorLabel.setVisible (false);
}

} // namespace eeq::ui