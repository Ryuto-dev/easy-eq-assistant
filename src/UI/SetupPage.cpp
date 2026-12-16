#include "SetupPage.h"

#include "Buttons.h"
#include "Strings.h"
#include "Theme.h"

#include "../Core/Log.h"

#include <cmath>

namespace eeq::ui
{

void ChecklistContent::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    // 確認リストのカード（上部はオーディオ I/O パネルが占める）
    const auto count = juce::jmax (1, (int) owner.checks.size());
    const auto checklistTop = TopBar::preferredHeight + 18;
    const auto checklistHeight = 40 + count * 52 + 16;
    const auto checklistBounds = juce::Rectangle<int> (0, checklistTop, getWidth(), checklistHeight);
    const auto card = checklistBounds.toFloat().reduced (0.5f);
    g.setColour (theme::get (theme::ColourId::raised));
    g.fillRoundedRectangle (card, 10.0f);
    g.setColour (theme::get (theme::ColourId::controlOutline));
    g.drawRoundedRectangle (card, 10.0f, 1.0f);

    auto rows = checklistBounds.reduced (20, 0);
    g.setColour (theme::get (theme::ColourId::text));
    g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
    g.drawText (strings::setupChecklistTitle, rows.removeFromTop (40), juce::Justification::centredLeft);

    const int rowHeight = 52;

    for (size_t i = 0; i < owner.checks.size(); ++i)
    {
        const auto& c = owner.checks[i];
        auto r = rows.removeFromTop (rowHeight);

        if (i > 0)
        {
            g.setColour (theme::get (theme::ColourId::controlOutline).withAlpha (0.6f));
            g.fillRect (r.getX(), r.getY(), r.getWidth(), 1);
        }

        juce::Colour colour;
        juce::String mark;
        switch (c.state)
        {
            case SetupPage::State::ok:       colour = theme::get (theme::ColourId::ok);     mark = "OK"; break;
            case SetupPage::State::warn:     colour = theme::get (theme::ColourId::warn);   mark = strings::checkMarkWarn; break;
            case SetupPage::State::bad:      colour = theme::get (theme::ColourId::danger); mark = strings::checkMarkBad; break;
            case SetupPage::State::optional: colour = theme::get (theme::ColourId::textDim); mark = strings::checkMarkOptional; break;
            case SetupPage::State::info:
            default:                         colour = theme::get (theme::ColourId::accent); mark = strings::checkMarkTodo; break;
        }

        auto badge = r.removeFromLeft (64).withSizeKeepingCentre (56, 22).toFloat();
        g.setColour (colour.withAlpha (0.14f));
        g.fillRoundedRectangle (badge, 11.0f);
        g.setColour (colour);
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold))); // 最小 12.0pt
        g.drawText (mark, badge, juce::Justification::centred);

        r.removeFromLeft (8);
        r.removeFromRight (180);
        g.setColour (theme::get (theme::ColourId::text));
        g.setFont (juce::Font (juce::FontOptions (14.0f)));
        g.drawText (c.title, r.removeFromLeft (170), juce::Justification::centredLeft, true);
        g.setColour (theme::get (theme::ColourId::textDim));
        g.setFont (juce::Font (juce::FontOptions (13.0f)));
        g.drawText (c.detail, r, juce::Justification::centredLeft, true);
    }
}

SetupPage::SetupPage (UiContext& context)
    : ctx (context), devicePanel (context.engine), checklistContent (*this)
{
    devicePanel.onError = [this] (const juce::String& message) { if (onError) onError (message); };
    checklistContent.addAndMakeVisible (devicePanel);

    styleButton (resetDataButton, {}, "ghost");
    resetDataButton.setButtonText (strings::resetSessionDataButton);
    resetDataButton.setTooltip (strings::resetSessionDataConfirmMessage);
    resetDataButton.onClick = [this] { if (onResetDataRequested) onResetDataRequested(); };
    addAndMakeVisible (resetDataButton);

    styleButton (startButton, {}, "primary");
    // 仕様 §3.1: 右下は「チューニングへ進む →」。新規文言はまず u8 リテラルで置く（T012 で Strings.h へ整理）
    startButton.setButtonText (juce::String (u8"チューニングへ進む  →"));
    startButton.onClick = [this] { if (onNavigate) onNavigate (Destination::measure); };
    addAndMakeVisible (startButton);

    // チェックリスト用 Viewport 設定（I/O パネルもこの中に入れて 1100×700 で見切れさせない）
    checklistViewport.setViewedComponent (&checklistContent, false);
    checklistViewport.setScrollBarsShown (true, false);
    checklistViewport.setScrollBarThickness (8);
    addAndMakeVisible (checklistViewport);

    evaluate();
}

void SetupPage::evaluate()
{
    auto& engine = ctx.engine;
    std::vector<Check> next;

    const auto rate = engine.getCurrentSampleRate();
    const auto inputName = engine.getSelectedInputDeviceName();
    const auto outputName = engine.getSelectedOutputDeviceName();
    const auto deviceOpen = rate > 0.0 && inputName.isNotEmpty();

    // 1. 機器
    {
        Check c { strings::checkDeviceTitle, {}, State::ok, true, Destination::measure, {} };
        if (! deviceOpen)
        {
            c.state = State::bad;
            c.detail = strings::checkDeviceMissing;
        }
        else
        {
            c.detail = inputName + juce::String (u8" → ") + outputName + juce::String (u8"  ·  ") + juce::String (juce::roundToInt (rate)) + " Hz";
        }
        next.push_back (c);
    }

    // 2. マイクの入力レベル（一度設定したら OK に固定し、閾値付近の揺れで ✓ をちらつかせない。
    //    設定後の過不足警告は平均化したうえでステータス帯に別枠表示する）
    {
        Check c { strings::checkInputTitle, {}, State::info, true, Destination::gainAssist, strings::checkOpenGainAssist };
        const auto nowSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
        const auto dt = lastPeakTickSec > 0.0 ? juce::jlimit (0.001, 0.5, nowSec - lastPeakTickSec) : 0.033;
        lastPeakTickSec = nowSec;
        const float alpha = 1.0f - std::exp ((float) (-dt / 0.4));

        const auto rawPeakDb = juce::Decibels::gainToDecibels (engine.getMeasMeter().peakLinear.load(), -100.0f);
        if (! smoothedPeakInit)
        {
            smoothedPeakDb = rawPeakDb;
            smoothedPeakInit = true;
        }
        else
        {
            smoothedPeakDb += alpha * (rawPeakDb - smoothedPeakDb);
        }
        ctx.state.smoothedMeasPeakDb.store (smoothedPeakDb, std::memory_order_relaxed);

        const auto externalSource = engine.getExcitationSource() == eeq::audio::AudioEngine::ExcitationSource::external;
        const auto signalActive = engine.isNoiseAudible() || externalSource;
        const auto inputPresent = smoothedPeakDb > -60.0f;

        if (! deviceOpen)
        {
            optimalHoldSec = 0.0;
            c.state = State::bad;
            c.detail = strings::checkDeviceMissing;
        }
        else if (ctx.state.gainConfigured.load (std::memory_order_relaxed))
        {
            c.state = State::ok;
            c.detail = juce::String (u8"設定済み（入力確認OK）");
        }
        else if (! inputPresent)
        {
            optimalHoldSec = 0.0;
            c.state = State::info;
            c.detail = signalActive ? juce::String (u8"入力が小さいです。ゲイン設定アシストで調整してください")
                                    : strings::checkInputPlayNoise;
        }
        else if (smoothedPeakDb >= -40.0f && smoothedPeakDb <= -6.0f && ! engine.getMeasMeter().clip.load())
        {
            optimalHoldSec += dt;
            if (optimalHoldSec >= 1.5)
            {
                ctx.state.gainConfigured.store (true, std::memory_order_relaxed);
                c.state = State::ok;
                c.detail = juce::String (u8"設定済み（入力確認OK）");
            }
            else
            {
                c.state = State::info;
                c.detail = juce::String (u8"レベル確認中... ") + juce::String (smoothedPeakDb, 1) + " dBFS";
            }
        }
        else
        {
            optimalHoldSec = 0.0;
            c.state = State::info;
            c.detail = juce::String (u8"ゲイン設定アシストで調整してください（現在 ")
                     + juce::String (smoothedPeakDb, 1) + juce::String (u8" dBFS）");
        }
        next.push_back (c);
    }

    // 3. Ref
    {
        Check c { strings::checkRefTitle, {}, State::ok, true, Destination::measure, {} };
        if (engine.isRefInternal())
            c.detail = strings::checkRefInternal;
        else if (engine.getRefChannel() < 0)
        {
            c.state = State::bad;
            c.detail = strings::checkRefMissing;
        }
        else
        {
            const auto refPeak = juce::Decibels::gainToDecibels (engine.getRefMeter().peakLinear.load(), -100.0f);
            c.detail = strings::checkRefExternal + juce::String (engine.getRefChannel() + 1);
            if (engine.isNoiseAudible() && refPeak < -60.0f)
            {
                c.state = State::warn;
                c.detail << strings::checkRefSilent;
            }
        }
        next.push_back (c);
    }

    // 4. クロック
    {
        Check c { strings::checkClockTitle, {}, State::ok, true, Destination::measure, {} };
        if (inputName == outputName)
            c.detail = strings::checkClockSame;
        else
        {
            const auto ppm = engine.getMeasurement().getCompensatedDriftPpm();
            c.detail = ppm != 0.0f ? strings::checkClockCompensating + juce::String (juce::roundToInt (ppm)) + " ppm"
                                   : juce::String (strings::checkClockSeparate);
        }
        next.push_back (c);
    }

    // 5. ループバック補正（任意）
    {
        Check c { strings::checkLoopbackTitle, {}, State::optional, false, Destination::loopback, strings::checkOpenLoopback };
        if (ctx.correction.isActive() && ctx.state.loopbackEnabled.load())
        {
            c.state = State::ok;
            c.detail = strings::checkLoopbackOn;
        }
        else
        {
            c.detail = strings::checkLoopbackOff;
        }
        next.push_back (c);
    }

    // 6. マイク補正（任意。ロードマップ B-5）
    {
        Check c { strings::checkMicTitle, {}, State::optional, false, Destination::micCalibration, strings::checkMicLoad };
        if (const auto& cal = ctx.state.micCalibration; cal != nullptr)
        {
            c.state = State::ok;
            c.detail = cal->name + "  (" + juce::String ((int) cal->freqHz.size()) + strings::checkMicPoints
                     + juce::String (juce::roundToInt (cal->freqHz.front())) + " Hz - "
                     + juce::String (cal->freqHz.back() / 1000.0, 1) + " kHz"
                     + (cal->phaseDeg.empty() ? juce::String() : juce::String (strings::checkMicWithPhase)) + ")";
            c.actionText = strings::checkMicRemove;
        }
        else
        {
            c.detail = strings::checkMicNone;
        }
        next.push_back (c);
    }

    // 7. SPL 校正（任意・入力デバイス別）
    {
        Check c { strings::checkSplTitle, {}, State::optional, false, Destination::splCalibration, strings::checkOpenSpl };
        const auto offset = engine.getSplAnalyzer().getCalibrationOffsetDb();
        if (std::abs (offset) > 1.0e-6)
        {
            c.state = State::ok;
            c.detail = strings::checkSplDone + juce::String (offset, 1) + " dB";
        }
        else
        {
            c.detail = strings::checkSplNotYet;
        }
        next.push_back (c);
    }

    bool allRequiredOk = true, anyProblem = false;
    juce::String sig;
    for (const auto& c : next)
    {
        if (c.required && c.state != State::ok)
            allRequiredOk = false;
        if (c.required && (c.state == State::bad || c.state == State::warn))
            anyProblem = true;
        sig << c.detail << (int) c.state << "|";
    }

    // 入力レベルが「ノイズを出して確認」のままなら完了扱いにしない（一度は確かめてほしい）。
    // ただし一度 OK になったら、ノイズを止めても完了のままにする
    if (allRequiredOk)
        inputVerified = true;
    if (! deviceOpen)
        inputVerified = false;

    // isReady() 判定から isNoiseAudible() 必須条件を外す:
    // デバイス正常オープン & 入力確認（外部音楽ソース含む）で完了 ✓ にする
    ready = deviceOpen && inputVerified && ! anyProblem;
    attention = anyProblem;

    if (sig != signature)
    {
        signature = sig;
        const bool countChanged = checks.size() != next.size();
        checks = std::move (next);

        if (countChanged || actionButtons.size() != (int) checks.size())
        {
            actionButtons.clear();
            for (size_t i = 0; i < checks.size(); ++i)
            {
                auto* button = actionButtons.add (new juce::TextButton());
                styleButton (*button);
                const auto destination = checks[i].destination;
                button->onClick = [this, destination]
                {
                    if (destination == Destination::micCalibration)
                        chooseMicCalibration();
                    else if (destination == Destination::loopback && onStartLoopbackCalibration)
                        onStartLoopbackCalibration(); // ループバック校正を直接開始する（P3-1）
                    else if (onNavigate)
                        onNavigate (destination);
                };
                checklistContent.addAndMakeVisible (button);
            }
        }

        for (size_t i = 0; i < checks.size(); ++i)
        {
            actionButtons[(int) i]->setButtonText (checks[i].actionText);
            actionButtons[(int) i]->setVisible (checks[i].actionText.isNotEmpty());
        }

        resized();
        checklistContent.repaint();
    }
}

void SetupPage::restoreMicCalibration (UiContext& context)
{
    const auto text = context.settings.getValue ("micCalibrationText");
    if (text.isEmpty())
        return;

    juce::String error;
    context.state.micCalibration = eeq::core::MicCalibration::parse (text, context.settings.getValue ("micCalibrationName"), error);
    eeq::log::write (context.state.micCalibration != nullptr ? "mic calibration restored: " + context.settings.getValue ("micCalibrationName")
                                                              : "mic calibration restore FAILED: " + error);
}

void SetupPage::chooseMicCalibration()
{
    // 読み込み済みなら外す
    if (ctx.state.micCalibration != nullptr)
    {
        ctx.state.micCalibration = nullptr;
        ctx.settings.removeValue ("micCalibrationText");
        ctx.settings.removeValue ("micCalibrationName");
        eeq::log::write ("mic calibration: removed");
        evaluate();
        return;
    }

    auto chooser = std::make_shared<juce::FileChooser> (strings::checkMicLoad,
                                                        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                        "*.txt;*.frd;*.cal;*.csv");
    juce::Component::SafePointer<SetupPage> safeThis (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safeThis, chooser] (const juce::FileChooser& fc)
                          {
                              const auto file = fc.getResult();
                              if (safeThis == nullptr || file == juce::File())
                                  return;

                              juce::String error;
                              const auto text = file.loadFileAsString();
                              auto cal = eeq::core::MicCalibration::parse (text, file.getFileName(), error);

                              if (cal == nullptr)
                              {
                                  juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, strings::checkMicTitle,
                                                                          strings::checkMicLoadFailed + "\n" + error, strings::okButton,
                                                                          safeThis.getComponent(), nullptr);
                                  return;
                              }

                              auto& c = safeThis->ctx;
                              c.state.micCalibration = std::move (cal);
                              c.settings.setValue ("micCalibrationText", text);
                              c.settings.setValue ("micCalibrationName", file.getFileName());
                              c.settings.saveIfNeeded();
                              eeq::log::write ("mic calibration: loaded " + file.getFullPathName() + " ("
                                               + juce::String ((int) c.state.micCalibration->freqHz.size()) + " points)");
                              safeThis->evaluate();
                          });
}

void SetupPage::timerTick()
{
    devicePanel.timerTick();
    evaluate();
}

void SetupPage::resized()
{
    auto area = getLocalBounds().reduced (24, 18);
    area.removeFromTop (58); // 見出し

    // 下部フッター（「測定データリセット」左 / 「測定へ進む →」右）は固定。スクロール領域と絶対に重ねない
    auto footer = area.removeFromBottom (40);
    resetDataButton.setBounds (footer.removeFromLeft (176).withSizeKeepingCentre (176, 34));
    startButton.setBounds (footer.removeFromRight (220).withSizeKeepingCentre (220, 36));
    area.removeFromBottom (8);

    checklistArea = area;
    checklistViewport.setBounds (checklistArea);

    // Viewport 内コンテンツ: オーディオ I/O パネル（232px）＋確認リスト
    const auto count = juce::jmax (1, (int) checks.size());
    const auto checklistTop = TopBar::preferredHeight + 18;
    const auto checklistHeight = 40 + count * 52 + 16;
    const auto contentWidth = juce::jmax (320, checklistArea.getWidth() - 8); // スクロールバー分
    const auto contentHeight = juce::jmax (checklistArea.getHeight(), checklistTop + checklistHeight + 8);
    checklistContent.setSize (contentWidth, contentHeight);

    devicePanel.setBounds (0, 0, contentWidth, TopBar::preferredHeight);

    // ChecklistContent::paint と同じ 52px 行で操作ボタンを並べる
    auto rows = juce::Rectangle<int> (0, checklistTop, contentWidth, checklistHeight).reduced (20, 0).withTrimmedTop (40);

    for (int i = 0; i < actionButtons.size(); ++i)
    {
        auto r = rows.removeFromTop (52);
        actionButtons[i]->setBounds (r.removeFromRight (170).withSizeKeepingCentre (170, 28));
    }
}

void SetupPage::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    auto area = getLocalBounds().reduced (24, 18);
    auto header = area.removeFromTop (58);
    g.setColour (theme::get (theme::ColourId::text));
    g.setFont (juce::Font (juce::FontOptions (22.0f, juce::Font::bold)));
    g.drawText (strings::setupTitle, header.removeFromTop (30), juce::Justification::centredLeft);
    g.setColour (theme::get (theme::ColourId::textDim));
    g.setFont (juce::Font (juce::FontOptions (13.0f)));
    g.drawText (strings::setupLead, header, juce::Justification::centredLeft, true);

    // 確認リストのカードは Viewport 内のコンテンツ (ChecklistContent) に描画される
}

} // namespace eeq::ui