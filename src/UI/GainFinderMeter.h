#pragma once

#include "Core/JuceModules.h"
#include "Theme.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace eeq::ui
{

// Yamaha TF シリーズの GainFinder 風レベルアシストメーター。
// - 0.4 s 時定数の EMA 平滑で境界付近のちらつきを抑える
// - ±1.5 dB のヒステリシスで状態（不足 / 最適 / 過大 / CLIP）を安定判定する
// - 最適ゾーン中央のダイヤ（ターゲットLED）が緑に点灯し、不足/過大時は方向矢印で案内する
// - 最適ゾーンに 1.5 秒連続滞在すると onStableOptimal を1度通知し、設定完了を自動ラッチできる
class GainFinderMeter final : public juce::Component
{
public:
    enum class Zone { idle, low, optimal, high, clip };

    std::function<void()> onStableOptimal;

    void resetLatch() noexcept
    {
        optimalHoldSec = 0.0;
        latchNotified = false;
    }

    void update (bool signalActive, float rawPeakDb, float rawRmsDb, double expectedRiseDb, bool clipped)
    {
        const auto nowSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
        const auto dt = lastUpdateSec > 0.0 ? juce::jlimit (0.001, 0.5, nowSec - lastUpdateSec) : 0.033;
        lastUpdateSec = nowSec;
        const float alpha = 1.0f - std::exp ((float) (-dt / 0.4));

        if (! initialized)
        {
            smoothPeakDb = rawPeakDb;
            smoothRmsDb = rawRmsDb;
            initialized = true;
        }
        else
        {
            smoothPeakDb += alpha * (rawPeakDb - smoothPeakDb);
            smoothRmsDb += alpha * (rawRmsDb - smoothRmsDb);
        }

        if (rawPeakDb > holdPeakDb)
        {
            holdPeakDb = rawPeakDb;
            holdRemainingSec = 1.5;
        }
        else if (holdRemainingSec > 0.0)
        {
            holdRemainingSec = std::max (0.0, holdRemainingSec - dt);
        }
        else
        {
            const float decayAlpha = 1.0f - std::exp ((float) (-dt / 0.2));
            holdPeakDb += decayAlpha * (smoothPeakDb - holdPeakDb);
        }

        lastExpectedRiseDb = expectedRiseDb;

        // 目標中心: 本番想定 RMS = -21 dBFS（許容 -24..-18 dBFS、中心からの差が deltaDb）
        const float targetRmsCenter = -21.0f - (float) expectedRiseDb;
        const float maxPeakAllowed = -6.0f - (float) expectedRiseDb;
        deltaDb = smoothRmsDb - targetRmsCenter;
        suggestedStepDb = -deltaDb;

        Zone nextZone = currentZone;

        if (! signalActive || smoothRmsDb < -65.0f)
        {
            nextZone = Zone::idle;
            optimalHoldSec = 0.0;
        }
        else if (clipped || smoothPeakDb > maxPeakAllowed + (currentZone == Zone::clip ? -1.5f : 0.0f))
        {
            nextZone = Zone::clip;
            optimalHoldSec = 0.0;
        }
        else
        {
            // ±3 dB が適正帯（-24..-18 dBFS）、境界に ±1.5 dB のヒステリシスを持たせる
            const float lowExit = currentZone == Zone::low ? -1.5f : -3.0f;
            const float highExit = currentZone == Zone::high ? 1.5f : 3.0f;

            if (deltaDb < lowExit)
                nextZone = Zone::low;
            else if (deltaDb > highExit)
                nextZone = Zone::high;
            else
                nextZone = Zone::optimal;
        }

        if (nextZone == Zone::optimal)
        {
            optimalHoldSec += dt;
            if (optimalHoldSec >= 1.5 && ! latchNotified)
            {
                latchNotified = true;
                if (onStableOptimal)
                    onStableOptimal();
            }
        }
        else
        {
            optimalHoldSec = 0.0;
        }

        currentZone = nextZone;
        repaint();
    }

    Zone getZone() const noexcept { return currentZone; }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const auto bg = theme::get (theme::ColourId::graphBackground);
        const auto outline = theme::get (theme::ColourId::controlOutline);
        const auto textCol = theme::get (theme::ColourId::text);
        const auto dimCol = theme::get (theme::ColourId::textDim);
        const auto okCol = theme::get (theme::ColourId::ok);
        const auto warnCol = theme::get (theme::ColourId::warn);
        const auto dangerCol = theme::get (theme::ColourId::danger);
        const auto accentCol = theme::get (theme::ColourId::accent);

        g.setColour (bg);
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (outline);
        g.drawRoundedRectangle (bounds.reduced (0.5f), 6.0f, 1.0f);

        auto inner = bounds.reduced (10.0f, 6.0f);

        // 上段: センター指示行（GainFinder 方式: ◀ 下げる / ◆ OPTIMAL / 上げる ▶）
        auto statusRow = inner.removeFromTop (18.0f);
        constexpr float minDelta = -24.0f;
        constexpr float maxDelta = 18.0f;
        auto barPreview = inner;
        auto toX = [&] (float d)
        {
            const auto norm = juce::jlimit (0.0f, 1.0f, (d - minDelta) / (maxDelta - minDelta));
            return barPreview.getX() + norm * barPreview.getWidth();
        };
        const float optCenterX = toX (0.0f);

        juce::Colour centerColour = dimCol;
        juce::String guideText = juce::String (u8"信号を入力してください");

        switch (currentZone)
        {
            case Zone::idle:
                centerColour = dimCol;
                guideText = juce::String (u8"信号待ち");
                break;
            case Zone::low:
                centerColour = warnCol;
                guideText = juce::String (u8"上げる  +") + juce::String (juce::jmax (1, juce::roundToInt (suggestedStepDb)))
                          + juce::String (u8" dB  ▶");
                break;
            case Zone::optimal:
                centerColour = okCol;
                guideText = juce::String (u8"OPTIMAL（適正ゲイン）");
                break;
            case Zone::high:
                centerColour = warnCol;
                guideText = juce::String (u8"◀  下げる  ") + juce::String (juce::jmin (-1, juce::roundToInt (suggestedStepDb)))
                          + juce::String (u8" dB");
                break;
            case Zone::clip:
                centerColour = dangerCol;
                guideText = juce::String (u8"◀◀  CLIP / 過大（下げてください）");
                break;
        }

        // 中央の GainFinder ダイヤ LED（0 dB 最適位置の上で緑に点灯）
        const float diamondSize = 9.0f;
        juce::Path diamond;
        diamond.addQuadrilateral (optCenterX, statusRow.getCentreY() - diamondSize * 0.5f,
                                  optCenterX + diamondSize * 0.55f, statusRow.getCentreY(),
                                  optCenterX, statusRow.getCentreY() + diamondSize * 0.5f,
                                  optCenterX - diamondSize * 0.55f, statusRow.getCentreY());
        g.setColour (currentZone == Zone::optimal ? okCol : dimCol.withAlpha (0.28f));
        g.fillPath (diamond);

        g.setColour (centerColour);
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
        if (currentZone == Zone::optimal)
        {
            g.drawText (guideText, statusRow.withLeft (optCenterX + 10.0f), juce::Justification::centredLeft, true);
        }
        else
        {
            g.drawText (guideText, statusRow,
                        currentZone == Zone::low ? juce::Justification::centredLeft
                      : (currentZone == Zone::high || currentZone == Zone::clip) ? juce::Justification::centredRight
                                                                                 : juce::Justification::centredLeft,
                        true);
        }

        inner.removeFromTop (4.0f);

        // 下段: セグメントバー（−24 dB .. +18 dB 相対値、中央 0 dB ±3 dB が緑の最適ゾーン）
        auto barArea = inner.removeFromTop (20.0f);

        // 最適ゾーン背景ハイライト（-3..+3 dB）
        const float optX0 = toX (-3.0f);
        const float optX1 = toX (3.0f);
        g.setColour (okCol.withAlpha (0.14f));
        g.fillRoundedRectangle (optX0, barArea.getY(), optX1 - optX0, barArea.getHeight(), 3.0f);
        g.setColour (okCol.withAlpha (0.65f));
        g.drawRoundedRectangle (optX0, barArea.getY(), optX1 - optX0, barArea.getHeight(), 3.0f, 1.0f);

        // 21 個の LED セグメント（-24 から +18 まで 2 dB 刻み）
        constexpr int numSegments = 21;
        const float segW = (barArea.getWidth() - (numSegments - 1) * 2.0f) / (float) numSegments;

        for (int i = 0; i < numSegments; ++i)
        {
            const float segDb = minDelta + (float) i * 2.0f;
            const float sx = barArea.getX() + (float) i * (segW + 2.0f);
            const auto segRect = juce::Rectangle<float> (sx, barArea.getY() + 3.0f, segW, barArea.getHeight() - 6.0f);

            const bool lit = (currentZone != Zone::idle) && (deltaDb >= segDb - 1.0f);
            juce::Colour segCol = segDb < -3.5f ? accentCol
                                : segDb <= 3.5f ? okCol
                                : segDb < 11.0f ? warnCol
                                                : dangerCol;

            g.setColour (lit ? segCol : segCol.withAlpha (0.16f));
            g.fillRoundedRectangle (segRect, 2.0f);
        }

        // 現在位置マーカー線
        if (currentZone != Zone::idle)
        {
            const float curX = toX (deltaDb);
            g.setColour (textCol);
            g.fillRect (curX - 1.0f, barArea.getY() + 1.0f, 2.0f, barArea.getHeight() - 2.0f);
        }

        // 目盛りラベル
        inner.removeFromTop (2.0f);
        g.setColour (dimCol);
        g.setFont (juce::Font (juce::FontOptions (11.0f)));
        g.drawText ("-24 dB", inner.withWidth (56.0f), juce::Justification::centredLeft);
        g.drawText ("OPTIMAL", juce::Rectangle<float> (optX0 - 20.0f, inner.getY(), (optX1 - optX0) + 40.0f, inner.getHeight()),
                    juce::Justification::centred);
        g.drawText ("CLIP", inner.withLeft (inner.getRight() - 48.0f), juce::Justification::centredRight);
    }

private:
    bool initialized = false;
    float smoothPeakDb = -100.0f;
    float smoothRmsDb = -100.0f;
    float holdPeakDb = -100.0f;
    double lastUpdateSec = 0.0;
    double holdRemainingSec = 0.0;
    double lastExpectedRiseDb = 0.0;
    float deltaDb = -100.0f;
    float suggestedStepDb = 0.0f;
    Zone currentZone = Zone::idle;
    double optimalHoldSec = 0.0;
    bool latchNotified = false;
};

} // namespace eeq::ui
