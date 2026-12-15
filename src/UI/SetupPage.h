#pragma once

#include "Core/JuceModules.h"

#include "TopBar.h"
#include "UiContext.h"

#include <functional>
#include <vector>

namespace eeq::ui
{

class SetupPage; // 前方宣言

// Viewport 内のチェックリスト描画用コンポーネント（SetupPage の friend）
class ChecklistContent : public juce::Component
{
public:
    explicit ChecklistContent (SetupPage& page) : owner (page) {}

    void paint (juce::Graphics& g) override;

private:
    SetupPage& owner;
};

// 「1 準備」画面（仕様 2026-12 §3.1）。
// チェックリスト・I/O 設定全体を juce::Viewport 内に収め、1100×700 でも下 3 行が溢れたり
// 「測定へ進む →」ボタンと重ならないようにする。
// 完了判定から isNoiseAudible() 必須条件を外し、デバイス正常オープン＆入力確認（外部音楽ソース含む）で完了 ✓ になる。
class SetupPage : public juce::Component
{
public:
    enum class Destination { loopback, gainAssist, splCalibration, measure, micCalibration };

    explicit SetupPage (UiContext& context);

    void timerTick();

    /** 必須の確認項目がすべて OK か（左のナビの完了マーク） */
    bool isReady() const noexcept { return ready; }
    bool needsAttention() const noexcept { return attention; }

    TopBar& getDevicePanel() noexcept { return devicePanel; }

    std::function<void (Destination)> onNavigate;
    std::function<void (const juce::String&)> onError;
    std::function<void()> onResetDataRequested;
    /** 「ループバック校正」アクション専用（P3-1）。未設定なら onNavigate (Destination::loopback) にフォールバックする */
    std::function<void()> onStartLoopbackCalibration;

    void paint (juce::Graphics&) override;
    void resized() override;

    // ChecklistContent が paint() でアクセスするために必要
    friend class ChecklistContent;

private:
    enum class State { ok, warn, bad, info, optional };

    struct Check
    {
        juce::String title, detail;
        State state = State::info;
        bool required = true;
        Destination destination = Destination::measure;
        juce::String actionText;
    };

    void evaluate();
    void chooseMicCalibration();

public:
    /** 起動時: 設定に保存したマイク補正を読み戻す */
    static void restoreMicCalibration (UiContext& context);

private:
    UiContext& ctx;
    TopBar devicePanel;
    std::vector<Check> checks;
    juce::OwnedArray<juce::TextButton> actionButtons;
    ChecklistContent checklistContent;      // Viewport 内のコンテンツ（viewedComponent より先に宣言して後に破棄）
    juce::Viewport checklistViewport;       // 縦スクロール用
    juce::Rectangle<int> checklistArea;
    juce::TextButton resetDataButton, startButton;
    juce::String signature;
    bool ready = false, attention = false, inputVerified = false;
    float smoothedPeakDb = -100.0f;
    bool smoothedPeakInit = false;
    double lastPeakTickSec = 0.0;
    double optimalHoldSec = 0.0;
};

} // namespace eeq::ui
