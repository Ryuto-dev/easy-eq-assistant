#pragma once

#include <vector>

#include "Core/JuceModules.h"

#include "../DSP/EQProposer.h"
#include "FrequencyGraphView.h"
#include "UiContext.h"

namespace eeq::ui
{

// 「EQ案」タブ（仕様 4章）。
// 測定カーブとターゲット曲線の差を埋めるPEQを反復法で提案し、
// 帯域一覧（種別・周波数・ゲイン・Q、ON/OFF・手動調整）、予測カーブ、CSV/テキスト書き出しを提供する。
// Issue #149: 専用グラフを置き、ツールチップと操作発見性を改善する
class EQTab : public juce::Component,
              private juce::ListBoxModel
{
public:
    explicit EQTab (UiContext& context);
    ~EQTab() override;

    void timerTick();
    void clearDisplayedData();
    /** 会場に保存されたターゲット曲線設定（Venue::targetCurve）を UI へ復元する（issue #177-2 / P2-4）。
        プロジェクトを読み込んだ後などに呼ぶ。UI の復元中は会場へ書き戻さない */
    void syncFromVenue();
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // ListBoxModel（帯域一覧）
    int getNumRows() override;
    void paintListBoxItem (int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
    void listBoxItemClicked (int rowNumber, const juce::MouseEvent&) override;

    void buildTargetPoints();
    void runProposal();
    void updatePrediction();
    void refreshBandTable();
    void selectBandForEditing (int rowNumber);
    void exportCsv();
    void exportText();
    void loadTargetCsv();
    /** ターゲット設定を現在の会場（Venue::targetCurve）へ書き戻す（issue #177-2 / P2-4） */
    void saveTargetToVenue();
    void updateEqGraph(); // Issue #149: グラフ更新
    void refreshTargetTraceCombo(); // 対象トレース選択コンボの更新
    // 既存 EQ（卓・プロセッサーに既に入っている EQ。W7-4 / Issue #164）
    void loadExistingEqFromProject();
    void updateExistingBandsFromEditor();
    void refreshExistingBandsEditor();
    void updateExistingCountLabel();
    [[nodiscard]] eeq::dsp::ExistingEqMode selectedExistingEqMode() const;

    UiContext& ctx;

    // 入力
    juce::Viewport leftViewport;
    juce::Component leftContent;
    juce::ComboBox targetCombo;
    juce::Label targetTitle, tiltTitle, rangeTitle, coherenceTitle, maxBandsTitle;
    juce::Label eqModeLabel, geqOptionLabel;
    juce::ComboBox eqModeCombo, geqTopologyCombo, geqStepCombo;
    juce::TextEditor tiltEditor, minFreqEditor, maxFreqEditor, coherenceEditor;
    juce::Slider maxBandsSlider;
    juce::ToggleButton valleyBoostToggle, resonanceAwareToggle, audiencePredictToggle;
    juce::TextEditor audienceCountEditor;
    juce::TextButton targetCsvButton, createButton, exportCsvButton, exportTextButton, recordButton;
    std::vector<juce::Rectangle<int>> cardRects; // セクションのカード（2026-11 リデザイン）

    // 対象トレース選択（測定停止後や空間平均後でも EQ 案を作成可能にする）
    juce::ComboBox targetTraceCombo;
    juce::Label targetTraceLabel;

    // 既存 EQ（W7-4 / Issue #164）: モード選択・記録済み EQ 読込・手動入力
    juce::Label existingTitle, existingCountLabel;
    juce::ComboBox existingModeCombo;
    juce::TextButton existingLoadButton, existingClearButton;
    juce::TextEditor existingBandsEditor;
    std::vector<eeq::dsp::peq::Band> existingBands;

    // Issue #149: EQ専用グラフ
    FrequencyGraphView eqGraph;
    juce::Label levelAlignLabel;

    // 帯域一覧と手動調整
    juce::Viewport bandViewport; // 1100px 見切れ対策: ビューポートでスクロール
    juce::Component bandContent;
    class GeqFaderBank;
    std::unique_ptr<GeqFaderBank> geqFaderBank;
    juce::ListBox bandList { {}, this };
    juce::Label bandTitle, selectedLabel;
    juce::ComboBox bandTypeCombo;
    juce::TextEditor bandFreqEditor, bandGainEditor, bandQEditor;
    juce::ToggleButton bandEnableToggle;
    juce::Label convergenceLabel;

    eeq::dsp::EQProposalResult lastResult;
    bool hasResult = false;
    double targetDisplayOffsetDb = 0.0; // ターゲットを測定の全体レベルに合わせて表示する量（issue #109）
    std::vector<double> gridFrequencies;
    std::vector<double> measuredDb;
    std::vector<double> predictionBaselineDb; // 予測カーブの基準（reoptimize 時は復元した素特性）
    std::vector<double> weight;
    // CSV読み込みしたターゲット（freq, dB）
    std::vector<std::pair<double, double>> csvTargetPoints;
    // syncFromVenue() 復元中の再入で会場へ書き戻さないためのガード（issue #177-2）
    bool syncTargetInProgress = false;

    // #178-1: EQ 提案計算をバックグラウンドで実行する joinable ワーカー
    struct ProposalOutcome;
    class ProposalWorker;
    void applyProposalOutcome (const ProposalOutcome& outcome);
    std::unique_ptr<ProposalWorker> proposalWorker;
    std::uint64_t proposalGeneration = 0;
};

} // namespace eeq::ui
