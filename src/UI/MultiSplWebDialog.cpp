#include "MultiSplWebDialog.h"
#include "Audio/AudioEngine.h"
#include "DSP/MultiChannelSplMonitor.h"
#include "Automation/SplWebViewerServer.h"

#include <random>
#include <sstream>
#include <iomanip>

namespace eeq::ui
{

// ============================================================================
// MultiSplWebDialogContent
// ============================================================================

MultiSplWebDialogContent::MultiSplWebDialogContent (eeq::audio::AudioEngine& e,
                                                    eeq::dsp::MultiChannelSplMonitor& m,
                                                    eeq::automation::SplWebViewerServer& w,
                                                    juce::PropertiesFile* s)
    : engine (e)
    , monitor (m)
    , webServer (w)
    , settings (s)
{
    setSize (780, 660);
    setOpaque (true);

    buildUpperSection (*this);
    buildLowerSection (*this);

    // 設定からトークンを読み込み
    if (settings != nullptr)
    {
        currentToken = settings->getValue ("splWebViewerToken", juce::String());
        currentPort  = settings->getIntValue ("splWebViewerPort", 18765);
        currentBindAddr = settings->getValue ("splWebViewerBindAddr", juce::String ("127.0.0.1"));

        if (currentToken.isEmpty())
            currentToken = generateRandomToken();

        tokenEdit.setText (currentToken);
        portEdit.setText (juce::String (currentPort));

        int bindIdx = (currentBindAddr == "0.0.0.0") ? 1 : 0;
        bindAddrCombo.setSelectedItemIndex (bindIdx, juce::dontSendNotification);
    }
    else
    {
        currentToken = generateRandomToken();
        tokenEdit.setText (currentToken);
        portEdit.setText (juce::String (currentPort));
    }

    refreshUrlDisplay();

    // 10 Hz タイマー開始
    startTimerHz (10);
}

MultiSplWebDialogContent::~MultiSplWebDialogContent()
{
    stopTimer();
}

void MultiSplWebDialogContent::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));
}

void MultiSplWebDialogContent::resized()
{
    auto area = getLocalBounds().reduced (12);

    // 上段（SPL 監視）を上 60% 程度、下段（WebViewer）を下 40% 程度に分割
    const int upperHeight = juce::roundToInt (getHeight() * 0.6f);
    auto upperArea = area.removeFromTop (upperHeight);
    auto lowerArea = area;

    // 上段レイアウト
    if (headerContainer != nullptr)
        headerContainer->setBounds (upperArea.removeFromTop (28));

    if (channelViewport != nullptr)
    {
        channelViewport->setBounds (upperArea.removeFromTop (upperArea.getHeight() - 50));
    }

    // ボタン行
    auto buttonRow = upperArea;
    const int btnW = 130;
    const int gap = 8;
    applyButton.setBounds (buttonRow.removeFromLeft (btnW).reduced (0, 4));
    resetButton.setBounds (buttonRow.removeFromLeft (btnW + gap).reduced (0, 4));
    exportPdfButton.setBounds (buttonRow.removeFromLeft (btnW + gap).reduced (0, 4));

    // 下段レイアウト
    const int labelW = 110;
    const int ctrlH = 26;
    const int vGap = 6;

    securityLabel.setBounds (lowerArea.removeFromTop (20));
    lowerArea.removeFromTop (4);

    auto row = lowerArea.removeFromTop (ctrlH);
    {
        portLabel.setText (juce::String (u8"ポート"), juce::dontSendNotification);
        portLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (portLabel, 12.0f, false);
        addAndMakeVisible (portLabel);
        portEdit.setBounds (row.removeFromLeft (100).reduced (0, 2));
    }

    row = lowerArea.removeFromTop (ctrlH + vGap);
    {
        bindLabel.setText (juce::String (u8"バインド"), juce::dontSendNotification);
        bindLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (bindLabel, 12.0f, false);
        addAndMakeVisible (bindLabel);
        bindAddrCombo.setBounds (row.removeFromLeft (160).reduced (0, 2));
    }

    row = lowerArea.removeFromTop (ctrlH + vGap);
    {
        tokenLabel.setText (juce::String (u8"アクセストークン"), juce::dontSendNotification);
        tokenLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tokenLabel, 12.0f, false);
        addAndMakeVisible (tokenLabel);
        tokenEdit.setBounds (row.removeFromLeft (260).reduced (0, 2));
        regenerateTokenButton.setBounds (row.removeFromLeft (100 + gap).reduced (0, 2));
    }

    row = lowerArea.removeFromTop (ctrlH + vGap);
    {
        startStopButton.setBounds (row.removeFromLeft (120).reduced (0, 2));
    }

    row = lowerArea.removeFromTop (ctrlH + vGap);
    {
        urlTitleLabel.setText (juce::String (u8"URL"), juce::dontSendNotification);
        urlTitleLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (urlTitleLabel, 12.0f, false);
        addAndMakeVisible (urlTitleLabel);
        urlLabel.setBounds (row.removeFromLeft (400).reduced (0, 2));
        copyUrlButton.setBounds (row.removeFromLeft (100 + gap).reduced (0, 2));
    }
}

// ============================================================================
// UI 構築
// ============================================================================

void MultiSplWebDialogContent::buildUpperSection (juce::Component& parent)
{
    // ヘッダー行
    auto headerArea = juce::Rectangle<int> (0, 0, 740, 28);
    const float colWidths[8] = { 60.0f, 50.0f, 80.0f, 120.0f, 60.0f, 70.0f, 80.0f, 80.0f };
    const char8_t* headers[8] = { u8"有効", u8"入力ch", u8"ラベル", u8"校正(dB)", u8"重み", u8"時定数", u8"警報(dB)", u8"状態" };

    headerContainer = std::make_unique<juce::Component>();
    headerContainer->setBounds (headerArea);
    headerLabels.clear();
    {
        auto r = headerContainer->getLocalBounds();
        for (int c = 0; c < 8; ++c)
        {
            auto* l = headerLabels.add (new juce::Label());
            l->setText (juce::String (headers[c]), juce::dontSendNotification);
            l->setBounds (r.removeFromLeft (juce::roundToInt (colWidths[c])));
            styleLabelWithColour (*l, theme::ColourId::textDim, 11.0f, true);
            headerContainer->addAndMakeVisible (l);
        }
    }
    parent.addAndMakeVisible (headerContainer.get());

    // チャンネル行コンテナ（Viewport 内）
    channelContainer = std::make_unique<juce::Component>();
    channelContainer->setBounds (0, 30, 740, 8 * 34);

    for (int i = 0; i < eeq::dsp::MultiChannelSplMonitor::maxChannels; ++i)
        buildChannelRow (*channelContainer, i);

    parent.addAndMakeVisible (channelContainer.get());

    // Viewport
    channelViewport = std::make_unique<juce::Viewport>();
    channelViewport->setViewedComponent (channelContainer.get(), false);
    channelViewport->setScrollBarsShown (true, false);
    channelViewport->setBounds (0, 30, 740, 8 * 34);
    parent.addAndMakeVisible (channelViewport.get());

    // ボタン
    applyButton.setButtonText (juce::String (u8"設定適用"));
    styleAccentButton (applyButton);
    applyButton.onClick = [this] { onApplySettings(); };
    parent.addAndMakeVisible (applyButton);

    resetButton.setButtonText (juce::String (u8"リセット"));
    styleButton (resetButton);
    resetButton.onClick = [this] { onResetAll(); };
    parent.addAndMakeVisible (resetButton);

    exportPdfButton.setButtonText (juce::String (u8"PDF エクスポート..."));
    styleButton (exportPdfButton);
    exportPdfButton.onClick = [this] { onExportPdf(); };
    parent.addAndMakeVisible (exportPdfButton);
}

void MultiSplWebDialogContent::buildChannelRow (juce::Component& parent, int rowIndex)
{
    ChannelRowWidgets* w = new ChannelRowWidgets();
    channelRows.add (w);

    const int y = rowIndex * 34;
    const int rowHeight = 30;
    auto rowArea = juce::Rectangle<int> (0, y, 740, rowHeight);

    const float colWidths[8] = { 60.0f, 50.0f, 80.0f, 120.0f, 60.0f, 70.0f, 80.0f, 80.0f };
    auto r = rowArea;

    // 0: 有効トグル
    w->enabledToggle.setButtonText (juce::String());
    styleToggle (w->enabledToggle);
    w->enabledToggle.setBounds (r.removeFromLeft (juce::roundToInt (colWidths[0])).reduced (4, 4));
    w->enabledToggle.onClick = [this, rowIndex] { updateChannelRow (rowIndex); };
    parent.addAndMakeVisible (w->enabledToggle);

    // 1: 入力 ch (1..16)
    for (int ch = 1; ch <= 16; ++ch)
        w->inputChCombo.addItem (juce::String (ch), ch); // ID は 1 以上
    w->inputChCombo.setSelectedItemIndex (rowIndex, juce::dontSendNotification);
    styleCombo (w->inputChCombo);
    w->inputChCombo.setBounds (r.removeFromLeft (juce::roundToInt (colWidths[1])).reduced (2, 2));
    parent.addAndMakeVisible (w->inputChCombo);

    // 2: ラベル
    w->labelEdit.setText (juce::String (u8"CH ") + juce::String (rowIndex + 1));
    styleTextEditor (w->labelEdit);
    w->labelEdit.setBounds (r.removeFromLeft (juce::roundToInt (colWidths[2])).reduced (2, 2));
    parent.addAndMakeVisible (w->labelEdit);

    // 3: 校正オフセット dB
    w->offsetEdit.setText (juce::String (u8"0.0"));
    styleTextEditor (w->offsetEdit);
    w->offsetEdit.setBounds (r.removeFromLeft (juce::roundToInt (colWidths[3])).reduced (2, 2));
    parent.addAndMakeVisible (w->offsetEdit);

    // 4: 重み付け (A/C/Z)
    w->weightingCombo.addItem (juce::String (u8"A"), 1); // ID 1 以上
    w->weightingCombo.addItem (juce::String (u8"C"), 2);
    w->weightingCombo.addItem (juce::String (u8"Z"), 3);
    w->weightingCombo.setSelectedItemIndex (0, juce::dontSendNotification);
    styleCombo (w->weightingCombo);
    w->weightingCombo.setBounds (r.removeFromLeft (juce::roundToInt (colWidths[4])).reduced (2, 2));
    parent.addAndMakeVisible (w->weightingCombo);

    // 5: 時定数
    w->timeConstantCombo.addItem (juce::String (u8"Slow"), 1); // ID 1 以上
    w->timeConstantCombo.addItem (juce::String (u8"Fast"), 2);
    w->timeConstantCombo.setSelectedItemIndex (0, juce::dontSendNotification);
    styleCombo (w->timeConstantCombo);
    w->timeConstantCombo.setBounds (r.removeFromLeft (juce::roundToInt (colWidths[5])).reduced (2, 2));
    parent.addAndMakeVisible (w->timeConstantCombo);

    // 6: 警報しきい値 dB
    w->alarmThresholdEdit.setText (juce::String (u8"100.0"));
    styleTextEditor (w->alarmThresholdEdit);
    w->alarmThresholdEdit.setBounds (r.removeFromLeft (juce::roundToInt (colWidths[6])).reduced (2, 2));
    parent.addAndMakeVisible (w->alarmThresholdEdit);

    // 7: 状態（リアルタイムバー＋数値＋アラーム表示）
    w->levelBar = std::make_unique<juce::ProgressBar> (w->levelProgress);
    w->levelBar->setPercentageDisplay (false);
    w->levelBar->setBounds (r.removeFromLeft (juce::roundToInt (colWidths[7])).reduced (2, 6));
    parent.addAndMakeVisible (w->levelBar.get());

    // 数値ラベル（ツールチップやオーバーレイで表示するため、一旦非表示にして後で更新）
    w->currentLabel.setText (juce::String (u8"-"), juce::dontSendNotification);
    styleLabel (w->currentLabel, 9.0f, true);
    w->leq1mLabel.setText (juce::String (u8"-"), juce::dontSendNotification);
    styleLabel (w->leq1mLabel, 9.0f, true);
    w->leq15mLabel.setText (juce::String (u8"-"), juce::dontSendNotification);
    styleLabel (w->leq15mLabel, 9.0f, true);
    w->peakLabel.setText (juce::String (u8"-"), juce::dontSendNotification);
    styleLabel (w->peakLabel, 9.0f, true);
    w->alarmLabel.setText (juce::String (u8"OK"), juce::dontSendNotification);
    styleLabelWithColour (w->alarmLabel, theme::ColourId::ok, 9.0f, true);

    // コンテナの高さを調整
    if (y + rowHeight > parent.getHeight())
        parent.setSize (parent.getWidth(), y + rowHeight + 10);
}

void MultiSplWebDialogContent::updateChannelRow (int rowIndex)
{
    if (rowIndex < 0 || rowIndex >= channelRows.size())
        return;

    // monitor.configure() は Apply ボタンで呼ばれるため、ここでは即時反映しない
    // （必要なら各ウィジェットの値を読んで即時適用することも可能）
}

void MultiSplWebDialogContent::buildLowerSection (juce::Component& parent)
{
    // セキュリティ注記ラベル
    securityLabel.setText (juce::String (u8"既定 OFF・GET 専用・認証トークン必須（読み取り専用）"), juce::dontSendNotification);
    styleLabelWithColour (securityLabel, theme::ColourId::warn, 12.0f, false);
    parent.addAndMakeVisible (securityLabel);

    // ポート入力
    portEdit.setText (juce::String (currentPort));
    styleTextEditor (portEdit);
    setPlaceholderText (portEdit, juce::String (u8"18765"));
    parent.addAndMakeVisible (portEdit);

    // バインドアドレス選択
    bindAddrCombo.addItem (juce::String (u8"127.0.0.1 (ローカル)"), 1); // ID 1 以上
    bindAddrCombo.addItem (juce::String (u8"0.0.0.0 (LAN 公開)"), 2);
    styleCombo (bindAddrCombo);
    parent.addAndMakeVisible (bindAddrCombo);

    // アクセストークン入力
    tokenEdit.setText (currentToken);
    styleTextEditor (tokenEdit);
    tokenEdit.setInputRestrictions (0, juce::String ("0123456789abcdefABCDEF"));
    setPlaceholderText (tokenEdit, juce::String (u8"空なら自動生成"));
    parent.addAndMakeVisible (tokenEdit);

    // トークン再生成ボタン
    regenerateTokenButton.setButtonText (juce::String (u8"トークン再生成"));
    styleButton (regenerateTokenButton);
    regenerateTokenButton.onClick = [this] { onRegenerateToken(); };
    parent.addAndMakeVisible (regenerateTokenButton);

    // 開始/停止トグルボタン
    startStopButton.setButtonText (juce::String (u8"開始"));
    startStopButton.setClickingTogglesState (true);
    startStopButton.setToggleState (false, juce::dontSendNotification);
    styleAccentButton (startStopButton);
    startStopButton.onClick = [this] { onStartStopWebViewer(); };
    parent.addAndMakeVisible (startStopButton);

    // URL 表示
    urlLabel.setText (juce::String (u8"停止中"), juce::dontSendNotification);
    styleLabelWithColour (urlLabel, theme::ColourId::textDim, 12.0f, false);
    parent.addAndMakeVisible (urlLabel);

    // URL コピーボタン
    copyUrlButton.setButtonText (juce::String (u8"URL コピー"));
    styleButton (copyUrlButton);
    copyUrlButton.onClick = [this] { onCopyUrl(); };
    parent.addAndMakeVisible (copyUrlButton);
}

// ============================================================================
// タイマー（10 Hz）
// ============================================================================

void MultiSplWebDialogContent::timerCallback()
{
    // 上段: SPL 監視値の更新
    const auto statuses = monitor.snapshotAll();

    for (size_t i = 0; i < statuses.size() && i < (size_t) channelRows.size(); ++i)
    {
        auto& w = *channelRows[i];
        const auto& s = statuses[i];

        // プログレスバー更新（0.0..1.0 に正規化）
        double currentDb = 0.0;
        if (s.spl.hasSignal)
            currentDb = juce::jlimit (0.0, 140.0, s.spl.currentDb);
        w.levelProgress = currentDb / 140.0; // 0.0..1.0 に正規化

        // 数値更新（ツールチップ用）
        const auto fmt = [&] (double v) -> juce::String
        {
            return (s.spl.hasSignal && v > -200.0) ? juce::String (v, 1) : juce::String (u8"-");
        };
        w.currentLabel.setText (juce::String (u8"Cur: ") + fmt (s.spl.currentDb), juce::dontSendNotification);
        w.leq1mLabel.setText (juce::String (u8"Leq1m: ") + fmt (s.spl.leq1minDb), juce::dontSendNotification);
        w.leq15mLabel.setText (juce::String (u8"Leq15m: ") + fmt (s.spl.leq15minDb), juce::dontSendNotification);
        w.peakLabel.setText (juce::String (u8"Peak: ") + fmt (s.spl.peakDb), juce::dontSendNotification);

        // アラーム状態
        bool alarmed = false;
        for (bool a : s.alarmActive)
            alarmed = alarmed || a;

        if (alarmed)
        {
            w.alarmLabel.setText (juce::String (u8"ALARM"), juce::dontSendNotification);
            styleLabelWithColour (w.alarmLabel, theme::ColourId::danger, 9.0f, true);
        }
        else
        {
            w.alarmLabel.setText (juce::String (u8"OK"), juce::dontSendNotification);
            styleLabelWithColour (w.alarmLabel, theme::ColourId::ok, 9.0f, true);
        }
    }

    // 下段: WebViewer 稼働中なら URL 表示を更新
    if (webViewerRunning && webServer.isRunning())
    {
        refreshUrlDisplay();
    }
    else if (webViewerRunning && !webServer.isRunning())
    {
        // サーバーが予期せず停止した
        webViewerRunning = false;
        startStopButton.setToggleState (false, juce::dontSendNotification);
        startStopButton.setButtonText (juce::String (u8"開始"));
        urlLabel.setText (juce::String (u8"停止中（サーバー異常停止）"), juce::dontSendNotification);
        styleLabelWithColour (urlLabel, theme::ColourId::danger, 12.0f, false);
    }
}

// ============================================================================
// イベントハンドラ
// ============================================================================

void MultiSplWebDialogContent::onApplySettings()
{
    std::vector<eeq::dsp::MultiSplChannelConfig> configs;
    configs.reserve (channelRows.size());

    for (int i = 0; i < channelRows.size(); ++i)
    {
        const auto& w = *channelRows[i];
        eeq::dsp::MultiSplChannelConfig cfg;

        cfg.enabled = w.enabledToggle.getToggleState();
        cfg.inputChannel = w.inputChCombo.getSelectedItemIndex(); // 0-based
        cfg.label = w.labelEdit.getText().trim();

        const double offset = w.offsetEdit.getText().getDoubleValue();
        cfg.calibrationOffsetDb = std::isfinite (offset) ? offset : 0.0;

        // 重み付け
        switch (w.weightingCombo.getSelectedItemIndex())
        {
            case 0: cfg.weighting = eeq::dsp::RtaSplAnalyzer::Weighting::aWeighted; break;
            case 1: cfg.weighting = eeq::dsp::RtaSplAnalyzer::Weighting::cWeighted; break;
            case 2: cfg.weighting = eeq::dsp::RtaSplAnalyzer::Weighting::zWeighted; break;
            default: cfg.weighting = eeq::dsp::RtaSplAnalyzer::Weighting::aWeighted; break;
        }

        // 時定数
        switch (w.timeConstantCombo.getSelectedItemIndex())
        {
            case 0: cfg.timeConstant = eeq::dsp::RtaSplAnalyzer::TimeConstant::slow; break;
            case 1: cfg.timeConstant = eeq::dsp::RtaSplAnalyzer::TimeConstant::fast; break;
            default: cfg.timeConstant = eeq::dsp::RtaSplAnalyzer::TimeConstant::slow; break;
        }

        // 警報ルール
        const double threshold = w.alarmThresholdEdit.getText().getDoubleValue();
        if (std::isfinite (threshold) && threshold > -200.0)
        {
            eeq::dsp::SplAlarmRule rule;
            rule.metric = eeq::dsp::SplAlarmRule::Metric::current;
            rule.thresholdDb = threshold;
            rule.releaseDb = threshold - 3.0; // ヒステリシス解除値 = threshold - 3.0
            rule.colour = juce::Colours::red;
            rule.enabled = true;
            cfg.alarms.push_back (rule);
        }

        configs.push_back (std::move (cfg));
    }

    monitor.configure (engine.getCurrentSampleRate(), configs);
}

void MultiSplWebDialogContent::onResetAll()
{
    // UI を初期値に戻し、monitor.configure() で履歴・警報ラッチを含めて再初期化する
    for (int i = 0; i < channelRows.size(); ++i)
    {
        auto& w = *channelRows[i];
        w.enabledToggle.setToggleState (true, juce::dontSendNotification);
        w.inputChCombo.setSelectedItemIndex (i, juce::dontSendNotification);
        w.labelEdit.setText (juce::String (u8"CH ") + juce::String (i + 1));
        w.offsetEdit.setText (juce::String (u8"0.0"));
        w.weightingCombo.setSelectedItemIndex (0, juce::dontSendNotification);
        w.timeConstantCombo.setSelectedItemIndex (0, juce::dontSendNotification);
        w.alarmThresholdEdit.setText (juce::String (u8"100.0"));
    }

    onApplySettings();
}

void MultiSplWebDialogContent::onExportPdf()
{
    pdfFileChooser = std::make_unique<juce::FileChooser> (
        juce::String (u8"PDF レポートを保存"),
        juce::File::getSpecialLocation (juce::File::userDesktopDirectory),
        juce::String ("*.pdf"));

    auto safeThis = juce::Component::SafePointer<MultiSplWebDialogContent> (this);
    pdfFileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis] (const juce::FileChooser& fc)
        {
            if (safeThis == nullptr)
                return;

            const auto file = fc.getResult();
            if (file == juce::File())
                return;

            // バックグラウンドで PDF 生成（簡易版：同期的に生成してコールバックで結果通知）
            const juce::String result = safeThis->monitor.exportPdfReport (file);
            const bool success = result.isEmpty();
            const juce::String message = success ? juce::String (u8"PDF を保存しました") : juce::String (u8"エラー: ") + result;

            // UI スレッドで結果表示
            juce::MessageManager::callAsync ([safeThis, success, message]
            {
                if (safeThis != nullptr)
                    safeThis->onExportPdfCallback (success, message);
            });
        });
}

void MultiSplWebDialogContent::onExportPdfCallback (bool success, const juce::String& message)
{
    if (success)
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
            juce::String (u8"完了"), message);
    }
    else
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            juce::String (u8"エラー"), message);
    }
}

void MultiSplWebDialogContent::onRegenerateToken()
{
    currentToken = generateRandomToken();
    tokenEdit.setText (currentToken);

    if (settings != nullptr)
        settings->setValue ("splWebViewerToken", currentToken);

    refreshUrlDisplay();
}

void MultiSplWebDialogContent::onStartStopWebViewer()
{
    if (! webViewerRunning)
    {
        // 開始
        currentToken = tokenEdit.getText().trim();
        if (currentToken.isEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                juce::String (u8"エラー"), juce::String (u8"アクセストークンが空です。トークンを入力するか「トークン再生成」を押してください。"));
            startStopButton.setToggleState (false, juce::dontSendNotification);
            return;
        }

        const int port = portEdit.getText().getIntValue();
        currentPort = port > 0 ? port : 18765;
        portEdit.setText (juce::String (currentPort));

        const int bindIdx = bindAddrCombo.getSelectedItemIndex();
        currentBindAddr = (bindIdx == 1) ? juce::String ("0.0.0.0") : juce::String ("127.0.0.1");

        // SnapshotProvider: ダイアログが閉じても安全なよう MainComponent 寿命の monitor / engine を参照する
        auto* monitorPtr = &monitor;
        auto* enginePtr = &engine;
        auto provider = [monitorPtr, enginePtr]() -> juce::var
        {
            const auto json = monitorPtr->toSummaryJson();
            if (auto* obj = json.getDynamicObject())
            {
                auto* channels = obj->getProperty ("channels").getArray();
                if (channels == nullptr || channels->size() == 0)
                {
                    // フォールバック: engine.getSplAnalyzer() の現在値
                    eeq::dsp::RtaSplAnalyzer::SplSnapshot snap;
                    enginePtr->getSplAnalyzer().copySpl (snap);

                    auto* chObj = new juce::DynamicObject();
                    chObj->setProperty ("label", juce::String (u8"Meas"));
                    chObj->setProperty ("inputChannel", 0);
                    chObj->setProperty ("hasSignal", snap.hasSignal);
                    chObj->setProperty ("currentDb", snap.currentDb);
                    chObj->setProperty ("leq1minDb", snap.leq1minDb);
                    chObj->setProperty ("leq15minDb", snap.leq15minDb);
                    chObj->setProperty ("leqSessionDb", snap.leqSessionDb);
                    chObj->setProperty ("peakDb", snap.peakDb);
                    chObj->setProperty ("cMinusADb", snap.cMinusADb);
                    chObj->setProperty ("l10Db", snap.l10Db);
                    chObj->setProperty ("l50Db", snap.l50Db);
                    chObj->setProperty ("l90Db", snap.l90Db);
                    chObj->setProperty ("oshaDosePercent", snap.oshaDosePercent);
                    chObj->setProperty ("nioshDosePercent", snap.nioshDosePercent);
                    chObj->setProperty ("alarmActive", false);
                    chObj->setProperty ("historyDb", juce::var (juce::Array<juce::var>()));

                    juce::Array<juce::var> chArr;
                    chArr.add (juce::var (chObj));
                    obj->setProperty ("channels", chArr);
                }
            }
            return json;
        };

        const int boundPort = webServer.start (currentPort, provider, currentToken, currentBindAddr);
        if (boundPort > 0)
        {
            webViewerRunning = true;
            startStopButton.setButtonText (juce::String (u8"停止"));
            startStopButton.setToggleState (true, juce::dontSendNotification);

            if (settings != nullptr)
            {
                settings->setValue ("splWebViewerPort", currentPort);
                settings->setValue ("splWebViewerBindAddr", currentBindAddr);
                settings->setValue ("splWebViewerToken", currentToken);
            }

            refreshUrlDisplay();
        }
        else
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                juce::String (u8"エラー"), juce::String (u8"WebViewer の開始に失敗しました（ポートが使用中の可能性があります）。"));
            startStopButton.setToggleState (false, juce::dontSendNotification);
        }
    }
    else
    {
        // 停止
        webServer.stop();
        webViewerRunning = false;
        startStopButton.setButtonText (juce::String (u8"開始"));
        startStopButton.setToggleState (false, juce::dontSendNotification);
        urlLabel.setText (juce::String (u8"停止中"), juce::dontSendNotification);
        styleLabelWithColour (urlLabel, theme::ColourId::textDim, 12.0f, false);
    }
}

void MultiSplWebDialogContent::onCopyUrl()
{
    const juce::String url = urlLabel.getText();
    if (url.isNotEmpty() && url != juce::String (u8"停止中") && ! url.contains (juce::String (u8"異常")))
    {
        juce::SystemClipboard::copyTextToClipboard (url);
        // 簡易フィードバック
        copyUrlButton.setButtonText (juce::String (u8"コピー済み"));
        auto safeThis = juce::Component::SafePointer<MultiSplWebDialogContent> (this);
        juce::Timer::callAfterDelay (1500, [safeThis]()
        {
            if (safeThis != nullptr)
                safeThis->copyUrlButton.setButtonText (juce::String (u8"URL コピー"));
        });
    }
}

// ============================================================================
// ヘルパー
// ============================================================================

juce::String MultiSplWebDialogContent::generateRandomToken() const
{
    static std::random_device rd;
    static std::mt19937 gen (rd());
    static std::uniform_int_distribution<> dis (0, 15);

    std::ostringstream oss;
    for (int i = 0; i < 16; ++i)
    {
        oss << std::hex << dis (gen);
    }
    return juce::String (oss.str().c_str());
}

juce::String MultiSplWebDialogContent::getPreferredBindIp() const
{
    const auto addresses = juce::IPAddress::getAllAddresses (false);
    for (const auto& addr : addresses)
    {
        if (! addr.isIPv6 && ! addr.isNull() && addr != juce::IPAddress::local())
            return addr.toString();
    }
    return juce::String ("127.0.0.1");
}

void MultiSplWebDialogContent::refreshUrlDisplay()
{
    if (! webViewerRunning || ! webServer.isRunning())
    {
        urlLabel.setText (juce::String (u8"停止中"), juce::dontSendNotification);
        styleLabelWithColour (urlLabel, theme::ColourId::textDim, 12.0f, false);
        return;
    }

    juce::String displayIp = currentBindAddr;
    if (currentBindAddr == "0.0.0.0")
        displayIp = getPreferredBindIp();

    const juce::String url = juce::String ("http://") + displayIp + ":" + juce::String (webServer.getPort())
                           + "/?token=" + currentToken;
    urlLabel.setText (url, juce::dontSendNotification);
    styleLabel (urlLabel, 12.0f, false);
}

// ============================================================================
// 静的 show()
// ============================================================================

void MultiSplWebDialogContent::show (juce::Component* parent,
                                     eeq::audio::AudioEngine& engine,
                                     eeq::dsp::MultiChannelSplMonitor& monitor,
                                     eeq::automation::SplWebViewerServer& webServer,
                                     juce::PropertiesFile* settings)
{
    auto* content = new MultiSplWebDialogContent (engine, monitor, webServer, settings);
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned (content);
    opts.dialogTitle = juce::String (u8"多チャンネル SPL 監視 / WebViewer");
    opts.dialogBackgroundColour = theme::get (theme::ColourId::windowBackground);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = true;
    opts.componentToCentreAround = parent;
    opts.launchAsync();
}

} // namespace eeq::ui