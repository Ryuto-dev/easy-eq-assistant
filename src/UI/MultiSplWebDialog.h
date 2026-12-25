#pragma once

#include "Theme.h"
#include "Buttons.h"

#include "Core/JuceModules.h"
#include "DSP/MultiChannelSplMonitor.h"

#include <atomic>
#include <memory>
#include <vector>

namespace eeq::audio { class AudioEngine; }
namespace eeq::dsp  { class MultiChannelSplMonitor; }
namespace eeq::automation { class SplWebViewerServer; }

namespace eeq::ui
{

/** 多チャンネル SPL 監視・警報・PDF エクスポート＋読み取り専用 LAN SPL WebViewer ダイアログ（Issue #75 & #76） */
class MultiSplWebDialogContent final : public juce::Component,
                                       private juce::Timer
{
public:
    explicit MultiSplWebDialogContent (eeq::audio::AudioEngine& engine,
                                       eeq::dsp::MultiChannelSplMonitor& monitor,
                                       eeq::automation::SplWebViewerServer& webServer,
                                       juce::PropertiesFile* settings);
    ~MultiSplWebDialogContent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** モーダルダイアログとして表示する（約 780×660） */
    static void show (juce::Component* parent,
                      eeq::audio::AudioEngine& engine,
                      eeq::dsp::MultiChannelSplMonitor& monitor,
                      eeq::automation::SplWebViewerServer& webServer,
                      juce::PropertiesFile* settings);

private:
    // ==== UI 構築 ====
    void buildUpperSection (juce::Component& parent);
    void buildLowerSection (juce::Component& parent);
    void buildChannelRow (juce::Component& parent, int rowIndex);

    // ==== タイマー（10 Hz）====
    void timerCallback() override;

    // ==== イベントハンドラ ====
    void onApplySettings();
    void onResetAll();
    void onExportPdf();
    void onExportPdfCallback (bool success, const juce::String& message);

    void onRegenerateToken();
    void onStartStopWebViewer();
    void onCopyUrl();

    // ==== ヘルパー ====
    juce::String generateRandomToken() const;
    juce::String getPreferredBindIp() const;
    void refreshUrlDisplay();

    // ==== メンバ ====
    eeq::audio::AudioEngine& engine;
    eeq::dsp::MultiChannelSplMonitor& monitor;
    eeq::automation::SplWebViewerServer& webServer;
    juce::PropertiesFile* settings;

    // 上段: 多チャンネル SPL 監視
    std::unique_ptr<juce::Component> headerContainer;
    juce::OwnedArray<juce::Label> headerLabels;
    std::unique_ptr<juce::Viewport> channelViewport;
    std::unique_ptr<juce::Component> channelContainer;
    struct ChannelRowWidgets
    {
        juce::ToggleButton enabledToggle;
        juce::ComboBox inputChCombo;
        juce::TextEditor labelEdit;
        juce::TextEditor offsetEdit;
        juce::ComboBox weightingCombo;
        juce::ComboBox timeConstantCombo;
        juce::TextEditor alarmThresholdEdit;
        std::unique_ptr<juce::ProgressBar> levelBar;
        double levelProgress = 0.0; // ProgressBar の値を保持（寿命を ProgressBar より長くする）
        juce::Label currentLabel;
        juce::Label leq1mLabel;
        juce::Label leq15mLabel;
        juce::Label peakLabel;
        juce::Label alarmLabel;
    };
    juce::OwnedArray<ChannelRowWidgets> channelRows;

    juce::TextButton applyButton;
    juce::TextButton resetButton;
    juce::TextButton exportPdfButton;

    // 下段: WebViewer
    juce::TextEditor portEdit;
    juce::ComboBox bindAddrCombo;
    juce::TextEditor tokenEdit;
    juce::TextButton regenerateTokenButton;
    juce::TextButton startStopButton;
    juce::Label securityLabel;
    juce::Label urlLabel;
    juce::TextButton copyUrlButton;
    std::unique_ptr<juce::FileChooser> pdfFileChooser;

    // resized() で使うラベル（スタック上で生成・破棄されないようにメンバ化）
    juce::Label portLabel;
    juce::Label bindLabel;
    juce::Label tokenLabel;
    juce::Label urlTitleLabel;

    // 状態
    bool webViewerRunning = false;
    juce::String currentToken;
    int currentPort = 18765;
    juce::String currentBindAddr = "127.0.0.1";

    // 最後に「設定適用」したチャンネル設定（リセット時に monitor をこの状態へ戻す）
    std::vector<eeq::dsp::MultiSplChannelConfig> appliedConfigs;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MultiSplWebDialogContent)
};

} // namespace eeq::ui