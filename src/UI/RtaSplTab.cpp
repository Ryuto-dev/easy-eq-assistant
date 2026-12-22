#include "RtaSplTab.h"

#include "../Core/Log.h"
#include "../Core/GainHeadroom.h"
#include "../Core/SplCalibrationStore.h"
#include "../Core/Utilities.h"
#include "Buttons.h"
#include "Strings.h"
#include "Theme.h"

namespace eeq::ui
{

namespace
{
constexpr const char* settingsWeightingKey = "splWeightingId";
constexpr const char* settingsTimeConstantKey = "splTimeConstantId2"; // 2026-11: 0.5 s を既定にしたので鍵を変えた
constexpr const char* settingsBandsKey = "rtaBandsId";
constexpr const char* settingsAvgTimeKey = "rtaAvgTimeId";
constexpr const char* settingsTargetSplKey = "gainAssistTargetSpl";
constexpr const char* settingsShowSplKey = "gainAssistShowSpl";
constexpr const char* settingsFloorKey = "splNoiseFloorDb";
constexpr const char* settingsFloorCentersKey = "splNoiseFloorCenters";

// 校正信号の開始/停止ボタンの文言。選択中の信号が 1kHz トーンや広帯域ピンクのときでも
// 「ピンクノイズ開始」と出ると誤解を招くため、信号の種類に依らない文言にする
const juce::String calibrationSoundStartText { u8"校正音を出す" };
const juce::String calibrationSoundStopText { u8"校正音を止める" };

// 時定数コンボの ID と解析器の enum の対応（ID は保存設定と互換維持: W7-1）
eeq::dsp::RtaSplAnalyzer::TimeConstant timeConstantForId (int id) noexcept
{
    using TC = eeq::dsp::RtaSplAnalyzer::TimeConstant;

    switch (id)
    {
        case 1: return TC::fast;
        case 2: return TC::slow;
        case 3: return TC::medium;
        case 4: return TC::avg2s;
        case 5: return TC::avg3s;
        case 6: return TC::avg5s;
        case 7: return TC::avg10s;
        case 8: return TC::avg30s;
        default: break;
    }

    return TC::medium;
}

juce::StringArray makeAvgTimeItems()
{
    return { "0.2 s", "0.5 s", "1 s", "2 s", "5 s", "10 s", "30 s" };
}

double avgTimeSecondsForId (int id)
{
    static const double values[] = { 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0 };
    return (id >= 1 && id <= 7) ? values[id - 1] : 1.0;
}

// 校正済みのときの表示（P-3）。入力デバイス名・オフセット・校正日時・再校正注意をまとめて出す。
juce::String calibrationSummaryText (double offsetDb, const juce::String& savedAt, const juce::String& inputDeviceName)
{
    juce::String text = juce::String (u8"前回校正");
    if (inputDeviceName.isNotEmpty())
        text << juce::String (u8"（") << inputDeviceName << juce::String (u8"）");
    text << ": "
         << (offsetDb > 0.0 ? juce::String ("+") : juce::String())
         << juce::String (offsetDb, 1) << juce::String (u8" dB");

    if (savedAt.isNotEmpty())
        text << juce::String (u8"（") << savedAt << juce::String (u8"）");

    text << juce::String (u8"※ゲイン・機器変更時は再校正");
    return text;
}
} // namespace

RtaSplTab::RtaSplTab (UiContext& context)
    : ctx (context)
{
    // ---- RTA設定 ----
    bandsTitle.setText (strings::rtaBandsLabel, juce::dontSendNotification);
    styleLabel (bandsTitle);
    addAndMakeVisible (bandsTitle);

    bandsCombo.addItem ("1/3 oct", 1);
    bandsCombo.addItem ("1/6 oct", 2);
    bandsCombo.addItem ("1/12 oct", 3);
    styleCombo (bandsCombo);
    addAndMakeVisible (bandsCombo);

    avgTimeTitle.setText (strings::rtaAvgTimeLabel, juce::dontSendNotification);
    styleLabel (avgTimeTitle);
    addAndMakeVisible (avgTimeTitle);

    for (const auto& item : makeAvgTimeItems())
        avgTimeCombo.addItem (item, avgTimeCombo.getNumItems() + 1);

    styleCombo (avgTimeCombo);
    addAndMakeVisible (avgTimeCombo);

    styleButton (peakHoldResetButton);
    peakHoldResetButton.setButtonText (strings::rtaPeakHoldButton);
    peakHoldResetButton.onClick = [this] { ctx.engine.getSplAnalyzer().resetPeakHold(); };
    addAndMakeVisible (peakHoldResetButton);

    styleButton (splResetButton);
    splResetButton.setButtonText (strings::splResetButton);
    splResetButton.onClick = [this] { ctx.engine.getSplAnalyzer().resetSpl(); };
    addAndMakeVisible (splResetButton);

    // 右カラムのスクロールコンテナ
    rightContent.paintCards = [this] (juce::Graphics& g)
    {
        for (const auto& card : rightCardRects)
        {
            g.setColour (theme::get (theme::ColourId::raised));
            g.fillRoundedRectangle (card.toFloat(), 10.0f);
            g.setColour (theme::get (theme::ColourId::controlOutline));
            g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 10.0f, 1.0f);
        }
    };
    rightViewport.setViewedComponent (&rightContent, false);
    rightViewport.setScrollBarsShown (true, false);
    rightViewport.setScrollBarThickness (8);
    addAndMakeVisible (rightViewport);

    // ---- SPL ----
    splTitle.setText (strings::splSection, juce::dontSendNotification);
    styleLabel (splTitle, 13.0f, false);
    rightContent.addAndMakeVisible (splTitle);

    splValueLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::text));
    splValueLabel.setFont (juce::Font (juce::FontOptions (34.0f, juce::Font::bold)));
    rightContent.addAndMakeVisible (splValueLabel);

    leqLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::text));
    rightContent.addAndMakeVisible (leqLabel);
    peakLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    rightContent.addAndMakeVisible (peakLabel);

    weightingCombo.addItem ("Z", 1);
    weightingCombo.addItem ("C", 2);
    weightingCombo.addItem ("A", 3);
    weightingCombo.setSelectedId (3, juce::dontSendNotification); // 既定 A（仕様 3.4）
    styleCombo (weightingCombo);
    rightContent.addAndMakeVisible (weightingCombo);

    timeConstantCombo.addItem (strings::splFast, 1);
    timeConstantCombo.addItem (strings::splSlow, 2);
    timeConstantCombo.addItem (strings::splMedium, 3);
    timeConstantCombo.addItem ("2 s", 4);
    timeConstantCombo.addItem ("3 s", 5);
    timeConstantCombo.addItem ("5 s", 6);
    timeConstantCombo.addItem ("10 s", 7);
    timeConstantCombo.addItem ("30 s", 8);
    timeConstantCombo.setSelectedId (3, juce::dontSendNotification);
    styleCombo (timeConstantCombo);
    rightContent.addAndMakeVisible (timeConstantCombo);

    uncalibratedLabel.setText (strings::splUncalibrated, juce::dontSendNotification);
    styleLabelWithColour (uncalibratedLabel, theme::ColourId::warn, 11.0f);
    rightContent.addAndMakeVisible (uncalibratedLabel);

    // ---- S/N（仕様 3.5.1）----
    snTitle.setText (strings::snrSection, juce::dontSendNotification);
    styleLabel (snTitle, 13.0f, false);
    addAndMakeVisible (snTitle);

    styleButton (noiseFloorButton);
    noiseFloorButton.setButtonText (strings::snrNoiseFloorButton);
    noiseFloorButton.onClick = [this]
    {
        if (noiseFloorMeasuring)
            stopNoiseFloorMeasurement();
        else
            startNoiseFloorMeasurement();
    };
    addAndMakeVisible (noiseFloorButton);

    snOverallLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::text));
    addAndMakeVisible (snOverallLabel);

    snHintLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    addAndMakeVisible (snHintLabel);

    // ---- 校正 ----
    calibrationTitle.setText (strings::calibrationSection, juce::dontSendNotification);
    styleLabel (calibrationTitle, 13.0f, false);
    rightContent.addAndMakeVisible (calibrationTitle);

    calibrationGuideLabel.setText (juce::String (strings::calibrationComparatorGuide) + "\n"
                                       + strings::calibrationCalibratorGuide + "\n"
                                       + strings::calibrationAccuracyNote,
                                   juce::dontSendNotification);
    calibrationGuideLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    calibrationGuideLabel.setFont (juce::Font (juce::FontOptions (11.5f)));
    rightContent.addAndMakeVisible (calibrationGuideLabel);

    styleCombo (calibrationSignalCombo);
    calibrationSignalCombo.addItem (strings::calibrationSignalBandNoise, 1);
    calibrationSignalCombo.addItem (strings::calibrationSignalTone, 2);
    calibrationSignalCombo.addItem (strings::calibrationSignalPink, 3);
    calibrationSignalCombo.setSelectedId (1, juce::dontSendNotification);
    rightContent.addAndMakeVisible (calibrationSignalCombo);

    styleAccentButton (calibrationStartButton);
    calibrationStartButton.setButtonText (calibrationSoundStartText);
    calibrationStartButton.onClick = [this]
    {
        if (ctx.engine.isNoiseAudible())
        {
            ctx.engine.stopExcitation();
            eeq::log::write ("excitation: stopped (calibration signal button)");
            calibrationStartButton.setButtonText (calibrationSoundStartText);
        }
        else
        {
            const auto id = calibrationSignalCombo.getSelectedId();
            ctx.engine.startCalibrationSignal (id == 2 ? eeq::audio::AudioEngine::CalibrationSignal::tone1k
                                             : id == 3 ? eeq::audio::AudioEngine::CalibrationSignal::pinkBroadband
                                                       : eeq::audio::AudioEngine::CalibrationSignal::bandNoise1k);
            eeq::log::write ("excitation: started (calibration signal button, type=" + juce::String (id) + ")");
            calibrationStartButton.setButtonText (calibrationSoundStopText);
        }
    };
    rightContent.addAndMakeVisible (calibrationStartButton);

    calibrationMeterLabel.setText (strings::calibrationNoiseMeterLabel, juce::dontSendNotification);
    styleLabel (calibrationMeterLabel);
    rightContent.addAndMakeVisible (calibrationMeterLabel);

    styleTextEditor (calibrationMeterEditor);
    calibrationMeterEditor.setInputRestrictions (8, "0123456789.");
    rightContent.addAndMakeVisible (calibrationMeterEditor);

    styleButton (calibrationApplyButton);
    calibrationApplyButton.setButtonText (strings::calibrationApplyButton);
    calibrationApplyButton.onClick = [this] { applyCalibrationOffset(); };
    rightContent.addAndMakeVisible (calibrationApplyButton);

    styleButton (calibrationResetButton);
    calibrationResetButton.setButtonText (strings::calibrationClearButton);
    calibrationResetButton.onClick = [this]
    {
        // 校正値は測り直さないと戻せないので確認する（issue #148）
        confirmThen (this, strings::calibrationClearButton, strings::confirmClearCalibration,
                     strings::okButton, strings::cancelButton, [this]
                     {
                         ctx.engine.getSplAnalyzer().setCalibrationOffsetDb (0.0);
                         eeq::core::SplCalibrationStore::clear (ctx.settings, ctx.engine.getSelectedInputDeviceName());
                         syncCalibrationForCurrentDevice();
                     });
    };
    rightContent.addAndMakeVisible (calibrationResetButton);

    calibrationOffsetLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::text));
    rightContent.addAndMakeVisible (calibrationOffsetLabel);

    // ---- ゲインアシスト（仕様 3.6 / Yamaha TF GainFinder 風）----
    gainTitle.setText (strings::gainAssistSection, juce::dontSendNotification);
    styleLabel (gainTitle, 13.0f, false);
    rightContent.addAndMakeVisible (gainTitle);

    gainTargetLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::text));
    gainTargetLabel.setFont (juce::Font (juce::FontOptions (14.0f, juce::Font::bold)));
    rightContent.addAndMakeVisible (gainTargetLabel);

    styleTextEditor (gainTargetEditor);
    gainTargetEditor.setInputRestrictions (6, "0123456789.");
    gainTargetEditor.onTextChange = [this]
    {
        const auto target = gainTargetEditor.getText().getDoubleValue();

        if (target > 30.0 && target < 140.0)
        {
            ctx.settings.setValue (settingsTargetSplKey, target);
            ctx.settings.saveIfNeeded();
        }

        updateGainAssist();
    };
    rightContent.addAndMakeVisible (gainTargetEditor);
    styleTextEditor (showSplEditor);
    showSplEditor.setInputRestrictions (6, "0123456789.");
    showSplEditor.onTextChange = [this]
    {
        const auto level = showSplEditor.getText().getDoubleValue();
        if (level > 30.0 && level < 140.0)
        {
            ctx.settings.setValue (settingsShowSplKey, level);
            ctx.settings.saveIfNeeded();
        }
        updateGainAssist();
    };
    rightContent.addAndMakeVisible (showSplEditor);
    showSplLabel.setText (juce::String (u8"本番想定 dB(A)"), juce::dontSendNotification);
    rightContent.addAndMakeVisible (showSplLabel);
    gainTargetEditor.setTooltip (juce::String (u8"騒音計で確認した基準音圧 dB(A) Fast"));

    styleButton (gainStartButton);
    gainStartButton.setButtonText (strings::startNoiseButton);
    gainStartButton.onClick = [this]
    {
        if (ctx.engine.isNoiseAudible())
        {
            ctx.engine.stopExcitation();
            eeq::log::write ("excitation: stopped (gain assist button)");
            gainStartButton.setButtonText (strings::startNoiseButton);
        }
        else
        {
            ctx.engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::pinkNoise);
            ctx.engine.startExcitation();
            eeq::log::write ("excitation: started (gain assist pink noise)");
            gainStartButton.setButtonText (strings::stopNoiseButton);
        }
    };
    rightContent.addAndMakeVisible (gainStartButton);

    styleButton (gainConfirmButton, {}, "primary");
    gainConfirmButton.onClick = [this]
    {
        const bool next = ! ctx.state.gainConfigured.load();
        ctx.state.gainConfigured.store (next);
        if (! next)
            gainFinderMeter.resetLatch();
        syncGainConfirmButton();
    };
    rightContent.addAndMakeVisible (gainConfirmButton);
    syncGainConfirmButton();

    gainFinderMeter.onStableOptimal = [this]
    {
        if (! ctx.state.gainConfigured.load())
        {
            ctx.state.gainConfigured.store (true);
            syncGainConfirmButton();
        }
    };
    rightContent.addAndMakeVisible (gainFinderMeter);

    gainMessageLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::text));
    gainMessageLabel.setFont (juce::Font (juce::FontOptions (14.0f, juce::Font::bold)));
    rightContent.addAndMakeVisible (gainMessageLabel);

    gainMetersLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    rightContent.addAndMakeVisible (gainMetersLabel);

    gainProceedLabel.setText (strings::gainAssistToCalibration, juce::dontSendNotification);
    gainProceedLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    rightContent.addAndMakeVisible (gainProceedLabel);

    // 多ch SPL / WebViewer 導線ボタン（右カラム末尾）
    styleButton (multiSplButton);
    multiSplButton.setButtonText (juce::String (u8"多ch SPL / WebViewer..."));
    multiSplButton.onClick = [this]
    {
        if (onMultiSplRequested != nullptr)
            onMultiSplRequested();
    };
    rightContent.addAndMakeVisible (multiSplButton);

    multiSplStatusLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    multiSplStatusLabel.setFont (juce::Font (juce::FontOptions (11.0f)));
    rightContent.addAndMakeVisible (multiSplStatusLabel);

    bandsCombo.onChange = [this] { applyAnalyzerConfig(); };
    avgTimeCombo.onChange = [this] { applyAnalyzerConfig(); };
    weightingCombo.onChange = [this]
    {
        const auto id = weightingCombo.getSelectedId();
        ctx.engine.getSplAnalyzer().setWeighting (id == 1 ? eeq::dsp::RtaSplAnalyzer::Weighting::zWeighted
                                                : id == 2 ? eeq::dsp::RtaSplAnalyzer::Weighting::cWeighted
                                                          : eeq::dsp::RtaSplAnalyzer::Weighting::aWeighted);
        ctx.settings.setValue (settingsWeightingKey, id);
        ctx.settings.saveIfNeeded();
    };
    timeConstantCombo.onChange = [this]
    {
        ctx.engine.getSplAnalyzer().setTimeConstant (timeConstantForId (timeConstantCombo.getSelectedId()));
        ctx.settings.setValue (settingsTimeConstantKey, timeConstantCombo.getSelectedId());
        ctx.settings.saveIfNeeded();
    };

    refreshFromSettings();
    applyAnalyzerConfig();
}

void RtaSplTab::refreshFromSettings()
{
    weightingCombo.setSelectedId (juce::jlimit (1, 3, ctx.settings.getIntValue (settingsWeightingKey, 3)),
                                  juce::dontSendNotification);
    timeConstantCombo.setSelectedId (juce::jlimit (1, 8, ctx.settings.getIntValue (settingsTimeConstantKey, 3)),
                                     juce::dontSendNotification);
    bandsCombo.setSelectedId (juce::jlimit (1, 3, ctx.settings.getIntValue (settingsBandsKey, 1)),
                              juce::dontSendNotification);
    avgTimeCombo.setSelectedId (juce::jlimit (1, 7, ctx.settings.getIntValue (settingsAvgTimeKey, 3)),
                                juce::dontSendNotification);
    showSplEditor.setText (juce::String (ctx.settings.getDoubleValue (settingsShowSplKey, 100.0), 1), juce::dontSendNotification);
    gainTargetEditor.setText (juce::String (ctx.settings.getDoubleValue (settingsTargetSplKey, 85.0), 1),
                              juce::dontSendNotification);

    // SPL 校正オフセットは入力デバイスごとに保持する（別感度のマイクへの誤流用を防止）
    syncCalibrationForCurrentDevice();

    // ノイズフロアの復元（仕様 3.5.1: 測って保存する）
    const auto centersVar = ctx.settings.getValue (settingsFloorCentersKey);
    const auto levelsVar = ctx.settings.getValue (settingsFloorKey);

    if (centersVar.isNotEmpty() && levelsVar.isNotEmpty())
    {
        auto readArray = [] (const juce::String& text)
        {
            std::vector<double> values;
            juce::StringArray tokens;
            tokens.addTokens (text, ",", "");

            for (const auto& token : tokens)
                values.push_back (token.getDoubleValue());

            return values;
        };

        floorCenters = readArray (centersVar);

        floorLevels.clear();

        // フロアは校正オフセット抜きの dBFS で保存する（issue #123）。旧形式（取得時のオフセット込み）は
        // どのオフセットで取ったか分からないので使わない（S/N が 100 dB 以上ずれるのを防ぐ）
        if (ctx.settings.getValue (juce::String (settingsFloorKey) + "Units") == "dbfs")
            for (const auto value : readArray (levelsVar))
                floorLevels.push_back ((float) value);
        else
            floorCenters.clear();
    }

    weightingCombo.onChange();
    timeConstantCombo.onChange();
    syncCalibrationForCurrentDevice();
}

void RtaSplTab::syncCalibrationForCurrentDevice()
{
    const auto inputDevice = ctx.engine.getSelectedInputDeviceName();
    const auto entry = eeq::core::SplCalibrationStore::load (ctx.settings, inputDevice);
    ctx.engine.getSplAnalyzer().setCalibrationOffsetDb (entry.offsetDb);

    const auto calibrated = entry.isCalibrated();
    calibrationOffsetLabel.setText (calibrated
                                        ? calibrationSummaryText (entry.offsetDb, entry.savedAt, inputDevice)
                                        : (strings::calibrationOffsetLabel + ": 0.0 dB"
                                           + (inputDevice.isNotEmpty() ? " (" + inputDevice + ")" : juce::String())),
                                    juce::dontSendNotification);
    uncalibratedLabel.setVisible (! calibrated);
    rightContent.repaint();
}

void RtaSplTab::applyAnalyzerConfig()
{
    const auto bands = bandsCombo.getSelectedId() == 2 ? 6 : bandsCombo.getSelectedId() == 3 ? 12 : 3;
    configuredSampleRate = ctx.engine.getCurrentSampleRate();
    ctx.engine.getSplAnalyzer().configure (configuredSampleRate, bands,
                                           avgTimeSecondsForId (avgTimeCombo.getSelectedId()));
    ctx.settings.setValue (settingsBandsKey, bandsCombo.getSelectedId());
    ctx.settings.setValue (settingsAvgTimeKey, avgTimeCombo.getSelectedId());
    ctx.settings.saveIfNeeded();
}

void RtaSplTab::timerTick()
{
    auto& analyzer = ctx.engine.getSplAnalyzer();

    // デバイスが開き直った（サンプルレートが変わった）ときは、保存済みの
    // ユーザー設定で解析器を張り直す（ハードコードで上書きしない）
    if (std::abs (ctx.engine.getCurrentSampleRate() - configuredSampleRate) > 0.5)
        applyAnalyzerConfig();

    // RTA表示の上端（issue #49）: 校正オフセットは「0 dBFS が何 dB SPL か」なので、
    // 校正後の上端は offset そのもの（94 を足すと 94 dB 分高くなり全バーが見えなくなる）
    const auto offset = analyzer.getCalibrationOffsetDb();
    splTopDb = eeq::dsp::RtaSplAnalyzer::rtaScaleTopDb (offset);

    // RTAとSPLを1回のロックで取得する（issue #37）
    eeq::dsp::RtaSplAnalyzer::RtaFrame frame;
    eeq::dsp::RtaSplAnalyzer::SplSnapshot spl;
    if (! analyzer.tryCopyAll (frame, spl))
        return; // 解析中なら前回表示を維持し、UIスレッドは待たない
    rtaCenters = frame.centerFreq;
    rtaNominals = frame.nominalFreq.size() == frame.centerFreq.size() ? frame.nominalFreq : frame.centerFreq;
    rtaLevels = frame.levelDb;
    rtaPeakLevels = frame.peakHoldDb;
    lastSplDb = spl.currentDb;

    splValueLabel.setText (spl.hasSignal ? juce::String (spl.currentDb, 1) : "--",
                           juce::dontSendNotification);

    // 励起の開始/停止ボタン文言はエンジンの実状態に同期させる（下部バーなど
    // 他の経路で止められた場合に「停止」表示のまま残らないように）。
    // ゲインアシストはピンクノイズ固定、校正音ボタンは選択中の信号に依らない文言にする
    const auto noiseButtonText = ctx.engine.isNoiseAudible() ? strings::stopNoiseButton
                                                              : strings::startNoiseButton;
    gainStartButton.setButtonText (noiseButtonText);
    calibrationStartButton.setButtonText (ctx.engine.isNoiseAudible() ? juce::String (calibrationSoundStopText)
                                                                      : juce::String (calibrationSoundStartText));

    leqLabel.setText (! spl.hasSignal ? juce::String ("Leq  --") : juce::String (u8"Leq  ") + strings::splLeq1min + ": " + juce::String (spl.leq1minDb, 1)
                          + "   " + strings::splLeq15min + ": " + juce::String (spl.leq15minDb, 1)
                          + "   " + strings::splLeqSession + ": " + juce::String (spl.leqSessionDb, 1),
                      juce::dontSendNotification);

    peakLabel.setText (strings::splPeakLabel + ": " + (spl.hasSignal ? juce::String (spl.peakDb, 1) + " dB" : juce::String ("--")),
                       juce::dontSendNotification);

    // ノイズフロア測定（5秒間の平均をフロアとして保存。仕様 3.5.1）
    if (noiseFloorMeasuring && juce::Time::getCurrentTime() > noiseFloorDeadline)
    {
        noiseFloorMeasuring = false;
        floorCenters = rtaCenters;
        floorLevels = rtaLevels;

        // 取得時の校正オフセットを引いて dBFS で持つ（issue #123）。比較は現在のオフセットを足して行う
        for (auto& level : floorLevels)
            if (level > -200.0f)
                level -= (float) ctx.engine.getSplAnalyzer().getCalibrationOffsetDb();

        noiseFloorButton.setButtonText (strings::snrNoiseFloorButton);

        // 設定に保存する
        juce::StringArray centerTokens, levelTokens;

        for (const auto center : floorCenters)
            centerTokens.add (juce::String (center, 2));

        for (const auto level : floorLevels)
            levelTokens.add (juce::String (level, 2));

        ctx.settings.setValue (settingsFloorCentersKey, centerTokens.joinIntoString (","));
        ctx.settings.setValue (settingsFloorKey, levelTokens.joinIntoString (","));
        ctx.settings.setValue (juce::String (settingsFloorKey) + "Units", "dbfs");
        ctx.settings.saveIfNeeded();
        eeq::log::write ("noise floor captured (" + juce::String (floorCenters.size()) + " bands)");
    }

    // S/N
    {
        juce::String snrText;
        double sumSignal = 0.0, sumFloor = 0.0;
        int validBands = 0;

        if (! floorCenters.empty())
        {
            for (size_t i = 0; i < rtaCenters.size(); ++i)
            {
                // ノイズフロアは同じ帯域数・同じ中心周波数のときだけ対応付ける
                //（フロア取得後にバンド数を変えたら無効とみなす）
                if (i < floorLevels.size() && i < floorCenters.size()
                    && floorCenters[i] > 0.0 && std::abs (floorCenters[i] - rtaCenters[i]) < 0.5
                    && floorLevels[i] > -200.0f && rtaLevels[i] > -200.0f)
                {
                    sumSignal += std::pow (10.0, rtaLevels[i] / 10.0);
                    sumFloor += std::pow (10.0, floorLevelNow (i) / 10.0);
                    ++validBands;
                }
            }
        }

        if (validBands > 0 && sumFloor > 0.0)
        {
            const auto overall = 10.0 * std::log10 (sumSignal / sumFloor);

            // 色による判定の目安（仕様 3.5.1）: 20dB以上=緑 10〜20=黄 10未満=赤。
            // 色だけでなく判定文字（良好/要注意/不良）も併記する（仕様 5.5）
            const auto verdict = overall >= 20.0 ? strings::snrGood
                               : overall >= 10.0 ? strings::snrFair
                                                 : strings::snrPoor;
            snrText = strings::snrOverall + ": " + juce::String (overall, 1)
                    + juce::String (u8" dB（") + verdict + juce::String (u8"）");

            snOverallLabel.setColour (juce::Label::textColourId,
                                      overall >= 20.0 ? theme::get (theme::ColourId::ok)
                                       : overall >= 10.0 ? theme::get (theme::ColourId::warn)
                                                         : theme::get (theme::ColourId::danger));
        }
        else
        {
            snrText = strings::snrNoiseFloorHint;
        }

        snOverallLabel.setText (snrText, juce::dontSendNotification);
    }

    updateSnHint();
    updateGainAssist();

    // 校正オフセット計算（重み付け切替後のリセット完了待ち）
    processCalibrationPending();

    // 多ch SPL 状態ラベルの更新（変化時のみ）
    if (getMultiSplStatusText != nullptr)
    {
        const auto newText = getMultiSplStatusText();
        if (multiSplStatusLabel.getText() != newText)
            multiSplStatusLabel.setText (newText, juce::dontSendNotification);
    }

    repaint();
}

void RtaSplTab::processCalibrationPending()
{
    // 校正待ちの進行（issue #55: タブ非表示でも MainComponent から呼ばれる）。
    // オフセットの計算は「既存オフセットを外した生の値」を基準にする（issue #48:
    // 表示値はすでにオフセット込みのため、そのまま差を取ると 2 回目で 0 に戻る）
    if (! calibrationOffsetPending)
        return;

    if (ctx.engine.getMeasMeter().clipEvents.load() != calibrationStartClipEvents)
    {
        calibrationOffsetPending = false;
        calibrationApplyButton.setEnabled (true);
        calibrationOffsetLabel.setText (juce::String (u8"入力クリップ：ゲインを下げて再校正"), juce::dontSendNotification);
        return;
    }

    auto& analyzer = ctx.engine.getSplAnalyzer();
    eeq::dsp::RtaSplAnalyzer::SplSnapshot spl;
    if (! analyzer.tryCopySpl (spl))
        return; // calibration待ちもメッセージスレッドをブロックしない

    const auto now = juce::Time::getCurrentTime();

    if (now < calibrationSettleUntil)
        return;

    if (now < calibrationCollectUntil)
    {
        if (spl.hasSignal && spl.currentDb > -200.0)
        {
            calibrationEnergySum += std::pow (10.0, spl.currentDb / 10.0);
            ++calibrationSamples;
        }

        const auto remaining = (calibrationCollectUntil - now).inSeconds();
        calibrationOffsetLabel.setText (strings::calibrationAveraging + juce::String (remaining, 1) + strings::secondsUnit,
                                        juce::dontSendNotification);
        return;
    }

    calibrationOffsetPending = false;
    calibrationApplyButton.setEnabled (true);

    if (calibrationSamples >= 10)
    {
        const auto appDb = 10.0 * std::log10 (calibrationEnergySum / (double) calibrationSamples);
        const auto previousOffset = analyzer.getCalibrationOffsetDb();
        const auto offset = eeq::dsp::RtaSplAnalyzer::calibrationOffsetFor (calibrationMeterValue, appDb, previousOffset);
        analyzer.setCalibrationOffsetDb (offset);
        uncalibratedLabel.setVisible (std::abs (offset) < 1.0e-9);
        const auto savedAt = now.formatted ("%Y-%m-%d %H:%M");
        const auto inputDevice = ctx.engine.getSelectedInputDeviceName();
        eeq::core::SplCalibrationStore::save (ctx.settings, inputDevice, offset, savedAt);

        calibrationOffsetLabel.setText (std::abs (offset) < 1.0e-9
                                            ? strings::calibrationOffsetLabel + ": " + juce::String (offset, 1) + " dB"
                                            : calibrationSummaryText (offset, savedAt, inputDevice),
                                        juce::dontSendNotification);
        eeq::log::write (juce::String ("SPL calibration: device=\"") + inputDevice + "\" meter="
                         + juce::String (calibrationMeterValue, 1)
                         + " app(3 s energy average)=" + juce::String (appDb, 2) + " over "
                         + juce::String (calibrationSamples) + " readings (previous offset "
                         + juce::String (previousOffset, 2) + ") offset=" + juce::String (offset, 2));
    }
    else
    {
        calibrationOffsetLabel.setText (strings::calibrationNoSignal, juce::dontSendNotification);
    }
}

float RtaSplTab::floorLevelNow (size_t index) const
{
    // 保存したフロア（dBFS）を、表示中の RTA と同じ基準（現在の校正オフセット込み）にする
    return floorLevels[index] + (float) ctx.engine.getSplAnalyzer().getCalibrationOffsetDb();
}

void RtaSplTab::timerTickBackground()
{
    // 非表示でもサンプルレートの変化には追従する（issue #113: 本番モード・SPL ログ・上限測定は
    // RTA タブを開かずに使うため、ここで張り直さないと古い fs のフィルタ・時定数で計算し続けた）
    if (std::abs (ctx.engine.getCurrentSampleRate() - configuredSampleRate) > 0.5)
        applyAnalyzerConfig();

    // 非表示タブ用の軽量ティック（issue #55）: 校正オフセット待ちの進行だけを行う
    processCalibrationPending();
}

void RtaSplTab::startNoiseFloorMeasurement()
{
    noiseFloorMeasuring = true;
    noiseFloorDeadline = juce::Time::getCurrentTime() + juce::RelativeTime::seconds (5.0);
    noiseFloorButton.setButtonText (strings::snrNoiseFloorStop);
    eeq::log::write ("noise floor: measuring ambient noise for 5 seconds");
}

void RtaSplTab::stopNoiseFloorMeasurement()
{
    noiseFloorMeasuring = false;
    noiseFloorButton.setButtonText (strings::snrNoiseFloorButton);
}

void RtaSplTab::applyCalibrationOffset()
{
    // 比較校正: マイク入力の表示（dB(A) Fast）と騒音計の読みの差を保存する。
    // アプリ内信号だけでなく、校正器や外部音源の入力でも校正できる（仕様 3.4）。
    const auto meterValue = calibrationMeterEditor.getText().getDoubleValue();

    if (! std::isfinite (meterValue) || meterValue < 30.0 || meterValue > 140.0)
    {
        calibrationOffsetLabel.setText (strings::calibrationMeterRange,
                                        juce::dontSendNotification);
        return;
    }

    auto& analyzer = ctx.engine.getSplAnalyzer();

    // 比較校正中はアプリ側の表示を dB(A) に合わせる（仕様 3.4）。設定にも保存する
    analyzer.setWeighting (eeq::dsp::RtaSplAnalyzer::Weighting::aWeighted);
    analyzer.setTimeConstant (eeq::dsp::RtaSplAnalyzer::TimeConstant::fast);
    // 重み付け・時定数変更後は古い平均値をリセットしてから新しいフレームを待つ
    analyzer.resetSpl();
    weightingCombo.setSelectedId (3, juce::dontSendNotification);
    timeConstantCombo.setSelectedId (1, juce::dontSendNotification);
    ctx.settings.setValue (settingsWeightingKey, 3);
    ctx.settings.setValue (settingsTimeConstantKey, 1);

    // 少し待ってから新しいフレームで値を取る（タイマーで再取得するためここでは返す）
    // 実際のオフセット計算は次の timerTick で行う
    calibrationOffsetPending = true;
    calibrationStartClipEvents = ctx.engine.getMeasMeter().clipEvents.load();
    calibrationMeterValue = meterValue;
    const auto now = juce::Time::getCurrentTime();
    calibrationSettleUntil = now + juce::RelativeTime::seconds (1.0);   // Fast（125 ms）が落ち着くまで
    calibrationCollectUntil = calibrationSettleUntil + juce::RelativeTime::seconds (3.0); // 3 秒のエネルギー平均
    calibrationDeadline = calibrationCollectUntil + juce::RelativeTime::seconds (1.0);
    calibrationEnergySum = 0.0;
    calibrationSamples = 0;
    calibrationApplyButton.setEnabled (false);
    calibrationOffsetLabel.setText (strings::calibrationAcquiring,
                                    juce::dontSendNotification);
}

void RtaSplTab::updateGainAssist()
{
    // 目標SPLを大きく表示（仕様 3.6 (1)）
    const auto target = ctx.settings.getDoubleValue (settingsTargetSplKey, 85.0);
    gainTargetLabel.setText (juce::String (u8"基準 dB(A) Fast"),
                             juce::dontSendNotification);

    const auto& meter = ctx.engine.getMeasMeter();
    const auto peak = meter.peakLinear.load (std::memory_order_relaxed);
    const auto rms = meter.rmsLinear.load (std::memory_order_relaxed);
    const auto peakDb = juce::Decibels::gainToDecibels (peak, -100.0f);
    const auto rmsDb = juce::Decibels::gainToDecibels (rms, -100.0f);

    gainMetersLabel.setText (juce::String (strings::gainAssistPeak) + ": " + juce::String (peakDb, 1)
                                 + " dBFS   " + strings::gainAssistRms + ": " + juce::String (rmsDb, 1)
                                 + " dBFS   " + strings::gainAssistHeadroom + ": " + juce::String (-(peakDb), 1)
                                 + " dB   (Meas)",
                             juce::dontSendNotification);

    // 状態に応じたメッセージ（仕様 3.6 (4)）: GainFinder メーター＋ヒステリシス判定
    const auto rise = eeq::gain::expectedRiseDb (target, ctx.settings.getDoubleValue (settingsShowSplKey, 100.0));
    const auto projectedPeak = peakDb + rise;
    const auto signalActive = ctx.engine.isNoiseAudible()
                           || ctx.engine.getExcitationSource() == eeq::audio::AudioEngine::ExcitationSource::external;
    gainFinderMeter.update (signalActive, peakDb, rmsDb, rise, meter.clip.load());
    syncGainConfirmButton();

    if (! signalActive)
    {
        gainMessageLabel.setText (juce::String (u8"基準音を出し、騒音計で音圧を確認してください"), juce::dontSendNotification);
        gainMessageLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    }
    else
    {
        switch (gainFinderMeter.getZone())
        {
            case GainFinderMeter::Zone::clip:
                gainMessageLabel.setText (strings::gainAssistLower + juce::String (u8"：本番推定ピーク ") + juce::String (projectedPeak, 1) + " dBFS",
                                          juce::dontSendNotification);
                gainMessageLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::danger));
                break;

            case GainFinderMeter::Zone::low:
            {
                const auto delta = eeq::gain::permittedGainIncrease (peakDb, rmsDb, rise);
                gainMessageLabel.setText (strings::gainAssistRaise + juce::String (juce::jmax (1, (int) std::floor (delta))) + juce::String (u8" dB）"),
                                          juce::dontSendNotification);
                gainMessageLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::warn));
                break;
            }

            case GainFinderMeter::Zone::high:
                gainMessageLabel.setText (strings::gainAssistLower, juce::dontSendNotification);
                gainMessageLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::warn));
                break;

            case GainFinderMeter::Zone::optimal:
                gainMessageLabel.setText (juce::String (u8"本番推定ピーク ") + juce::String (projectedPeak, 1) + juce::String (u8" dBFS（適正範囲）"),
                                          juce::dontSendNotification);
                gainMessageLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::ok));
                break;

            case GainFinderMeter::Zone::idle:
            default:
                gainMessageLabel.setText ({}, juce::dontSendNotification);
                break;
        }
    }
}

void RtaSplTab::syncGainConfirmButton()
{
    const bool done = ctx.state.gainConfigured.load (std::memory_order_relaxed);
    const auto text = done ? juce::String (u8"✓ ゲイン設定済み") : juce::String (u8"ゲイン設定完了");
    if (gainConfirmButton.getButtonText() != text)
        gainConfirmButton.setButtonText (text);
    gainConfirmButton.setToggleState (done, juce::dontSendNotification);
}

void RtaSplTab::updateSnHint()
{
    // S/N とコヒーレンスを合わせて読むためのヒント（仕様 3.5.1）
    if (floorCenters.empty() || rtaCenters.empty())
    {
        snHintLabel.setText ({}, juce::dontSendNotification);
        return;
    }

    bool lowSnr = false;
    bool lowCoherence = false;

    // ロックフリーでフレーム取得（コヒーレンスのみ参照）
    auto framePtr = ctx.engine.getMeasurement().getLatestFrame();
    if (! framePtr)
        return;
    const eeq::dsp::SpectrumFrame& frame = *framePtr;

    for (size_t i = 0; i < rtaCenters.size() && i < floorLevels.size() && i < floorCenters.size(); ++i)
    {
        // フロアは同じ帯域のときだけ対応付ける（バンド数を変えたら無効）
        if (floorCenters[i] <= 0.0 || std::abs (floorCenters[i] - rtaCenters[i]) >= 0.5)
            continue;

        if (rtaLevels[i] < -200.0f || floorLevels[i] < -200.0f)
            continue;

        if (rtaCenters[i] < 100.0 || rtaCenters[i] > 10000.0)
            continue;

        const auto snr = rtaLevels[i] - floorLevelNow (i);

        if (snr < 10.0)
            lowSnr = true;

        // コヒーレンスはTF測定から近傍binを拾う（平均1回の未確定フレームは無視する: #176-2）
        if (frame.hasReliableCoherence() && ! frame.coherence.empty())
        {
            const auto binWidth = frame.sampleRate / (double) frame.fftSize;
            const auto k = juce::jlimit (1, (int) frame.coherence.size() - 1,
                                         (int) (rtaCenters[i] / binWidth));

            if (frame.coherence[(size_t) k] < 0.6f && snr >= 20.0)
                lowCoherence = true;
        }
    }

    if (lowSnr)
        snHintLabel.setText (strings::snrHintNoise, juce::dontSendNotification);
    else if (lowCoherence)
        snHintLabel.setText (strings::snrHintReflection, juce::dontSendNotification);
    else
        snHintLabel.setText ({}, juce::dontSendNotification);
}

void RtaSplTab::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    for (const auto& card : cardRects)
    {
        g.setColour (theme::get (theme::ColourId::raised));
        g.fillRoundedRectangle (card.toFloat(), 10.0f);
        g.setColour (theme::get (theme::ColourId::controlOutline));
        g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 10.0f, 1.0f);
    }

    // ---- RTAバー（領域は resized() が決めた rtaGraphArea）----
    const auto rtaArea = rtaGraphArea.toFloat();

    g.setColour (theme::get (theme::ColourId::graphBackground));
    g.fillRoundedRectangle (rtaArea, 6.0f);

    if (rtaCenters.empty())
    {
        g.setColour (theme::get (theme::ColourId::textDim));
        g.drawText (strings::graphPlaceholder, rtaArea.toNearestInt(), juce::Justification::centred);
        return;
    }

    const auto count = (int) rtaCenters.size();
    const auto plotArea = rtaArea.withTrimmedBottom (16.0f).withTrimmedLeft (40.0f); // 左は dB 目盛りの数字
    const auto barWidth = plotArea.getWidth() / (float) count;
    const auto rangeDb = 90.0f; // 90 dB幅で表示

    // S/N が保存されている帯域は背景に色を付ける（仕様 3.5.1）
    if (! floorLevels.empty())
    {
        for (int i = 0; i < count && i < (int) floorLevels.size(); ++i)
        {
            if (rtaLevels[(size_t) i] < -200.0f || floorLevels[(size_t) i] < -200.0f)
                continue;

            const auto snr = rtaLevels[(size_t) i] - floorLevelNow ((size_t) i);
            const auto colour = snr >= 20.0f ? theme::get (theme::ColourId::ok).withAlpha (0.10f)
                              : snr >= 10.0f ? theme::get (theme::ColourId::warn).withAlpha (0.10f)
                                             : theme::get (theme::ColourId::danger).withAlpha (0.12f);

            g.setColour (colour);
            g.fillRect (plotArea.getX() + (float) i * barWidth, plotArea.getY(), barWidth, plotArea.getHeight());
        }
    }

    bool anySignal = false;
    for (int i = 0; i < count; ++i)
    {
        const auto level = rtaLevels[(size_t) i];

        if (level < -200.0f)
            continue;

        anySignal = true;
        const auto normalized = juce::jlimit (0.0f, 1.0f, (level - (splTopDb - rangeDb)) / rangeDb);
        const auto h = normalized * plotArea.getHeight();
        const auto x = plotArea.getX() + (float) i * barWidth;

        g.setColour (theme::get (theme::ColourId::accent).withAlpha (0.75f));
        g.fillRect (x + 1.0f, plotArea.getBottom() - h, std::max (1.0f, barWidth - 2.0f), h);

        // ピークホールド（仕様 3.4）
        const auto peak = rtaPeakLevels[(size_t) i];

        if (peak > -200.0f)
        {
            const auto peakNorm = juce::jlimit (0.0f, 1.0f, (peak - (splTopDb - rangeDb)) / rangeDb);
            const auto py = plotArea.getBottom() - peakNorm * plotArea.getHeight();
            g.setColour (theme::get (theme::ColourId::warn));
            g.fillRect (x + 1.0f, py - 1.5f, std::max (1.0f, barWidth - 2.0f), 1.5f);
        }
    }

    // 無音時の表示（OS音量0やマイク未接続等で入力がない場合）
    if (! anySignal)
    {
        g.setColour (theme::get (theme::ColourId::textDim));
        g.setFont (juce::Font (juce::FontOptions (13.0f)));
        g.drawText (strings::rtaNoSignal, plotArea, juce::Justification::centred);
    }

    // バンドのラベル（主要な1/3オクターブ中心だけ）
    g.setColour (theme::get (theme::ColourId::gridText));
    g.setFont (juce::Font (juce::FontOptions (11.5f)));

    for (int i = 0; i < count; ++i)
    {
        // ラベルは公称周波数（IEC 61260 の 1 kHz 基準: issue #116）のオクターブ系列だけ
        const auto f = i < (int) rtaNominals.size() ? rtaNominals[(size_t) i] : rtaCenters[(size_t) i];
        static constexpr double labelled[] = { 31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0 };
        bool show = false;

        for (const auto l : labelled)
            show = show || std::abs (f - l) < l * 0.01;

        if (! show)
            continue;

        const auto text = f >= 1000.0 ? juce::String ((int) (f / 1000.0)) + "k"
                                      : (f < 100.0 && std::abs (f - std::round (f)) > 0.01 ? juce::String (f, 1)
                                                                                           : juce::String ((int) f));
        const auto x = plotArea.getX() + ((float) i + 0.5f) * barWidth;
        g.drawText (text, (int) x - 22, (int) plotArea.getBottom() + 2, 44, 12, juce::Justification::centred);
    }
    // dB目盛りと水平グリッド（issue #27）: 上端 splTopDb から 10 dB 刻み。
    // 未校正（0 dBFS 基準）と校正後（94 dB SPL 基準）のどちらのスケールかラベルで明示する
    g.setFont (juce::Font (juce::FontOptions (11.5f)));

    for (auto db = splTopDb; db >= splTopDb - rangeDb; db -= 10.0f)
    {
        const auto y = plotArea.getBottom ()
                     - (db - (splTopDb - rangeDb)) / rangeDb * plotArea.getHeight ();

        if (y < plotArea.getY () - 0.5f || y > plotArea.getBottom () + 0.5f)
            continue;

        const auto isTop = std::abs (db - splTopDb) < 0.01f;
        g.setColour (theme::get (theme::ColourId::grid).withAlpha (isTop ? 0.9f : 0.45f));
        g.drawLine (plotArea.getX (), y, plotArea.getRight (), y, isTop ? 1.2f : 1.0f);

        g.setColour (theme::get (theme::ColourId::gridText));
        g.drawText (juce::String (juce::roundToInt (db)), (int) plotArea.getX () - 34, (int) y - 6, 30, 12,
                    juce::Justification::centredRight);
    }

    g.setColour (theme::get (theme::ColourId::gridText));
    g.drawText (std::abs (splTopDb) < 0.01f ? strings::rtaScaleUncalibrated
                                            : strings::rtaScaleCalibrated,
                (int) plotArea.getX () - 40, (int) plotArea.getY () - 18, 150, 12,
                juce::Justification::centredLeft);
}


void RtaSplTab::resized()
{
    // 2026-11 リデザイン: 左 [RTA（設定・グラフ・S/N）]  右 [SPL] / [SPL 校正] / [ゲイン設定アシスト]
    // 1100px幅での崩れ防止: 右カラムはViewportでスクロール可能にし、最小幅でもボタンが潰れないようにする
    auto bounds = getLocalBounds().reduced (16);
    cardRects.clear();

    auto leftCard = bounds.removeFromLeft ((bounds.getWidth() - 16) * 3 / 5);
    bounds.removeFromLeft (16);
    cardRects.push_back (leftCard);
    auto graphColumn = leftCard.reduced (14, 12);

    // configRow: 最小幅を確保し、bandsTitleが消えないように左寄せで配置
    auto configRow = graphColumn.removeFromTop (34);
    // 右から順に固定幅で配置（最小幅でも溢れない）
    const auto btnW = 110;
    const auto peakW = 140;
    const auto comboW = 80;
    const auto titleW = 70;
    const auto bandsComboW = 100;
    const auto gap = 8;
    
    splResetButton.setBounds (configRow.removeFromRight (btnW));
    configRow.removeFromRight (gap);
    peakHoldResetButton.setBounds (configRow.removeFromRight (peakW));
    configRow.removeFromRight (gap);
    avgTimeCombo.setBounds (configRow.removeFromRight (comboW));
    avgTimeTitle.setBounds (configRow.removeFromRight (titleW));
    configRow.removeFromRight (gap);
    bandsCombo.setBounds (configRow.removeFromRight (bandsComboW));
    // bandsTitle は残り全部（最小幅確保のため拡大率を制限しない）
    bandsTitle.setBounds (configRow);
    bandsTitle.setMinimumHorizontalScale (0.7f);
    graphColumn.removeFromTop (8);

    auto snArea = graphColumn.removeFromBottom (110);
    graphColumn.removeFromBottom (8);
    rtaGraphArea = graphColumn;
    rtaGraphHeight = graphColumn.getHeight();

    snTitle.setBounds (snArea.removeFromTop (22));
    snOverallLabel.setBounds (snArea.removeFromTop (22));
    snHintLabel.setBounds (snArea.removeFromTop (22));
    snArea.removeFromTop (4);
    noiseFloorButton.setBounds (snArea.removeFromTop (32).removeFromLeft (180));

    // 右: Viewport で縦スクロール可能にし、GainFinder・SPL・校正が 1100×700 でも崩れないようにする
    rightViewport.setBounds (bounds);
    rightCardRects.clear();

    const int contentW = juce::jmax (300, bounds.getWidth() - 10);
    const int splCardH = 152;
    const int calCardH = 248;
    const int gainCardH = 274;
    const int multiSplCardH = 68; // 多ch SPL / WebViewer 導線カードの高さ
    const int contentH = juce::jmax (bounds.getHeight(), splCardH + calCardH + gainCardH + multiSplCardH + 40);
    rightContent.setSize (contentW, contentH);

    auto rightPanel = juce::Rectangle<int> (0, 0, contentW, contentH);

    // SPLカード
    auto splCard = rightPanel.removeFromTop (splCardH);
    rightCardRects.push_back (splCard);
    auto splPanel = splCard.reduced (14, 10);
    auto splHeader = splPanel.removeFromTop (22);
    splTitle.setBounds (splHeader);
    auto splTop = splPanel.removeFromTop (50);
    auto splControls = splTop.removeFromRight (juce::jmin (160, splTop.getWidth() - 20)).withSizeKeepingCentre (juce::jmin (160, splTop.getWidth() - 20), 30);
    weightingCombo.setBounds (splControls.removeFromLeft (70));
    splControls.removeFromLeft (8);
    timeConstantCombo.setBounds (splControls);
    splValueLabel.setBounds (splTop);
    splValueLabel.setFont (juce::Font (juce::FontOptions (40.0f)));
    uncalibratedLabel.setBounds (splPanel.removeFromTop (18));
    leqLabel.setBounds (splPanel.removeFromTop (22));
    peakLabel.setBounds (splPanel);

    rightPanel.removeFromTop (12);

    // SPL 校正カード
    auto calibrationCard = rightPanel.removeFromTop (calCardH);
    rightCardRects.push_back (calibrationCard);
    auto calibrationPanel = calibrationCard.reduced (14, 10);
    calibrationTitle.setBounds (calibrationPanel.removeFromTop (22));
    calibrationPanel.removeFromTop (4);

    // calRow1: 信号選択 + 開始ボタン
    auto calRow1 = calibrationPanel.removeFromTop (34);
    calibrationSignalCombo.setBounds (calRow1.removeFromLeft (juce::jmin (190, calRow1.getWidth() - 8)));
    calRow1.removeFromLeft (8);
    calibrationStartButton.setBounds (calRow1.removeFromLeft (juce::jmin (150, calRow1.getWidth())));
    calibrationPanel.removeFromTop (8);

    // calRow2: メーター入力 + 適用ボタン
    auto calRow2 = calibrationPanel.removeFromTop (34);
    calibrationMeterLabel.setBounds (calRow2.removeFromLeft (juce::jmin (140, calRow2.getWidth() - 8)));
    calibrationMeterEditor.setBounds (calRow2.removeFromLeft (juce::jmin (76, calRow2.getWidth() - 8)));
    calRow2.removeFromLeft (8);
    calibrationApplyButton.setBounds (calRow2.removeFromLeft (juce::jmin (130, calRow2.getWidth())));
    calibrationPanel.removeFromTop (8);

    // calRow3: リセットボタン + オフセット表示
    auto calRow3 = calibrationPanel.removeFromTop (34);
    calibrationResetButton.setBounds (calRow3.removeFromLeft (juce::jmin (130, calRow3.getWidth())).withHeight (30));
    calRow3.removeFromLeft (10);
    calibrationOffsetLabel.setBounds (calRow3);
    calibrationOffsetLabel.setMinimumHorizontalScale (0.7f);
    calibrationPanel.removeFromTop (4);
    calibrationGuideLabel.setBounds (calibrationPanel);

    rightPanel.removeFromTop (12);

    // ゲイン設定アシストカード（Yamaha TF GainFinder 風）
    auto gainCard = rightPanel.removeFromTop (gainCardH);
    rightCardRects.push_back (gainCard);
    auto gainPanel = gainCard.reduced (14, 10);
    auto gainHeader = gainPanel.removeFromTop (26);
    gainConfirmButton.setBounds (gainHeader.removeFromRight (146).withSizeKeepingCentre (146, 24));
    gainHeader.removeFromRight (8);
    gainTitle.setBounds (gainHeader);
    gainPanel.removeFromTop (6);

    // GainFinder メーター
    gainFinderMeter.setBounds (gainPanel.removeFromTop (64));
    gainPanel.removeFromTop (8);

    // gainRow1: 目標SPL入力 + 開始ボタン
    auto gainRow1 = gainPanel.removeFromTop (34);
    gainTargetLabel.setBounds (gainRow1.removeFromLeft (juce::jmin (125, gainRow1.getWidth() - 8)));
    gainTargetEditor.setBounds (gainRow1.removeFromLeft (juce::jmin (64, gainRow1.getWidth() - 8)).withHeight (30));
    gainRow1.removeFromLeft (8);
    gainStartButton.setBounds (gainRow1.removeFromLeft (juce::jmin (150, gainRow1.getWidth())).withHeight (30));

    auto showRow = gainPanel.removeFromTop (28);
    showSplLabel.setBounds (showRow.removeFromLeft (juce::jmin (125, showRow.getWidth() - 8)));
    showSplEditor.setBounds (showRow.removeFromLeft (juce::jmin (64, showRow.getWidth())).withHeight (26));
    gainPanel.removeFromTop (4);
    gainMessageLabel.setBounds (gainPanel.removeFromTop (24));
    gainMetersLabel.setBounds (gainPanel.removeFromTop (20));
    gainProceedLabel.setBounds (gainPanel);

    rightPanel.removeFromTop (12);

    // 多ch SPL / WebViewer 導線カード
    auto multiSplCard = rightPanel.removeFromTop (multiSplCardH);
    rightCardRects.push_back (multiSplCard);
    auto multiSplPanel = multiSplCard.reduced (14, 10);

    // ボタンとステータスラベルを横並びで配置
    auto msRow = multiSplPanel.removeFromTop (34);
    multiSplButton.setBounds (msRow.removeFromLeft (juce::jmin (200, msRow.getWidth())).withHeight (30));
    msRow.removeFromLeft (10);
    multiSplStatusLabel.setBounds (msRow);
    multiSplStatusLabel.setMinimumHorizontalScale (0.7f);
}

} // namespace eeq::ui
