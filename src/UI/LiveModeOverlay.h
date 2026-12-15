#pragma once

#include "Core/JuceModules.h"

#include "../Audio/AudioEngine.h"
#include "../Core/KeepAwake.h"
#include "../DSP/Waterfall.h"
#include "Theme.h"

#include <atomic>
#include <deque>

namespace eeq::ui
{

// 本番モード（仕様 5.4）。ワンボタンで切り替わる専用画面。
// SPL（Fast/Slow切替）を大きく、Leq（1分・15分・開始から）、ピーク、直近60分の推移、
// 1/3 oct RTA を下段に常時表示。しきい値で緑→黄→赤に色分けし、超過は枠色でも知らせる。
// ウォーターフォール表示（5.4.1）に切替可能: 持続する狭帯域のピーク（ハウリングの
// 始まりなど）が帯として見える。
// 誤操作防止のため、戻る操作は長押しで行う。SPL と Leq を1秒ごとに CSV へ自動保存。
class LiveModeOverlay : public juce::Component
{
public:
    explicit LiveModeOverlay (eeq::audio::AudioEngine& engineIn);

    /** 30Hzタイマーから呼ぶ（MainComponent側で統一して呼ぶ） */
    void timerTick();

    /** 単体テスト用: 1 秒ログスケジュールの進行（W6-5）。
        30 Hz タイマーの端数で間隔が 1 秒をわずかに超えても、`lastLogMs += 1000` で
        正確に 1 秒刻みを保つ（`lastLogMs = nowMs` にすると端数が毎回蓄積して欠損する）。
        `nowMs - lastLogMs >= 3000` と大きく遅延したときだけ `lastLogMs = nowMs` に
        再同期して 1 ステップ進める。戻り値は進めたステップ数 */
    static int advanceLogSchedule (juce::int64 nowMs, juce::int64& lastLogMs)
    {
        if (nowMs - lastLogMs < 1000)
            return 0;

        if (nowMs - lastLogMs >= 3000)
        {
            lastLogMs = nowMs;
            return 1;
        }

        int steps = 0;

        while (nowMs - lastLogMs >= 1000)
        {
            lastLogMs += 1000;
            ++steps;
        }

        return steps;
    }

    /** 単体テスト用: SPL 推移の X 座標（右端が「今」）。
        spanSeconds は表示スパン（ウォーターフォール表示時は 5 分=300、通常は 60 分=3600） */
    static float historyPointX (float areaX, float areaWidth, int spanSeconds, int drawCount, int index) noexcept
    {
        if (spanSeconds <= 1 || drawCount <= 0 || index < 0 || index >= drawCount)
            return areaX;

        return areaX + (float) (spanSeconds - drawCount + index) / (float) (spanSeconds - 1) * areaWidth;
    }

    /** 本番モードの開始/終了。終了時は必ず呼ぶ（ログ停止・スリープ防止解除） */
    void beginLiveMode();
    void endLiveMode();

    /** SPL 履歴スナップショット（レポート用サマリーへ受け渡し） */
    struct LiveSplHistorySnapshot
    {
        std::vector<float> historySpl;
        float maxSplDb = -200.0f;
        int warningCount = 0;
        int limitExceedCount = 0;
    };
    [[nodiscard]] LiveSplHistorySnapshot getSplHistorySnapshot() const;

    /** 長押しで戻る操作が確定したときに呼ばれる（MainComponentがオーバーレイを閉じる） */
    std::function<void()> onHideRequested;

    /** しきい値の保存先（会場や規制値に合わせて変える: issue #149） */
    void setSettings (juce::PropertiesFile* settingsToUse);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // 長押し専用ボタン（誤操作防止: 仕様 5.4）。押下中は背景が左→右へ塗りつぶされる
    class LongPressButton : public juce::TextButton,
                            private juce::Timer
    {
    public:
        std::function<void()> onLongPress;
        int pressMs = 800;

        void mouseDown (const juce::MouseEvent&) override
        {
            pressStart = juce::Time::getMillisecondCounter();
            startTimerHz (30);
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            stopTimer();
            repaint();
        }

        void timerCallback() override
        {
            if (! isMouseButtonDown())
            {
                stopTimer();
                return;
            }

            repaint();

            if (juce::Time::getMillisecondCounter() - pressStart >= (juce::uint32) pressMs)
            {
                stopTimer();

                if (onLongPress != nullptr)
                    onLongPress();
            }
        }

        /** 長押しの進捗を背景の左→右の塗りつぶしで見せる（仕様 §4） */
        void paintButton (juce::Graphics& g, bool isOver, bool isDown) override
        {
            juce::TextButton::paintButton (g, isOver, isDown);

            if (isMouseButtonDown())
            {
                const auto progress = juce::jlimit (0.0f, 1.0f,
                    (float) (juce::Time::getMillisecondCounter() - pressStart)
                        / (float) juce::jmax (1, pressMs));
                const auto area = getLocalBounds().toFloat().reduced (3.0f);
                g.setColour (findColour (juce::TextButton::textColourOffId).withAlpha (0.45f));
                g.fillRoundedRectangle (area.withWidth (area.getWidth() * progress), area.getHeight() * 0.5f);
            }
        }

    private:
        juce::uint32 pressStart = 0;
    };

    void paintHistory (juce::Graphics& g, const juce::Rectangle<float>& area, juce::Colour frameColour);
    void paintWaterfall (juce::Graphics& g, const juce::Rectangle<float>& area);
    void paintRta (juce::Graphics& g, const juce::Rectangle<float>& area);
    /** 履歴グラフの中段領域（paint と push で共有） */
    juce::Rectangle<float> graphArea() const;
    /** SPL 推移（60分）のプロット領域。ウォーターフォール ON 時は上半分（仕様 5.4.1） */
    juce::Rectangle<float> historyPlotArea() const;
    /** ウォーターフォールのプロット領域（横軸=時間・縦軸=対数周波数）。OFF 時は空 */
    juce::Rectangle<float> waterfallPlotArea() const;
    /** 新しい列をオフスクリーン画像へ積む（0.5秒ごと。issue #24） */
    void pushWaterfallColumn();

    eeq::audio::AudioEngine& engine;

    LongPressButton exitButton;
    juce::TextButton waterfallButton;
    // 仕様 §4: ヘッダーから SPL の時定数（Fast/Slow/0.5 s/2〜30 s Avg）・重み付け（A/C/Z）を
    // 直接切り替える（W7-1 で長い平均時間を追加）
    juce::ComboBox timeConstantCombo, weightingCombo;
    // しきい値コンボの誤タッチ防止ロック（既定ロック。トグルを押した時だけ編集できる）
    juce::ToggleButton thresholdLockToggle;
    juce::Label splLabel, leqLabel, peakLabel, sessionLabel, hintLabel;

    // 直近60分のSPL推移（1秒間隔）
    std::deque<float> historySpl;
    // SPL 履歴統計（レポート用）
    float liveMaxSplDb = -200.0f;
    int liveWarningCount = 0;
    int liveLimitExceedCount = 0;
    juce::Time lastLogTime;
    juce::Time lastWaterfallPush;
    mutable juce::int64 cachedClockSecond = -1;
    mutable juce::String cachedClockString;
    std::unique_ptr<eeq::core::KeepAwake> keepAwake;

    // ウォーターフォール（仕様 5.4.1）: 1/3 oct の帯域レベルを0.5秒間隔で溜める。
    // 描画はオフスクリーン画像へ積み上げ、paint は画像を貼るだけ（issue #24）:
    // 毎フレームに全履歴（最大600列×33帯域）の矩形を描き直さない
    eeq::dsp::Waterfall waterfall;
    bool waterfallVisible = false;
    juce::Image waterfallImage;
    juce::ComboBox specSpanCombo, specResCombo, specRangeCombo, specPaletteCombo;
    void applySpectrographConfig();

    // CSVログ（仕様 5.4）
    juce::File currentLogFile;
    bool loggingActive = false;

    // 周波数ログ（2026-11）: 1 秒間の RTA をエネルギー平均して 1 行にする
    juce::File spectrumLogFile;
    bool spectrumLogActive = false;
    std::vector<double> spectrumCentres;
    std::vector<double> spectrumEnergySum;
    int spectrumSamples = 0, spectrumFilePart = 1;

    // RTA表示のキャッシュ
    std::vector<double> rtaCenters;
    std::vector<float> rtaLevels;

    int greenThresholdDb = 95;   // これ以上で黄（注意）。本番モード画面で変更できる（issue #149）
    int yellowThresholdDb = 105; // これ以上で赤（上限）
    juce::PropertiesFile* settings = nullptr;
    juce::ComboBox warnThresholdCombo, limitThresholdCombo;
    juce::Label warnThresholdTitle, limitThresholdTitle;
    // 出力中バッジ（issue #141 / 仕様 §4）: 赤地＋白文字を TextButton で直接保持し、
    // テーマ再適用（restyleTree）でも黒くならないようにする。クリックで即時停止できる
    juce::TextButton outputBadge;
    void applyThresholdsFromCombos();
    /** Fast/Slow・A/C/Z コンボ → SPL 解析器へ反映（設定にも保存） */
    void applyTimeConstantFromCombo();
    void applyWeightingFromCombo();
    /** 解析器の現在値をコンボへ同期（本番モード開始時など） */
    void syncAnalyzerControls();
    /** しきい値コンボの有効/無効をロックトグルへ反映 */
    void updateThresholdLockState();

    // 2026-11 リデザインのレイアウト（resized で決め、paint が使う）
    juce::Rectangle<int> headerArea, noticeArea, numberArea, meterArea, tilesArea, statStripArea, historyArea, rtaArea, footerArea;
    eeq::dsp::RtaSplAnalyzer::SplSnapshot latestSpl;
    juce::String unitText;
    bool calibrated = false;
    void paintTile (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title, const juce::String& value,
                    juce::Colour valueColour) const;
    static constexpr int historySeconds = 60 * 60;
    int waterfallSpanSeconds = 300; // 30秒〜10分の範囲で設定可能（#81）
    int waterfallBandsPerOctave = 3;
    double waterfallRangeLo = -100.0;
    double waterfallRangeHi = -40.0;
    bool waterfallAutoRange = true;
    eeq::dsp::Waterfall::ColourMap waterfallColourMap = eeq::dsp::Waterfall::ColourMap::classic;
};

} // namespace eeq::ui
