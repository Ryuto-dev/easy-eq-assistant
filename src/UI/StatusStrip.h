#pragma once

#include "Core/JuceModules.h"

#include "LevelMeter.h"
#include "UiContext.h"

#include <functional>
#include <vector>

namespace eeq::ui
{

// 上部の常時ステータス帯（仕様 2026-12 §2.1）。
// 高さ 56px 想定。「いまの測定を信じてよいか」を一目で判断できる項目だけを並べ、
// 安全状態（CLIP、● 出力 ON、補正失効、SPL未校正）は幅不足でも絶対に非表示にしない。
// 左側の会場・系統表示をクリック可能にし、系統セレクタ/コールバックを追加。
class StatusStrip : public juce::Component
{
public:
    enum class Target { none, setup, measure, delay, apply, venue, rta };

    explicit StatusStrip (UiContext& context);

    /** 30Hz タイマーから呼ぶ */
    void update();

    std::function<void()> onLiveModeRequested;
    std::function<void (Target)> onNavigate;
    /** 会場・系統クリック時のコールバック（系統セレクタ表示等に使用） */
    std::function<void()> onSystemSwitchRequested;
    /** 系統選択コールバック（ComboBox 等から呼ばれる） */
    std::function<void (const juce::String& newSystemName)> onSystemSelected;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;

    static constexpr int preferredHeight = 56;

private:
    enum class Tone { neutral, ok, warn, danger, accent };

    struct Pill
    {
        juce::String title, value;
        Tone tone = Tone::neutral;
        Target target = Target::none;
        juce::Rectangle<int> bounds;
        int priority = 0; // 幅が足りないときは大きい順に隠す（Tier 1 は -1 で絶対に消さない）
        bool isTier1 = false; // Tier 1: 幅不足でも絶対非表示にしない
    };

    juce::Colour toneColour (Tone tone) const;
    void layoutPills();

    UiContext& ctx;
    std::vector<Pill> pills;
    juce::String venueName, systemName;
    juce::Rectangle<int> brandArea, contextArea, pillArea;
    LevelMeter refMeter, measMeter;
    juce::TextButton liveButton;
    juce::String lastSignature;

    enum class GainWarn { none, low, high };
    float slowPeakDb = -100.0f;
    bool slowPeakInit = false;
    GainWarn gainWarning = GainWarn::none;
    double lastGainTickSec = 0.0;
    double gainWarnEnterSec = 0.0;
    double gainWarnExitSec = 0.0;
};

} // namespace eeq::ui
