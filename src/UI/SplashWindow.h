#pragma once

#include "Core/JuceModules.h"
#include "UI/Strings.h"

#include <BinaryData.h>
#include <BuildInfo.h>

#include <functional>
#include <utility>

namespace eeq::ui
{

// 起動スプラッシュ。起動直後に表示し、minimumMs（2秒）後にメインウィンドウを表に出してから
// フェードアウトして破棄する。
class SplashWindow final : public juce::Component, private juce::Timer
{
public:
    static constexpr int minimumMs = 2000;

    static void show()
    {
        // 自分で delete する（finish() 後のフェード完了時）
        auto* splash = new SplashWindow();
        splash->addToDesktop (juce::ComponentPeer::windowIsTemporary | juce::ComponentPeer::windowHasDropShadow);
        splash->setAlwaysOnTop (true);
        splash->setVisible (true);
        splash->toFront (false);
        instance = splash;
    }

    // メインウィンドウの準備ができたら呼ぶ。最短表示時間を過ぎてから onRevealMain を呼んでフェードアウトする
    static void finish (std::function<void()> onRevealMain = {})
    {
        if (instance != nullptr)
        {
            instance->onReveal = std::move (onRevealMain);
            instance->readyToClose = true;
        }
        else if (onRevealMain)
        {
            onRevealMain();
        }
    }

    static void closeImmediately()
    {
        if (instance != nullptr)
            delete instance;
    }

private:
    SplashWindow()
    {
        monogram = juce::ImageCache::getFromMemory (BinaryData::splash_monogram_png, BinaryData::splash_monogram_pngSize);
        setOpaque (false);
        centreWithSize (600, 340);
        shownAt = juce::Time::getMillisecondCounter();
        startTimerHz (60);
    }

    ~SplashWindow() override
    {
        if (instance == this)
            instance = nullptr;
    }

    void timerCallback() override
    {
        const auto elapsed = (int) (juce::Time::getMillisecondCounter() - shownAt);
        phase = (float) elapsed / 1000.0f;

        // 万一 finish() が呼ばれなくても残り続けない
        if (elapsed > 15000)
            readyToClose = true;

        if (readyToClose && elapsed >= minimumMs)
        {
            if (! revealed)
            {
                revealed = true;
                if (onReveal)
                {
                    auto cb = std::move (onReveal);
                    cb();
                }
            }

            alpha -= 0.06f;
            if (alpha <= 0.0f)
            {
                stopTimer();
                // タイマーコールバックの中で自分を消さない
                juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<SplashWindow> (this)]
                                                 { delete safe.getComponent(); });
                return;
            }
            setAlpha (alpha);
        }

        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);

        juce::ColourGradient bg (juce::Colour (0xff1d2c42), bounds.getX(), bounds.getY(),
                                 juce::Colour (0xff0a0f18), bounds.getRight(), bounds.getBottom(), false);
        g.setGradientFill (bg);
        g.fillRoundedRectangle (bounds, 18.0f);

        // 対数周波数グリッド
        const auto plot = bounds.reduced (28.0f, 24.0f);
        for (int decade = 0; decade < 3; ++decade)
            for (int k = 1; k <= 9; ++k)
            {
                const auto f = std::log10 ((double) k) + decade;
                const auto x = plot.getX() + plot.getWidth() * (float) (f / 3.0);
                g.setColour (juce::Colours::white.withAlpha (k == 1 ? 0.08f : 0.03f));
                g.drawVerticalLine ((int) x, bounds.getY() + 8.0f, bounds.getBottom() - 8.0f);
            }

        // 計測カーブが走る演出（左から右へ光点が流れる 0 dB 線）
        const auto lineY = bounds.getY() + 238.0f;
        g.setColour (juce::Colour (0xff7fa6c8).withAlpha (0.35f));
        g.drawHorizontalLine ((int) lineY, plot.getX(), plot.getRight());
        const auto sweepX = plot.getX() + plot.getWidth() * std::fmod (phase * 0.55f, 1.0f);
        juce::ColourGradient glow (juce::Colour (0x0038d5ff), sweepX - 120.0f, lineY,
                                   juce::Colour (0xff38d5ff), sweepX, lineY, false);
        g.setGradientFill (glow);
        g.fillRect (juce::Rectangle<float> (sweepX - 120.0f, lineY - 1.5f, 120.0f, 3.0f).getIntersection (plot));

        // モノグラム（アイコンと同じ EEA）
        if (monogram.isValid())
        {
            const auto src = juce::Rectangle<int> (130, 260, 764, 470);
            const auto dst = juce::Rectangle<float> (bounds.getX() + 34.0f, bounds.getY() + 40.0f, 230.0f, 230.0f * 470.0f / 764.0f);
            g.drawImage (monogram.getClippedImage (src), dst, juce::RectanglePlacement::stretchToFit);
        }

        const auto textX = bounds.getX() + 296.0f;
        g.setColour (juce::Colour (0xffeaf6ff));
        g.setFont (juce::FontOptions (30.0f, juce::Font::bold));
        g.drawText (strings::appName, juce::Rectangle<float> (textX, bounds.getY() + 62.0f, 290.0f, 38.0f), juce::Justification::centredLeft);

        g.setColour (juce::Colour (0xff8fb0cc));
        g.setFont (juce::FontOptions (14.0f));
        g.drawText (strings::splashTagline, juce::Rectangle<float> (textX, bounds.getY() + 102.0f, 290.0f, 22.0f), juce::Justification::centredLeft);

        g.setColour (juce::Colour (0xffffc45c));
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        g.drawText ("v" + juce::String (buildinfo::version) + "  (" + juce::String (buildinfo::commit) + ")",
                    juce::Rectangle<float> (textX, bounds.getY() + 140.0f, 290.0f, 20.0f), juce::Justification::centredLeft);
        g.setColour (juce::Colour (0xff6d859c));
        g.setFont (juce::FontOptions (12.0f));
        g.drawText (strings::splashBuilt + juce::String (buildinfo::builtAt),
                    juce::Rectangle<float> (textX, bounds.getY() + 160.0f, 290.0f, 18.0f), juce::Justification::centredLeft);

        // 状態
        const int dots = 1 + ((int) (phase * 3.0f) % 3);
        g.setColour (juce::Colour (0xff8fb0cc));
        g.setFont (juce::FontOptions (13.0f));
        g.drawText ((readyToClose ? strings::splashReady : strings::splashStarting) + juce::String::repeatedString (".", readyToClose ? 0 : dots),
                    juce::Rectangle<float> (bounds.getX() + 34.0f, bounds.getBottom() - 54.0f, 400.0f, 20.0f), juce::Justification::centredLeft);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawRoundedRectangle (bounds, 18.0f, 1.0f);
    }

    inline static SplashWindow* instance = nullptr;
    juce::Image monogram;
    juce::uint32 shownAt = 0;
    float phase = 0.0f;
    float alpha = 1.0f;
    bool readyToClose = false;
    bool revealed = false;
    std::function<void()> onReveal;
};

} // namespace eeq::ui
