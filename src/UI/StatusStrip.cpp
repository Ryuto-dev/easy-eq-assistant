#include "StatusStrip.h"

#include <algorithm>

#include "Buttons.h"
#include "Strings.h"
#include "Theme.h"

#include "../Core/Acoustics.h"
#include "../Core/SystemCorrection.h"

#include <cmath>
#include <limits>

namespace eeq::ui
{

StatusStrip::StatusStrip (UiContext& context)
    : ctx (context), refMeter (strings::refLabel), measMeter (strings::measLabel)
{
    for (auto* meter : { &refMeter, &measMeter })
    {
        meter->onClick = [this] { ctx.engine.clearClipLatches(); };
        meter->setTooltip (strings::meterTooltip);
        addAndMakeVisible (meter);
    }

    styleButton (liveButton, {}, "accent");
    liveButton.setButtonText (strings::tabLiveMode);
    liveButton.setTooltip (strings::liveModeTooltip);
    liveButton.onClick = [this] { if (onLiveModeRequested) onLiveModeRequested(); };
    addAndMakeVisible (liveButton);
}

juce::Colour StatusStrip::toneColour (Tone tone) const
{
    switch (tone)
    {
        case Tone::ok:     return theme::get (theme::ColourId::ok);
        case Tone::warn:   return theme::get (theme::ColourId::warn);
        case Tone::danger: return theme::get (theme::ColourId::danger);
        case Tone::accent: return theme::get (theme::ColourId::accent);
        case Tone::neutral:
        default:           return theme::get (theme::ColourId::textDim);
    }
}

void StatusStrip::update()
{
    auto& engine = ctx.engine;
    auto& measurement = engine.getMeasurement();

    // メーター
    auto toDb = [] (float linear) { return juce::Decibels::gainToDecibels (linear, -100.0f); };
    auto applyMeter = [&toDb] (const eeq::audio::MeterState& source, LevelMeter& target)
    {
        target.setLevels (toDb (source.peakLinear.load (std::memory_order_relaxed)),
                          toDb (source.rmsLinear.load (std::memory_order_relaxed)),
                          source.clip.load (std::memory_order_relaxed));
    };
    applyMeter (engine.getRefMeter(), refMeter);
    applyMeter (engine.getMeasMeter(), measMeter);

    std::vector<Pill> next;
    const auto rate = engine.getCurrentSampleRate();
    const auto deviceOpen = rate > 0.0 && engine.getSelectedInputDeviceName().isNotEmpty();

    // クリップ（起きたときだけ出す） - Tier 1: 絶対に消さない
    if (engine.getRefMeter().clip.load() || engine.getMeasMeter().clip.load())
    {
        Pill p { strings::statusInput, strings::inputMeterClipLabel, Tone::danger, Target::setup };
        p.priority = -1;
        p.isTier1 = true;
        next.insert (next.begin(), p);
    }

    // ゲイン設定後の過不足警告（1.2秒 EMA 平均 + ヒステリシス + 1.5秒持続判定でちらつき防止。実時間ベース）
    {
        const auto nowSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
        const auto dt = lastGainTickSec > 0.0 ? juce::jlimit (0.001, 0.5, nowSec - lastGainTickSec) : 0.033;
        lastGainTickSec = nowSec;
        const float alpha = 1.0f - std::exp ((float) (-dt / 1.2));

        const auto rawPeakDb = toDb (engine.getMeasMeter().peakLinear.load (std::memory_order_relaxed));
        if (! slowPeakInit)
        {
            slowPeakDb = rawPeakDb;
            slowPeakInit = true;
        }
        else
        {
            slowPeakDb += alpha * (rawPeakDb - slowPeakDb);
        }

        const auto signalActive = engine.isNoiseAudible()
                               || engine.getExcitationSource() == eeq::audio::AudioEngine::ExcitationSource::external;
        if (! ctx.state.gainConfigured.load (std::memory_order_relaxed) || ! deviceOpen || ! signalActive)
        {
            gainWarning = GainWarn::none;
            gainWarnEnterSec = 0.0;
            gainWarnExitSec = 0.0;
        }
        else
        {
            if (gainWarning == GainWarn::none)
            {
                if (slowPeakDb > -3.0f)
                {
                    gainWarnEnterSec += dt;
                    if (gainWarnEnterSec >= 1.5)
                    {
                        gainWarning = GainWarn::high;
                        gainWarnEnterSec = 0.0;
                    }
                }
                else if (slowPeakDb < -42.0f)
                {
                    gainWarnEnterSec += dt;
                    if (gainWarnEnterSec >= 1.5)
                    {
                        gainWarning = GainWarn::low;
                        gainWarnEnterSec = 0.0;
                    }
                }
                else
                {
                    gainWarnEnterSec = 0.0;
                }
            }
            else if (gainWarning == GainWarn::high)
            {
                if (slowPeakDb < -5.5f)
                {
                    gainWarnExitSec += dt;
                    if (gainWarnExitSec >= 1.5)
                    {
                        gainWarning = GainWarn::none;
                        gainWarnExitSec = 0.0;
                    }
                }
                else
                {
                    gainWarnExitSec = 0.0;
                }
            }
            else // GainWarn::low
            {
                if (slowPeakDb > -37.0f)
                {
                    gainWarnExitSec += dt;
                    if (gainWarnExitSec >= 1.5)
                    {
                        gainWarning = GainWarn::none;
                        gainWarnExitSec = 0.0;
                    }
                }
                else
                {
                    gainWarnExitSec = 0.0;
                }
            }
        }

        if (gainWarning != GainWarn::none && ! engine.getMeasMeter().clip.load())
        {
            Pill p { strings::statusInput,
                     gainWarning == GainWarn::high ? juce::String (u8"⚠ 過大（クリップ注意）")
                                                   : juce::String (u8"⚠ ゲイン不足"),
                     Tone::warn, Target::rta };
            p.priority = 0;
            next.push_back (p);
        }
    }

    // 出力 ON - Tier 1: 絶対に消さない（ソース名＋dBFS＋ch、onDanger 文字）
    {
        Pill p { strings::statusOutput, {}, Tone::neutral, Target::measure };
        if (engine.isNoiseAudible())
        {
            using Source = eeq::audio::AudioEngine::ExcitationSource;
            juce::String name;
            switch (engine.getExcitationSource())
            {
                case Source::sweep:       name = strings::excitationSweep; break;
                case Source::wavFile:     name = strings::excitationWav; break;
                case Source::external:    name = strings::excitationExternal; break;
                case Source::tone1k:      name = strings::excitationCalTone; break;
                case Source::bandNoise1k: name = strings::excitationCalBandNoise; break;
                case Source::pinkNoise:
                default:                  name = strings::excitationPinkNoise; break;
            }
            // ch 情報を追加（出力ルーティングマスクから "ch1" / "ch1+2" などを整形）
            const auto outLabel = eeq::audio::AudioEngine::formatOutputChannels (engine.getOutputRoutingMask());
            p.value = juce::String (u8"● ON  ") + juce::String (engine.getNoiseLevelDb(), 1) + " dBFS  " + name
                    + (outLabel.isNotEmpty() ? " " + outLabel : juce::String());
            p.tone = Tone::danger; // 赤背景
            p.isTier1 = true;
        }
        else
        {
            p.value = "OFF";
            p.tone = Tone::neutral;
        }
        p.priority = 5; // 出力 OFF は Tier 3 と Tier 2 の間に畳む
        next.push_back (p);
    }

    // 遅延
    {
        Pill p { strings::delayLabel, {}, Tone::neutral, Target::delay };
        const auto samples = ctx.state.appliedDelaySamples.load();

        if (std::abs (samples) < 0.5)
        {
            p.value = strings::statusDelayNone;
            p.tone = measurement.isMeasuring() ? Tone::warn : Tone::neutral;
        }
        else
        {
            p.value = juce::String (eeq::acoustics::delayMsForSamples (samples, rate > 0.0 ? rate : 48000.0), 2) + " ms";
            p.tone = Tone::ok;
        }
        p.priority = 1;
        next.push_back (p);
    }

    // 平均
    {
        Pill p { strings::statusAverages, {}, Tone::neutral, Target::measure };
        const auto averages = measurement.getAverages();
        const auto capacity = measurement.getAverageCapacity();

        if (! measurement.isMeasuring())
            p.value = strings::statusStopped;
        else
        {
            p.value = juce::String (averages)
                    + (capacity < std::numeric_limits<int>::max() ? " / " + juce::String (capacity) : juce::String());
            p.tone = averages >= 2 ? Tone::ok : Tone::warn;
        }
        p.priority = 2;
        next.push_back (p);
    }

    // ループバック補正 - ctx.correction.matches(latestFrame) を確認し、失効時は「⚠ 補正要再測」
    {
        Pill p { strings::statusCorrection, {}, Tone::neutral, Target::setup };
        const auto on = ctx.correction.isActive() && ctx.state.loopbackEnabled.load();

        // 最新フレームとの整合性チェック（生の最新フレームで評価する: 仕様 §2.1）
        // まだ測定結果が無いときは「失効」と断定しない（測った時点で不一致なら再測表示）
        const auto latestFrame = measurement.getLatestFrame();
        const bool matches = latestFrame == nullptr || ctx.correction.matches (*latestFrame, ctx.currentReferenceMode());

        if (on && matches)
        {
            p.value = strings::statusOn;
            p.tone = Tone::ok;
        }
        else if (on && ! matches)
        {
            p.value = juce::String (u8"⚠ ") + strings::statusCorrectionStale; // "補正要再測"
            p.tone = Tone::warn;
        }
        else
        {
            p.value = strings::statusNone;
            p.tone = Tone::neutral;
        }
        p.priority = 3;
        next.push_back (p);
    }

    // マイク補正
    {
        Pill p { strings::statusMic, {}, Tone::neutral, Target::setup };
        if (ctx.state.micCalibration != nullptr)
        {
            p.value = ctx.state.micCalibration->name.upToLastOccurrenceOf (".", false, false);
            if (p.value.length() > 14)
                p.value = p.value.substring (0, 13) + juce::String (u8"…");
            p.tone = Tone::ok;
        }
        else
        {
            p.value = strings::statusNone;
        }
        p.priority = 11; // Tier 3（狭い幅で先に畳む）
        next.push_back (p);
    }

    // SPL 校正 - 未校正時は「⚠ SPL未校正」と文字明記（入力デバイス別の校正値を見る）
    {
        Pill p { strings::statusCalibration, {}, Tone::neutral, Target::rta };
        const auto calibrated = std::abs (engine.getSplAnalyzer().getCalibrationOffsetDb()) > 1.0e-6;
        if (calibrated)
        {
            p.value = strings::statusDone;
            p.tone = Tone::ok;
        }
        else
        {
            p.value = juce::String (u8"⚠ ") + strings::statusNotCalibrated; // "SPL未校正"
            p.tone = Tone::warn;
        }
        p.priority = 4;
        next.push_back (p);
    }

    // 入出力
    {
        Pill p { strings::statusIo, {}, Tone::neutral, Target::setup };
        if (! deviceOpen)
        {
            p.value = strings::noDeviceInfo;
            p.tone = Tone::danger;
        }
        else
        {
            p.value = juce::String (rate / 1000.0, rate == std::floor (rate / 1000.0) * 1000.0 ? 0 : 1) + juce::String (u8" kHz · ")
                    + juce::String (engine.getCurrentBufferSize());
        }
        p.priority = 13; // Tier 3（狭い幅で最初に畳む）
        next.push_back (p);
    }

    // クロック
    {
        Pill p { strings::statusClock, {}, Tone::ok, Target::setup };
        const auto sameDevice = engine.getSelectedInputDeviceName() == engine.getSelectedOutputDeviceName();
        const auto compensating = measurement.getCompensatedDriftPpm();

        if (sameDevice)
            p.value = strings::statusClockSame;
        else if (compensating != 0.0f)
        {
            p.value = strings::statusClockCompensating + (compensating > 0 ? "+" : "")
                    + juce::String (juce::roundToInt (compensating)) + " ppm";
            p.tone = Tone::accent;
        }
        else
        {
            p.value = strings::statusClockSeparate;
            p.tone = Tone::neutral;
        }
        p.priority = 12; // Tier 3
        next.push_back (p);
    }

    auto& venue = ctx.project.currentVenue();
    const auto newVenue = venue.name;
    const auto newSystem = ctx.state.currentSystemName.isNotEmpty() ? ctx.state.currentSystemName
                                                                      : juce::String (strings::systemsAll);

    juce::String signature = newVenue + "|" + newSystem;
    for (const auto& p : next)
        signature << "|" << p.value << (int) p.tone << (p.isTier1 ? 1 : 0);

    if (signature != lastSignature)
    {
        lastSignature = signature;
        pills = std::move (next);
        venueName = newVenue;
        systemName = newSystem;
        layoutPills();
        repaint();
    }
}

void StatusStrip::resized()
{
    auto area = getLocalBounds().reduced (14, 0);

    brandArea = area.removeFromLeft (92);
    liveButton.setBounds (area.removeFromRight (84).withSizeKeepingCentre (84, 30));
    area.removeFromRight (12);

    const auto meterWidth = getWidth() >= 1400 ? 120 : 96;
    measMeter.setBounds (area.removeFromRight (meterWidth).withSizeKeepingCentre (meterWidth, 26));
    area.removeFromRight (8);
    refMeter.setBounds (area.removeFromRight (meterWidth).withSizeKeepingCentre (meterWidth, 26));
    area.removeFromRight (14);

    contextArea = area.removeFromLeft (juce::jlimit (160, 300, area.getWidth() / 4));
    area.removeFromLeft (10);
    pillArea = area;
    layoutPills();
}

void StatusStrip::layoutPills()
{
    // 幅に収まるまで優先度の低い項目から隠す（Tier 1 は絶対に隠さない）
    const juce::Font titleFont (juce::FontOptions (12.0f));
    const juce::Font valueFont (juce::FontOptions (13.5f));

    auto widthOf = [&] (const Pill& p)
    {
        return (int) std::ceil (juce::jmax (juce::GlyphArrangement::getStringWidth (titleFont, p.title),
                                            juce::GlyphArrangement::getStringWidth (valueFont, p.value))) + 24;
    };

    std::vector<int> visible;
    for (size_t i = 0; i < pills.size(); ++i)
        visible.push_back ((int) i);

    auto totalWidth = [&]
    {
        int w = 0;
        for (auto i : visible)
            w += widthOf (pills[(size_t) i]) + 6;
        return w;
    };

    while (! visible.empty() && totalWidth() > pillArea.getWidth())
    {
        // Tier 1 (isTier1) は除外して最も優先度の低いものを探す
        auto worst = std::max_element (visible.begin(), visible.end(), [&] (int a, int b)
        {
            const auto& pa = pills[(size_t) a];
            const auto& pb = pills[(size_t) b];
            if (pa.isTier1 != pb.isTier1)
                return pa.isTier1; // Tier 1 でない方が「より悪い（消せる）」
            return pa.priority < pb.priority;
        });

        if (worst == visible.end() || pills[(size_t) *worst].isTier1)
            break; // すべて Tier 1 ならこれ以上削れない

        visible.erase (worst);
    }

    for (auto& p : pills)
        p.bounds = {};

    auto x = pillArea.getX();
    for (auto i : visible)
    {
        auto& p = pills[(size_t) i];
        const auto w = widthOf (p);
        p.bounds = { x, pillArea.getCentreY() - 20, w, 40 };
        x += w + 6;
    }
}

void StatusStrip::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::sidebarBackground));
    g.setColour (theme::get (theme::ColourId::controlOutline));
    g.fillRect (getLocalBounds().removeFromBottom (1));

    // ロゴ
    g.setColour (theme::get (theme::ColourId::accent));
    g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)).withExtraKerningFactor (0.08f));
    g.drawText ("EASY EQ", brandArea, juce::Justification::centredLeft);

    // 会場 › 系統（クリック可能）
    {
        auto r = contextArea;
        // contextArea 高さ 56px に 2 行収めるためフォントサイズを少し下げ、
        // singleLine=true であふれをクリッピングする
        const float venueFontSize = 12.0f; // 最小 12.0pt（仕様 §5）
        const float systemFontSize = 13.0f;
        const int topPadding = 3;
        const int bottomPadding = 3;
        const int lineGap = 1;

        auto topHalf = r.removeFromTop (r.getHeight() / 2);
        auto bottomHalf = r;

        g.setColour (theme::get (theme::ColourId::textDim));
        g.setFont (juce::Font (juce::FontOptions (venueFontSize)));
        g.drawText (venueName.isNotEmpty() ? venueName : juce::String (strings::statusNoVenue),
                    topHalf.withTrimmedTop (topPadding).withTrimmedBottom (lineGap),
                    juce::Justification::bottomLeft, true); // singleLine = true

        g.setColour (theme::get (theme::ColourId::text));
        g.setFont (juce::Font (juce::FontOptions (systemFontSize, juce::Font::bold)));
        g.drawText (strings::statusSystemPrefix + systemName,
                    bottomHalf.withTrimmedBottom (bottomPadding).withTrimmedTop (lineGap),
                    juce::Justification::topLeft, true); // singleLine = true
    }

    for (const auto& p : pills)
    {
        if (p.bounds.isEmpty())
            continue;

        const auto colour = toneColour (p.tone);
        const auto r = p.bounds.toFloat();
        const auto isOutputOn = p.tone == Tone::danger && p.title == strings::statusOutput;

        if (isOutputOn)
        {
            // 発振中は赤地＋白文字（onDanger）で絶対に見落とさない（仕様 §2.1 / §5）
            g.setColour (theme::get (theme::ColourId::danger));
            g.fillRoundedRectangle (r, 6.0f);
        }
        else if (p.tone == Tone::danger || p.tone == Tone::warn)
        {
            g.setColour (colour.withAlpha (0.12f));
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (colour.withAlpha (0.5f));
            g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
        }

        auto inner = p.bounds.reduced (12, 3);
        g.setColour (isOutputOn ? theme::get (theme::ColourId::onDanger).withAlpha (0.85f)
                                : theme::get (theme::ColourId::textDim));
        g.setFont (juce::Font (juce::FontOptions (12.0f)));
        g.drawText (p.title, inner.removeFromTop (16), juce::Justification::bottomLeft);

        if (isOutputOn)
            g.setColour (theme::get (theme::ColourId::onDanger));
        else
            g.setColour (p.tone == Tone::neutral ? theme::get (theme::ColourId::text) : colour);
        g.setFont (juce::Font (juce::FontOptions (13.5f)));
        g.drawText (p.value, inner, juce::Justification::centredLeft);
    }
}

void StatusStrip::mouseMove (const juce::MouseEvent& event)
{
    bool overPill = false;
    bool overContext = contextArea.contains (event.getPosition());

    for (const auto& p : pills)
        if (p.bounds.contains (event.getPosition()) && p.target != Target::none)
            overPill = true;

    setMouseCursor ((overPill || overContext) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void StatusStrip::mouseUp (const juce::MouseEvent& event)
{
    if (event.mouseWasDraggedSinceMouseDown())
        return;

    // 会場・系統エリアクリック: 系統セレクタ（全系統 + 現在の会場の系統 + 会場・系統管理）を出す（P3-4）
    if (contextArea.contains (event.getPosition()))
    {
        juce::PopupMenu menu;
        const auto& systems = ctx.project.currentVenue().systems;
        const auto current = ctx.state.currentSystemName;

        // 1 = 「全系統」。MainComponent 側は systemName が空かどうかで判定するため、明示的な名前を渡す
        menu.addItem (1, strings::systemsAll, true, current.isEmpty() || current == juce::String (strings::systemsAll));

        int itemId = 2;

        for (const auto& system : systems)
            menu.addItem (itemId++, system.name, true, current == system.name);

        menu.addSeparator();
        menu.addItem (1000, juce::String (u8"会場・系統管理を開く…"));

        juce::Component::SafePointer<StatusStrip> safeThis (this);

        menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (contextArea)),
                            [safeThis] (int result)
                            {
                                if (safeThis == nullptr || result == 0)
                                    return;

                                if (result == 1)
                                {
                                    if (safeThis->onSystemSelected)
                                        safeThis->onSystemSelected (strings::systemsAll);

                                    return;
                                }

                                if (result == 1000)
                                {
                                    if (safeThis->onSystemSwitchRequested)
                                        safeThis->onSystemSwitchRequested();

                                    return;
                                }

                                const auto index = result - 2;
                                const auto& list = safeThis->ctx.project.currentVenue().systems;

                                if (index >= 0 && index < (int) list.size() && safeThis->onSystemSelected)
                                    safeThis->onSystemSelected (list[(size_t) index].name);
                            });
        return;
    }

    for (const auto& p : pills)
        if (p.bounds.contains (event.getPosition()) && p.target != Target::none && onNavigate)
        {
            onNavigate (p.target);
            return;
        }
}

} // namespace eeq::ui