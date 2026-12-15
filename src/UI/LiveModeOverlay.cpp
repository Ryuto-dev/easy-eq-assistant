#include "LiveModeOverlay.h"

#include "BottomBar.h"

#include "../Core/Exporters.h"
#include "../Core/Log.h"
#include "../Core/SpectrumLog.h"
#include "Buttons.h"
#include "Strings.h"

namespace eeq::ui
{

namespace
{
// RtaSplTab と同じ設定キー（本番モードで切り替えた Fast/Slow・A/C/Z を次回起動にも引き継ぐ）
constexpr const char* settingsWeightingKey = "splWeightingId";
constexpr const char* settingsTimeConstantKey = "splTimeConstantId2";

// 時定数コンボの ID と解析器の enum の対応（RtaSplTab と同じ ID: W7-1）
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

// 表示単位の接尾辞（dB(A) Fast / dB(A) 5s Avg など: W7-1）。
// 先頭の空白は重量表示の後ろにそのまま連結するため
juce::String timeConstantSuffix (eeq::dsp::RtaSplAnalyzer::TimeConstant timeConstant)
{
    using TC = eeq::dsp::RtaSplAnalyzer::TimeConstant;

    switch (timeConstant)
    {
        case TC::fast:   return " Fast";
        case TC::slow:   return " Slow";
        case TC::medium: return " 0.5s";
        case TC::avg2s:  return " 2s Avg";
        case TC::avg3s:  return " 3s Avg";
        case TC::avg5s:  return " 5s Avg";
        case TC::avg10s: return " 10s Avg";
        case TC::avg30s: return " 30s Avg";
    }

    return " 0.5s";
}

// 経過時間を秒まで出す（本番中に「いま何分何秒」が分かるように）: 1:02:03 / 12:34
juce::String formatElapsed (double seconds)
{
    const auto total = juce::jmax (0, (int) seconds);
    const auto h = total / 3600, m = (total / 60) % 60, sec = total % 60;
    return h > 0 ? juce::String::formatted ("%d:%02d:%02d", h, m, sec) : juce::String::formatted ("%d:%02d", m, sec);
}

// SPL値を緑→黄→赤に色分けする（仕様 5.4）
juce::Colour splColour (double spl, int greenThreshold, int yellowThreshold)
{
    if (spl >= yellowThreshold)
        return theme::get (theme::ColourId::danger);

    if (spl >= greenThreshold)
        return theme::get (theme::ColourId::warn);

    return theme::get (theme::ColourId::ok);
}

// ウォーターフォールのレベル→色（青→シアン→黄→白の簡易ヒートカラー）
juce::Colour waterfallColour (float normalized)
{
    normalized = juce::jlimit (0.0f, 1.0f, normalized);

    if (normalized < 0.5f)
    {
        const auto t = normalized / 0.5f;
        return juce::Colour::fromHSV (0.6f - 0.1f * t, 0.85f, 0.12f + 0.5f * t, 1.0f);
    }

    const auto t = (normalized - 0.5f) / 0.5f;
    return juce::Colour::fromHSV (0.1f - 0.1f * t, 0.85f - 0.6f * t, 0.62f + 0.38f * t, 1.0f);
}

// 帯域の棒の下にオクターブごとの周波数を打つ（帯域の細かさ 1/1〜1/24 oct に関係なく、
// 31.5 / 63 / 125 … 16k に最も近い帯域の位置へ）
void drawOctaveLabels (juce::Graphics& g, const std::vector<double>& centers, float x0, float width, float y)
{
    if (centers.empty())
        return;

    const auto barWidth = width / (float) centers.size();
    g.setColour (theme::get (theme::ColourId::gridText));
    g.setFont (juce::Font (juce::FontOptions (11.5f)));

    for (const auto target : { 31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0 })
    {
        int best = -1;
        double bestDistance = 1.0e9;
        for (size_t i = 0; i < centers.size(); ++i)
            if (centers[i] > 0.0)
                if (const auto d = std::abs (std::log2 (centers[i] / target)); d < bestDistance)
                {
                    bestDistance = d;
                    best = (int) i;
                }

        if (best < 0 || bestDistance > 0.2)
            continue;

        const auto text = target >= 1000.0 ? juce::String ((int) (target / 1000.0)) + "k"
                                           : juce::String (target, target < 50.0 ? 1 : 0);
        const auto x = x0 + ((float) best + 0.5f) * barWidth;
        g.drawText (text, (int) x - 22, (int) y, 44, 14, juce::Justification::centred);
    }
}

// ウォーターフォールの縦軸（対数周波数。下が低域）にオクターブごとの周波数を打つ。
// 帯域は対数間隔で並ぶので、帯域インデックスへの等間隔マッピングがそのまま対数軸になる
void drawOctaveLabelsAlongY (juce::Graphics& g, const std::vector<double>& centers, float yTop, float height, float xRight)
{
    if (centers.empty() || height < 30.0f)
        return;

    const auto rowHeight = height / (float) centers.size();
    g.setColour (theme::get (theme::ColourId::gridText));
    g.setFont (juce::Font (juce::FontOptions (11.5f)));

    for (const auto target : { 31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0 })
    {
        int best = -1;
        double bestDistance = 1.0e9;

        for (size_t i = 0; i < centers.size(); ++i)
            if (centers[i] > 0.0)
                if (const auto d = std::abs (std::log2 (centers[i] / target)); d < bestDistance)
                {
                    bestDistance = d;
                    best = (int) i;
                }

        if (best < 0 || bestDistance > 0.2)
            continue;

        const auto text = target >= 1000.0 ? juce::String ((int) (target / 1000.0)) + "k"
                                           : juce::String (target, target < 50.0 ? 1 : 0);
        const auto y = yTop + height - ((float) best + 0.5f) * rowHeight;
        g.drawText (text, (int) xRight - 34, (int) y - 7, 32, 14, juce::Justification::centredRight);
    }
}
} // namespace

LiveModeOverlay::LiveModeOverlay (eeq::audio::AudioEngine& engineIn)
    : engine (engineIn)
{
    setOpaque (true);

    exitButton.setButtonText (strings::liveExitButton);
    styleDangerButton (exitButton);
    exitButton.onLongPress = [this]
    {
        if (onHideRequested != nullptr)
            onHideRequested();
    };
    addAndMakeVisible (exitButton);

    // ウォーターフォール / Spectrograph 切替・設定（仕様 5.4.1 / Issue #81）
    styleButton (waterfallButton);
    waterfallButton.setButtonText (strings::liveWaterfallToggle);
    waterfallButton.onClick = [this]
    {
        waterfallVisible = ! waterfallVisible;

        if (waterfallVisible)
        {
            waterfall.clear();
            waterfallImage = juce::Image();
            lastWaterfallPush = {};
        }

        resized();
        repaint();
    };
    waterfallVisible = true; // デフォルトON
    addAndMakeVisible (waterfallButton);

    styleCombo (specSpanCombo);
    specSpanCombo.addItem ("30s", 1);
    specSpanCombo.addItem (juce::String (u8"2分"), 2);
    specSpanCombo.addItem (juce::String (u8"5分"), 3);
    specSpanCombo.addItem (juce::String (u8"10分"), 4);
    specSpanCombo.setSelectedId (3, juce::dontSendNotification);
    specSpanCombo.onChange = [this] { applySpectrographConfig(); };
    addAndMakeVisible (specSpanCombo);

    styleCombo (specResCombo);
    specResCombo.addItem ("1/3 oct", 1);
    specResCombo.addItem ("1/6 oct", 2);
    specResCombo.addItem ("1/12 oct", 3);
    specResCombo.setSelectedId (1, juce::dontSendNotification);
    specResCombo.onChange = [this] { applySpectrographConfig(); };
    addAndMakeVisible (specResCombo);

    styleCombo (specRangeCombo);
    specRangeCombo.addItem (juce::String (u8"自動レンジ"), 1);
    specRangeCombo.addItem ("-100..-40", 2);
    specRangeCombo.addItem ("-80..-20", 3);
    specRangeCombo.addItem ("40..110", 4);
    specRangeCombo.setSelectedId (1, juce::dontSendNotification);
    specRangeCombo.onChange = [this] { applySpectrographConfig(); };
    addAndMakeVisible (specRangeCombo);

    styleCombo (specPaletteCombo);
    specPaletteCombo.addItem ("Classic", 1);
    specPaletteCombo.addItem ("Thermal", 2);
    specPaletteCombo.addItem ("Viridis", 3);
    specPaletteCombo.setSelectedId (1, juce::dontSendNotification);
    specPaletteCombo.onChange = [this] { applySpectrographConfig(); };
    addAndMakeVisible (specPaletteCombo);

    waterfall.configure (waterfallBandsPerOctave, (double) waterfallSpanSeconds, waterfallRangeLo, waterfallRangeHi);

    for (auto* label : { &splLabel, &leqLabel, &peakLabel, &sessionLabel })
        addAndMakeVisible (label);

    // 履歴グラフのタイトルは paintHistory が描くため、専用ラベルは持たない

    hintLabel.setText (strings::liveLongPressHint, juce::dontSendNotification);

    // 警告しきい値（注意/上限）。規制値や会場ごとに変える（issue #149）
    for (auto* title : { &warnThresholdTitle, &limitThresholdTitle })
    {
        styleLabel (*title);
        addAndMakeVisible (title);
    }

    warnThresholdTitle.setText (strings::liveWarnThreshold, juce::dontSendNotification);
    limitThresholdTitle.setText (strings::liveLimitThreshold, juce::dontSendNotification);

    for (auto* combo : { &warnThresholdCombo, &limitThresholdCombo })
    {
        styleCombo (*combo);

        for (int db = 80; db <= 120; ++db)
            combo->addItem (juce::String (db) + " dB", db);

        combo->onChange = [this] { applyThresholdsFromCombos(); };
        addAndMakeVisible (combo);
    }

    warnThresholdCombo.setSelectedId (greenThresholdDb, juce::dontSendNotification);
    limitThresholdCombo.setSelectedId (yellowThresholdDb, juce::dontSendNotification);

    // しきい値の誤操作防止（仕様 §4）: 既定はロック。トグルを押した時だけ編集できる
    styleToggle (thresholdLockToggle);
    thresholdLockToggle.setButtonText (juce::String (u8"しきい値変更"));
    thresholdLockToggle.onClick = [this] { updateThresholdLockState(); };
    addAndMakeVisible (thresholdLockToggle);
    updateThresholdLockState();

    // SPL の時定数と重み付け（A/C/Z）をヘッダーから直接切り替える（仕様 §4）
    // 長い平均時間（2 s〜30 s）も RtaSplTab と同じ ID・ラベルで選べる（W7-1）
    timeConstantCombo.addItem ("Fast", 1);
    timeConstantCombo.addItem ("Slow", 2);
    timeConstantCombo.addItem ("0.5 s", 3);
    timeConstantCombo.addItem ("2 s Avg", 4);
    timeConstantCombo.addItem ("3 s Avg", 5);
    timeConstantCombo.addItem ("5 s Avg", 6);
    timeConstantCombo.addItem ("10 s Avg", 7);
    timeConstantCombo.addItem ("30 s Avg", 8);
    styleCombo (timeConstantCombo);
    timeConstantCombo.onChange = [this] { applyTimeConstantFromCombo(); };
    addAndMakeVisible (timeConstantCombo);

    weightingCombo.addItem ("Z", 1);
    weightingCombo.addItem ("C", 2);
    weightingCombo.addItem ("A", 3);
    styleCombo (weightingCombo);
    weightingCombo.onChange = [this] { applyWeightingFromCombo(); };
    addAndMakeVisible (weightingCombo);

    syncAnalyzerControls();

    // 発振器の出力中バッジ（issue #141 / 仕様 §4）: 本番モードでは下部バーが見えないため、ここにも出す。
    // 最小幅 200px を最優先で確保し（1100px でも潰さない）、赤地＋白文字を直接保持する
    // （restyleTree に触らせないのでテーマ再適用で黒にならない）。クリックで即時停止できる
    outputBadge.setColour (juce::TextButton::buttonColourId, theme::get (theme::ColourId::danger));
    outputBadge.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    outputBadge.getProperties().set ("eeqRole", "status");
    outputBadge.onClick = [this]
    {
        eeq::log::write ("excitation: stopped from live mode badge");
        engine.stopExcitation();
    };
    addChildComponent (outputBadge);
    hintLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    addAndMakeVisible (hintLabel);
}

void LiveModeOverlay::setSettings (juce::PropertiesFile* settingsToUse)
{
    settings = settingsToUse;

    if (settings == nullptr)
        return;

    warnThresholdCombo.setSelectedId (juce::jlimit (80, 120, settings->getIntValue ("liveWarnThresholdDb", 95)),
                                      juce::dontSendNotification);
    limitThresholdCombo.setSelectedId (juce::jlimit (80, 120, settings->getIntValue ("liveLimitThresholdDb", 105)),
                                       juce::dontSendNotification);
    applyThresholdsFromCombos();
}

void LiveModeOverlay::applyThresholdsFromCombos()
{
    greenThresholdDb = warnThresholdCombo.getSelectedId();
    yellowThresholdDb = juce::jmax (greenThresholdDb + 1, limitThresholdCombo.getSelectedId());

    if (limitThresholdCombo.getSelectedId() != yellowThresholdDb)
        limitThresholdCombo.setSelectedId (juce::jmin (120, yellowThresholdDb), juce::dontSendNotification);

    if (settings != nullptr)
    {
        settings->setValue ("liveWarnThresholdDb", greenThresholdDb);
        settings->setValue ("liveLimitThresholdDb", yellowThresholdDb);
    }

    repaint();
}

void LiveModeOverlay::applyTimeConstantFromCombo()
{
    const auto id = timeConstantCombo.getSelectedId();
    engine.getSplAnalyzer().setTimeConstant (timeConstantForId (id));

    // RtaSplTab と同じキーへ保存し、次回起動時も同じ時定数で始まる
    if (settings != nullptr)
    {
        settings->setValue (settingsTimeConstantKey, id);
        settings->saveIfNeeded();
    }
}

void LiveModeOverlay::applyWeightingFromCombo()
{
    const auto id = weightingCombo.getSelectedId();
    engine.getSplAnalyzer().setWeighting (id == 1 ? eeq::dsp::RtaSplAnalyzer::Weighting::zWeighted
                                        : id == 2 ? eeq::dsp::RtaSplAnalyzer::Weighting::cWeighted
                                                  : eeq::dsp::RtaSplAnalyzer::Weighting::aWeighted);

    if (settings != nullptr)
    {
        settings->setValue (settingsWeightingKey, id);
        settings->saveIfNeeded();
    }
}

void LiveModeOverlay::syncAnalyzerControls()
{
    const auto& analyzer = engine.getSplAnalyzer();
    const auto weighting = analyzer.getWeighting();
    weightingCombo.setSelectedId (weighting == eeq::dsp::RtaSplAnalyzer::Weighting::zWeighted ? 1
                                : weighting == eeq::dsp::RtaSplAnalyzer::Weighting::cWeighted ? 2 : 3,
                                  juce::dontSendNotification);

    const auto timeConstant = analyzer.getTimeConstant();
    timeConstantCombo.setSelectedId (timeConstant == eeq::dsp::RtaSplAnalyzer::TimeConstant::fast ? 1
                                   : timeConstant == eeq::dsp::RtaSplAnalyzer::TimeConstant::slow ? 2
                                   : timeConstant == eeq::dsp::RtaSplAnalyzer::TimeConstant::medium ? 3
                                   : timeConstant == eeq::dsp::RtaSplAnalyzer::TimeConstant::avg2s ? 4
                                   : timeConstant == eeq::dsp::RtaSplAnalyzer::TimeConstant::avg3s ? 5
                                   : timeConstant == eeq::dsp::RtaSplAnalyzer::TimeConstant::avg5s ? 6
                                   : timeConstant == eeq::dsp::RtaSplAnalyzer::TimeConstant::avg10s ? 7 : 8,
                                     juce::dontSendNotification);
}

void LiveModeOverlay::updateThresholdLockState()
{
    // ロック中（既定）はコンボを触れない。本番中の誤タッチで規制値を変えないようにする（仕様 §4）
    const auto editable = thresholdLockToggle.getToggleState();
    warnThresholdCombo.setEnabled (editable);
    limitThresholdCombo.setEnabled (editable);
    warnThresholdTitle.setEnabled (editable);
    limitThresholdTitle.setEnabled (editable);
}

void LiveModeOverlay::applySpectrographConfig()
{
    const int spanId = specSpanCombo.getSelectedId();
    waterfallSpanSeconds = spanId == 1 ? 30 : (spanId == 2 ? 120 : (spanId == 4 ? 600 : 300));

    const int resId = specResCombo.getSelectedId();
    const int newBpo = resId == 2 ? 6 : (resId == 3 ? 12 : 3);
    if (newBpo != waterfallBandsPerOctave)
    {
        waterfallBandsPerOctave = newBpo;
        const double sr = engine.getCurrentSampleRate() > 0.0 ? engine.getCurrentSampleRate() : 48000.0;
        engine.getSplAnalyzer().configure (sr, waterfallBandsPerOctave, 1.0);
    }

    const int rangeId = specRangeCombo.getSelectedId();
    waterfallAutoRange = (rangeId == 1);
    if (rangeId == 2)      { waterfallRangeLo = -100.0; waterfallRangeHi = -40.0; }
    else if (rangeId == 3) { waterfallRangeLo = -80.0;  waterfallRangeHi = -20.0; }
    else if (rangeId == 4) { waterfallRangeLo = 40.0;   waterfallRangeHi = 110.0; }

    const int palId = specPaletteCombo.getSelectedId();
    waterfallColourMap = palId == 2 ? eeq::dsp::Waterfall::ColourMap::thermal
                       : palId == 3 ? eeq::dsp::Waterfall::ColourMap::viridis
                                    : eeq::dsp::Waterfall::ColourMap::classic;

    waterfall.configure (waterfallBandsPerOctave, (double) waterfallSpanSeconds, waterfallRangeLo, waterfallRangeHi);
    waterfallImage = juce::Image();
    repaint();
}

void LiveModeOverlay::beginLiveMode()
{
    setVisible (true);
    keepAwake = std::make_unique<eeq::core::KeepAwake>(); // 画面スリープ防止（仕様 5.4）

    // 前セッションの Leq / Peak / 開始からの積算を持ち越さない（W6-5 / A-7）
    engine.getSplAnalyzer().resetSpl();

    // SPLログ: 1秒ごとにCSVへ自動保存（仕様 5.4）
    const auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                         .getChildFile ("EasyEQAssistant")
                         .getChildFile ("spl");

    if (! dir.exists())
        dir.createDirectory();

    currentLogFile = dir.getChildFile (juce::Time::getCurrentTime().formatted ("%Y%m%d_%H%M%S") + ".csv");
    loggingActive = eeq::core::exporters::createSplLogCsv (currentLogFile);
    eeq::log::write (loggingActive ? "live mode: SPL log started: " + currentLogFile.getFullPathName()
                                   : "live mode: SPL log could not be created");

    // 周波数ログ（あとからログページで見返す）
    spectrumLogFile = currentLogFile.getSiblingFile (currentLogFile.getFileNameWithoutExtension() + "_spectrum.csv");
    spectrumLogActive = true;
    spectrumCentres.clear();
    spectrumEnergySum.clear();
    spectrumSamples = 0;
    spectrumFilePart = 1;

    lastLogTime = juce::Time::getCurrentTime();
    lastWaterfallPush = lastLogTime;
    historySpl.clear();

    // SPL 履歴統計をリセット
    liveMaxSplDb = -200.0f;
    liveWarningCount = 0;
    liveLimitExceedCount = 0;

    // RTA タブなどで変えた重み付け・時定数をコンボへ反映しておく
    syncAnalyzerControls();

    if (waterfallVisible)
        waterfall.clear();
}

void LiveModeOverlay::endLiveMode()
{
    setVisible (false);
    keepAwake = nullptr;

    if (loggingActive)
    {
        loggingActive = false;
        eeq::log::write ("live mode: SPL log stopped: " + currentLogFile.getFullPathName());
    }

    spectrumLogActive = false;
}

void LiveModeOverlay::timerTick()
{
    eeq::dsp::RtaSplAnalyzer::SplSnapshot spl;
    engine.getSplAnalyzer().copySpl (spl);
    latestSpl = spl;

    // 未校正（オフセット 0）かどうか。相対 dBFS 表示への自動切替に使う（仕様 §4）
    calibrated = std::abs (engine.getSplAnalyzer().getCalibrationOffsetDb()) > 1.0e-9;

    splLabel.setText (spl.hasSignal ? juce::String (spl.currentDb, 1) : "--",
                      juce::dontSendNotification);
    splLabel.setColour (juce::Label::textColourId,
                        splColour (spl.currentDb, greenThresholdDb, yellowThresholdDb));

    leqLabel.setText (juce::String (u8"Leq   ") + strings::splLeq1min + ": "
                          + juce::String (spl.leq1minDb, 1) + "   " + strings::splLeq15min + ": "
                          + juce::String (spl.leq15minDb, 1) + "   " + strings::splLeqSession + ": "
                          + juce::String (spl.leqSessionDb, 1),
                      juce::dontSendNotification);

    // 重み付けと時定数を必ず併記する（issue #139: 何を測っている数字か分からなかった）
    {
        const auto& analyzer = engine.getSplAnalyzer();
        const auto weighting = analyzer.getWeighting();
        const auto unit = juce::String (weighting == eeq::dsp::RtaSplAnalyzer::Weighting::aWeighted ? "dB(A)"
                                        : weighting == eeq::dsp::RtaSplAnalyzer::Weighting::cWeighted ? "dB(C)"
                                                                                                      : "dB(Z)")
                        + timeConstantSuffix (analyzer.getTimeConstant());

        unitText = unit + (calibrated ? juce::String() : juce::String (u8"（相対 dBFS）"));
        peakLabel.setText (unit + "    " + strings::splPeakLabel + ": " + juce::String (spl.peakDb, 1) + " dB",
                           juce::dontSendNotification);
    }

    sessionLabel.setText (formatElapsed (spl.sessionSeconds),
                          juce::dontSendNotification);

    // 校正済みなら「未校正」注記を出さない（issue #139）
    {
        auto hint = strings::liveLongPressHint;

        if (! calibrated)
            hint << " / " << strings::splUncalibrated;

        if (! loggingActive)
            hint << " / " << strings::liveLogInactive;

        if (hintLabel.getText() != hint)
            hintLabel.setText (hint, juce::dontSendNotification);
    }

    // 出力中バッジ（issue #141 / 仕様 §4）
    {
        const auto audible = engine.isNoiseAudible();
        outputBadge.setVisible (audible);

        if (audible)
            outputBadge.setButtonText (BottomBar::outputStatusText (engine));
    }

    // 1秒ごとの履歴とCSV保存（仕様 5.4）。履歴はログの成否と切り離す（issue #149: ログが失敗しても止めない）
    const auto now = juce::Time::getCurrentTime();
    juce::int64 lastLogMs = lastLogTime.toMilliseconds();

    // 30 Hz タイマーの端数を蓄積しない（W6-5 / A-6）。1 秒ちょうどの時刻を基準に CSV に書く
    if (advanceLogSchedule (now.toMilliseconds(), lastLogMs) > 0)
    {
        lastLogTime = juce::Time (lastLogMs);
        const auto stamp = lastLogTime.formatted ("%H:%M:%S");

        if (spl.hasSignal)
        {
            historySpl.push_back ((float) spl.currentDb);

            while ((int) historySpl.size() > historySeconds)
                historySpl.pop_front();

            // SPL 履歴統計を更新
            liveMaxSplDb = std::max (liveMaxSplDb, (float) spl.currentDb);
            if (spl.currentDb >= greenThresholdDb)
                ++liveWarningCount;
            if (spl.currentDb >= yellowThresholdDb)
                ++liveLimitExceedCount;

            // 書き込みが続けられない（移動/ディスク満杯など）場合は通知して止める
            if (spectrumLogActive && spectrumSamples > 0)
            {
                std::vector<float> bandDb (spectrumEnergySum.size());
                for (size_t b = 0; b < bandDb.size(); ++b)
                    bandDb[b] = (float) (10.0 * std::log10 (std::max (spectrumEnergySum[b] / spectrumSamples, 1.0e-30)));

                if (! eeq::core::SpectrumLog::append (spectrumLogFile, spectrumCentres, stamp,
                                                      spl.currentDb, spl.leq1minDb, bandDb))
                {
                    spectrumLogActive = false;
                    eeq::log::write ("live mode: spectrum log write FAILED, logging stopped");
                }

                std::fill (spectrumEnergySum.begin(), spectrumEnergySum.end(), 0.0);
                spectrumSamples = 0;
            }

            if (loggingActive
                && ! eeq::core::exporters::appendSplLogLine (currentLogFile, stamp,
                                                             spl.currentDb, spl.leq1minDb, spl.leq15minDb,
                                                             spl.leqSessionDb, spl.peakDb))
            {
                loggingActive = false;
                eeq::log::write ("live mode: SPL log write FAILED, logging stopped");
            }
        }
    }

    eeq::dsp::RtaSplAnalyzer::RtaFrame frame;
    engine.getSplAnalyzer().copyRta (frame);
    rtaCenters = frame.centerFreq;
    rtaLevels = frame.levelDb;

    // 周波数ログ用に 1 秒ぶんを貯める（帯域の数が変わったら、別ファイルに分けて続ける）
    if (spectrumLogActive && ! frame.levelDb.empty() && frame.levelDb.size() == frame.centerFreq.size())
    {
        if (spectrumCentres != frame.centerFreq)
        {
            if (! spectrumCentres.empty())
                spectrumLogFile = currentLogFile.getSiblingFile (currentLogFile.getFileNameWithoutExtension()
                                                                 + "_spectrum_" + juce::String (++spectrumFilePart) + ".csv");
            spectrumCentres = frame.centerFreq;
            spectrumEnergySum.assign (spectrumCentres.size(), 0.0);
            spectrumSamples = 0;
        }

        for (size_t b = 0; b < frame.levelDb.size(); ++b)
            spectrumEnergySum[b] += std::pow (10.0, (double) frame.levelDb[b] / 10.0);
        ++spectrumSamples;
    }

    // ウォーターフォールへ0.5秒間隔で帯域レベルを積む（仕様 5.4.1）。
    // 色の dB レンジは現在のピークに追従させる。
    // 描画はオフスクリーン画像に積み上げるため、ここでの再描画は1回のdrawImageで済む（issue #24）
    if (waterfallVisible && (now.toMilliseconds() - lastWaterfallPush.toMilliseconds()) >= 500)
    {
        lastWaterfallPush = now;
        pushWaterfallColumn();
    }

    repaint();
}

juce::Rectangle<float> LiveModeOverlay::graphArea() const
{
    // 見出し（上 26px）と時間ラベル（下 18px）を除いた中
    return historyArea.toFloat().reduced (12.0f, 0.0f).withTrimmedTop (28.0f).withTrimmedBottom (20.0f);
}

juce::Rectangle<float> LiveModeOverlay::historyPlotArea() const
{
    auto area = graphArea();

    // ウォーターフォールと上下に分け、右端=現在の時間軸を揃える（仕様 5.4.1）
    if (waterfallVisible)
        area = area.removeFromTop ((int) ((float) area.getHeight() * 0.42f)).withTrimmedBottom (6.0f)
                   // 左の dB 目盛り帯 34 px をウォーターフォールと揃える（#162）
                   .withTrimmedLeft (34.0f);

    return area;
}

juce::Rectangle<float> LiveModeOverlay::waterfallPlotArea() const
{
    if (! waterfallVisible)
        return {};

    auto area = graphArea();
    area = area.removeFromBottom ((int) ((float) area.getHeight() * 0.58f));
    return area.withTrimmedLeft (34.0f); // 左側は縦軸（対数周波数）のラベル
}

void LiveModeOverlay::pushWaterfallColumn()
{
    const auto area = waterfallPlotArea(); // 横軸=時間・縦軸=対数周波数
    const auto imgW = juce::jmax (2, (int) area.getWidth());
    const auto imgH = juce::jmax (2, (int) area.getHeight());

    if (! waterfallImage.isValid() || waterfallImage.getWidth() != imgW
        || waterfallImage.getHeight() != imgH)
    {
        waterfallImage = juce::Image (juce::Image::ARGB, imgW, imgH, true);
    }

    float peakLevel = -300.0f;

    for (const auto level : rtaLevels)
        peakLevel = juce::jmax (peakLevel, level);

    if (waterfallAutoRange && peakLevel > -200.0f)
        waterfall.setDbRange (peakLevel - 55.0, peakLevel - 5.0);

    waterfall.push (rtaLevels, 0.5);

    const auto bands = waterfall.numBands();
    const auto rows = waterfall.numRows();

    if (bands < 1 || rows < 1)
        return;

    // 0.5 秒ごとに全列を描き直す（最大 1200 列。paint は画像を貼るだけなので
    // 毎フレームの再描画コストは増えない: issue #24 / #81）
    juce::Image rendered (juce::Image::ARGB, imgW, imgH, true);
    {
        juce::Graphics gs (rendered);
        const auto lo = (float) waterfall.getMinDb();
        const auto hi = (float) waterfall.getMaxDb();
        const auto colW = (float) imgW / (float) juce::jmax (1, waterfallSpanSeconds * 2); // 0.5 秒 = 1 列
        const auto rowH = (float) imgH / (float) juce::jmax (1, bands);

        for (int r = 0; r < rows; ++r)
        {
            const auto& levels = waterfall.row (r);
            const auto x = (float) imgW - (float) (rows - r) * colW; // 右端が「今」

            for (int b = 0; b < bands && b < (int) levels.size(); ++b)
            {
                if (levels[(size_t) b] < -200.0f)
                    continue;

                const auto normalized = juce::jlimit (0.0f, 1.0f, (levels[(size_t) b] - lo) / (hi - lo));
                gs.setColour (eeq::dsp::Waterfall::colourFor (normalized, waterfallColourMap));
                // 下が低域（対数周波数軸）。1px 未満の列/行は 1px に切り上げて途切れを防ぐ
                gs.fillRect (x, (float) imgH - ((float) b + 1.0f) * rowH,
                             juce::jmax (1.0f, colW), juce::jmax (1.0f, rowH));
            }
        }
    }

    waterfallImage = std::move (rendered);
}

void LiveModeOverlay::paint (juce::Graphics& g)
{
    // 暗い会場で目に刺さらない、ほぼ黒の面。数字だけが状態の色で光る（2026-11 リデザイン）
    g.fillAll (theme::mode() == theme::Mode::dark ? juce::Colour (0xff07090b)
                                                  : theme::get (theme::ColourId::windowBackground));

    const auto& spl = latestSpl;
    const auto stateColour = splColour (spl.currentDb, greenThresholdDb, yellowThresholdDb);
    const auto dim = theme::get (theme::ColourId::textDim);
    const auto text = theme::get (theme::ColourId::text);
    const auto line = theme::get (theme::ColourId::controlOutline);

    // しきい値超過は画面全体の枠でも知らせる（仕様 5.4）
    if (spl.hasSignal && spl.currentDb >= greenThresholdDb)
    {
        g.setColour (stateColour.withAlpha (0.85f));
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (3.0f), 12.0f, 4.0f);
    }

    // ---- ヘッダー: LIVE / 時刻。右側は出力バッジと操作部品（resized が配置する） ----
    {
        auto r = headerArea;
        g.setColour (theme::get (theme::ColourId::accent));
        g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)).withExtraKerningFactor (0.08f));
        g.drawText ("LIVE", r.removeFromLeft (48), juce::Justification::centredLeft);
        g.setColour (text);
        g.setFont (juce::Font (juce::FontOptions (22.0f)));
        const auto now = juce::Time::getCurrentTime();
        const auto sec = now.toMilliseconds() / 1000;
        if (sec != cachedClockSecond)
        {
            cachedClockSecond = sec;
            cachedClockString = now.formatted ("%H:%M:%S");
        }
        g.drawText (cachedClockString, r.removeFromLeft (96), juce::Justification::centredLeft);
    }

    // ---- 安全表示帯（仕様 §4）: 未校正バッジ / しきい値超過バッジ。色だけでなく文字で知らせる ----
    {
        auto r = noticeArea.toFloat();
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));

        if (! calibrated)
        {
            const auto warn = theme::get (theme::ColourId::warn);
            const auto badge = r.removeFromLeft (232).withHeight (20.0f);
            g.setColour (warn.withAlpha (0.16f));
            g.fillRoundedRectangle (badge, 6.0f);
            g.setColour (warn.withAlpha (0.8f));
            g.drawRoundedRectangle (badge.reduced (0.5f), 6.0f, 1.0f);
            g.setColour (warn);
            g.drawText (juce::String (u8"⚠ 未校正（相対 dBFS 表示）"), badge, juce::Justification::centred);
        }

        if (spl.hasSignal && spl.currentDb >= yellowThresholdDb)
        {
            const auto danger = theme::get (theme::ColourId::danger);
            const auto badge = r.removeFromRight (120).withHeight (20.0f);
            g.setColour (danger.withAlpha (0.22f));
            g.fillRoundedRectangle (badge, 6.0f);
            g.setColour (danger);
            g.drawText (juce::String (u8"⚠ 上限超過"), badge, juce::Justification::centred);
        }
        else if (spl.hasSignal && spl.currentDb >= greenThresholdDb)
        {
            const auto warn = theme::get (theme::ColourId::warn);
            const auto badge = r.removeFromRight (120).withHeight (20.0f);
            g.setColour (warn.withAlpha (0.18f));
            g.fillRoundedRectangle (badge, 6.0f);
            g.setColour (warn);
            g.drawText (juce::String (u8"⚠ 注意超過"), badge, juce::Justification::centred);
        }
    }

    // ---- 大きな数字 ----
    {
        auto r = numberArea;
        g.setColour (dim);
        g.setFont (juce::Font (juce::FontOptions (15.0f)));
        g.drawText (strings::liveCurrentLevel + "  " + unitText, r.removeFromTop (24), juce::Justification::bottomLeft);

        const auto value = spl.hasSignal ? juce::String (spl.currentDb, 1) : juce::String ("--");
        auto size = juce::jlimit (60.0f, 260.0f, (float) r.getHeight() * 0.9f);
        juce::Font big { juce::FontOptions (size) };
        // 幅に収まるまで縮める（「-100.0」のような桁でも単位まで入るように）
        while (size > 60.0f && juce::GlyphArrangement::getStringWidth (big, value) + size * 0.5f > (float) r.getWidth())
            big = juce::Font (juce::FontOptions (size -= 8.0f));

        const auto valueWidth = juce::GlyphArrangement::getStringWidth (big, value);
        g.setFont (big);
        g.setColour (spl.hasSignal ? stateColour : dim);
        g.drawText (value, r, juce::Justification::centredLeft);

        // 単位は数字の右下（ベースライン付近）に添える
        const auto baseline = (float) r.getCentreY() + big.getAscent() * 0.5f - big.getDescent() * 0.5f;
        g.setColour (dim);
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (18.0f, size * 0.2f))));
        g.drawText ("dB", juce::Rectangle<float> ((float) r.getX() + valueWidth + size * 0.08f, baseline - size * 0.24f,
                                                  size * 0.5f, size * 0.24f).toNearestInt(),
                    juce::Justification::bottomLeft);
    }

    // ---- 横のレベルバー（未校正: -60〜0 dBFS / 校正済み: 60〜120 dB SPL へ自動切替。仕様 §4）----
    {
        const auto bar = meterArea.toFloat().withHeight (10.0f).withY ((float) meterArea.getY() + 4.0f);
        const auto lo = calibrated ? 60.0 : -60.0;
        const auto hi = calibrated ? 120.0 : 0.0;
        const auto toX = [&bar, lo, hi] (double db)
        {
            return bar.getX() + (float) juce::jlimit (0.0, 1.0, (db - lo) / (hi - lo)) * bar.getWidth();
        };

        g.setColour (theme::get (theme::ColourId::raised));
        g.fillRoundedRectangle (bar, 5.0f);

        if (spl.hasSignal)
        {
            g.setColour (stateColour);
            g.fillRoundedRectangle (bar.withRight (toX (spl.currentDb)), 5.0f);
            g.setColour (text.withAlpha (0.8f));
            g.fillRect (toX (spl.peakDb) - 1.0f, bar.getY() - 3.0f, 2.0f, bar.getHeight() + 6.0f);
        }

        g.setFont (juce::Font (juce::FontOptions (12.0f)));

        // しきい値の目盛りは校正済み（dB SPL 基準）のときだけ意味を持つ
        if (calibrated)
            for (const auto& [db, colour] : { std::pair<int, juce::Colour> { greenThresholdDb, theme::get (theme::ColourId::warn) },
                                              std::pair<int, juce::Colour> { yellowThresholdDb, theme::get (theme::ColourId::danger) } })
            {
                const auto x = toX (db);
                g.setColour (colour);
                g.fillRect (x - 1.0f, bar.getY() - 5.0f, 2.0f, bar.getHeight() + 10.0f);
                g.drawText (juce::String (db), (int) x - 20, (int) bar.getBottom() + 6, 40, 16, juce::Justification::centred);
            }

        g.setColour (dim);
        for (int db = (int) lo; db <= (int) hi; db += 10)
            if (! calibrated || (db != greenThresholdDb && db != yellowThresholdDb))
                g.drawText (juce::String (db), (int) toX (db) - 20, (int) bar.getBottom() + 6, 40, 16, juce::Justification::centred);
    }

    // ---- 統計のタイル ----
    {
        auto r = tilesArea;
        const auto w = (r.getWidth() - 3 * 10) / 4;
        auto tile = [&] (const juce::String& title, double value)
        {
            const auto valueText = value > -200.0 && spl.hasSignal ? juce::String (value, 1) : juce::String ("--");
            paintTile (g, r.removeFromLeft (w), title, valueText,
                       value > -200.0 && spl.hasSignal ? splColour (value, greenThresholdDb, yellowThresholdDb) : dim);
            r.removeFromLeft (10);
        };
        tile ("Leq " + strings::splLeq1min, spl.leq1minDb);
        tile ("Leq " + strings::splLeq15min, spl.leq15minDb);
        tile ("Leq " + strings::splLeqSession, spl.leqSessionDb);
        tile (strings::splPeakLabel, spl.peakDb);
    }

    // ---- #74: 統計（C-A・L10/L50/L90・曝露量 OSHA / NIOSH） ----
    {
        g.setColour (dim);
        g.setFont (juce::Font (juce::FontOptions (11.5f)));
        juce::String statsLine;
        if (spl.hasSignal)
        {
            statsLine << "C-A: " << (spl.cMinusADb >= 0.0 ? "+" : "") << juce::String (spl.cMinusADb, 1) << " dB"
                      << "   |   L10: " << (spl.l10Db > -200.0 ? juce::String (spl.l10Db, 1) : "--")
                      << "  L50: " << (spl.l50Db > -200.0 ? juce::String (spl.l50Db, 1) : "--")
                      << "  L90: " << (spl.l90Db > -200.0 ? juce::String (spl.l90Db, 1) : "--")
                      << "   |   OSHA: " << juce::String (spl.oshaDosePercent, 2) << "%"
                      << "  NIOSH: " << juce::String (spl.nioshDosePercent, 2) << "%";
        }
        else
        {
            statsLine = "C-A / L10-L90 / OSHA-NIOSH Dose: --";
        }
        g.drawText (statsLine, statStripArea, juce::Justification::centredLeft, true);
    }

    // ---- 右: 推移（またはウォーターフォール）と RTA ----
    for (const auto& card : { historyArea, rtaArea })
    {
        g.setColour (theme::get (theme::ColourId::graphBackground).withAlpha (0.7f));
        g.fillRoundedRectangle (card.toFloat(), 10.0f);
        g.setColour (line.withAlpha (0.6f));
        g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 10.0f, 1.0f);
    }

    if (waterfallVisible)
    {
        // 上: SPL 推移（60分） / 下: ウォーターフォール。右端=現在の時間軸を揃える（仕様 5.4.1）
        paintHistory (g, historyPlotArea(), stateColour);
        paintWaterfall (g, waterfallPlotArea());
    }
    else
        paintHistory (g, historyPlotArea(), stateColour);

    // 時間軸ラベル（推移・ウォーターフォール共通）＋色凡例（#81）
    g.setColour (dim);
    g.setFont (juce::Font (juce::FontOptions (11.5f)));
    {
        auto strip = historyArea.toFloat().reduced (12.0f, 0.0f).removeFromBottom (18.0f);
        const juce::String leftSpan = waterfallVisible
                                          ? (waterfallSpanSeconds < 60
                                                 ? (juce::String (u8"← ") + juce::String (waterfallSpanSeconds) + juce::String (u8" 秒前"))
                                                 : (juce::String (u8"← ") + juce::String (waterfallSpanSeconds / 60) + juce::String (u8" 分前")))
                                          : juce::String (u8"← 60 分前");
        g.drawText (leftSpan, strip.removeFromLeft (90), juce::Justification::centredLeft);
        g.drawText (juce::String (u8"現在 →"), strip.removeFromRight (66), juce::Justification::centredRight);

        if (waterfallVisible && strip.getWidth() > 140.0f)
        {
            const auto lo = waterfall.getMinDb();
            const auto hi = waterfall.getMaxDb();
            auto leg = strip.withSizeKeepingCentre (150.0f, 10.0f);
            g.setColour (dim);
            g.drawText (juce::String (juce::roundToInt (lo)), (int) leg.getX() - 32, (int) leg.getY() - 2, 28, 14,
                        juce::Justification::centredRight);
            g.drawText (juce::String (juce::roundToInt (hi)) + " dB", (int) leg.getRight() + 4, (int) leg.getY() - 2, 46, 14,
                        juce::Justification::centredLeft);
            const int steps = 16;
            const float stepW = leg.getWidth() / (float) steps;
            for (int si = 0; si < steps; ++si)
            {
                g.setColour (eeq::dsp::Waterfall::colourFor ((float) si / (float) (steps - 1), waterfallColourMap));
                g.fillRect (leg.getX() + (float) si * stepW, leg.getY(), stepW + 0.5f, leg.getHeight());
            }
        }
    }

    g.setColour (dim);
    g.setFont (juce::Font (juce::FontOptions (12.0f)));
    g.drawText (waterfallVisible ? juce::String ("Spectrograph")
                                 : juce::String (strings::liveSplHistory),
                historyArea.reduced (12, 6).removeFromTop (18), juce::Justification::centredLeft);
    g.drawText ("RTA", rtaArea.reduced (12, 6).removeFromTop (16), juce::Justification::centredLeft);
    paintRta (g, rtaArea.toFloat().reduced (12.0f, 6.0f).withTrimmedTop (22.0f));

    // ---- フッター: ヒント + 記録状態 + 経過時間（ヘッダーは出力バッジと操作に譲る） ----
    {
        auto r = footerArea;
        g.setColour (dim);
        g.setFont (juce::Font (juce::FontOptions (12.5f)));
        g.drawText (strings::liveLongPressHint + (calibrated ? juce::String() : juce::String (u8"   ·   ") + strings::splUncalibrated),
                    r.removeFromLeft ((int) ((float) r.getWidth() * 0.58f)), juce::Justification::centredLeft, true);

        g.setColour (loggingActive ? theme::get (theme::ColourId::danger) : dim);
        g.drawText (loggingActive ? juce::String (u8"● ") + strings::liveRecording : juce::String (strings::liveLogInactive),
                    r.removeFromRight (160), juce::Justification::centredRight);
        r.removeFromRight (14);
        g.setColour (dim);
        g.drawText (formatElapsed (latestSpl.sessionSeconds) + strings::liveElapsedSuffix,
                    r.removeFromRight (110), juce::Justification::centredRight);
    }
}

void LiveModeOverlay::paintTile (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title,
                                 const juce::String& value, juce::Colour valueColour) const
{
    g.setColour (theme::get (theme::ColourId::raised).withAlpha (0.8f));
    g.fillRoundedRectangle (area.toFloat(), 10.0f);
    auto r = area.reduced (14, 10);
    g.setColour (theme::get (theme::ColourId::textDim));
    g.setFont (juce::Font (juce::FontOptions (12.5f)));
    g.drawText (title, r.removeFromTop (18), juce::Justification::centredLeft);
    g.setColour (valueColour);
    g.setFont (juce::Font (juce::FontOptions (juce::jlimit (20.0f, 40.0f, (float) r.getHeight() * 0.8f))));
    g.drawText (value, r, juce::Justification::centredLeft);
}

void LiveModeOverlay::paintHistory (juce::Graphics& g, const juce::Rectangle<float>& area,
                                    juce::Colour frameColour)
{
    // 未校正時は dBFS（-60〜0）、校正済みなら dB SPL（40〜130）のレンジへ自動切替（仕様 §4）
    const bool relative = ! calibrated;
    const auto dbLo = relative ? -60.0f : 40.0f;
    const auto dbHi = relative ? 0.0f : 130.0f;
    const auto yOf = [&area, dbLo, dbHi] (float db)
    {
        return area.getBottom()
             - (juce::jlimit (dbLo, dbHi, db) - dbLo) / (dbHi - dbLo) * area.getHeight();
    };

    // 目盛り（20 dB 刻みの水平グリッドと値）
    g.setFont (juce::Font (juce::FontOptions (11.5f)));

    for (int db = (int) dbLo; db <= (int) dbHi; db += 20)
    {
        const auto y = yOf ((float) db);
        g.setColour (theme::get (theme::ColourId::grid).withAlpha (0.45f));
        g.drawHorizontalLine ((int) y, area.getX(), area.getRight());
        g.setColour (theme::get (theme::ColourId::gridText));

        // ウォーターフォール表示時はプロットが左 34 px 詰められているので、目盛り数字は
        // その余白帯へ右寄せで描く（プロット左端と重ならない: #162）
        if (waterfallVisible)
            g.drawText (juce::String (db), (int) area.getX() - 34, (int) y - 7, 30, 14,
                        juce::Justification::centredRight);
        else
            g.drawText (juce::String (db), (int) area.getX(), (int) y - 7, 34, 14,
                        juce::Justification::centredLeft);
    }

    // しきい値の線（注意 / 上限）。相対表示（未校正）では SPL しきい値と比較できないので描かない
    if (! relative)
    {
        g.setColour (theme::get (theme::ColourId::warn).withAlpha (0.6f));
        g.drawHorizontalLine ((int) yOf ((float) greenThresholdDb), area.getX(), area.getRight());
        g.setColour (theme::get (theme::ColourId::danger).withAlpha (0.7f));
        g.drawHorizontalLine ((int) yOf ((float) yellowThresholdDb), area.getX(), area.getRight());
    }

    if (! historySpl.empty())
    {
        juce::Path path;
        const auto n = (int) historySpl.size();

        // ウォーターフォール表示時は設定スパン（waterfallSpanSeconds）、通常は 60 分（historySeconds）の
        // スパンで描く（#162 / #81）。履歴自体は 60 分ぶん保持したまま末尾だけを使う
        const int spanSeconds = waterfallVisible ? waterfallSpanSeconds : historySeconds;
        const auto drawCount = juce::jmin (n, spanSeconds);
        const auto firstIndex = n - drawCount;

        for (int i = 0; i < drawCount; ++i)
        {
            const auto x = historyPointX (area.getX(), area.getWidth(), spanSeconds, drawCount, i);
            const auto db = juce::jlimit (dbLo, dbHi, historySpl[(size_t) (firstIndex + i)]);
            const auto y = yOf (db);

            if (i == 0)
                path.startNewSubPath (x, y);
            else
                path.lineTo (x, y);
        }

        g.setColour (frameColour);
        g.strokePath (path, juce::PathStrokeType (1.5f));
    }

}

void LiveModeOverlay::paintWaterfall (juce::Graphics& g, const juce::Rectangle<float>& area)
{
    // 横軸=時間（右が現在）・縦軸=対数周波数（下が低域）。上の SPL 推移と時間軸を揃える（仕様 5.4.1）
    if (waterfallImage.isValid())
        g.drawImageAt (waterfallImage, (int) area.getX(), (int) area.getY());

    // 縦軸の周波数ラベル（RTA と同じ系列の位置）
    drawOctaveLabelsAlongY (g, rtaCenters, area.getY(), area.getHeight(), area.getX());
}
void LiveModeOverlay::paintRta (juce::Graphics& g, const juce::Rectangle<float>& area)
{
    if (rtaCenters.empty() || area.getWidth() < 50.0f)
        return;

    const auto plot = area.withTrimmedBottom (14.0f);
    const auto count = (int) rtaCenters.size();
    const auto barWidth = plot.getWidth() / (float) count;

    // 表示レンジはフレーム内のピークから60 dB下まで（校正オフセットに影響されない）
    float peakLevel = -300.0f;

    for (const auto level : rtaLevels)
        peakLevel = juce::jmax (peakLevel, level);

    const auto rangeTop = peakLevel > -200.0f ? peakLevel : 0.0f;
    const auto rangeBottom = rangeTop - 60.0f;

    bool anySignal = false;
    for (int i = 0; i < count; ++i)
    {
        const auto db = rtaLevels[(size_t) i];

        if (db < -200.0f)
            continue;

        anySignal = true;
        const auto normalized = juce::jlimit (0.0f, 1.0f, (db - rangeBottom) / 60.0f);
        const auto h = normalized * plot.getHeight();
        const auto x = plot.getX() + (float) i * barWidth;

        g.setColour (theme::get (theme::ColourId::accent).withAlpha (0.65f));
        g.fillRect (x + 1.0f, plot.getBottom() - h, barWidth - 2.0f, h);
    }

    // 無音時の表示（OS音量0やマイク未接続等で入力がない場合）
    if (! anySignal)
    {
        g.setColour (theme::get (theme::ColourId::textDim));
        g.setFont (juce::Font (juce::FontOptions (13.0f)));
        g.drawText (strings::rtaNoSignal, plot, juce::Justification::centred);
    }

    drawOctaveLabels (g, rtaCenters, plot.getX(), plot.getWidth(), plot.getBottom() + 1.0f);

    // dB目盛り（issue #27）: 20 dB 刻みの水平グリッドと値。範囲はピーク-60 dB
    g.setFont (juce::Font (juce::FontOptions (11.5f)));

    for (auto db = std::ceil (rangeBottom / 20.0f) * 20.0f; db <= rangeTop; db += 20.0f)
    {
        const auto y = plot.getBottom() - (db - rangeBottom) / 60.0f * plot.getHeight();

        if (y < plot.getY() - 0.5f || y > plot.getBottom() + 0.5f)
            continue;

        g.setColour (theme::get (theme::ColourId::grid).withAlpha (0.45f));
        g.drawLine (plot.getX(), y, plot.getRight(), y);

        g.setColour (theme::get (theme::ColourId::gridText));
        g.drawText (juce::String (juce::roundToInt (db)), (int) plot.getX() + 2, (int) y - 8, 44, 16,
                    juce::Justification::centredLeft);
    }
}

void LiveModeOverlay::resized()
{
    // 2026-11 リデザイン: 左に大きな数字と統計、右に推移と RTA。操作はヘッダー右にまとめる
    for (auto* label : { &splLabel, &leqLabel, &peakLabel, &sessionLabel, &hintLabel })
        label->setVisible (false);

    auto bounds = getLocalBounds().reduced (24, 16);

    // ヘッダー（仕様 §4: H=52px）。右から戻る・しきい値ロック・しきい値・A/C/Z・Fast/Slow・
    // 出力中バッジ（最小幅 200px を最優先で確保。1100px でも潰れない）
    headerArea = bounds.removeFromTop (52);
    {
        auto controls = headerArea;
        exitButton.setBounds (controls.removeFromRight (132).withSizeKeepingCentre (132, 36));
        controls.removeFromRight (8);
        thresholdLockToggle.setBounds (controls.removeFromRight (108).withSizeKeepingCentre (108, 30));
        controls.removeFromRight (8);
        limitThresholdCombo.setBounds (controls.removeFromRight (78).withSizeKeepingCentre (78, 30));
        limitThresholdTitle.setBounds (controls.removeFromRight (32).withSizeKeepingCentre (32, 24));
        controls.removeFromRight (6);
        warnThresholdCombo.setBounds (controls.removeFromRight (78).withSizeKeepingCentre (78, 30));
        warnThresholdTitle.setBounds (controls.removeFromRight (32).withSizeKeepingCentre (32, 24));
        controls.removeFromRight (10);
        weightingCombo.setBounds (controls.removeFromRight (58).withSizeKeepingCentre (58, 30));
        controls.removeFromRight (6);
        timeConstantCombo.setBounds (controls.removeFromRight (96).withSizeKeepingCentre (96, 30));
        controls.removeFromRight (12);

        // 出力中バッジ: 200〜300px を保証する（1100px でも幅 2px に潰れない。仕様 §4）
        const auto badgeWidth = juce::jlimit (200, 300, juce::jmax (0, controls.getWidth() - 8));
        outputBadge.setBounds (controls.removeFromRight (badgeWidth).withSizeKeepingCentre (badgeWidth, 32));
    }

    // 安全表示帯（未校正 / しきい値超過の文字バッジ。paint が描く）
    noticeArea = bounds.removeFromTop (20);
    bounds.removeFromTop (6);

    footerArea = bounds.removeFromBottom (24);
    bounds.removeFromBottom (8);

    auto left = bounds.removeFromLeft ((int) (bounds.getWidth() * 0.54f));
    bounds.removeFromLeft (24);
    auto right = bounds;

    statStripArea = left.removeFromBottom (20);
    left.removeFromBottom (6);
    tilesArea = left.removeFromBottom (juce::jlimit (76, 106, left.getHeight() / 5));
    left.removeFromBottom (18);
    meterArea = left.removeFromBottom (40);
    left.removeFromBottom (10);
    numberArea = left;

    historyArea = right.removeFromTop ((int) (right.getHeight() * 0.56f));
    right.removeFromTop (14);
    rtaArea = right;

    {
        auto topBar = historyArea.reduced (10, 4).removeFromTop (22);
        topBar.removeFromLeft (92); // "Spectrograph" タイトル余白
        waterfallButton.setBounds (topBar.removeFromRight (88));
        for (auto* c : { &specSpanCombo, &specResCombo, &specRangeCombo, &specPaletteCombo })
            c->setVisible (waterfallVisible);
        if (waterfallVisible)
        {
            topBar.removeFromRight (4);
            specPaletteCombo.setBounds (topBar.removeFromRight (74));
            topBar.removeFromRight (4);
            specRangeCombo.setBounds (topBar.removeFromRight (84));
            topBar.removeFromRight (4);
            specResCombo.setBounds (topBar.removeFromRight (72));
            topBar.removeFromRight (4);
            specSpanCombo.setBounds (topBar.removeFromRight (56));
        }
    }

    waterfallImage = juce::Image(); // 大きさが変わったら作り直す
}

LiveModeOverlay::LiveSplHistorySnapshot LiveModeOverlay::getSplHistorySnapshot() const
{
    LiveSplHistorySnapshot snapshot;
    snapshot.historySpl.assign (historySpl.begin(), historySpl.end());
    snapshot.maxSplDb = liveMaxSplDb;
    snapshot.warningCount = liveWarningCount;
    snapshot.limitExceedCount = liveLimitExceedCount;
    return snapshot;
}

} // namespace eeq::ui
