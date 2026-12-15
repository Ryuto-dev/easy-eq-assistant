#pragma once

#include "Core/JuceModules.h"

#include "../Audio/AudioEngine.h"

namespace eeq::ui
{

// 下部バー（仕様 2026-12 §2.3 / 5.1）。
// levelSlider の最小幅 140px を 1100px 幅でも保証（通知テキストを優先縮小）。
// 発振ボタンのラベルに現在の励起ソース名（ピンクノイズ N / 1kHzトーン N / スイープ N）を反映。
// 全停止 Esc ボタンを右端固定・赤強調。
// overLimitConfirmed を外部からリセットできる resetOverLimitConfirmation() を公開（デバイス・ソース切替・Esc 時に T012 から呼ぶ）。
class BottomBar : public juce::Component, private juce::Slider::Listener
{
public:
    explicit BottomBar (eeq::audio::AudioEngine& engine);

    /** 30Hz程度のタイマーから呼ぶ。ボタンの表示を状態に合わせる */
    void update();
    void setStatusText (const juce::String& text);

    /** 「● 出力中 −24.0 dBFS ピンクノイズ」の表示文字列（本番モードの表示とも共通） */
    static juce::String outputStatusText (const eeq::audio::AudioEngine& engine);
    static int comboIdForSource (eeq::audio::AudioEngine::ExcitationSource source) noexcept;

    /** スナップショット保存（Sキー/ボタン共通） */
    std::function<void()> onSnapshotRequested;
    /** 遅延測定（IR・遅延タブへ移動して実行） */
    std::function<void()> onDelayMeasureRequested;
    /** 校正（RTA・SPLタブへ移動） */
    std::function<void()> onCalibrationRequested;

    /** 過大レベル確認フラグをリセット（デバイス切替・ソース切替・Esc 時に呼ぶ） */
    void resetOverLimitConfirmation() noexcept { overLimitConfirmed = false; }

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void sliderValueChanged (juce::Slider*) override;
    void sliderDragEnded (juce::Slider*) override;
    void confirmOverLimitIfNeeded();
    void applyExcitationSource (int comboId);

    eeq::audio::AudioEngine& engine;

    juce::TextButton measurementButton, pauseButton, resetButton, noiseButton;
    juce::TextButton snapshotButton, delayButton, calibrationButton, stopAllButton;
    juce::ComboBox excitationCombo;
    juce::Label levelTitle, statusLabel;
    juce::Label oscillatorActiveLabel;      // 発振中インジケータ
    juce::Label shortcutsLabel;              // ショートカットヒント
    juce::Slider levelSlider;

    bool loadingWav = false;
    juce::String loadingWavName, loadedWavName; // 読み込み中 / 読み込んだ曲の名前（状態表示）
    int lastExcitationId = 1; // 変化検出（デバイス再構築でコンボが再設定されても発火させない）
    bool overLimitConfirmed = false;
    bool dialogOpen = false;

    // C-2: 天井に合わせて levelSlider の上限を動的追従させる（変化時のみ更新）。
    // 無効値（1.0）を初期値にして、最初の update() で必ず適用する
    float lastCeilingDb = 1.0f;
    bool updatingSliderRange = false;
};

} // namespace eeq::ui
