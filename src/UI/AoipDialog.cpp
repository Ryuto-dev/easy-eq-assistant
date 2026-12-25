#include "UI/AoipDialog.h"
#include "Audio/AudioEngine.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace eeq::ui
{

namespace
{
    constexpr int kDialogWidth = 740;
    constexpr int kDialogHeight = 680;
    constexpr int kMargin = 12;
    constexpr int kHeaderHeight = 36;
    constexpr int kDiagnosticsHeight = 182;
    constexpr int kErrorHeight = 18;
    constexpr int kFooterHeight = 34;

    void drawCardFrame (juce::Graphics& g, const juce::Rectangle<int>& area,
                        const juce::String& title = {})
    {
        if (area.isEmpty())
            return;

        const auto r = area.toFloat();
        g.setColour (theme::get (theme::ColourId::raised));
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (theme::get (theme::ColourId::controlOutline));
        g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);

        if (title.isNotEmpty())
        {
            g.setColour (theme::get (theme::ColourId::textDim));
            g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            g.drawText (title, area.getX() + 10, area.getY() + 3, area.getWidth() - 20, 16,
                        juce::Justification::centredLeft, true);
        }
    }

    int clampChannelChoice (int count) noexcept
    {
        if (count <= 2) return 2;
        if (count <= 4) return 4;
        return 8;
    }

    int clampLatencyChoice (int ms) noexcept
    {
        if (ms <= 3) return 2;
        if (ms <= 7) return 5;
        return 10;
    }

    bool sameStringVector (const std::vector<juce::String>& a, const std::vector<juce::String>& b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i] != b[i])
                return false;
        return true;
    }

    void setLabelRoleIfChanged (juce::Label& label, theme::ColourId colourId,
                                float fontHeight = 12.0f, bool bold = false)
    {
        const auto& props = label.getProperties();
        if (props.contains (styleRoleProperty)
            && (int) props[styleRoleProperty] == (int) colourId
            && label.getFont().isBold() == bold)
            return;

        styleLabelWithColour (label, colourId, fontHeight, bold);
    }

    juce::String aoipModeToString (eeq::audio::AoipMode mode)
    {
        switch (mode)
        {
            case eeq::audio::AoipMode::nativeDanteWithAes67: return "nativeDanteWithAes67";
            case eeq::audio::AoipMode::aes67Only:            return "aes67Only";
            case eeq::audio::AoipMode::nativeDante:
            default:                                         return "nativeDante";
        }
    }

    eeq::audio::AoipMode aoipStringToMode (const juce::String& text) noexcept
    {
        if (text == "nativeDanteWithAes67")
            return eeq::audio::AoipMode::nativeDanteWithAes67;
        if (text == "aes67Only")
            return eeq::audio::AoipMode::aes67Only;
        return eeq::audio::AoipMode::nativeDante;
    }

    juce::String serializeAoipConfigToJson (const eeq::audio::AudioEngine::AoipRoutingConfig& config)
    {
        auto* root = new juce::DynamicObject();
        root->setProperty ("mode", aoipModeToString (config.mode));
        root->setProperty ("nicIp", config.dante.bindInterfaceIp);
        root->setProperty ("deviceName", config.dante.deviceName);
        root->setProperty ("sampleRate", config.dante.sampleRate);
        root->setProperty ("txChannels", config.dante.txChannels);
        root->setProperty ("rxChannels", config.dante.rxChannels);
        root->setProperty ("latencyMs", config.dante.rxLatencyMs);
        root->setProperty ("useAltPorts", config.dante.useAltPorts);
        root->setProperty ("independentClockMaster", config.independentClockMaster);
        root->setProperty ("mutePhysicalOutputs", config.mutePhysicalOutputs);
        root->setProperty ("sapDiscoveryEnabled", config.sapDiscoveryEnabled);

        auto* txObj = new juce::DynamicObject();
        txObj->setProperty ("enabled", config.tx.enabled);
        txObj->setProperty ("streamName", config.tx.streamName);
        txObj->setProperty ("multicastAddress", config.tx.multicastAddress);
        txObj->setProperty ("port", config.tx.port);
        txObj->setProperty ("sampleRate", config.tx.sampleRate);
        txObj->setProperty ("numChannels", config.tx.numChannels);
        txObj->setProperty ("payloadType", config.tx.payloadType);
        txObj->setProperty ("samplesPerPacket", config.tx.samplesPerPacket);
        txObj->setProperty ("ttl", config.tx.ttl);
        txObj->setProperty ("format", config.tx.format == eeq::audio::AoipSampleFormat::pcm16Be ? "L16" : "L24");
        txObj->setProperty ("sapAnnounceEnabled", config.tx.sapAnnounceEnabled);
        txObj->setProperty ("sapPort", config.tx.sapPort);
        txObj->setProperty ("sapAddress", config.tx.sapAddress);
        root->setProperty ("tx", juce::var (txObj));

        auto* rxObj = new juce::DynamicObject();
        rxObj->setProperty ("enabled", config.rx.enabled);
        rxObj->setProperty ("multicastAddress", config.rx.multicastAddress);
        rxObj->setProperty ("port", config.rx.port);
        rxObj->setProperty ("sampleRate", config.rx.sampleRate);
        rxObj->setProperty ("numChannels", config.rx.numChannels);
        rxObj->setProperty ("payloadType", config.rx.payloadType);
        rxObj->setProperty ("format", config.rx.format == eeq::audio::AoipSampleFormat::pcm16Be ? "L16" : "L24");
        rxObj->setProperty ("loopChannelIndex", config.rx.loopChannelIndex);
        rxObj->setProperty ("measChannelIndex", config.rx.measChannelIndex);
        rxObj->setProperty ("useForRef", config.rx.useForRef);
        rxObj->setProperty ("useForMeas", config.rx.useForMeas);
        rxObj->setProperty ("jitterBufferMs", config.rx.jitterBufferMs);
        root->setProperty ("rx", juce::var (rxObj));

        return juce::JSON::toString (juce::var (root), true);
    }

    bool deserializeAoipConfigFromJson (const juce::String& jsonText,
                                        eeq::audio::AudioEngine::AoipRoutingConfig& configInOut)
    {
        const auto parsed = juce::JSON::parse (jsonText);
        auto* root = parsed.getDynamicObject();
        if (root == nullptr)
            return false;

        if (root->hasProperty ("mode"))
            configInOut.mode = aoipStringToMode (root->getProperty ("mode").toString());
        if (root->hasProperty ("nicIp"))
            configInOut.dante.bindInterfaceIp = root->getProperty ("nicIp").toString();
        if (root->hasProperty ("deviceName"))
            configInOut.dante.deviceName = root->getProperty ("deviceName").toString().substring (0, 31);
        if (root->hasProperty ("sampleRate"))
        {
            const int sr = (int) root->getProperty ("sampleRate");
            configInOut.dante.sampleRate = (sr == 96000) ? 96000 : 48000;
        }
        if (root->hasProperty ("txChannels"))
            configInOut.dante.txChannels = juce::jlimit (1, 8, (int) root->getProperty ("txChannels"));
        if (root->hasProperty ("rxChannels"))
            configInOut.dante.rxChannels = juce::jlimit (1, 8, (int) root->getProperty ("rxChannels"));
        if (root->hasProperty ("latencyMs"))
        {
            const int lat = juce::jlimit (1, 20, (int) root->getProperty ("latencyMs"));
            configInOut.dante.rxLatencyMs = lat;
            configInOut.dante.txLatencyMs = lat;
        }
        if (root->hasProperty ("useAltPorts"))
            configInOut.dante.useAltPorts = (bool) root->getProperty ("useAltPorts");
        if (root->hasProperty ("independentClockMaster"))
            configInOut.independentClockMaster = (bool) root->getProperty ("independentClockMaster");
        if (root->hasProperty ("mutePhysicalOutputs"))
            configInOut.mutePhysicalOutputs = (bool) root->getProperty ("mutePhysicalOutputs");
        if (root->hasProperty ("sapDiscoveryEnabled"))
            configInOut.sapDiscoveryEnabled = (bool) root->getProperty ("sapDiscoveryEnabled");

        if (auto* txObj = root->getProperty ("tx").getDynamicObject())
        {
            if (txObj->hasProperty ("enabled"))
                configInOut.tx.enabled = (bool) txObj->getProperty ("enabled");
            if (txObj->hasProperty ("streamName"))
                configInOut.tx.streamName = txObj->getProperty ("streamName").toString();
            if (txObj->hasProperty ("multicastAddress"))
                configInOut.tx.multicastAddress = txObj->getProperty ("multicastAddress").toString();
            if (txObj->hasProperty ("port"))
                configInOut.tx.port = juce::jlimit (1, 65535, (int) txObj->getProperty ("port"));
            if (txObj->hasProperty ("sampleRate"))
                configInOut.tx.sampleRate = (int) txObj->getProperty ("sampleRate");
            if (txObj->hasProperty ("numChannels"))
                configInOut.tx.numChannels = juce::jlimit (1, 8, (int) txObj->getProperty ("numChannels"));
            if (txObj->hasProperty ("payloadType"))
                configInOut.tx.payloadType = juce::jlimit (0, 127, (int) txObj->getProperty ("payloadType"));
            if (txObj->hasProperty ("samplesPerPacket"))
                configInOut.tx.samplesPerPacket = (int) txObj->getProperty ("samplesPerPacket");
            if (txObj->hasProperty ("ttl"))
                configInOut.tx.ttl = juce::jlimit (1, 255, (int) txObj->getProperty ("ttl"));
            if (txObj->hasProperty ("format"))
                configInOut.tx.format = txObj->getProperty ("format").toString().containsIgnoreCase ("L16")
                                            ? eeq::audio::AoipSampleFormat::pcm16Be
                                            : eeq::audio::AoipSampleFormat::pcm24Be;
            if (txObj->hasProperty ("sapAnnounceEnabled"))
                configInOut.tx.sapAnnounceEnabled = (bool) txObj->getProperty ("sapAnnounceEnabled");
            if (txObj->hasProperty ("sapPort"))
                configInOut.tx.sapPort = (int) txObj->getProperty ("sapPort");
            if (txObj->hasProperty ("sapAddress"))
                configInOut.tx.sapAddress = txObj->getProperty ("sapAddress").toString();
        }

        if (auto* rxObj = root->getProperty ("rx").getDynamicObject())
        {
            if (rxObj->hasProperty ("enabled"))
                configInOut.rx.enabled = (bool) rxObj->getProperty ("enabled");
            if (rxObj->hasProperty ("multicastAddress"))
                configInOut.rx.multicastAddress = rxObj->getProperty ("multicastAddress").toString();
            if (rxObj->hasProperty ("port"))
                configInOut.rx.port = juce::jlimit (1, 65535, (int) rxObj->getProperty ("port"));
            if (rxObj->hasProperty ("sampleRate"))
                configInOut.rx.sampleRate = (int) rxObj->getProperty ("sampleRate");
            if (rxObj->hasProperty ("numChannels"))
                configInOut.rx.numChannels = juce::jlimit (1, 8, (int) rxObj->getProperty ("numChannels"));
            if (rxObj->hasProperty ("payloadType"))
                configInOut.rx.payloadType = juce::jlimit (0, 127, (int) rxObj->getProperty ("payloadType"));
            if (rxObj->hasProperty ("format"))
                configInOut.rx.format = rxObj->getProperty ("format").toString().containsIgnoreCase ("L16")
                                            ? eeq::audio::AoipSampleFormat::pcm16Be
                                            : eeq::audio::AoipSampleFormat::pcm24Be;
            if (rxObj->hasProperty ("loopChannelIndex"))
                configInOut.rx.loopChannelIndex = juce::jlimit (0, 7, (int) rxObj->getProperty ("loopChannelIndex"));
            if (rxObj->hasProperty ("measChannelIndex"))
                configInOut.rx.measChannelIndex = juce::jlimit (0, 7, (int) rxObj->getProperty ("measChannelIndex"));
            if (rxObj->hasProperty ("useForRef"))
                configInOut.rx.useForRef = (bool) rxObj->getProperty ("useForRef");
            if (rxObj->hasProperty ("useForMeas"))
                configInOut.rx.useForMeas = (bool) rxObj->getProperty ("useForMeas");
            if (rxObj->hasProperty ("jitterBufferMs"))
                configInOut.rx.jitterBufferMs = juce::jlimit (0, 60, (int) rxObj->getProperty ("jitterBufferMs"));
        }

        configInOut.tx.bindInterfaceIp = configInOut.dante.bindInterfaceIp;
        configInOut.rx.bindInterfaceIp = configInOut.dante.bindInterfaceIp;
        configInOut.dante.aes67InteropEnabled = (configInOut.mode == eeq::audio::AoipMode::nativeDanteWithAes67);
        configInOut.dante.aes67SapDiscoveryEnabled = configInOut.sapDiscoveryEnabled;
        configInOut.dante.aes67Tx = configInOut.tx;
        configInOut.dante.aes67Rx = configInOut.rx;

        return true;
    }
}

//==============================================================================
// RxSubscriptionList
//==============================================================================

void AoipDialogContent::RxSubscriptionList::setSubscriptions (
    const std::vector<eeq::audio::DanteRxChannelStatus>& subs, int numChannels)
{
    const int clamped = juce::jlimit (1, 8, numChannels);
    bool changed = (clamped != channelCount) || (subs.size() != items.size());

    if (! changed)
    {
        for (size_t i = 0; i < subs.size(); ++i)
        {
            const auto& a = subs[i];
            const auto& b = items[i];
            if (a.localChannel != b.localChannel
                || a.localName != b.localName
                || a.remoteHostname != b.remoteHostname
                || a.remoteChannelName != b.remoteChannelName
                || a.status != b.status
                || a.subscribed != b.subscribed)
            {
                changed = true;
                break;
            }
        }
    }

    if (changed)
    {
        items = subs;
        channelCount = clamped;
        repaint();
    }
}

void AoipDialogContent::RxSubscriptionList::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    g.setColour (theme::get (theme::ColourId::control));
    g.fillRoundedRectangle (bounds.toFloat(), 5.0f);
    g.setColour (theme::get (theme::ColourId::controlOutline));
    g.drawRoundedRectangle (bounds.toFloat().reduced (0.5f), 5.0f, 1.0f);

    const int rowCount = juce::jmax (channelCount, (int) items.size());
    const int visibleRows = juce::jlimit (1, 8, rowCount);
    const int rowH = juce::jmax (18, juce::jmin (22, (bounds.getHeight() - 8) / visibleRows));
    const int startY = bounds.getY() + 4;

    g.setFont (juce::Font (juce::FontOptions (12.0f)));

    for (int ch = 0; ch < visibleRows; ++ch)
    {
        auto row = juce::Rectangle<int> (bounds.getX() + 10, startY + ch * rowH,
                                         bounds.getWidth() - 20, rowH);

        if (ch % 2 == 1)
        {
            g.setColour (theme::get (theme::ColourId::hover).withAlpha (0.35f));
            g.fillRoundedRectangle (row.toFloat().expanded (4.0f, 0.0f), 3.0f);
        }

        const eeq::audio::DanteRxChannelStatus* found = nullptr;
        for (const auto& item : items)
        {
            if (item.localChannel == ch)
            {
                found = &item;
                break;
            }
        }

        juce::String leftText = juce::String (u8"RX ") + juce::String (ch + 1);
        if (found != nullptr && found->localName.isNotEmpty())
            leftText += juce::String (u8" (") + found->localName + juce::String (u8")");
        leftText += juce::String (u8": ");

        if (found != nullptr && found->subscribed)
        {
            leftText += found->remoteHostname + juce::String (u8" / ") + found->remoteChannelName;
        }
        else
        {
            leftText += juce::String (u8"(未購読)");
        }

        theme::ColourId statusColour = theme::ColourId::textDim;
        juce::String statusText = juce::String (u8"[未購読]");
        if (found != nullptr)
            statusText = formatSubscriptionStatus (*found, statusColour);

        auto badgeArea = row.removeFromRight (140);
        g.setColour (theme::get (found != nullptr && found->subscribed
                                     ? theme::ColourId::text
                                     : theme::ColourId::textDim));
        g.drawText (leftText, row, juce::Justification::centredLeft, true);

        g.setColour (theme::get (statusColour));
        g.drawText (statusText, badgeArea, juce::Justification::centredRight, true);
    }
}

//==============================================================================
// AoipDialogContent
//==============================================================================

AoipDialogContent::AoipDialogContent (eeq::audio::AudioEngine& engineIn,
                                      juce::PropertiesFile* settingsIn)
    : engine (engineIn),
      settings (settingsIn)
{
    setSize (kDialogWidth, kDialogHeight);
    buildUI();
    populateNetworkInterfaces();
    loadInitialConfig();
    updateModeDependentUi();
    refreshDiscoveredDevices();
    refreshDiscoveredStreams();
    updateDiagnosticsDisplay();

    // 5 Hz (200 ms) でライブ診断・検出一覧を更新
    startTimerHz (5);
}

AoipDialogContent::~AoipDialogContent()
{
    stopTimer();

    modeCombo.removeListener (this);
    sampleRateCombo.removeListener (this);
    danteRxChannelsCombo.removeListener (this);
    discoveredDeviceCombo.removeListener (this);
    sapDiscoveredStreamsCombo.removeListener (this);

    refreshDiscoveryButton.removeListener (this);
    subscribeButton.removeListener (this);
    unsubscribeButton.removeListener (this);
    sapApplyToRxButton.removeListener (this);
    stopButton.removeListener (this);
    applyButton.removeListener (this);
}

void AoipDialogContent::show (juce::Component* parent,
                              eeq::audio::AudioEngine& engine,
                              juce::PropertiesFile* settings)
{
    auto* content = new AoipDialogContent (engine, settings);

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

    // ヘッダー背景カード
    drawCardFrame (g, headerBounds);

    // ステータスバッジ背景
    if (! statusBadgeBounds.isEmpty())
    {
        const bool active = engine.isAoipActive();
        const auto fill = active ? theme::get (theme::ColourId::accentSoft)
                                 : theme::get (theme::ColourId::control);
        const auto outline = active ? theme::get (theme::ColourId::ok)
                                    : theme::get (theme::ColourId::controlOutline);
        g.setColour (fill);
        g.fillRoundedRectangle (statusBadgeBounds.toFloat(), 5.0f);
        g.setColour (outline);
        g.drawRoundedRectangle (statusBadgeBounds.toFloat().reduced (0.5f), 5.0f, 1.0f);
    }

    // ライブ診断カード背景
    drawCardFrame (g, diagnosticsCardBounds);
}

void AoipDialogContent::resized()
{
    auto bounds = getLocalBounds().reduced (kMargin);

    // 1. ヘッダー / モードバー
    headerBounds = bounds.removeFromTop (kHeaderHeight);
    {
        auto h = headerBounds.reduced (10, 5);
        modeLabel.setBounds (h.removeFromLeft (52));
        modeCombo.setBounds (h.removeFromLeft (250));
        h.removeFromLeft (12);
        statusBadgeBounds = h;
        statusBadgeLabel.setBounds (statusBadgeBounds.reduced (8, 0));
    }
    bounds.removeFromTop (8);

    // 2. フッターボタン（下から積む）
    auto footerArea = bounds.removeFromBottom (kFooterHeight);
    stopButton.setBounds (footerArea.removeFromLeft (112));
    applyButton.setBounds (footerArea.removeFromRight (144));
    bounds.removeFromBottom (6);

    // 3. エラーバー
    errorLabel.setBounds (bounds.removeFromBottom (kErrorHeight));
    bounds.removeFromBottom (4);

    // 4. ライブ診断パネル
    diagnosticsCardBounds = bounds.removeFromBottom (kDiagnosticsHeight);
    {
        auto d = diagnosticsCardBounds.reduced (12, 8);
        auto titleRow = d.removeFromTop (20);
        diagTitleLabel.setBounds (titleRow.removeFromLeft (260));
        diagRunningLabel.setBounds (titleRow);

        d.removeFromTop (6);
        diagPtpNoticeLabel.setBounds (d.removeFromBottom (22));
        d.removeFromBottom (6);

        const int halfWidth = (d.getWidth() - 16) / 2;
        auto leftCol = d.removeFromLeft (halfWidth);
        d.removeFromLeft (16);
        auto rightCol = d;

        constexpr int kDiagRowH = 20;
        constexpr int kDiagGap = 2;

        auto place = [] (juce::Label& lbl, juce::Rectangle<int>& col)
        {
            lbl.setBounds (col.removeFromTop (kDiagRowH));
            col.removeFromTop (kDiagGap);
        };

        place (diagPtpStateLabel,   leftCol);
        place (diagPtpMasterLabel,  leftCol);
        place (diagPtpOffsetLabel,  leftCol);
        place (diagDantePortsLabel, leftCol);
        place (diagDanteFlowsLabel, leftCol);

        place (diagTxStatsLabel,    rightCol);
        place (diagRxStatsLabel,    rightCol);
        place (diagRxOrderLabel,    rightCol);
        place (diagRxErrLabel,      rightCol);
        place (diagLastErrorLabel,  rightCol);
    }
    bounds.removeFromBottom (8);

    // 5. 中央タブコンポーネント
    tabs.setBounds (bounds);
}

void AoipDialogContent::timerCallback()
{
    updateDiagnosticsDisplay();
    refreshDiscoveredDevices();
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
        updateDiagnosticsDisplay();
    }
    else if (button == &refreshDiscoveryButton)
    {
        engine.refreshDanteDiscovery();
        clearError();
    }
    else if (button == &subscribeButton)
    {
        const int devIdx = discoveredDeviceCombo.getSelectedItemIndex();
        const int localCh = localRxChCombo.getSelectedItemIndex();
        const auto remoteCh = remoteTxChCombo.getText().trim();

        if (devIdx < 0 || devIdx >= (int) discoveredDevices.size())
        {
            showError (juce::String (u8"検出されたデバイスを選択してください"));
            return;
        }
        if (remoteCh.isEmpty())
        {
            showError (juce::String (u8"購読する相手の TX ch を選択してください"));
            return;
        }
        if (localCh < 0)
        {
            showError (juce::String (u8"ローカル RX ch を選択してください"));
            return;
        }

        const auto& host = discoveredDevices[(size_t) devIdx].hostname;
        if (engine.subscribeDanteRxChannel (localCh, host, remoteCh))
        {
            clearError();
            updateDiagnosticsDisplay();
        }
        else
        {
            showError (juce::String (u8"購読に失敗しました（Dante が稼働中か確認してください）"));
        }
    }
    else if (button == &unsubscribeButton)
    {
        const int localCh = localRxChCombo.getSelectedItemIndex();
        if (localCh >= 0)
        {
            engine.unsubscribeDanteRxChannel (localCh);
            clearError();
            updateDiagnosticsDisplay();
        }
    }
    else if (button == &sapApplyToRxButton)
    {
        applySelectedSapStreamToRx();
    }
}

void AoipDialogContent::comboBoxChanged (juce::ComboBox* combo)
{
    if (combo == &modeCombo)
    {
        updateModeDependentUi();
        clearError();
    }
    else if (combo == &sampleRateCombo)
    {
        pendingRxSampleRate = selectedSampleRate();
        rxAppliedRateLabel.setText (juce::String (u8"適用レート: ") + juce::String (pendingRxSampleRate) + juce::String (u8" Hz"),
                                    juce::dontSendNotification);
    }
    else if (combo == &danteRxChannelsCombo)
    {
        refreshLocalRxChannelCombo (selectedChannelCount (danteRxChannelsCombo, 2));
    }
    else if (combo == &discoveredDeviceCombo)
    {
        refreshRemoteTxChannelsForSelectedDevice();
        clearError();
    }
    else if (combo == &sapDiscoveredStreamsCombo)
    {
        clearError();
    }
}

//==============================================================================
// UI 構築
//==============================================================================

void AoipDialogContent::buildUI()
{
    buildHeaderBar();
    buildNetworkTab();
    buildPatchTab();
    buildAes67Tab();
    buildDiagnosticsPanel();
    buildFooterBar();

    // TabbedComponent 設定
    tabs.setTabBarDepth (30);
    tabs.setOutline (1);
    tabs.setColour (juce::TabbedComponent::backgroundColourId, theme::get (theme::ColourId::panelBackground));
    tabs.setColour (juce::TabbedComponent::outlineColourId, theme::get (theme::ColourId::controlOutline));

    const auto tabBg = theme::get (theme::ColourId::raised);
    tabs.addTab (juce::String (u8"ネットワーク・デバイス設定"), tabBg, &networkTab, false);
    tabs.addTab (juce::String (u8"Dante パッチ / 検出デバイス"), tabBg, &patchTab, false);
    tabs.addTab (juce::String (u8"AES67 互換設定"), tabBg, &aes67Tab, false);

    tabs.getTabbedButtonBar().setColour (juce::TabbedButtonBar::tabTextColourId, theme::get (theme::ColourId::textDim));
    tabs.getTabbedButtonBar().setColour (juce::TabbedButtonBar::frontTextColourId, theme::get (theme::ColourId::accent));
    tabs.getTabbedButtonBar().setColour (juce::TabbedButtonBar::tabOutlineColourId, theme::get (theme::ColourId::controlOutline));
    addAndMakeVisible (tabs);
}

void AoipDialogContent::buildHeaderBar()
{
    modeLabel.setText (juce::String (u8"モード"), juce::dontSendNotification);
    modeLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabel (modeLabel, 12.0f, false);
    addAndMakeVisible (modeLabel);

    modeCombo.addItem (juce::String (u8"ネイティブ Dante (推奨)"), 1);
    modeCombo.addItem (juce::String (u8"ネイティブ Dante + AES67 互換"), 2);
    modeCombo.addItem (juce::String (u8"AES67 のみ"), 3);
    styleCombo (modeCombo);
    modeCombo.setSelectedId (1, juce::dontSendNotification);
    modeCombo.addListener (this);
    addAndMakeVisible (modeCombo);

    statusBadgeLabel.setJustificationType (juce::Justification::centred);
    styleLabelWithColour (statusBadgeLabel, theme::ColourId::textDim, 12.0f, true);
    addAndMakeVisible (statusBadgeLabel);
}

void AoipDialogContent::buildNetworkTab()
{
    auto setupLabel = [this] (juce::Label& label, const juce::String& text, bool dim = false)
    {
        label.setText (text, juce::dontSendNotification);
        label.setJustificationType (juce::Justification::centredLeft);
        styleLabel (label, 12.0f, dim);
        networkTab.addAndMakeVisible (label);
    };

    setupLabel (nicLabel, juce::String (u8"NIC 選択"));
    styleCombo (nicCombo);
    networkTab.addAndMakeVisible (nicCombo);

    setupLabel (deviceNameLabel, juce::String (u8"デバイス名"));
    styleTextEditor (deviceNameEditor);
    deviceNameEditor.setInputRestrictions (31);
    deviceNameEditor.setText (juce::String (u8"EasyEQ-Assistant"), false);
    networkTab.addAndMakeVisible (deviceNameEditor);

    setupLabel (deviceNameHintLabel, juce::String (u8"最大 31 文字 (ASCII 推奨)"), true);

    setupLabel (sampleRateLabel, juce::String (u8"サンプルレート"));
    sampleRateCombo.addItem (juce::String (u8"48000 Hz"), 48000);
    sampleRateCombo.addItem (juce::String (u8"96000 Hz"), 96000);
    styleCombo (sampleRateCombo);
    sampleRateCombo.setSelectedId (48000, juce::dontSendNotification);
    sampleRateCombo.addListener (this);
    networkTab.addAndMakeVisible (sampleRateCombo);

    sampleRateNoteLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabelWithColour (sampleRateNoteLabel, theme::ColourId::warn, 12.0f, false);
    networkTab.addAndMakeVisible (sampleRateNoteLabel);

    setupLabel (danteTxChannelsLabel, juce::String (u8"TX ch 数"));
    danteTxChannelsCombo.addItem (juce::String (u8"2 ch"), 2);
    danteTxChannelsCombo.addItem (juce::String (u8"4 ch"), 4);
    danteTxChannelsCombo.addItem (juce::String (u8"8 ch"), 8);
    styleCombo (danteTxChannelsCombo);
    danteTxChannelsCombo.setSelectedId (2, juce::dontSendNotification);
    networkTab.addAndMakeVisible (danteTxChannelsCombo);

    setupLabel (danteRxChannelsLabel, juce::String (u8"RX ch 数"));
    danteRxChannelsCombo.addItem (juce::String (u8"2 ch"), 2);
    danteRxChannelsCombo.addItem (juce::String (u8"4 ch"), 4);
    danteRxChannelsCombo.addItem (juce::String (u8"8 ch"), 8);
    styleCombo (danteRxChannelsCombo);
    danteRxChannelsCombo.setSelectedId (2, juce::dontSendNotification);
    danteRxChannelsCombo.addListener (this);
    networkTab.addAndMakeVisible (danteRxChannelsCombo);

    setupLabel (latencyLabel, juce::String (u8"レイテンシ"));
    latencyCombo.addItem (juce::String (u8"2 ms"), 2);
    latencyCombo.addItem (juce::String (u8"5 ms"), 5);
    latencyCombo.addItem (juce::String (u8"10 ms"), 10);
    styleCombo (latencyCombo);
    latencyCombo.setSelectedId (5, juce::dontSendNotification);
    networkTab.addAndMakeVisible (latencyCombo);

    altPortsToggle.setButtonText (juce::String (u8"同一PC共存モード (Altポート 14440〜)"));
    styleToggle (altPortsToggle);
    networkTab.addAndMakeVisible (altPortsToggle);

    independentClockToggle.setButtonText (juce::String (u8"AoIP 独立クロック駆動 (ローカルI/F不要)"));
    styleToggle (independentClockToggle);
    networkTab.addAndMakeVisible (independentClockToggle);

    mutePhysicalOutputsToggle.setButtonText (juce::String (u8"物理出力をミュート (PCスピーカー保護)"));
    styleToggle (mutePhysicalOutputsToggle);
    networkTab.addAndMakeVisible (mutePhysicalOutputsToggle);

    networkHintLabel.setText (
        juce::String (u8"※ 同一 PC 上で Dante Virtual Soundcard / Dante Controller と共存する場合は Alt ポートを有効にしてください。\n")
        + juce::String (u8"※ 設定は「適用 / 開始」を押したときに反映・保存されます（起動時の自動再生は行いません）。"),
        juce::dontSendNotification);
    networkHintLabel.setJustificationType (juce::Justification::topLeft);
    styleLabel (networkHintLabel, 12.0f, true);
    networkTab.addAndMakeVisible (networkHintLabel);

    networkTab.onResized = [this]()
    {
        auto a = networkTab.getLocalBounds().reduced (16, 14);
        constexpr int rowH = 26;
        constexpr int gap = 8;

        {
            auto r = a.removeFromTop (rowH);
            nicLabel.setBounds (r.removeFromLeft (120));
            nicCombo.setBounds (r);
        }
        a.removeFromTop (gap);
        {
            auto r = a.removeFromTop (rowH);
            deviceNameLabel.setBounds (r.removeFromLeft (120));
            deviceNameEditor.setBounds (r.removeFromLeft (280));
            r.removeFromLeft (12);
            deviceNameHintLabel.setBounds (r);
        }
        a.removeFromTop (gap);
        {
            auto r = a.removeFromTop (rowH);
            sampleRateLabel.setBounds (r.removeFromLeft (120));
            sampleRateCombo.setBounds (r.removeFromLeft (140));
            r.removeFromLeft (12);
            sampleRateNoteLabel.setBounds (r);
        }
        a.removeFromTop (gap);
        {
            auto r = a.removeFromTop (rowH);
            danteTxChannelsLabel.setBounds (r.removeFromLeft (120));
            danteTxChannelsCombo.setBounds (r.removeFromLeft (90));
            r.removeFromLeft (24);
            danteRxChannelsLabel.setBounds (r.removeFromLeft (72));
            danteRxChannelsCombo.setBounds (r.removeFromLeft (90));
            r.removeFromLeft (24);
            latencyLabel.setBounds (r.removeFromLeft (80));
            latencyCombo.setBounds (r.removeFromLeft (96));
        }
        a.removeFromTop (14);

        altPortsToggle.setBounds (a.removeFromTop (rowH));
        a.removeFromTop (6);
        independentClockToggle.setBounds (a.removeFromTop (rowH));
        a.removeFromTop (6);
        mutePhysicalOutputsToggle.setBounds (a.removeFromTop (rowH));
        a.removeFromTop (14);

        networkHintLabel.setBounds (a.removeFromTop (44));
    };

    networkTab.onPaint = [this] (juce::Graphics& g)
    {
        const int lineY = 14 + 4 * 26 + 3 * 8 + 7;
        g.setColour (theme::get (theme::ColourId::gridMajor));
        g.drawHorizontalLine (lineY, 16.0f, (float) (networkTab.getWidth() - 16));
    };
}

void AoipDialogContent::buildPatchTab()
{
    auto setupLabel = [this] (juce::Label& label, const juce::String& text, bool dim = false)
    {
        label.setText (text, juce::dontSendNotification);
        label.setJustificationType (juce::Justification::centredLeft);
        styleLabel (label, 12.0f, dim);
        patchTab.addAndMakeVisible (label);
    };

    setupLabel (discoveredDeviceLabel, juce::String (u8"検出デバイス"));
    styleCombo (discoveredDeviceCombo);
    discoveredDeviceCombo.setTextWhenNoChoicesAvailable (juce::String (u8"(未検出)"));
    discoveredDeviceCombo.setTextWhenNothingSelected (juce::String (u8"デバイスを選択..."));
    discoveredDeviceCombo.addListener (this);
    patchTab.addAndMakeVisible (discoveredDeviceCombo);

    refreshDiscoveryButton.setButtonText (juce::String (u8"再検出"));
    styleButton (refreshDiscoveryButton);
    refreshDiscoveryButton.addListener (this);
    patchTab.addAndMakeVisible (refreshDiscoveryButton);

    setupLabel (remoteTxChLabel, juce::String (u8"相手 TX ch"));
    styleCombo (remoteTxChCombo);
    remoteTxChCombo.setTextWhenNoChoicesAvailable (juce::String (u8"(なし)"));
    patchTab.addAndMakeVisible (remoteTxChCombo);

    setupLabel (localRxChLabel, juce::String (u8"ローカル RX ch"));
    styleCombo (localRxChCombo);
    patchTab.addAndMakeVisible (localRxChCombo);

    subscribeButton.setButtonText (juce::String (u8"購読"));
    styleAccentButton (subscribeButton);
    subscribeButton.addListener (this);
    patchTab.addAndMakeVisible (subscribeButton);

    unsubscribeButton.setButtonText (juce::String (u8"解除"));
    styleDangerButton (unsubscribeButton);
    unsubscribeButton.addListener (this);
    patchTab.addAndMakeVisible (unsubscribeButton);

    rxSubHeaderLabel.setText (juce::String (u8"ローカル RX チャンネル購読状態"), juce::dontSendNotification);
    rxSubHeaderLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabelWithColour (rxSubHeaderLabel, theme::ColourId::textDim, 12.0f, true);
    patchTab.addAndMakeVisible (rxSubHeaderLabel);

    patchTab.addAndMakeVisible (rxSubList);

    patchHintLabel.setText (
        juce::String (u8"ヒント: Dante Controller からも本デバイスへ直接パッチできます。手動で購読・解除する場合は上段から選択してください。"),
        juce::dontSendNotification);
    patchHintLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabel (patchHintLabel, 12.0f, true);
    patchTab.addAndMakeVisible (patchHintLabel);

    refreshLocalRxChannelCombo (2);

    patchTab.onResized = [this]()
    {
        auto a = patchTab.getLocalBounds().reduced (14, 12);

        {
            auto r = a.removeFromTop (28);
            discoveredDeviceLabel.setBounds (r.removeFromLeft (96));
            refreshDiscoveryButton.setBounds (r.removeFromRight (92));
            r.removeFromRight (10);
            discoveredDeviceCombo.setBounds (r);
        }
        a.removeFromTop (8);
        {
            auto r = a.removeFromTop (28);
            remoteTxChLabel.setBounds (r.removeFromLeft (96));
            remoteTxChCombo.setBounds (r.removeFromLeft (156));
            r.removeFromLeft (14);
            localRxChLabel.setBounds (r.removeFromLeft (106));
            localRxChCombo.setBounds (r.removeFromLeft (100));
            unsubscribeButton.setBounds (r.removeFromRight (76));
            r.removeFromRight (8);
            subscribeButton.setBounds (r.removeFromRight (76));
        }
        a.removeFromTop (12);
        rxSubHeaderLabel.setBounds (a.removeFromTop (20));
        a.removeFromTop (4);
        patchHintLabel.setBounds (a.removeFromBottom (22));
        a.removeFromBottom (6);
        rxSubList.setBounds (a);
    };
}

void AoipDialogContent::buildAes67Tab()
{
    auto setupLabel = [this] (juce::Label& label, const juce::String& text, bool dim = false)
    {
        label.setText (text, juce::dontSendNotification);
        label.setJustificationType (juce::Justification::centredLeft);
        styleLabel (label, 12.0f, dim);
        aes67Tab.addAndMakeVisible (label);
    };

    aes67ModeNoticeLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabelWithColour (aes67ModeNoticeLabel, theme::ColourId::textDim, 12.0f, false);
    aes67Tab.addAndMakeVisible (aes67ModeNoticeLabel);

    // TX
    txEnabledToggle.setButtonText (juce::String (u8"TX 有効"));
    styleToggle (txEnabledToggle);
    aes67Tab.addAndMakeVisible (txEnabledToggle);

    setupLabel (txStreamNameLabel, juce::String (u8"ストリーム名"));
    styleTextEditor (txStreamNameEditor);
    txStreamNameEditor.setText (juce::String (u8"EasyEQ-Ref"), false);
    aes67Tab.addAndMakeVisible (txStreamNameEditor);

    txSapAnnounceToggle.setButtonText (juce::String (u8"SAP アナウンス有効"));
    styleToggle (txSapAnnounceToggle);
    aes67Tab.addAndMakeVisible (txSapAnnounceToggle);

    setupLabel (txMulticastIpLabel, juce::String (u8"マルチキャスト IP"));
    styleTextEditor (txMulticastIpEditor);
    txMulticastIpEditor.setText (juce::String (u8"239.69.10.1"), false);
    aes67Tab.addAndMakeVisible (txMulticastIpEditor);

    setupLabel (txPortLabel, juce::String (u8"ポート"));
    styleTextEditor (txPortEditor);
    txPortEditor.setText (juce::String (5004), false);
    aes67Tab.addAndMakeVisible (txPortEditor);

    setupLabel (txFormatLabel, juce::String (u8"形式"));
    txFormatCombo.addItem (juce::String (u8"L24 (24-bit)"), 1);
    txFormatCombo.addItem (juce::String (u8"L16 (16-bit)"), 2);
    styleCombo (txFormatCombo);
    txFormatCombo.setSelectedId (1, juce::dontSendNotification);
    aes67Tab.addAndMakeVisible (txFormatCombo);

    setupLabel (txChannelsLabel, juce::String (u8"ch 数"));
    styleTextEditor (txChannelsEditor);
    txChannelsEditor.setText (juce::String (2), false);
    aes67Tab.addAndMakeVisible (txChannelsEditor);

    // RX
    rxEnabledToggle.setButtonText (juce::String (u8"RX 有効"));
    styleToggle (rxEnabledToggle);
    aes67Tab.addAndMakeVisible (rxEnabledToggle);

    setupLabel (rxMulticastIpLabel, juce::String (u8"マルチキャスト IP"));
    styleTextEditor (rxMulticastIpEditor);
    rxMulticastIpEditor.setText (juce::String (u8"239.69.10.2"), false);
    aes67Tab.addAndMakeVisible (rxMulticastIpEditor);

    setupLabel (rxPortLabel, juce::String (u8"ポート"));
    styleTextEditor (rxPortEditor);
    rxPortEditor.setText (juce::String (5004), false);
    aes67Tab.addAndMakeVisible (rxPortEditor);

    setupLabel (rxPayloadTypeLabel, juce::String (u8"PT"));
    styleTextEditor (rxPayloadTypeEditor);
    rxPayloadTypeEditor.setText (juce::String (98), false);
    aes67Tab.addAndMakeVisible (rxPayloadTypeEditor);

    setupLabel (rxFormatLabel, juce::String (u8"形式"));
    rxFormatCombo.addItem (juce::String (u8"L24 (24-bit)"), 1);
    rxFormatCombo.addItem (juce::String (u8"L16 (16-bit)"), 2);
    styleCombo (rxFormatCombo);
    rxFormatCombo.setSelectedId (1, juce::dontSendNotification);
    aes67Tab.addAndMakeVisible (rxFormatCombo);

    setupLabel (rxChannelsLabel, juce::String (u8"ch 数"));
    styleTextEditor (rxChannelsEditor);
    rxChannelsEditor.setText (juce::String (2), false);
    aes67Tab.addAndMakeVisible (rxChannelsEditor);

    setupLabel (rxLoopChannelLabel, juce::String (u8"Loop ch"));
    styleTextEditor (rxLoopChannelEditor);
    rxLoopChannelEditor.setText (juce::String (0), false);
    aes67Tab.addAndMakeVisible (rxLoopChannelEditor);

    setupLabel (rxMeasChannelLabel, juce::String (u8"Meas ch"));
    styleTextEditor (rxMeasChannelEditor);
    rxMeasChannelEditor.setText (juce::String (1), false);
    aes67Tab.addAndMakeVisible (rxMeasChannelEditor);

    rxUseForRefToggle.setButtonText (juce::String (u8"Ref に使用"));
    styleToggle (rxUseForRefToggle);
    aes67Tab.addAndMakeVisible (rxUseForRefToggle);

    rxUseForMeasToggle.setButtonText (juce::String (u8"Meas に使用"));
    styleToggle (rxUseForMeasToggle);
    aes67Tab.addAndMakeVisible (rxUseForMeasToggle);

    setupLabel (rxJitterMsLabel, juce::String (u8"Jitter (ms)"));
    styleTextEditor (rxJitterMsEditor);
    rxJitterMsEditor.setText (juce::String (8), false);
    aes67Tab.addAndMakeVisible (rxJitterMsEditor);

    setupLabel (rxAppliedRateLabel, juce::String (u8"適用レート: 48000 Hz"), true);

    // SAP
    sapEnabledToggle.setButtonText (juce::String (u8"SAP 検出有効"));
    styleToggle (sapEnabledToggle);
    aes67Tab.addAndMakeVisible (sapEnabledToggle);

    setupLabel (sapDiscoveredStreamsLabel, juce::String (u8"検出ストリーム"));
    styleCombo (sapDiscoveredStreamsCombo);
    sapDiscoveredStreamsCombo.setTextWhenNoChoicesAvailable (juce::String (u8"(未検出)"));
    sapDiscoveredStreamsCombo.addListener (this);
    aes67Tab.addAndMakeVisible (sapDiscoveredStreamsCombo);

    sapApplyToRxButton.setButtonText (juce::String (u8"RX に反映"));
    styleAccentButton (sapApplyToRxButton);
    sapApplyToRxButton.addListener (this);
    aes67Tab.addAndMakeVisible (sapApplyToRxButton);

    aes67Tab.onResized = [this]()
    {
        auto a = aes67Tab.getLocalBounds().reduced (12, 8);
        constexpr int rowH = 23;
        constexpr int rowGap = 4;

        aes67ModeNoticeLabel.setBounds (a.removeFromTop (18));
        a.removeFromTop (4);

        // TX Card
        aes67TxCardBounds = a.removeFromTop (80);
        {
            auto tx = aes67TxCardBounds.reduced (10, 0);
            tx.removeFromTop (20);

            auto r1 = tx.removeFromTop (rowH);
            txEnabledToggle.setBounds (r1.removeFromLeft (90));
            r1.removeFromLeft (8);
            txStreamNameLabel.setBounds (r1.removeFromLeft (90));
            txSapAnnounceToggle.setBounds (r1.removeFromRight (166));
            r1.removeFromRight (10);
            txStreamNameEditor.setBounds (r1);

            tx.removeFromTop (rowGap);
            auto r2 = tx.removeFromTop (rowH);
            txMulticastIpLabel.setBounds (r2.removeFromLeft (118));
            txMulticastIpEditor.setBounds (r2.removeFromLeft (130));
            r2.removeFromLeft (10);
            txPortLabel.setBounds (r2.removeFromLeft (46));
            txPortEditor.setBounds (r2.removeFromLeft (60));
            r2.removeFromLeft (10);
            txFormatLabel.setBounds (r2.removeFromLeft (40));
            txFormatCombo.setBounds (r2.removeFromLeft (116));
            r2.removeFromLeft (10);
            txChannelsLabel.setBounds (r2.removeFromLeft (44));
            txChannelsEditor.setBounds (r2);
        }
        a.removeFromTop (6);

        // RX Card
        aes67RxCardBounds = a.removeFromTop (106);
        {
            auto rx = aes67RxCardBounds.reduced (10, 0);
            rx.removeFromTop (20);

            auto r1 = rx.removeFromTop (rowH);
            rxEnabledToggle.setBounds (r1.removeFromLeft (90));
            r1.removeFromLeft (8);
            rxMulticastIpLabel.setBounds (r1.removeFromLeft (118));
            rxMulticastIpEditor.setBounds (r1.removeFromLeft (134));
            r1.removeFromLeft (10);
            rxPortLabel.setBounds (r1.removeFromLeft (46));
            rxPortEditor.setBounds (r1.removeFromLeft (64));
            r1.removeFromLeft (10);
            rxPayloadTypeLabel.setBounds (r1.removeFromLeft (28));
            rxPayloadTypeEditor.setBounds (r1.removeFromLeft (52));

            rx.removeFromTop (rowGap);
            auto r2 = rx.removeFromTop (rowH);
            rxFormatLabel.setBounds (r2.removeFromLeft (40));
            rxFormatCombo.setBounds (r2.removeFromLeft (116));
            r2.removeFromLeft (12);
            rxChannelsLabel.setBounds (r2.removeFromLeft (44));
            rxChannelsEditor.setBounds (r2.removeFromLeft (50));
            r2.removeFromLeft (14);
            rxLoopChannelLabel.setBounds (r2.removeFromLeft (58));
            rxLoopChannelEditor.setBounds (r2.removeFromLeft (48));
            r2.removeFromLeft (14);
            rxMeasChannelLabel.setBounds (r2.removeFromLeft (60));
            rxMeasChannelEditor.setBounds (r2.removeFromLeft (48));

            rx.removeFromTop (rowGap);
            auto r3 = rx.removeFromTop (rowH);
            rxUseForRefToggle.setBounds (r3.removeFromLeft (114));
            r3.removeFromLeft (8);
            rxUseForMeasToggle.setBounds (r3.removeFromLeft (122));
            r3.removeFromLeft (12);
            rxJitterMsLabel.setBounds (r3.removeFromLeft (78));
            rxJitterMsEditor.setBounds (r3.removeFromLeft (54));
            r3.removeFromLeft (14);
            rxAppliedRateLabel.setBounds (r3);
        }
        a.removeFromTop (6);

        // SAP Card
        aes67SapCardBounds = a.removeFromTop (76);
        {
            auto sap = aes67SapCardBounds.reduced (10, 0);
            sap.removeFromTop (21);
            auto r1 = sap.removeFromTop (rowH);
            sapEnabledToggle.setBounds (r1.removeFromLeft (140));
            sap.removeFromTop (rowGap);
            auto r2 = sap.removeFromTop (rowH);
            sapDiscoveredStreamsLabel.setBounds (r2.removeFromLeft (106));
            sapApplyToRxButton.setBounds (r2.removeFromRight (104));
            r2.removeFromRight (10);
            sapDiscoveredStreamsCombo.setBounds (r2);
        }
    };

    aes67Tab.onPaint = [this] (juce::Graphics& g)
    {
        drawCardFrame (g, aes67TxCardBounds, juce::String (u8"AES67 TX (送信)"));
        drawCardFrame (g, aes67RxCardBounds, juce::String (u8"AES67 RX (受信)"));
        drawCardFrame (g, aes67SapCardBounds, juce::String (u8"SAP ディスカバリ"));
    };
}

void AoipDialogContent::buildDiagnosticsPanel()
{
    diagTitleLabel.setText (juce::String (u8"ライブ診断・ステータス (5 Hz)"), juce::dontSendNotification);
    diagTitleLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabelWithColour (diagTitleLabel, theme::ColourId::text, 12.0f, true);
    addAndMakeVisible (diagTitleLabel);

    diagRunningLabel.setJustificationType (juce::Justification::centredRight);
    styleLabelWithColour (diagRunningLabel, theme::ColourId::textDim, 12.0f, false);
    addAndMakeVisible (diagRunningLabel);

    auto setupDiagLabel = [this] (juce::Label& label, bool dim = false)
    {
        label.setJustificationType (juce::Justification::centredLeft);
        styleLabel (label, 12.0f, dim);
        addAndMakeVisible (label);
    };

    setupDiagLabel (diagPtpStateLabel);
    setupDiagLabel (diagPtpMasterLabel, true);
    setupDiagLabel (diagPtpOffsetLabel, true);
    setupDiagLabel (diagDantePortsLabel, true);
    setupDiagLabel (diagDanteFlowsLabel, true);

    setupDiagLabel (diagTxStatsLabel, true);
    setupDiagLabel (diagRxStatsLabel, true);
    setupDiagLabel (diagRxOrderLabel, true);
    setupDiagLabel (diagRxErrLabel, true);

    diagLastErrorLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabelWithColour (diagLastErrorLabel, theme::ColourId::textDim, 12.0f, false);
    addAndMakeVisible (diagLastErrorLabel);

    diagPtpNoticeLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabelWithColour (diagPtpNoticeLabel, theme::ColourId::textDim, 12.0f, false);
    addAndMakeVisible (diagPtpNoticeLabel);
}

void AoipDialogContent::buildFooterBar()
{
    errorLabel.setJustificationType (juce::Justification::centredLeft);
    styleLabelWithColour (errorLabel, theme::ColourId::danger, 12.0f, true);
    errorLabel.setVisible (false);
    addAndMakeVisible (errorLabel);

    stopButton.setButtonText (juce::String (u8"停止"));
    styleDangerButton (stopButton);
    stopButton.addListener (this);
    addAndMakeVisible (stopButton);

    applyButton.setButtonText (juce::String (u8"適用 / 開始"));
    styleAccentButton (applyButton);
    applyButton.addListener (this);
    addAndMakeVisible (applyButton);
}

//==============================================================================
// データ反映 / 永続化
//==============================================================================

void AoipDialogContent::populateNetworkInterfaces()
{
    networkInterfaces = engine.getAvailableNetworkInterfaces();
    nicCombo.clear (juce::dontSendNotification);
    nicCombo.addItem (juce::String (u8"自動選択"), 1);

    for (size_t i = 0; i < networkInterfaces.size(); ++i)
    {
        const auto& iface = networkInterfaces[i];
        juce::String label = iface.displayName.isNotEmpty() ? iface.displayName : iface.name;
        label += juce::String (u8" (") + iface.ipv4 + juce::String (u8")");
        nicCombo.addItem (label, (int) i + 2);
    }

    nicCombo.setSelectedId (1, juce::dontSendNotification);
}

void AoipDialogContent::loadInitialConfig()
{
    auto config = engine.getAoipConfig();

    // 稼働中でなければ PropertiesFile から設定を復元（自動開始は絶対にしない）
    if (settings != nullptr && ! engine.isAoipActive())
    {
        const auto savedJson = settings->getValue (kSettingsKey);
        if (savedJson.isNotEmpty())
            deserializeAoipConfigFromJson (savedJson, config);
    }

    // モード
    int modeId = 1;
    if (config.mode == eeq::audio::AoipMode::nativeDanteWithAes67)
        modeId = 2;
    else if (config.mode == eeq::audio::AoipMode::aes67Only)
        modeId = 3;
    modeCombo.setSelectedId (modeId, juce::dontSendNotification);

    // NIC
    int nicId = 1;
    if (config.dante.bindInterfaceIp.isNotEmpty())
    {
        for (size_t i = 0; i < networkInterfaces.size(); ++i)
        {
            if (networkInterfaces[i].ipv4 == config.dante.bindInterfaceIp)
            {
                nicId = (int) i + 2;
                break;
            }
        }
    }
    nicCombo.setSelectedId (nicId, juce::dontSendNotification);

    // デバイス設定
    deviceNameEditor.setText (config.dante.deviceName.substring (0, 31), false);
    const int sr = (config.dante.sampleRate == 96000) ? 96000 : 48000;
    sampleRateCombo.setSelectedId (sr, juce::dontSendNotification);
    selectChannelCount (danteTxChannelsCombo, config.dante.txChannels);
    selectChannelCount (danteRxChannelsCombo, config.dante.rxChannels);
    latencyCombo.setSelectedId (clampLatencyChoice (config.dante.rxLatencyMs), juce::dontSendNotification);
    altPortsToggle.setToggleState (config.dante.useAltPorts, juce::dontSendNotification);
    independentClockToggle.setToggleState (config.independentClockMaster, juce::dontSendNotification);
    mutePhysicalOutputsToggle.setToggleState (config.mutePhysicalOutputs, juce::dontSendNotification);

    refreshLocalRxChannelCombo (selectedChannelCount (danteRxChannelsCombo, 2));

    // AES67 TX
    txEnabledToggle.setToggleState (config.tx.enabled, juce::dontSendNotification);
    txStreamNameEditor.setText (config.tx.streamName, false);
    txMulticastIpEditor.setText (config.tx.multicastAddress, false);
    txPortEditor.setText (juce::String (config.tx.port), false);
    txFormatCombo.setSelectedId (config.tx.format == eeq::audio::AoipSampleFormat::pcm16Be ? 2 : 1,
                                 juce::dontSendNotification);
    txChannelsEditor.setText (juce::String (juce::jlimit (1, 8, config.tx.numChannels)), false);
    txSapAnnounceToggle.setToggleState (config.tx.sapAnnounceEnabled, juce::dontSendNotification);

    // AES67 RX
    rxEnabledToggle.setToggleState (config.rx.enabled, juce::dontSendNotification);
    rxMulticastIpEditor.setText (config.rx.multicastAddress, false);
    rxPortEditor.setText (juce::String (config.rx.port), false);
    rxPayloadTypeEditor.setText (juce::String (config.rx.payloadType), false);
    rxFormatCombo.setSelectedId (config.rx.format == eeq::audio::AoipSampleFormat::pcm16Be ? 2 : 1,
                                 juce::dontSendNotification);
    rxChannelsEditor.setText (juce::String (juce::jlimit (1, 8, config.rx.numChannels)), false);
    rxLoopChannelEditor.setText (juce::String (juce::jlimit (0, 7, config.rx.loopChannelIndex)), false);
    rxMeasChannelEditor.setText (juce::String (juce::jlimit (0, 7, config.rx.measChannelIndex)), false);
    rxUseForRefToggle.setToggleState (config.rx.useForRef, juce::dontSendNotification);
    rxUseForMeasToggle.setToggleState (config.rx.useForMeas, juce::dontSendNotification);
    rxJitterMsEditor.setText (juce::String (juce::jlimit (0, 60, config.rx.jitterBufferMs)), false);

    pendingRxSampleRate = (config.rx.sampleRate > 0) ? config.rx.sampleRate : sr;
    rxAppliedRateLabel.setText (juce::String (u8"適用レート: ") + juce::String (pendingRxSampleRate) + juce::String (u8" Hz"),
                                juce::dontSendNotification);

    // SAP
    sapEnabledToggle.setToggleState (config.sapDiscoveryEnabled, juce::dontSendNotification);
}

void AoipDialogContent::applyConfigToEngine()
{
    auto config = engine.getAoipConfig();

    config.mode = selectedMode();
    config.independentClockMaster = independentClockToggle.getToggleState();
    config.mutePhysicalOutputs = mutePhysicalOutputsToggle.getToggleState();
    config.sapDiscoveryEnabled = sapEnabledToggle.getToggleState();

    // NIC IP
    juce::String nicIp;
    const int nicId = nicCombo.getSelectedId();
    if (nicId >= 2 && (size_t) (nicId - 2) < networkInterfaces.size())
        nicIp = networkInterfaces[(size_t) (nicId - 2)].ipv4;

    const bool aes67Mode = (config.mode != eeq::audio::AoipMode::nativeDante);
    const int sr = aes67Mode ? 48000 : selectedSampleRate();
    const int txCh = selectedChannelCount (danteTxChannelsCombo, 2);
    const int rxCh = selectedChannelCount (danteRxChannelsCombo, 2);
    const int latencyMs = selectedLatencyMs();

    // Dante 設定
    config.dante.deviceName = deviceNameEditor.getText().trim().substring (0, 31);
    if (config.dante.deviceName.isEmpty())
        config.dante.deviceName = juce::String (u8"EasyEQ-Assistant");
    config.dante.bindInterfaceIp = nicIp;
    config.dante.sampleRate = sr;
    config.dante.txChannels = txCh;
    config.dante.rxChannels = rxCh;
    config.dante.rxLatencyMs = latencyMs;
    config.dante.txLatencyMs = latencyMs;
    config.dante.useAltPorts = altPortsToggle.getToggleState();
    config.dante.aes67InteropEnabled = (config.mode == eeq::audio::AoipMode::nativeDanteWithAes67);
    config.dante.aes67SapDiscoveryEnabled = config.sapDiscoveryEnabled;

    // AES67 TX
    config.tx.enabled = txEnabledToggle.getToggleState();
    config.tx.streamName = txStreamNameEditor.getText().trim();
    config.tx.multicastAddress = txMulticastIpEditor.getText().trim();
    config.tx.bindInterfaceIp = nicIp;
    config.tx.port = juce::jlimit (1, 65535, txPortEditor.getText().getIntValue());
    config.tx.sampleRate = sr;
    config.tx.numChannels = juce::jlimit (1, 8, txChannelsEditor.getText().getIntValue());
    config.tx.format = (txFormatCombo.getSelectedId() == 2) ? eeq::audio::AoipSampleFormat::pcm16Be
                                                            : eeq::audio::AoipSampleFormat::pcm24Be;
    config.tx.sapAnnounceEnabled = txSapAnnounceToggle.getToggleState();

    // AES67 RX
    config.rx.enabled = rxEnabledToggle.getToggleState();
    config.rx.multicastAddress = rxMulticastIpEditor.getText().trim();
    config.rx.bindInterfaceIp = nicIp;
    config.rx.port = juce::jlimit (1, 65535, rxPortEditor.getText().getIntValue());
    const int ptParsed = rxPayloadTypeEditor.getText().getIntValue();
    config.rx.payloadType = (ptParsed > 0 && ptParsed <= 127) ? ptParsed : 98;
    config.rx.sampleRate = (pendingRxSampleRate > 0) ? pendingRxSampleRate : sr;
    config.rx.numChannels = juce::jlimit (1, 8, rxChannelsEditor.getText().getIntValue());
    config.rx.format = (rxFormatCombo.getSelectedId() == 2) ? eeq::audio::AoipSampleFormat::pcm16Be
                                                            : eeq::audio::AoipSampleFormat::pcm24Be;
    config.rx.loopChannelIndex = juce::jlimit (0, 7, rxLoopChannelEditor.getText().getIntValue());
    config.rx.measChannelIndex = juce::jlimit (0, 7, rxMeasChannelEditor.getText().getIntValue());
    config.rx.useForRef = rxUseForRefToggle.getToggleState();
    config.rx.useForMeas = rxUseForMeasToggle.getToggleState();
    config.rx.jitterBufferMs = juce::jlimit (0, 60, rxJitterMsEditor.getText().getIntValue());

    config.dante.aes67Tx = config.tx;
    config.dante.aes67Rx = config.rx;

    juce::String error;
    if (engine.configureAoip (config, error))
    {
        clearError();
        if (settings != nullptr)
        {
            settings->setValue (kSettingsKey, serializeAoipConfigToJson (config));
            settings->saveIfNeeded();
        }
        updateModeDependentUi();
        updateDiagnosticsDisplay();
    }
    else
    {
        showError (error.isEmpty() ? juce::String (u8"設定の適用・開始に失敗しました") : error);
    }
}

void AoipDialogContent::updateModeDependentUi()
{
    const auto mode = selectedMode();
    const bool aes67Enabled = (mode != eeq::audio::AoipMode::nativeDante);

    // AES67 有効時は 48000 Hz に自動制限
    if (aes67Enabled)
    {
        sampleRateCombo.setSelectedId (48000, juce::dontSendNotification);
        sampleRateCombo.setEnabled (false);
        sampleRateCombo.setTooltip (juce::String (u8"AES67 互換モードでは 48000 Hz 固定です"));
        sampleRateNoteLabel.setText (juce::String (u8"※ AES67 有効時は 48000 Hz に自動制限されます"),
                                     juce::dontSendNotification);
        styleLabelWithColour (sampleRateNoteLabel, theme::ColourId::warn, 12.0f, false);
    }
    else
    {
        sampleRateCombo.setEnabled (true);
        sampleRateCombo.setTooltip ({});
        sampleRateNoteLabel.setText (juce::String (u8"ネイティブ Dante は 48 / 96 kHz に対応"),
                                     juce::dontSendNotification);
        styleLabelWithColour (sampleRateNoteLabel, theme::ColourId::textDim, 12.0f, false);
    }

    // Tab 3 (AES67) の有効・無効切り替え
    if (aes67Enabled)
    {
        aes67ModeNoticeLabel.setText (
            mode == eeq::audio::AoipMode::aes67Only
                ? juce::String (u8"モード: AES67 のみ（RTP マルチキャスト + SAP）")
                : juce::String (u8"モード: ネイティブ Dante + AES67 互換（同時運用）"),
            juce::dontSendNotification);
        styleLabelWithColour (aes67ModeNoticeLabel, theme::ColourId::ok, 12.0f, false);
    }
    else
    {
        aes67ModeNoticeLabel.setText (
            juce::String (u8"※ AES67 互換設定は「ネイティブ Dante + AES67 互換」または「AES67 のみ」モードで有効になります。"),
            juce::dontSendNotification);
        styleLabelWithColour (aes67ModeNoticeLabel, theme::ColourId::warn, 12.0f, false);
    }

    const auto setAes67ControlsEnabled = [aes67Enabled] (std::initializer_list<juce::Component*> list)
    {
        for (auto* c : list)
            c->setEnabled (aes67Enabled);
    };

    setAes67ControlsEnabled ({
        &txEnabledToggle, &txStreamNameEditor, &txSapAnnounceToggle,
        &txMulticastIpEditor, &txPortEditor, &txFormatCombo, &txChannelsEditor,
        &rxEnabledToggle, &rxMulticastIpEditor, &rxPortEditor, &rxPayloadTypeEditor,
        &rxFormatCombo, &rxChannelsEditor, &rxLoopChannelEditor, &rxMeasChannelEditor,
        &rxUseForRefToggle, &rxUseForMeasToggle, &rxJitterMsEditor,
        &sapEnabledToggle, &sapDiscoveredStreamsCombo, &sapApplyToRxButton
    });

    // Tab 2 (Dante パッチ) は AES67 のみモード時は操作無効
    const bool danteEnabled = (mode != eeq::audio::AoipMode::aes67Only);
    discoveredDeviceCombo.setEnabled (danteEnabled);
    refreshDiscoveryButton.setEnabled (danteEnabled);
    remoteTxChCombo.setEnabled (danteEnabled);
    localRxChCombo.setEnabled (danteEnabled);
    subscribeButton.setEnabled (danteEnabled);
    unsubscribeButton.setEnabled (danteEnabled);

    deviceNameEditor.setEnabled (danteEnabled);
    danteTxChannelsCombo.setEnabled (danteEnabled);
    danteRxChannelsCombo.setEnabled (danteEnabled);
    latencyCombo.setEnabled (danteEnabled);
    altPortsToggle.setEnabled (danteEnabled);
}

void AoipDialogContent::refreshLocalRxChannelCombo (int numChannels)
{
    const int clamped = juce::jlimit (1, 8, numChannels);
    if (clamped == lastLocalRxComboCount && localRxChCombo.getNumItems() == clamped)
        return;

    const int prevIdx = localRxChCombo.getSelectedItemIndex();
    localRxChCombo.clear (juce::dontSendNotification);
    for (int ch = 0; ch < clamped; ++ch)
        localRxChCombo.addItem (juce::String (u8"RX ") + juce::String (ch + 1), ch + 1);

    lastLocalRxComboCount = clamped;
    const int restoreIdx = (prevIdx >= 0 && prevIdx < clamped) ? prevIdx : 0;
    localRxChCombo.setSelectedItemIndex (restoreIdx, juce::dontSendNotification);
}

void AoipDialogContent::refreshDiscoveredDevices()
{
    const auto status = engine.getDanteStatus();
    const auto& devices = status.discoveredDevices;

    bool changed = (devices.size() != discoveredDevices.size());
    if (! changed)
    {
        for (size_t i = 0; i < devices.size(); ++i)
        {
            const auto& a = devices[i];
            const auto& b = discoveredDevices[i];
            if (a.hostname != b.hostname || a.ip != b.ip || a.arcPort != b.arcPort
                || ! sameStringVector (a.txChannels, b.txChannels))
            {
                changed = true;
                break;
            }
        }
    }

    if (! changed)
        return;

    juce::String prevHostname;
    const int prevIdx = discoveredDeviceCombo.getSelectedItemIndex();
    if (prevIdx >= 0 && prevIdx < (int) discoveredDevices.size())
        prevHostname = discoveredDevices[(size_t) prevIdx].hostname;

    discoveredDevices = devices;
    discoveredDeviceCombo.clear (juce::dontSendNotification);

    int selectIdx = -1;
    for (size_t i = 0; i < discoveredDevices.size(); ++i)
    {
        const auto& dev = discoveredDevices[i];
        juce::String item = dev.hostname;
        if (dev.ip.isNotEmpty())
            item += juce::String (u8" (") + dev.ip + juce::String (u8")");
        discoveredDeviceCombo.addItem (item, (int) i + 1);

        if (prevHostname.isNotEmpty() && dev.hostname == prevHostname)
            selectIdx = (int) i;
    }

    if (selectIdx < 0 && ! discoveredDevices.empty())
        selectIdx = 0;

    if (selectIdx >= 0)
        discoveredDeviceCombo.setSelectedItemIndex (selectIdx, juce::dontSendNotification);

    refreshRemoteTxChannelsForSelectedDevice();
}

void AoipDialogContent::refreshRemoteTxChannelsForSelectedDevice()
{
    const juce::String prevTxName = remoteTxChCombo.getText();
    remoteTxChCombo.clear (juce::dontSendNotification);

    const int devIdx = discoveredDeviceCombo.getSelectedItemIndex();
    if (devIdx < 0 || devIdx >= (int) discoveredDevices.size())
        return;

    const auto& txChannels = discoveredDevices[(size_t) devIdx].txChannels;
    int selectIdx = -1;
    for (size_t i = 0; i < txChannels.size(); ++i)
    {
        remoteTxChCombo.addItem (txChannels[i], (int) i + 1);
        if (prevTxName.isNotEmpty() && txChannels[i] == prevTxName)
            selectIdx = (int) i;
    }

    if (selectIdx < 0 && ! txChannels.empty())
        selectIdx = 0;

    if (selectIdx >= 0)
        remoteTxChCombo.setSelectedItemIndex (selectIdx, juce::dontSendNotification);
}

void AoipDialogContent::refreshDiscoveredStreams()
{
    const auto streams = engine.getDiscoveredAoipStreams();

    bool changed = (streams.size() != discoveredStreams.size());
    if (! changed)
    {
        for (size_t i = 0; i < streams.size(); ++i)
        {
            const auto& a = streams[i];
            const auto& b = discoveredStreams[i];
            if (a.id != b.id || a.name != b.name
                || a.multicastAddress != b.multicastAddress
                || a.port != b.port
                || a.payloadType != b.payloadType
                || a.sampleRate != b.sampleRate
                || a.numChannels != b.numChannels
                || a.format != b.format)
            {
                changed = true;
                break;
            }
        }
    }

    if (! changed)
        return;

    juce::String prevId;
    const int prevIdx = sapDiscoveredStreamsCombo.getSelectedItemIndex();
    if (prevIdx >= 0 && prevIdx < (int) discoveredStreams.size())
        prevId = discoveredStreams[(size_t) prevIdx].id;

    discoveredStreams = streams;
    sapDiscoveredStreamsCombo.clear (juce::dontSendNotification);

    int selectIdx = -1;
    for (size_t i = 0; i < discoveredStreams.size(); ++i)
    {
        const auto& s = discoveredStreams[i];
        juce::String item = s.name.isNotEmpty() ? s.name : s.id;
        item += juce::String (u8" @ ") + s.multicastAddress + juce::String (u8":") + juce::String (s.port);
        item += juce::String (u8" (") + formatSampleFormat (s.format)
              + juce::String (u8", ") + juce::String (s.numChannels) + juce::String (u8"ch, ")
              + juce::String (s.sampleRate) + juce::String (u8"Hz, PT") + juce::String (s.payloadType)
              + juce::String (u8")");
        sapDiscoveredStreamsCombo.addItem (item, (int) i + 1);

        if (prevId.isNotEmpty() && s.id == prevId)
            selectIdx = (int) i;
    }

    if (selectIdx >= 0)
        sapDiscoveredStreamsCombo.setSelectedItemIndex (selectIdx, juce::dontSendNotification);
}

void AoipDialogContent::applySelectedSapStreamToRx()
{
    const int idx = sapDiscoveredStreamsCombo.getSelectedItemIndex();
    if (idx < 0 || idx >= (int) discoveredStreams.size())
    {
        showError (juce::String (u8"反映する SAP ストリームが選択されていません"));
        return;
    }

    const auto& stream = discoveredStreams[(size_t) idx];

    rxMulticastIpEditor.setText (stream.multicastAddress, false);
    rxPortEditor.setText (juce::String (stream.port), false);
    rxPayloadTypeEditor.setText (juce::String (stream.payloadType), false);
    rxFormatCombo.setSelectedId (stream.format == eeq::audio::AoipSampleFormat::pcm16Be ? 2 : 1,
                                 juce::dontSendNotification);
    rxChannelsEditor.setText (juce::String (juce::jlimit (1, 8, stream.numChannels)), false);

    // stream.sampleRate も必ず反映
    pendingRxSampleRate = (stream.sampleRate > 0) ? stream.sampleRate : 48000;
    rxAppliedRateLabel.setText (juce::String (u8"適用レート: ") + juce::String (pendingRxSampleRate) + juce::String (u8" Hz"),
                                juce::dontSendNotification);
    if (sampleRateCombo.isEnabled() && (pendingRxSampleRate == 48000 || pendingRxSampleRate == 96000))
        sampleRateCombo.setSelectedId (pendingRxSampleRate, juce::dontSendNotification);

    rxEnabledToggle.setToggleState (true, juce::dontSendNotification);
    clearError();
}

void AoipDialogContent::updateDiagnosticsDisplay()
{
    const auto stats = engine.getAoipStats();
    const auto danteStatus = engine.getDanteStatus();
    const auto backendName = engine.getAoipBackendName();
    const bool active = engine.isAoipActive();

    // ヘッダーバッジ
    statusBadgeLabel.setText ((active ? juce::String (u8"● 稼働中: ") : juce::String (u8"○ 停止中: "))
                              + (backendName.isNotEmpty() ? backendName : juce::String (u8"-")),
                              juce::dontSendNotification);
    setLabelRoleIfChanged (statusBadgeLabel,
                           active ? theme::ColourId::ok : theme::ColourId::textDim,
                           12.0f, true);

    // 稼働サマリー
    diagRunningLabel.setText (
        juce::String (u8"TX: ") + (stats.txRunning ? juce::String (u8"稼働") : juce::String (u8"停止"))
        + juce::String (u8"  /  RX: ") + (stats.rxRunning ? juce::String (u8"稼働") : juce::String (u8"停止"))
        + juce::String (u8"  /  SAP: ") + (stats.sapListening ? juce::String (u8"監視中") : juce::String (u8"停止")),
        juce::dontSendNotification);

    // PTP 状態（Dante 稼働時は詳細 PtpStatus を優先、それ以外は AoipStats から表示）
    const bool ptpLocked = danteStatus.running ? danteStatus.ptp.locked : stats.ptpLocked;
    const int ptpVersion = danteStatus.running ? danteStatus.ptp.ptpVersion : stats.ptpVersion;
    const juce::String masterId = danteStatus.running && danteStatus.ptp.masterClockIdText.isNotEmpty()
                                      ? danteStatus.ptp.masterClockIdText
                                      : stats.ptpMasterId;
    const std::int32_t offsetPpb = danteStatus.running ? danteStatus.ptp.freqOffsetPpb : stats.ptpFreqOffsetPpb;
    const double offsetPpm = (double) offsetPpb / 1000.0;

    juce::String ptpVerText;
    if (ptpVersion == 1) ptpVerText = juce::String (u8"PTPv1");
    else if (ptpVersion == 2) ptpVerText = juce::String (u8"PTPv2");
    else ptpVerText = juce::String (u8"PTP 未検出");

    diagPtpStateLabel.setText (juce::String (u8"PTP: ")
                               + (ptpLocked ? juce::String (u8"Lock") : juce::String (u8"Free-run"))
                               + juce::String (u8" (") + ptpVerText + juce::String (u8")"),
                               juce::dontSendNotification);
    setLabelRoleIfChanged (diagPtpStateLabel,
                           ptpLocked ? theme::ColourId::ok : theme::ColourId::warn,
                           12.0f, true);

    diagPtpMasterLabel.setText (juce::String (u8"Master ID: ")
                                + (masterId.isNotEmpty() ? masterId : juce::String (u8"-")),
                                juce::dontSendNotification);

    const juce::String sign = (offsetPpb >= 0) ? juce::String (u8"+") : juce::String();
    diagPtpOffsetLabel.setText (juce::String (u8"周波数オフセット: ")
                                + sign + juce::String (offsetPpb) + juce::String (u8" ppb (")
                                + sign + juce::String (offsetPpm, 3) + juce::String (u8" ppm)"),
                                juce::dontSendNotification);

    // Dante ポート・フロー
    if (danteStatus.running)
    {
        diagDantePortsLabel.setText (juce::String (u8"ポート: ARC ") + juce::String (danteStatus.arcPort)
                                     + juce::String (u8" / CMC ") + juce::String (danteStatus.cmcPort)
                                     + juce::String (u8" / Flow ") + juce::String (danteStatus.flowsControlPort),
                                     juce::dontSendNotification);
        diagDanteFlowsLabel.setText (juce::String (u8"フロー: TX ") + juce::String (danteStatus.activeTxFlows)
                                     + juce::String (u8" / RX ") + juce::String (danteStatus.activeRxFlows)
                                     + (danteStatus.boundIp.isNotEmpty()
                                            ? (juce::String (u8"  (") + danteStatus.boundIp + juce::String (u8")"))
                                            : juce::String()),
                                     juce::dontSendNotification);
    }
    else
    {
        diagDantePortsLabel.setText (juce::String (u8"ポート: ARC - / CMC - / Flow -"),
                                     juce::dontSendNotification);
        diagDanteFlowsLabel.setText (juce::String (u8"フロー: TX 0 / RX 0"),
                                     juce::dontSendNotification);
    }

    // パケット統計
    diagTxStatsLabel.setText (juce::String (u8"TX 送信: ") + juce::String (stats.txPacketsSent)
                              + juce::String (u8"  |  アンダーラン: ") + juce::String (stats.txUnderruns),
                              juce::dontSendNotification);
    diagRxStatsLabel.setText (juce::String (u8"RX 受信: ") + juce::String (stats.rxPacketsReceived)
                              + juce::String (u8"  |  ロス: ") + juce::String (stats.rxPacketsLost),
                              juce::dontSendNotification);
    diagRxOrderLabel.setText (juce::String (u8"並び替え: ") + juce::String (stats.rxOutOfOrder)
                              + juce::String (u8"  |  ジッター充填: ") + juce::String (stats.jitterFillSamples)
                              + juce::String (u8" smp"),
                              juce::dontSendNotification);
    diagRxErrLabel.setText (juce::String (u8"RX アンダーラン: ") + juce::String (stats.rxUnderruns)
                            + juce::String (u8"  |  オーバーラン: ") + juce::String (stats.rxOverruns),
                            juce::dontSendNotification);

    // 最終エラー
    const juce::String lastErr = stats.lastError.isNotEmpty() ? stats.lastError : danteStatus.lastError;
    if (lastErr.isNotEmpty())
    {
        diagLastErrorLabel.setText (juce::String (u8"最終エラー: ") + lastErr, juce::dontSendNotification);
        setLabelRoleIfChanged (diagLastErrorLabel, theme::ColourId::danger, 12.0f, true);
    }
    else
    {
        diagLastErrorLabel.setText (juce::String (u8"最終エラー: (なし)"), juce::dontSendNotification);
        setLabelRoleIfChanged (diagLastErrorLabel, theme::ColourId::textDim, 12.0f, false);
    }

    // PTP portBindRestricted 警告表示
    if (danteStatus.ptp.portBindRestricted)
    {
        const juce::String msg = danteStatus.ptp.statusMessage.isNotEmpty()
                                     ? danteStatus.ptp.statusMessage
                                     : juce::String (u8"PTP ポート (319/320) をバインドできません。フリーラン動作中です。");
        diagPtpNoticeLabel.setText (juce::String (u8"⚠ ") + msg, juce::dontSendNotification);
        setLabelRoleIfChanged (diagPtpNoticeLabel, theme::ColourId::warn, 12.0f, true);
    }
    else if (danteStatus.ptp.statusMessage.isNotEmpty())
    {
        diagPtpNoticeLabel.setText (danteStatus.ptp.statusMessage, juce::dontSendNotification);
        setLabelRoleIfChanged (diagPtpNoticeLabel, theme::ColourId::textDim, 12.0f, false);
    }
    else
    {
        diagPtpNoticeLabel.setText (juce::String (u8"PTP ステータス: 正常"), juce::dontSendNotification);
        setLabelRoleIfChanged (diagPtpNoticeLabel, theme::ColourId::textDim, 12.0f, false);
    }

    // RX 購読一覧更新
    const int subRows = (danteStatus.running && ! danteStatus.rxSubscriptions.empty())
                            ? (int) danteStatus.rxSubscriptions.size()
                            : selectedChannelCount (danteRxChannelsCombo, 2);
    rxSubList.setSubscriptions (danteStatus.rxSubscriptions, subRows);

    repaint (statusBadgeBounds);
}

//==============================================================================
// ヘルパー
//==============================================================================

eeq::audio::AoipMode AoipDialogContent::selectedMode() const noexcept
{
    switch (modeCombo.getSelectedId())
    {
        case 2:  return eeq::audio::AoipMode::nativeDanteWithAes67;
        case 3:  return eeq::audio::AoipMode::aes67Only;
        default: return eeq::audio::AoipMode::nativeDante;
    }
}

int AoipDialogContent::selectedSampleRate() const noexcept
{
    return (sampleRateCombo.getSelectedId() == 96000) ? 96000 : 48000;
}

int AoipDialogContent::selectedLatencyMs() const noexcept
{
    const int id = latencyCombo.getSelectedId();
    if (id == 2 || id == 5 || id == 10)
        return id;
    return 5;
}

int AoipDialogContent::selectedChannelCount (const juce::ComboBox& combo, int fallback) const noexcept
{
    const int id = combo.getSelectedId();
    if (id == 2 || id == 4 || id == 8)
        return id;
    return fallback;
}

void AoipDialogContent::selectChannelCount (juce::ComboBox& combo, int count)
{
    combo.setSelectedId (clampChannelChoice (count), juce::dontSendNotification);
}

juce::String AoipDialogContent::formatSampleFormat (eeq::audio::AoipSampleFormat format)
{
    return format == eeq::audio::AoipSampleFormat::pcm16Be ? juce::String (u8"L16") : juce::String (u8"L24");
}

juce::String AoipDialogContent::formatSubscriptionStatus (
    const eeq::audio::DanteRxChannelStatus& status,
    theme::ColourId& colourOut)
{
    if (! status.subscribed)
    {
        colourOut = theme::ColourId::textDim;
        return juce::String (u8"[未購読]");
    }

    switch (status.status)
    {
        case eeq::audio::dante::SubscriptionStatus::ReceivingUnicast:
            colourOut = theme::ColourId::ok;
            return juce::String (u8"[受信中]");

        case eeq::audio::dante::SubscriptionStatus::ReceivingMulticast:
            colourOut = theme::ColourId::ok;
            return juce::String (u8"[受信中・MC]");

        case eeq::audio::dante::SubscriptionStatus::InProgress:
            colourOut = theme::ColourId::warn;
            return juce::String (u8"[接続中]");

        case eeq::audio::dante::SubscriptionStatus::TooManyTxFlows:
            colourOut = theme::ColourId::danger;
            return juce::String (u8"[TX上限]");

        case eeq::audio::dante::SubscriptionStatus::TxFail:
            colourOut = theme::ColourId::danger;
            return juce::String (u8"[TX失敗]");

        case eeq::audio::dante::SubscriptionStatus::Unresolved:
        default:
            colourOut = theme::ColourId::warn;
            return juce::String (u8"[未解決]");
    }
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
