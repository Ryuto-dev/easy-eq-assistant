#include <utility>
#include "DelayIrTab.h"

#include "ApplyValues.h"

#include "../Core/Acoustics.h"
#include "../Core/Exporters.h"
#include "../Core/Log.h"
#include "../Core/Utilities.h"
#include "../DSP/SystemAlignment.h"
#include "Buttons.h"
#include "Strings.h"
#include "Theme.h"

namespace eeq::ui
{

// 系統リストのモデル
class DelayIrTab::SystemListModel : public juce::ListBoxModel
{
public:
    explicit SystemListModel (DelayIrTab& ownerIn) : owner (ownerIn) {}

    int getNumRows() override
    {
        return (int) owner.ctx.project.currentVenue().systems.size();
    }

    void paintListBoxItem (int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override
    {
        const auto& systems = owner.ctx.project.currentVenue().systems;

        if (rowNumber < 0 || rowNumber >= (int) systems.size())
            return;

        const auto& system = systems[(size_t) rowNumber];

        g.fillAll (rowIsSelected ? theme::get (theme::ColourId::control)
                                 : theme::get (theme::ColourId::panelBackground));

        g.setColour (system.colour);
        g.fillRoundedRectangle (6.0f, (float) height / 2 - 6.0f, 12.0f, 12.0f, 2.0f);

        g.setColour (theme::get (theme::ColourId::text));
        g.setFont (juce::Font (juce::FontOptions (12.5f)));
        g.drawText (system.name + "  (ch" + juce::String (system.outputChannel + 1) + ")",
                    24, 0, width - 28, height, juce::Justification::centredLeft);

        if (rowNumber == owner.exciteTarget)
        {
            g.setColour (theme::get (theme::ColourId::accent));
            g.drawText (u8"◀", width - 24, 0, 20, height, juce::Justification::centred);
        }
    }

    void listBoxItemDoubleClicked (int rowNumber, const juce::MouseEvent&) override
    {
        owner.setExciteTarget (rowNumber);
    }

    void selectedRowsChanged (int) override
    {
        // 選択が変わったら名前/出力chの編集欄へ反映する（issue #15）
        owner.refreshSystemEditors();
    }

private:
    DelayIrTab& owner;
};

DelayIrTab::DelayIrTab (UiContext& context)
    : ctx (context)
{
    // ---- 遅延パネル ----
    delayTitle.setText (strings::delayLabel, juce::dontSendNotification);
    styleLabel (delayTitle, 13.0f, false);
    addAndMakeVisible (delayTitle);

    styleLabelWithColour (delayValueLabel, theme::ColourId::text, 20.0f, true);
    addAndMakeVisible (delayValueLabel);

    styleAccentButton (measureButton);
    measureButton.setButtonText (strings::delayMeasureButton);
    measureButton.onClick = [this] { runDelayMeasurement (false); };
    measureButton.setTooltip (strings::delayMeasureTooltip);
    addAndMakeVisible (measureButton);

    styleButton (applyButton);
    applyButton.setButtonText (strings::delayApplyButton);
    applyButton.onClick = [this] { applyDelay(); };
    addAndMakeVisible (applyButton);

    styleButton (clearButton);
    clearButton.setButtonText (strings::delayClearButton);
    clearButton.onClick = [this] { clearDelay(); };
    addAndMakeVisible (clearButton);

    // GCC-PHAT を既定で有効にする（issue #34）: 振幅相関だと低域のエネルギーが支配し、
    // ピンクノイズでの到達時間がサブ〜ウーファー帯で決まってしまう。
    // PHAT はスペクトルを白色化するため、帯域依存の偏りがなくなる
    phatToggle.setToggleState (true, juce::dontSendNotification);
    phatToggle.setButtonText (strings::delayPhatToggle);
    styleToggle (phatToggle);
    addAndMakeVisible (phatToggle);

    rawPhaseToggle.setButtonText (strings::delayRawPhaseToggle);
    rawPhaseToggle.setTooltip (strings::delayRawPhaseTooltip);
    rawPhaseToggle.onClick = [this]
    {
        ctx.state.showRawPhase.store (rawPhaseToggle.getToggleState());
    };
    styleToggle (rawPhaseToggle);
    addAndMakeVisible (rawPhaseToggle);

    // Issue #142: Delay Finder 改善
    autoApplyToggle.setButtonText (strings::delayAutoApplyToggle);
    autoApplyToggle.setTooltip (strings::delayAutoApplyTooltip);
    autoApplyToggle.onClick = [this]
    {
        autoApplyDelay = autoApplyToggle.getToggleState();
    };
    styleToggle (autoApplyToggle);
    addAndMakeVisible (autoApplyToggle);

    trackFollowToggle.setButtonText (strings::delayTrackFollowToggle);
    trackFollowToggle.setTooltip (strings::delayTrackTooltip);
    trackFollowToggle.onClick = [this]
    {
        trackFollowEnabled = trackFollowToggle.getToggleState();
        trackTickCounter = 0;
        tracker.reset();
        trackStatusLabel.setText (trackFollowEnabled ? strings::delayTrackWaiting : juce::String(),
                                  juce::dontSendNotification);
    };
    styleToggle (trackFollowToggle);
    addAndMakeVisible (trackFollowToggle);

    trackModeCombo.addItem (strings::delayTrackModeStop, 1);
    trackModeCombo.addItem (strings::delayTrackModeContinue, 2);
    trackModeCombo.addItem (strings::delayTrackModeDisplay, 3);
    trackModeCombo.setSelectedId (1, juce::dontSendNotification);
    trackModeCombo.setTooltip (strings::delayTrackModeTooltip);
    trackModeCombo.onChange = [this]
    {
        const auto id = trackModeCombo.getSelectedId();
        tracker.mode = id == 2 ? eeq::dsp::DelayTracker::Mode::applyContinuously
                     : id == 3 ? eeq::dsp::DelayTracker::Mode::displayOnly
                               : eeq::dsp::DelayTracker::Mode::applyAndStopWhenStable;
        tracker.reset();
    };
    styleCombo (trackModeCombo);
    addAndMakeVisible (trackModeCombo);

    irHoldToggle.setButtonText (strings::irClipHoldToggle);
    irHoldToggle.setTooltip (strings::irHoldTooltip);

    styleLabel (trackStatusLabel);
    addAndMakeVisible (trackStatusLabel);
    irHoldToggle.onClick = [this]
    {
        irClipHold = irHoldToggle.getToggleState();
        if (! irClipHold)
            heldIr.reset();
    };
    styleToggle (irHoldToggle);
    addAndMakeVisible (irHoldToggle);

    delayProposalLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    addAndMakeVisible (delayProposalLabel);

    // P1-5: 距離の妥当性・警告は見落とさないよう、通常より一段大きく・意味色で表示する
    styleLabelWithColour (distanceCheckLabel, theme::ColourId::text, 13.0f, false);
    addAndMakeVisible (distanceCheckLabel);

    styleLabelWithColour (manualWarnLabel, theme::ColourId::danger, 13.0f, true);
    addAndMakeVisible (manualWarnLabel);

    // 手動入力（ms と m が連動。仕様 3.3.2）
    manualDelayTitle.setText (strings::delayLabel + " (ms)", juce::dontSendNotification);
    manualDistanceTitle.setText (strings::delayDistanceLabel + " (m)", juce::dontSendNotification);
    styleLabel (manualDelayTitle);
    styleLabel (manualDistanceTitle);
    addAndMakeVisible (manualDelayTitle);
    addAndMakeVisible (manualDistanceTitle);

    styleTextEditor (manualDelayEditor);
    styleTextEditor (manualDistanceEditor);
    manualDelayEditor.setInputRestrictions (10, "0123456789.-");
    manualDistanceEditor.setInputRestrictions (10, "0123456789.-");
    manualDelayEditor.onTextChange = [this] { refreshDistanceFromManualDelay(); };
    styleButton (manualApplyButton);
    manualApplyButton.setButtonText (strings::delayApplyManualButton);
    manualApplyButton.onClick = [this]
    {
        const auto text = manualDelayEditor.getText().trim();
        const auto ms = text.getDoubleValue();
        const auto sampleRate = ctx.engine.getCurrentSampleRate();

        if (text.isEmpty() || ! std::isfinite (ms) || ms < 0.0
            || ! std::isfinite (sampleRate) || sampleRate <= 0.0)
        {
            const auto invalidDelay = text.isEmpty() || ! std::isfinite (ms) || ms < 0.0;
            manualWarnLabel.setText (invalidDelay
                                         ? juce::String (u8"遅延 (ms) は 0 以上の数値を入力してください")
                                         : juce::String (u8"有効なサンプルレートがありません"),
                                     juce::dontSendNotification);
            return;
        }

        eeq::core::DelayService::applyDelayMs (ms, sampleRate, delayTargets (false));
        manualWarnLabel.setText ({}, juce::dontSendNotification);
        eeq::log::write (juce::String ("delay: manually applied ") + juce::String (ms, 2) + " ms");
        repaint();
    };
    addAndMakeVisible (manualApplyButton);
    manualDistanceEditor.onTextChange = [this]
    {
        // 距離→ms（気温で換算。仕様 3.3.2）
        const auto metres = manualDistanceEditor.getText().getDoubleValue();

        if (metres > 0.0)
        {
            const auto ms = eeq::acoustics::delayMillisecondsForDistance (metres, ctx.state.airTemperatureC.load());
            manualDelayEditor.setText (juce::String (ms, 2), juce::dontSendNotification);
        }
    };
    addAndMakeVisible (manualDelayEditor);
    addAndMakeVisible (manualDistanceEditor);

    // ---- IR ----
    irTitle.setText (strings::irLabel, juce::dontSendNotification);
    styleLabel (irTitle, 13.0f, false);
    addAndMakeVisible (irTitle);

    styleButton (irExportButton);
    irExportButton.setButtonText (strings::exportIrWav);
    irExportButton.onClick = [this]
    {
        // 最新の測定から IR を作って書き出す（仕様 6.2: 32bit float WAV）
        eeq::dsp::SpectrumFrame frame;
        ctx.engine.getMeasurement().copyLatestResult (frame);

        if (frame.averages == 0)
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
                strings::snapshotExportTitle,
                juce::String (u8"測定結果がまだありません。測定を開始してから IR を書き出してください。"),
                strings::okButton, this, nullptr);
            return;
        }

        auto chooser = std::make_shared<juce::FileChooser> ("impulse_response.wav",
                                                            juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                            "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
            [chooser, frame] (const juce::FileChooser& fc)
            {
                const auto file = fc.getResult();

                if (file == juce::File())
                    return;

                const auto error = eeq::core::exporters::writeImpulseResponseWav (
                    eeq::dsp::buildImpulseResponse (frame), file);

                if (error.isNotEmpty())
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                        strings::snapshotExportTitle, error, strings::okButton, nullptr, nullptr);
            });
    };
    addAndMakeVisible (irExportButton);

    peakAlignToggle.setButtonText (strings::irPeakAlignToggle);
    peakAlignToggle.setToggleState (true, juce::dontSendNotification);
    styleToggle (peakAlignToggle);
    peakAlignToggle.onClick = [this]
    {
        peakAligned = peakAlignToggle.getToggleState();
        repaint();
    };
    addAndMakeVisible (peakAlignToggle);

    etcToggle.setButtonText (strings::irEtcToggle);
    etcToggle.setToggleState (true, juce::dontSendNotification);
    styleToggle (etcToggle);
    etcToggle.onClick = [this]
    {
        showEtc = etcToggle.getToggleState();
        repaint();
    };
    addAndMakeVisible (etcToggle);

    // ---- 右カラムの入れ物（ループバック・系統・比較）----
    // 1100×700 でも系統比較のラベルが高さ 0 に潰れないよう Viewport に入れて縦スクロールできる。
    // 実体はメンバなので Viewport に破棄させない
    rightViewport.setViewedComponent (&rightContent, false);
    rightViewport.setScrollBarsShown (true, false);
    addAndMakeVisible (rightViewport);

    // 右カラムのカードは rightContent の座標で描く（左カラムのカードは DelayIrTab::paint が描く）
    rightContent.paintCards = [this] (juce::Graphics& g)
    {
        for (const auto& card : rightCardRects)
        {
            g.setColour (theme::get (theme::ColourId::raised));
            g.fillRoundedRectangle (card.toFloat(), 10.0f);
            g.setColour (theme::get (theme::ColourId::controlOutline));
            g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 10.0f, 1.0f);
        }

        // P1-5: ディレイタワー用途で提案が出ているとき、強調1行の背景に薄いアクセント枠を描く
        if (compareTowerEmphasised)
        {
            const auto area = compareTowerLabel.getBounds().toFloat();

            if (! area.isEmpty())
            {
                const auto frameArea = area.expanded (4.0f, 2.0f);
                g.setColour (theme::get (theme::ColourId::accent).withAlpha (0.10f));
                g.fillRoundedRectangle (frameArea, 6.0f);
                g.setColour (theme::get (theme::ColourId::accent).withAlpha (0.45f));
                g.drawRoundedRectangle (frameArea.reduced (0.5f), 6.0f, 1.0f);
            }
        }
    };

    // ---- ループバック校正（仕様 6.1）----
    loopbackTitle.setText (strings::loopbackSection, juce::dontSendNotification);
    styleLabel (loopbackTitle, 13.0f, false);
    rightContent.addAndMakeVisible (loopbackTitle);

    styleAccentButton (loopbackMeasureButton);
    loopbackMeasureButton.setButtonText (strings::loopbackMeasureButton);
    loopbackMeasureButton.onClick = [this] { measureLoopback(); };
    rightContent.addAndMakeVisible (loopbackMeasureButton);

    styleButton (loopbackClearButton);
    loopbackClearButton.setButtonText (strings::loopbackClearButton);
    loopbackClearButton.onClick = [this]
    {
        // Issue #148: 削除確認ダイアログ
        juce::Component::SafePointer<DelayIrTab> safeThis { this };
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon,
            strings::loopbackSection, strings::confirmClearLoopback,
            strings::okButton, strings::cancelButton, this,
            juce::ModalCallbackFunction::create ([safeThis] (int result) mutable
            {
                if (safeThis == nullptr || result == 0)
                    return;

                safeThis->ctx.correction.clear();
                safeThis->ctx.settings.setValue ("loopbackCorrection", juce::var());
                safeThis->ctx.settings.saveIfNeeded();
                // プロジェクト側の写しも無効にする（issue #121: クリアしても再起動で復活していた）
                safeThis->ctx.project.setSystemCorrection (safeThis->ctx.correction);
                safeThis->updateLoopbackUi();
            }));
    };
    rightContent.addAndMakeVisible (loopbackClearButton);

    loopbackEnableToggle.setButtonText (strings::loopbackEnableToggle);
    loopbackEnableToggle.setToggleState (true, juce::dontSendNotification);
    loopbackEnableToggle.onClick = [this]
    {
        ctx.state.loopbackEnabled.store (loopbackEnableToggle.getToggleState());
    };
    styleToggle (loopbackEnableToggle);
    rightContent.addAndMakeVisible (loopbackEnableToggle);

    loopbackStatusLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    rightContent.addAndMakeVisible (loopbackStatusLabel);

    // ---- 系統管理（仕様 3.3.4）----
    systemsTitle.setText (strings::systemsSection, juce::dontSendNotification);
    styleLabel (systemsTitle, 13.0f, false);
    rightContent.addAndMakeVisible (systemsTitle);

    systemsHint.setText (strings::systemsMuteOthersHint, juce::dontSendNotification);
    styleLabel (systemsHint, 12.0f);
    rightContent.addAndMakeVisible (systemsHint);

    styleButton (systemsAddButton);
    systemsAddButton.setButtonText (strings::systemsAddButton);
    systemsAddButton.onClick = [this]
    {
        auto& systems = ctx.project.currentVenue().systems;
        const int paletteCount = 6;
        eeq::core::SpeakerSystemInfo system;
        system.name = juce::String (u8"系統") + juce::String (systems.size() + 1);

        // 未使用の最小出力chを割り当てる（issue #15: すべて ch0 固定だと個別測定が成立しない）
        uint64_t used = 0;

        for (const auto& existing : systems)
            used |= (uint64_t) 1 << juce::jlimit (0, 63, existing.outputChannel);

        int freeChannel = 0;

        while (freeChannel < 64 && (used & ((uint64_t) 1 << freeChannel)) != 0)
            ++freeChannel;

        system.outputChannel = freeChannel;
        system.colour = theme::get ((theme::ColourId) ((int) theme::ColourId::snapshotPalette1
                                                     + systems.size() % paletteCount));
        systems.push_back (system);
        saveSystemsToVenue();
        rebuildSystemList();
        systemList.selectRow ((int) systems.size() - 1);
        refreshSystemEditors();
    };
    rightContent.addAndMakeVisible (systemsAddButton);

    styleButton (systemsRemoveButton);
    systemsRemoveButton.setButtonText (strings::systemsRemoveButton);
    systemsRemoveButton.onClick = [this]
    {
        auto& systems = ctx.project.currentVenue().systems;
        const auto selected = systemList.getSelectedRow();

        if (selected >= 0 && selected < (int) systems.size())
        {
            // Issue #148: 削除確認ダイアログ
            juce::Component::SafePointer<DelayIrTab> safeThis { this };
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon,
                strings::systemsSection, strings::confirmDeleteSystem,
                strings::okButton, strings::cancelButton, this,
                juce::ModalCallbackFunction::create ([safeThis, selected] (int result) mutable
                {
                    if (safeThis == nullptr || result == 0)
                        return;

                    auto& sys = safeThis->ctx.project.currentVenue().systems;
                    if (selected >= 0 && selected < (int) sys.size())
                    {
                        sys.erase (sys.begin() + selected);
                        safeThis->saveSystemsToVenue();

                        // 測定対象の印とルーティングを、消した系統に残さない（issue #140）
                        auto& target = safeThis->exciteTarget;

                        if (target == selected)
                            safeThis->setExciteTarget (-1);
                        else if (target > selected)
                            --target;
                        else if (target < 0)
                            safeThis->setExciteTarget (-1); // 「全体」のマスクから消した系統の ch を外す

                        safeThis->rebuildSystemList();
                    }
                }));
        }
    };
    rightContent.addAndMakeVisible (systemsRemoveButton);

    styleButton (systemsAllButton);
    systemsAllButton.setButtonText (strings::systemsAll);
    systemsAllButton.onClick = [this] { setExciteTarget (-1); };
    rightContent.addAndMakeVisible (systemsAllButton);

    // 選択中の系統を測定対象にする（ダブルクリックと同じ。見つけやすいようボタンも置く: issue #149）
    styleAccentButton (systemsTargetButton);
    systemsTargetButton.setButtonText (strings::systemsSetTarget);
    systemsTargetButton.setTooltip (strings::systemsSetTargetTooltip);
    systemsTargetButton.onClick = [this]
    {
        const auto selected = systemList.getSelectedRow();

        if (selected >= 0 && selected < (int) ctx.project.currentVenue().systems.size())
            setExciteTarget (selected);
    };
    rightContent.addAndMakeVisible (systemsTargetButton);

    systemListModel = std::make_unique<SystemListModel> (*this);
    systemList.setModel (systemListModel.get());
    systemList.setColour (juce::ListBox::backgroundColourId, theme::get (theme::ColourId::panelBackground));
    systemList.setRowHeight (22);
    rightContent.addAndMakeVisible (systemList);

    // ---- 系統の編集（名前・出力ch。issue #15）----
    styleTextEditor (systemNameEditor);
    systemNameEditor.setTextToShowWhenEmpty (juce::String (u8"系統名"),
                                             theme::get (theme::ColourId::textDim));
    systemNameEditor.onTextChange = [this]
    {
        const auto row = systemList.getSelectedRow();
        auto& systems = ctx.project.currentVenue().systems;

        if (row >= 0 && row < (int) systems.size())
        {
            const auto newName = systemNameEditor.getText().trim();

            if (newName.isNotEmpty() && newName != systems[(size_t) row].name)
            {
                systems[(size_t) row].name = newName;
                saveSystemsToVenue();
                systemList.updateContent();
            }
        }
    };
    rightContent.addAndMakeVisible (systemNameEditor);

    styleCombo (systemChannelCombo);
    systemChannelCombo.onChange = [this]
    {
        const auto row = systemList.getSelectedRow();
        auto& systems = ctx.project.currentVenue().systems;
        const auto channel = systemChannelCombo.getSelectedId() - 1;

        if (row >= 0 && row < (int) systems.size() && channel >= 0
            && channel != systems[(size_t) row].outputChannel)
        {
            systems[(size_t) row].outputChannel = channel;
            saveSystemsToVenue();
            systemList.updateContent();

            // 測定対象がこの系統だった場合はルーティングも張り直す
            if (exciteTarget == row && channel >= 0 && channel < 64)
                ctx.engine.setOutputRoutingMask ((uint64_t) 1 << channel);
        }
    };
    rightContent.addAndMakeVisible (systemChannelCombo);
    refreshChannelComboChoices();

    // ---- 系統比較（3.3.1 / 3.3.3 / 3.3.5）----
    compareTitle.setText (strings::compareSection, juce::dontSendNotification);
    styleLabel (compareTitle, 13.0f, false);
    rightContent.addAndMakeVisible (compareTitle);

    compareARowLabel.setText (strings::compareSelectA, juce::dontSendNotification);
    compareBRowLabel.setText (strings::compareSelectB, juce::dontSendNotification);
    styleLabel (compareARowLabel);
    styleLabel (compareBRowLabel);
    rightContent.addAndMakeVisible (compareARowLabel);
    rightContent.addAndMakeVisible (compareBRowLabel);

    for (auto* combo : { &compareComboA, &compareComboB })
    {
        styleCombo (*combo);
        combo->onChange = [this] { updateCompare(); };
        rightContent.addAndMakeVisible (*combo);
    }

    styleLabel (compareResultLabel, 12.0f, false);
    compareResultLabel.setJustificationType (juce::Justification::topLeft);
    rightContent.addAndMakeVisible (compareResultLabel);

    // 強調の1行表示（用途別の文言。22pt Bold）
    styleLabelWithColour (compareTowerLabel, theme::ColourId::accent, 22.0f, true);
    rightContent.addAndMakeVisible (compareTowerLabel);

    styleLabel (comparePolarityLabel, 12.0f, false);
    rightContent.addAndMakeVisible (comparePolarityLabel);

    styleLabel (compareCrossoverLabel, 12.0f, true);
    rightContent.addAndMakeVisible (compareCrossoverLabel);

    // 用途（強調1行表示の文言を切替する。測定と提案の内容は共通）
    compareUseLabel.setText (juce::String (u8"用途"), juce::dontSendNotification);
    styleLabel (compareUseLabel);
    rightContent.addAndMakeVisible (compareUseLabel);

    compareUseCombo.addItem (juce::String (u8"サブ×メイン（位相合わせ）"), 1);
    compareUseCombo.addItem (juce::String (u8"ディレイタワー"), 2);
    compareUseCombo.addItem (juce::String (u8"ステージ中音"), 3);
    compareUseCombo.setSelectedId (1, juce::dontSendNotification);
    compareUseCombo.setTooltip (juce::String (u8"強調1行表示の用途。選ぶと文言が切り替わります（測定と提案の内容は共通です）"));
    compareUseCombo.onChange = [this] { updateCompare(); };
    styleCombo (compareUseCombo);
    rightContent.addAndMakeVisible (compareUseCombo);

    // クロスオーバー周波数の入力欄（venue.subCrossoverHz と双方向同期。会場タブへ往復しなくてよい）
    compareCrossoverEditorLabel.setText (juce::String (u8"クロスオーバー (Hz)"), juce::dontSendNotification);
    styleLabel (compareCrossoverEditorLabel);
    rightContent.addAndMakeVisible (compareCrossoverEditorLabel);

    styleTextEditor (compareCrossoverEditor);
    compareCrossoverEditor.setInputRestrictions (6, "0123456789");
    compareCrossoverEditor.setTextToShowWhenEmpty (juce::String (u8"未入力"), theme::get (theme::ColourId::textDim));
    compareCrossoverEditor.setTooltip (juce::String (u8"空欄なら測定カーブの交差から自動推定します。入力すると会場メモの値として保存されます"));
    compareCrossoverEditor.onTextChange = [this]
    {
        // 0 = 未入力（測定カーブの交差から自動推定）
        ctx.project.currentVenue().subCrossoverHz = compareCrossoverEditor.getText().trim().getDoubleValue();
        saveSystemsToVenue(); // 会場データの変更フラグ（実保存はプロジェクト保存時）
        updateCompare();
    };
    rightContent.addAndMakeVisible (compareCrossoverEditor);

    compareFineLabel.setText (strings::compareFineAdjust, juce::dontSendNotification);
    styleLabel (compareFineLabel);
    rightContent.addAndMakeVisible (compareFineLabel);

    styleSlider (compareFineSlider);
    compareFineSlider.setRange (-20.0, 20.0, 0.1);
    compareFineSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 20);
    compareFineSlider.onValueChange = [this] { updateCompare(); };
    rightContent.addAndMakeVisible (compareFineSlider);

    styleButton (compareRecordButton, {}, "accent");
    compareRecordButton.setButtonText (strings::applyRecordDelay);
    compareRecordButton.setTooltip (strings::applyRecordDelayTooltip);
    compareRecordButton.onClick = [this]
    {
        if (! proposalValid)
            return;

        applyvalues::recordDelay (ctx, proposalDelaySystem, proposalDelayMs, proposalNote);

        // 基準 A 側も遅らせる割当（B を A より早くできないとき）は両側を記録する
        if (proposalDelay2Valid)
            applyvalues::recordDelay (ctx, proposalDelaySystem2, proposalDelayMs2, proposalNote);

        if (proposalPolarityValid)
            applyvalues::recordPolarity (ctx, proposalPolaritySystem, proposalInvert);

        compareRecordButton.setButtonText (strings::applyRecordedShort);
    };
    compareRecordButton.setEnabled (false);
    rightContent.addAndMakeVisible (compareRecordButton);

    // 気温（仕様 3.3.2: 既定 20 ℃。UIからの変更はすべての換算に反映する）
    updateDelayReadout();
    updateLoopbackUi();
    rebuildSystemList();
    syncCrossoverEditorFromVenue(); // 会場メモのクロスオーバーを入力欄へ反映（プロジェクト復元後）

    // IR再構築ワーカーを開始（issue #65）
    irWorker.start();
}

DelayIrTab::~DelayIrTab() = default; // SystemListModel の完全型が必要（unique_ptr）

// IR再構築をバックグラウンドワーカーに要求（issue #65）
void DelayIrTab::requestIrRebuild (const eeq::dsp::SpectrumFrame& frame)
{
    const auto width = juce::jmax (100, getWidth() - 100);
    const auto now = juce::Time::getCurrentTime();

    // 結果の更新による再構築は250 ms以上の間隔を空ける（issue #37）
    if (now < irRebuildAllowed)
        return;

    // 新しい結果が出るたびに作り直す。FIFO/指数平均では平均回数が上限で止まるため、
    // 回数の変化だけを見ていると IR が最初の 16 回の時点で固まっていた
    const auto* framePointer = &frame;
    const bool newFrame = framePointer != lastIrFramePointer;

    if (frame.averages > 0 && (newFrame || frame.averages != cachedIrAverages || width != cachedIrWidth
                               || frame.fftSize != cachedIrFftSize
                               || std::abs (frame.sampleRate - cachedIrSampleRate) > 0.5))
    {
        // バックグラウンドワーカーにフレームを渡す（shared_ptrでコピー）
        auto framePtr = ctx.engine.getMeasurement().getLatestFrame();
        if (framePtr)
            irWorker.submit ({ framePtr });
        lastIrFramePointer = framePointer;
        irRebuildAllowed = now + juce::RelativeTime::milliseconds (250);
    }
}

// IR再構築ワーカーの結果をチェック
void DelayIrTab::checkIrRebuildResult()
{
    IrRebuildWorker::Result result;
    if (irWorker.takeResult (result))
    {
        cachedIr = std::move (result.ir);

        // Issue #142: IR保持
        if (irClipHold && cachedIr)
            heldIr = std::make_unique<eeq::dsp::ImpulseResponse> (*cachedIr);

        // cachedIrAverages 等は requestIrRebuild 側で更新するが、ここでも念のため
        auto framePtr = ctx.engine.getMeasurement().getLatestFrame();
        if (framePtr)
        {
            cachedIrAverages = framePtr->averages;
            cachedIrWidth = juce::jmax (100, getWidth() - 100);
            cachedIrFftSize = framePtr->fftSize;
            cachedIrSampleRate = framePtr->sampleRate;
        }
        repaint();
    }
}

void DelayIrTab::timerTick()
{
    // デバイスが開き直されたら出力chの選択肢を作り直す（issue #15）
    if (ctx.engine.getDeviceGeneration() != seenDeviceGenerationForChannels)
        refreshChannelComboChoices();

    // ループバック校正の自動進行（issue #17/#31/#55）
    processLoopbackRanging();
    trackDelayStep();
    autoDelayStep();

    // IR再構築ワーカーの結果をチェック（issue #65: バックグラウンドで重いFFTを実行）
    checkIrRebuildResult();

    // IRの再構築が必要か（平均数・幅・FFTサイズが変わったら）
    auto framePtr = ctx.engine.getMeasurement().getLatestFrame();
    if (framePtr)
        requestIrRebuild (*framePtr);

    // ---- 温度変化による遅延のずれ予測（仕様 3.8）----
    // 遅延を適用したときの気温を基準に、現在の気温でのずれを計算する
    if (ctx.state.appliedDelaySamples.load() != 0.0 && ctx.engine.getCurrentSampleRate() > 0.0)
    {
        const auto appliedMs = eeq::acoustics::delayMsForSamples (ctx.state.appliedDelaySamples.load(),
                                                                  ctx.engine.getCurrentSampleRate());
        const auto tempNow = ctx.state.airTemperatureC.load();

        if (tempAtDelayApply < 900.0)
        {
            // 同じ距離を新しい気温で伝わる時間を計算し、ずれを出す
            const auto distance = eeq::acoustics::distanceMetresForDelay (appliedMs, tempAtDelayApply);
            const auto delayNow = eeq::acoustics::delayMillisecondsForDistance (distance, tempNow);
            const auto drift = delayNow - appliedMs;

            if (std::abs (drift) > 0.5) // しきい値は既定 0.5 ms（仕様 3.8）
            {
                delayProposalLabel.setText (juce::String (strings::temperatureDriftWarning)
                                                + juce::String (drift, 2) + strings::temperatureDriftSuffix,
                                            juce::dontSendNotification);
                delayProposalLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::warn));
            }
            else if (delayProposalLabel.getText().contains (strings::temperatureDriftWarning))
            {
                delayProposalLabel.setText ({}, juce::dontSendNotification);
            }
        }
    }

    // スナップショット一覧の変化を比較コンボへ反映（選択中のA/Bはできるだけ保持する）
    const auto version = (int) ctx.state.snapshotVersion.load();

    if (version != compareVersionSeen)
    {
        compareVersionSeen = version;
        auto& snapshots = ctx.project.snapshots();

        const auto previousA = compareComboA.getSelectedId();
        const auto previousB = compareComboB.getSelectedId();

        auto fill = [&snapshots] (juce::ComboBox& combo)
        {
            combo.clear (juce::dontSendNotification);

            for (int i = 0; i < (int) snapshots.size(); ++i)
                combo.addItem (snapshots[(size_t) i].name, i + 1);
        };

        fill (compareComboA);
        fill (compareComboB);

        // 前の選択がまだ有効なら維持、無効なら既定（A=最初, B=2番目）へ
        if (previousA < 1 || previousA > (int) snapshots.size())
            compareComboA.setSelectedId (snapshots.empty() ? 0 : 1, juce::dontSendNotification);
        else
            compareComboA.setSelectedId (previousA, juce::dontSendNotification);

        if (previousB < 1 || previousB > (int) snapshots.size())
            compareComboB.setSelectedId (snapshots.size() >= 2 ? 2 : (snapshots.empty() ? 0 : 1),
                                         juce::dontSendNotification);
        else
            compareComboB.setSelectedId (previousB, juce::dontSendNotification);

        updateCompare();
    }

    // クロスオーバー入力欄を会場メモの値へ同期（会場タブで編集された場合。入力中は触らない）
    syncCrossoverEditorFromVenue();

    // ループバック校正の鮮度（仕様 6.1: 接続・レート・ゲイン・参照モードが変わったら促す）
    if (ctx.correction.isActive())
    {
        auto framePtr = ctx.engine.getMeasurement().getLatestFrame();
        if (framePtr)
        {
            const auto stale = ! ctx.correction.matches (*framePtr, ctx.currentReferenceMode());
            loopbackStatusLabel.setColour (juce::Label::textColourId,
                                           stale ? theme::get (theme::ColourId::warn)
                                                 : theme::get (theme::ColourId::textDim));
        }
    }
}

void DelayIrTab::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    // 左カラムのカード（2026-12 リデザイン）。右カラムのカードは rightContent が
    // rightCardRects をもとに描く（Viewport の中にスクロールで入っているため）
    for (const auto& card : cardRects)
    {
        g.setColour (theme::get (theme::ColourId::raised));
        g.fillRoundedRectangle (card.toFloat(), 10.0f);
        g.setColour (theme::get (theme::ColourId::controlOutline));
        g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 10.0f, 1.0f);
    }

    // ---- IRグラフ（時間軸。仕様 3.3）。領域は resized() が決めた irPlotArea ----
    const auto irArea = irPlotArea.toFloat();

    g.setColour (theme::get (theme::ColourId::graphBackground));
    g.fillRoundedRectangle (irArea, 6.0f);

    // Issue #142: IR保持 - irClipHold 有効時は heldIr を優先表示
    const eeq::dsp::ImpulseResponse* irToDraw = nullptr;
    if (irClipHold && heldIr && heldIr->samples.empty() == false)
        irToDraw = heldIr.get();
    else if (cachedIr && cachedIr->samples.empty() == false)
        irToDraw = cachedIr.get();

    lastIrArea = {};

    if (irToDraw == nullptr)
    {
        g.setColour (theme::get (theme::ColourId::textDim));
        g.setFont (juce::Font (juce::FontOptions (14.0f)));
        g.drawFittedText (strings::irPlaceholder, irArea.toNearestInt().reduced (24), juce::Justification::centred, 4);
        return;
    }

    // 時間軸: ピークを基準に ±irTimeRange。ETC（対数エンベロープ）か波形かを切替
    const auto& ir = *irToDraw;
    const auto sampleRate = ir.sampleRate;
    const auto peakMs = ir.peakTimeSamples * 1000.0 / sampleRate;
    const auto t0 = peakAligned ? peakMs + irTimeRangeMs.getStart() : irTimeRangeMs.getStart();
    const auto t1 = peakAligned ? peakMs + irTimeRangeMs.getEnd() : irTimeRangeMs.getEnd();
    lastIrArea = irArea;
    lastIrT0 = t0;
    lastIrT1 = t1;

    // 適用中の遅延を IR 上に縦線で示す（クリックで指定した位置が分かるように）
    if (sampleRate > 0.0 && ctx.state.appliedDelaySamples.load() > 0.0)
    {
        const auto appliedMs = ctx.state.appliedDelaySamples.load() * 1000.0 / sampleRate;

        if (appliedMs >= t0 && appliedMs <= t1)
        {
            const auto x = irArea.getX() + (float) ((appliedMs - t0) / (t1 - t0)) * irArea.getWidth();
            g.setColour (theme::get (theme::ColourId::warn).withAlpha (0.8f));
            const float dashes[] = { 3.0f, 3.0f };
            g.drawDashedLine ({ x, irArea.getY(), x, irArea.getBottom() }, dashes, 2, 1.2f);
        }
    }

    auto timeToX = [&] (double timeMs)
    {
        const auto t = juce::jlimit (0.0, 1.0, (timeMs - t0) / std::max (1.0e-9, t1 - t0));
        return irArea.getX() + (float) t * irArea.getWidth();
    };

    // 0msグリッド
    g.setColour (theme::get (theme::ColourId::gridMajor));
    g.drawLine (timeToX (0.0), irArea.getY(), timeToX (0.0), irArea.getBottom(), 1.0f);

    // 時間ラベル
    g.setColour (theme::get (theme::ColourId::gridText));
    g.setFont (juce::Font (juce::FontOptions (10.5f)));

    for (double ms = std::ceil (t0 / 10.0) * 10.0; ms < t1; ms += 10.0)
    {
        const auto x = timeToX (ms);
        g.drawLine (x, irArea.getBottom(), x, irArea.getBottom() - 4.0f, 1.0f);
        g.drawText (juce::String (juce::roundToInt (peakAligned ? ms - peakMs : ms)), (int) x - 18,
                    (int) irArea.getBottom() + 2, 36, 12, juce::Justification::centred);
    }

    // 曲線はグラフの枠の中だけに描く（下限より小さい値が下のカードへはみ出さないように）
    const juce::Graphics::ScopedSaveState clipState (g);
    g.reduceClipRegion (irArea.toNearestInt());

    juce::Path curve;
    bool curveStarted = false; // Path::isEmpty() は始点だけのパスも空とみなす

    if (showEtc)
    {
        // ETC（対数エンベロープ。仕様 3.3）
        float maxDb = -300.0f, minDb = 0.0f;
        std::vector<float> etc (ir.samples.size());

        for (size_t i = 0; i < ir.samples.size(); ++i)
        {
            etc[i] = 20.0f * std::log10 (juce::jmax (std::abs (ir.samples[i]), 1.0e-6f));
            maxDb = std::max (maxDb, etc[i]);
            minDb = std::min (minDb, etc[i]);
        }

        minDb = std::max (minDb, maxDb - 80.0f);

        auto etcY = [&] (float db)
        { return irArea.getBottom() - (db - minDb) / std::max (1.0f, maxDb - minDb) * (irArea.getHeight() - 24.0f); };

        // 1 ピクセルの列ごとに最大値を取ってエンベロープとして描く（全サンプルを結ぶと塗りつぶしに見える）
        const auto columns = juce::jmax (1, (int) irArea.getWidth());
        std::vector<float> columnMax ((size_t) columns, -1.0e9f);

        for (size_t i = 0; i < ir.samples.size(); ++i)
        {
            const auto timeMs = (double) i * 1000.0 / sampleRate;

            if (timeMs < t0 || timeMs > t1)
                continue;

            const auto column = juce::jlimit (0, columns - 1, (int) (timeToX (timeMs) - irArea.getX()));
            columnMax[(size_t) column] = std::max (columnMax[(size_t) column], etc[i]);
        }

        juce::Path fill;
        fill.startNewSubPath (irArea.getX(), irArea.getBottom());

        for (int c = 0; c < columns; ++c)
        {
            if (columnMax[(size_t) c] < -1.0e8f)
                continue;

            const auto x = irArea.getX() + (float) c + 0.5f;
            const auto y = etcY (std::max (columnMax[(size_t) c], minDb));
            fill.lineTo (x, y);

            if (! std::exchange (curveStarted, true))
                curve.startNewSubPath (x, y);
            else
                curve.lineTo (x, y);
        }

        fill.lineTo (irArea.getRight(), irArea.getBottom());
        fill.closeSubPath();
        g.setColour (theme::get (theme::ColourId::accent).withAlpha (0.12f));
        g.fillPath (fill);

        g.setColour (theme::get (theme::ColourId::accent));
        g.strokePath (curve, juce::PathStrokeType (1.2f));
    }
    else
    {
        // 波形
        float peak = 1.0e-6f;

        for (const auto sample : ir.samples)
            peak = std::max (peak, std::abs (sample));

        const auto midY = (irArea.getY() + irArea.getBottom() - 24.0f) / 2.0f;
        const auto scaleY = (irArea.getHeight() - 24.0f) / 2.0f / peak;

        for (size_t i = 0; i < ir.samples.size(); ++i)
        {
            const auto timeMs = (double) i * 1000.0 / sampleRate;

            if (timeMs < t0 || timeMs > t1)
                continue;

            const auto x = timeToX (timeMs);
            const auto y = midY - ir.samples[i] * scaleY;

            if (! std::exchange (curveStarted, true))
                curve.startNewSubPath (x, y);
            else
                curve.lineTo (x, y);
        }

        g.setColour (theme::get (theme::ColourId::accent));
        g.strokePath (curve, juce::PathStrokeType (1.0f));

        // 中線
        g.setColour (theme::get (theme::ColourId::grid));
        g.drawLine (irArea.getX(), midY, irArea.getRight(), midY, 1.0f);
    }
}

void DelayIrTab::runDelayMeasurement (bool forceApply)
{
    usePhat = phatToggle.getToggleState();
    lastEstimate = ctx.engine.getMeasurement().estimateCurrentDelay (usePhat);
    if (lastEstimate.valid)
        eeq::core::DelayService::markPhaseMeasured (ctx.project.currentSession().phaseMeasured);
    hasEstimate = true;
    updateDelayReadout();

    // 検出して即適用（issue #142）。信頼できない結果は適用しない
    if ((forceApply || autoApplyDelay) && lastEstimate.valid)
        applyDelay();
}

void DelayIrTab::trackDelayStep()
{
    if (! trackFollowEnabled || ! ctx.engine.getMeasurement().isMeasuring())
        return;

    // 約 1 秒ごと（30Hz × 30）に再推定する。1 回あたり 32768 点の相関なので UI への負担は小さい
    if (++trackTickCounter < 30)
        return;

    trackTickCounter = 0;
    const auto estimate = ctx.engine.getMeasurement().estimateCurrentDelay (phatToggle.getToggleState());
    const auto sampleRate = ctx.engine.getCurrentSampleRate();

    if (sampleRate <= 0.0)
        return;

    const auto newMs = eeq::acoustics::delayMsForSamples (estimate.delaySamples, sampleRate);
    const auto oldMs = eeq::acoustics::delayMsForSamples (ctx.state.appliedDelaySamples.load(), sampleRate);
    const auto result = tracker.feed (estimate.valid, newMs, oldMs);
    if (estimate.valid)
        eeq::core::DelayService::markPhaseMeasured (ctx.project.currentSession().phaseMeasured);
    const auto confidence = juce::String (u8"（確からしさ ") + juce::String (estimate.confidence, 0)
                          + juce::String (u8"、") + juce::String (result.stableReadings) + "/" + juce::String (tracker.stableCount)
                          + juce::String (u8" 回一致）");

    using A = eeq::dsp::DelayTracker::Action;
    auto colour = theme::ColourId::textDim;
    juce::String text;

    auto applyMs = [this, sampleRate, &estimate] (double ms)
    {
        lastEstimate = estimate;
        lastEstimate.delaySamples = ms * sampleRate / 1000.0;
        hasEstimate = true;
        updateDelayReadout();
        applyDelay();
    };

    switch (result.action)
    {
        case A::lost:
            text = strings::delayTrackLost;
            colour = theme::ColourId::warn;
            break;

        case A::apply:
            applyMs (result.delayMs);
            text = strings::delayTrackFollowed + juce::String (oldMs, 2) + juce::String (u8" → ") + juce::String (result.delayMs, 2) + " ms " + confidence;
            break;

        case A::candidate:
            text = strings::delayTrackCandidate + juce::String (result.delayMs, 2) + " ms " + confidence;
            colour = theme::ColourId::accent;
            break;

        case A::stopStable:
            if (std::abs (result.delayMs - oldMs) >= tracker.thresholdMs)
                applyMs (result.delayMs);
            text = strings::delayTrackStopped + juce::String (result.delayMs, 2) + " ms";
            colour = theme::ColourId::ok;
            trackFollowEnabled = false;
            trackFollowToggle.setToggleState (false, juce::dontSendNotification);
            tracker.reset();
            eeq::log::write ("delay tracker: stable at " + juce::String (result.delayMs, 3) + " ms, stopped");
            break;

        case A::stable:
        case A::none:
        default:
            text = strings::delayTrackStable + juce::String (result.delayMs, 2) + " ms " + confidence;
            break;
    }

    trackStatusLabel.setColour (juce::Label::textColourId, theme::get (colour));
    trackStatusLabel.setText (text, juce::dontSendNotification);
}

eeq::core::DelayService::DelayTargets DelayIrTab::delayTargets (bool markPhaseMeasured)
{
    eeq::core::DelayService::DelayTargets targets;
    targets.appliedDelaySamples = &ctx.state.appliedDelaySamples;
    targets.manualDelayMs = &ctx.state.manualDelayMs;
    targets.airTemperatureC = &ctx.state.airTemperatureC;
    targets.tempAtApply = &tempAtDelayApply;
    targets.phaseMeasured = markPhaseMeasured ? &ctx.project.currentSession().phaseMeasured : nullptr;

    // Ref の遅延補償は MainComponent が適用値から一元管理している（issue #106）。
    // ここで二重に書き込まないよう measurement は渡さない
    targets.measurement = nullptr;
    return targets;
}

void DelayIrTab::setAppliedDelayMs (double ms, const juce::String& reason)
{
    const auto sampleRate = ctx.engine.getCurrentSampleRate();

    if (sampleRate <= 0.0 || ! std::isfinite (ms))
        return;

    // 測定済みの IR から遅延を決めた時点で「遅延・位相」の完了マークを立てる
    eeq::core::DelayService::applyDelayMs (ms, sampleRate, delayTargets (true));

    manualDelayEditor.setText (juce::String (ms, 2), juce::dontSendNotification);
    refreshDistanceFromManualDelay();
    eeq::log::write ("delay: " + reason + " " + juce::String (ms, 3) + " ms");
    repaint();
}

void DelayIrTab::mouseDown (const juce::MouseEvent& event)
{
    // IR グラフのクリックで、近傍のピーク（サブサンプル補間済み）へスナップして遅延を適用する（issue #142）
    if (lastIrArea.contains (event.position) && lastIrT1 > lastIrT0)
    {
        const auto t = (event.position.x - lastIrArea.getX()) / juce::jmax (1.0f, lastIrArea.getWidth());
        auto ms = lastIrT0 + (double) t * (lastIrT1 - lastIrT0);

        const auto* irToSnap = (irClipHold && heldIr && ! heldIr->samples.empty()) ? heldIr.get()
                             : (cachedIr && ! cachedIr->samples.empty()) ? cachedIr.get()
                             : nullptr;

        if (irToSnap != nullptr && irToSnap->sampleRate > 0.0
            && ! event.mods.isShiftDown() && ! event.mods.isAltDown())
        {
            const auto n = (int) irToSnap->samples.size();
            const auto sr = irToSnap->sampleRate;
            const auto halfWindowMs = juce::jlimit (0.5, 1.0, (lastIrT1 - lastIrT0) * 0.04);
            const auto centerIdx = (int) std::lround (ms * sr / 1000.0);
            const auto halfIdx = (int) std::ceil (halfWindowMs * sr / 1000.0);
            const auto lo = juce::jlimit (0, n - 1, centerIdx - halfIdx);
            const auto hi = juce::jlimit (0, n - 1, centerIdx + halfIdx);

            int bestIdx = -1;
            float bestAbs = 0.0f;
            for (int i = lo; i <= hi; ++i)
            {
                const auto a = std::abs (irToSnap->samples[(size_t) i]);
                if (a > bestAbs)
                {
                    bestAbs = a;
                    bestIdx = i;
                }
            }

            if (bestIdx >= 0 && bestAbs > 0.0f)
            {
                const auto frac = eeq::dsp::subsamplePeakOffset (irToSnap->samples.data(), n, bestIdx);
                ms = ((double) bestIdx + (double) frac) * 1000.0 / sr;
            }
        }

        if (ms >= 0.0)
            setAppliedDelayMs (ms, "set from IR click");
    }
}

void DelayIrTab::updateDelayReadout()
{
    const auto sampleRate = ctx.engine.getCurrentSampleRate();
    const auto temperature = ctx.state.airTemperatureC.load();

    if (! hasEstimate || ! lastEstimate.valid)
    {
        delayValueLabel.setText (strings::delayNotDetected, juce::dontSendNotification);
        applyButton.setEnabled (false);
        return;
    }

    applyButton.setEnabled (true);

    // 表示: ms / サンプル / 距離（気温から。仕様 3.3）
    const auto ms = eeq::acoustics::delayMsForSamples (lastEstimate.delaySamples, sampleRate);

    // 内部参照では、測った遅延は「アプリが出した瞬間 → 出力機器 → スピーカー → 空気 → マイク → 入力機器」の全体。
    // 機器のレイテンシを差し引いて空間伝播時間・距離を出す。H-1: ループバック校正が無いときは
    // OS 申告値を差し引かない（バッファサイズ込みの安全側値のため、距離を過小／負にする）。
    const bool internalRef = ctx.engine.isRefInternal();
    const auto decomposition = eeq::core::DelayService::decomposeDelay (
        lastEstimate.delaySamples, sampleRate, temperature, internalRef,
        ctx.correction.isActive() && ctx.state.loopbackEnabled.load(),
        ctx.correction.getRoundtripDelaySamples(),
        ctx.engine.getReportedRoundTripLatency());

    const auto acousticMs = decomposition.acousticMs;
    const auto metres = decomposition.distanceMetres;
    const auto feet = metres * 3.28084;

    if (internalRef)
        delayValueLabel.setText (juce::String (ms, 2) + " ms  /  " + juce::String (lastEstimate.delaySamples, 1) + " "
                                     + strings::delaySamplesUnit,
                                 juce::dontSendNotification);
    else
        delayValueLabel.setText (juce::String (ms, 2) + " ms  /  "
                                     + juce::String (lastEstimate.delaySamples, 1) + " " + strings::delaySamplesUnit
                                     + "  /  " + juce::String (metres, 2) + " m  /  " + juce::String (feet, 1) + " ft",
                                 juce::dontSendNotification);

    if (decomposition.osLatencyUncertain)
    {
        // H-1: OS 申告値は上限目安で、差し引くと距離が負になる。距離は確定しない
        distanceCheckLabel.setText (strings::delayOsLatencyUncertain, juce::dontSendNotification);
        manualWarnLabel.setText ({}, juce::dontSendNotification);
        return;
    }

    // 提案値の妥当性チェック（仕様 3.3.2）: 距離を算出して確認を促す
    const auto checkText = internalRef
        ? strings::delayBreakdownPrefix + juce::String (decomposition.systemMs, 1) + " ms"
              + strings::delaySystemFromLoopback
              + strings::delayBreakdownRest + juce::String (acousticMs, 1) + juce::String (u8" ms ≈ ")
              + juce::String (metres, 1) + " m"
              + strings::delayBreakdownNote
        : strings::delayDistanceCheckLabel + " " + juce::String (metres, 1) + " " + strings::delayDistanceCheckSuffix;
    distanceCheckLabel.setText (checkText, juce::dontSendNotification);

    // 手動入力と10%以上ずれていたら警告（仕様 3.3.2）
    const auto manualMetres = manualDistanceEditor.getText().getDoubleValue();

    if (manualMetres > 0.0 && std::abs (manualMetres - metres) > manualMetres * 0.10)
        manualWarnLabel.setText (juce::String (u8"⚠ ") + strings::delayDistanceMismatch,
                                 juce::dontSendNotification);
    else
        manualWarnLabel.setText ({}, juce::dontSendNotification);
}

void DelayIrTab::applyDelay()
{
    if (! hasEstimate || ! lastEstimate.valid)
        return;

    eeq::core::DelayService::applyDelaySamples (lastEstimate.delaySamples, delayTargets (true));
    eeq::log::write (juce::String ("delay: applied ") + juce::String (lastEstimate.delaySamples, 2) + " samples");

    // 手動入力欄に値を反映する（ms）
    const auto ms = eeq::acoustics::delayMsForSamples (lastEstimate.delaySamples,
                                                       ctx.engine.getCurrentSampleRate());
    manualDelayEditor.setText (juce::String (ms, 2), juce::dontSendNotification);

    // 内部参照のときは、システム補正で測った往復遅延を差し引いた
    // 「音が空間を伝わった時間」も表示する（仕様 3.3.2）
    if (ctx.correction.isActive())
    {
        const auto roundtripMs = eeq::acoustics::delayMsForSamples (ctx.correction.getRoundtripDelaySamples(),
                                                                    ctx.engine.getCurrentSampleRate());
        delayProposalLabel.setText (juce::String (strings::systemDelayLabel) + ": "
                                        + juce::String (roundtripMs, 2) + " ms / "
                                        + strings::spatialDelayLabel + ": "
                                        + juce::String (std::max (0.0, ms - roundtripMs), 2) + " ms",
                                    juce::dontSendNotification);
        delayProposalLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    }

    repaint();
}

void DelayIrTab::clearDelay()
{
    eeq::core::DelayService::clearDelay (delayTargets (false));
    repaint();
}

void DelayIrTab::applySweepDetectedDelay (double peakSamples)
{
    // スイープ由来の IR ピークをそのまま位相補正の遅延として使う（W5-3 / #163）。
    // 手動で合わせた遅延を上書きしないよう、未設定か「検出即適用」オンのときだけ適用する
    if (! std::isfinite (peakSamples) || peakSamples < 0.0)
        return;

    const auto sampleRate = ctx.engine.getCurrentSampleRate();

    if (! std::isfinite (sampleRate) || sampleRate <= 0.0)
        return;

    if (std::abs (ctx.state.appliedDelaySamples.load()) >= 0.5 && ! autoApplyDelay)
        return;

    eeq::core::DelayService::applyDelaySamples (peakSamples, delayTargets (true));

    lastEstimate = {};
    lastEstimate.delaySamples = peakSamples;
    lastEstimate.valid = true;
    hasEstimate = true;

    const auto ms = eeq::acoustics::delayMsForSamples (peakSamples, sampleRate);
    manualDelayEditor.setText (juce::String (ms, 2), juce::dontSendNotification);
    refreshDistanceFromManualDelay();
    updateDelayReadout();
    repaint();

    eeq::log::write ("delay: applied sweep-detected peak " + juce::String (peakSamples, 2) + " samples");
}

void DelayIrTab::clearDisplayedData()
{
    ctx.state.appliedDelaySamples.store (0.0);
    ctx.state.manualDelayMs.store (0.0);
    ctx.state.showRawPhase.store (false);
    rawPhaseToggle.setToggleState (false, juce::dontSendNotification);

    hasEstimate = false;
    lastEstimate = {};
    cachedIr.reset();
    heldIr.reset();
    irClipHold = false;
    irHoldToggle.setToggleState (false, juce::dontSendNotification);
    lastIrFramePointer = nullptr;
    cachedIrAverages = -1;
    tracker.reset();
    trackFollowEnabled = false;
    trackFollowToggle.setToggleState (false, juce::dontSendNotification);
    autoDelayPending = false;
    autoDelayTicks = 0;
    wasMeasuringForAutoDelay = false;
    tempAtDelayApply = 999.0;

    manualDelayEditor.setText ("0.00", juce::dontSendNotification);
    manualDistanceEditor.setText ("0.00", juce::dontSendNotification);
    delayProposalLabel.setText ({}, juce::dontSendNotification);
    distanceCheckLabel.setText ({}, juce::dontSendNotification);
    trackStatusLabel.setText ({}, juce::dontSendNotification);
    updateDelayReadout();
    repaint();
}

void DelayIrTab::refreshDistanceFromManualDelay()
{
    const auto ms = manualDelayEditor.getText().getDoubleValue();
    ctx.state.manualDelayMs.store (ms);

    if (ms > 0.0)
    {
        const auto metres = eeq::acoustics::distanceMetresForDelay (ms, ctx.state.airTemperatureC.load());
        manualDistanceEditor.setText (juce::String (metres, 2), juce::dontSendNotification);
    }

    updateDelayReadout();
}

void DelayIrTab::measureLoopback()
{
    // 進行中は無視（ボタンは「測定中…」になり無効化されている）
    if (isLoopbackActive())
        return;

    // 安全確認（2026-12 リデザイン）: 直結していないまま測ると、部屋の音を
    // 誤ったシステム補正として保存してしまい、以降の測定がすべて狂う
    confirmThen (this, strings::loopbackSection,
                 juce::String (u8"出力→入力をケーブルで直結していますか？\n\n直結していない状態で測定すると、部屋の音がシステム補正として誤って保存され、以降の測定がすべて狂います。"),
                 strings::okButton, strings::cancelButton,
                 [this] { startLoopbackMeasurement(); });
}

void DelayIrTab::startLoopbackMeasurement()
{
    // 出力→入力のループバック測定（仕様 6.1）。1回のクリックで
    // 「励起開始 → ハードウェア往復遅延の推定・仮適用 → 平均が溜まるまで待つ →
    //  検証して保存 → 停止」を自動で行う（issue #17/#31/#163 / W5-1）
    if (isLoopbackActive())
        return; // 進行中は無視（ボタンは「測定中…」になり無効化されている）

    auto& measurement = ctx.engine.getMeasurement();

    // 往復遅延だけの系を測るので、Ref の遅延補償は一時的に外す（issue #106）。
    // 遅延検出後は loopbackTempRefDelaySamples に仮適用する（W5-1）
    ctx.state.suspendReferenceDelay.store (true);
    ctx.state.loopbackTempRefDelaySamples.store (0.0);
    measurement.setReferenceDelaySamples (0);

    // ループバック専用の測定としてやり直す。通常測定の平均を使わないので、
    // 測定中の部屋の応答を誤って保存することがない
    measurement.resetAverages();
    measurement.startMeasurement();
    ctx.engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::pinkNoise);
    ctx.engine.startExcitation();

    loopbackPhase = LoopbackPhase::rangingDelay;
    loopbackDeadline = juce::Time::getCurrentTime() + juce::RelativeTime::seconds (12.0);
    loopbackPhaseStart = juce::Time::getCurrentTime();
    loopbackMeasureButton.setEnabled (false);
    loopbackMeasureButton.setButtonText (strings::loopbackMeasuring);
    loopbackStatusLabel.setText (juce::String (u8"ループバックを測定中です（出力→入力をケーブルで接続してください）"),
                                 juce::dontSendNotification);
    eeq::log::write ("loopback: measurement started (ranging delay)");
}

void DelayIrTab::finishLoopbackMeasurement()
{
    loopbackPhase = LoopbackPhase::idle;
    ctx.state.loopbackTempRefDelaySamples.store (0.0);
    ctx.state.suspendReferenceDelay.store (false);
    loopbackMeasureButton.setEnabled (true);
    loopbackMeasureButton.setButtonText (strings::loopbackMeasureButton);

    auto& measurement = ctx.engine.getMeasurement();
    measurement.stopMeasurement();
    ctx.engine.stopExcitation();

    eeq::dsp::SpectrumFrame frame;
    measurement.copyLatestResult (frame);

    const auto requiredAverages = eeq::core::DelayService::loopbackRequiredAverages (measurement.getAverageCapacity());
    const auto detail = eeq::core::DelayService::validateLoopbackFrameDetailed (frame, requiredAverages);

    // 推定遅延（診断表示用）。不合格でも「何サンプルで見えていたか」を残す
    auto estimate = measurement.estimateCurrentDelay (false);

    if (! estimate.valid)
        estimate = measurement.estimateCurrentDelay (true);

    if (detail.error.isNotEmpty())
    {
        // 検証に落ちたものは保存しない（issue #31: 誤った補正で以降の全測定を汚染しない）。
        // 実測の中央値 γ²・振幅レンジ・推定遅延を出して、部屋の音か非平坦かを切り分けられるようにする
        const auto estimatedSamples = estimate.valid && std::isfinite (estimate.delaySamples)
                                          ? estimate.delaySamples
                                          : frame.refDelaySamples;
        const auto diagnostic = juce::String (u8"（中央値 γ² ") + juce::String (detail.medianCoherence, 2)
                              + juce::String (u8"、振幅レンジ ") + juce::String (detail.bandRangeDb, 1)
                              + juce::String (u8" dB、推定遅延 ") + juce::String (estimatedSamples, 1)
                              + juce::String (u8" サンプル）");
        loopbackStatusLabel.setText (detail.error + diagnostic, juce::dontSendNotification);
        loopbackStatusLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::danger));
        eeq::log::write ("loopback: validation FAILED: " + detail.error + diagnostic);
        return;
    }

    // frame.refDelaySamples は測定中に仮適用した D_hw（＝エンジンが Ref を遅らせた量）。
    // estimateCurrentDelay() は生の Ref/Meas から全体の往復遅延を返すため、その値をそのまま
    // 合算する（負小数を切り捨てる std::max は使わない。W5-1 / T034）
    const auto totalDelay = (estimate.valid && std::isfinite (estimate.delaySamples)
                             && estimate.delaySamples >= 0.0)
                                ? estimate.delaySamples
                                : frame.refDelaySamples;
    const auto refMode = ctx.currentReferenceMode();
    ctx.correction.setCorrection (frame, totalDelay, refMode);

    // 補正をアプリ設定へ保存する（issue #21: 再起動で消えない）。
    // どの配線・レートで測ったかも一緒に残す。fftSize/レートが変わった場合は
    // matches() が自動で適用を止める（要再測定）
    ctx.settings.setValue ("loopbackCorrection", juce::JSON::toString (ctx.correction.toVar()));
    ctx.settings.setValue ("loopbackDevice", ctx.engine.getSelectedInputDeviceName()
                                                + " / " + ctx.engine.getSelectedOutputDeviceName());
    ctx.settings.setValue ("loopbackRate", frame.sampleRate);
    ctx.settings.saveIfNeeded();

    // ProjectStore にも frame と delay を保存（.eea プロジェクトファイル永続化用）
    ctx.project.setSystemCorrection (ctx.correction);
    ctx.project.setSystemCorrectionFrame (frame, totalDelay, (int) refMode);

    // ループバック校正でも位相（複素応答）を実測しているので「遅延・位相」の完了マークを立てる
    ctx.project.currentSession().notePhaseFrame (frame);

    eeq::log::write (juce::String ("loopback correction measured: delay=")
                     + juce::String (ctx.correction.getRoundtripDelaySamples(), 2) + " samples, averages="
                     + juce::String (frame.averages) + ", medianCoherence=" + juce::String (detail.medianCoherence, 2));
    updateLoopbackUi();
}

void DelayIrTab::cancelLoopback()
{
    if (! isLoopbackActive())
        return;

    // 緊急停止に連動して、進行中のループバック測定を破棄する（S-4）。
    // 検証・保存は行わず、平均も残さない
    loopbackPhase = LoopbackPhase::idle;
    ctx.state.loopbackTempRefDelaySamples.store (0.0);
    ctx.state.suspendReferenceDelay.store (false);
    ctx.engine.getMeasurement().stopMeasurement();
    ctx.engine.stopExcitation();
    loopbackMeasureButton.setEnabled (true);
    loopbackMeasureButton.setButtonText (strings::loopbackMeasureButton);
    loopbackStatusLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::danger));
    loopbackStatusLabel.setText (juce::String (u8"緊急停止によりループバック測定を中止しました"),
                                 juce::dontSendNotification);
    eeq::log::write ("loopback: measurement cancelled by emergency stop");
}

void DelayIrTab::updateLoopbackUi()
{
    if (! ctx.correction.isActive())
    {
        loopbackStatusLabel.setText (strings::loopbackInstruction, juce::dontSendNotification);
        loopbackEnableToggle.setEnabled (false);
        return;
    }

    loopbackEnableToggle.setEnabled (true);
    loopbackStatusLabel.setText (juce::String (u8"測定済み（往復遅延 ")
                                     + juce::String (ctx.correction.getRoundtripDelaySamples(), 1)
                                     + " " + strings::delaySamplesUnit + juce::String (u8"） ") + strings::loopbackStaleWarning,
                                 juce::dontSendNotification);
}

void DelayIrTab::processLoopbackRanging()
{
    // ループバック校正の自動進行（issue #17/#31/#55/#163）:
    //  - rangingDelay: フェードイン完了＋バッファ充填を待ってハードウェア往復遅延 D_hw を推定し、
    //    仮の Ref 遅延として適用してから平均を取り直す（W5-1）
    //  - averaging: 平均が溜まったら検証して保存、期限を過ぎたら理由を出して止める
    // タブ非表示のときも MainComponent の timerTickBackground() 経由で必ず評価される
    if (! isLoopbackActive())
        return;

    auto& measurement = ctx.engine.getMeasurement();
    const auto now = juce::Time::getCurrentTime();
    const auto requiredAverages = eeq::core::DelayService::loopbackRequiredAverages (measurement.getAverageCapacity());

    const auto stopWithError = [this] (const juce::String& message)
    {
        loopbackPhase = LoopbackPhase::idle;
        ctx.state.loopbackTempRefDelaySamples.store (0.0);
        ctx.state.suspendReferenceDelay.store (false);
        loopbackMeasureButton.setEnabled (true);
        loopbackMeasureButton.setButtonText (strings::loopbackMeasureButton);
        ctx.engine.stopExcitation();
        ctx.engine.getMeasurement().stopMeasurement();
        loopbackStatusLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::danger));
        loopbackStatusLabel.setText (message, juce::dontSendNotification);
        eeq::log::write ("loopback: " + message);
    };

    if (loopbackPhase == LoopbackPhase::rangingDelay)
    {
        // 発振開始直後はフェードイン（約 0.3 s）と 32768 サンプルの充填待ちが必要（約 0.9 s）
        if ((now - loopbackPhaseStart).inSeconds() < 0.9)
            return;

        auto estimate = measurement.estimateCurrentDelay (false);

        if (! estimate.valid)
            estimate = measurement.estimateCurrentDelay (true);

        if (estimate.valid && std::isfinite (estimate.delaySamples) && estimate.delaySamples >= 0.0)
        {
            const auto hardwareDelaySamples = estimate.delaySamples;
            ctx.state.loopbackTempRefDelaySamples.store (hardwareDelaySamples);
            measurement.setReferenceDelaySamples ((int) std::lround (hardwareDelaySamples));
            measurement.resetAverages();
            loopbackPhase = LoopbackPhase::averaging;

            loopbackStatusLabel.setText (juce::String (u8"往復遅延 ")
                                             + juce::String (hardwareDelaySamples, 1)
                                             + juce::String (u8" サンプルを検出。平均を取っています…"),
                                         juce::dontSendNotification);
            eeq::log::write ("loopback: ranging estimated hardware delay="
                             + juce::String (hardwareDelaySamples, 2) + " samples (averaging)");
            return;
        }

        if (now > loopbackDeadline)
            stopWithError (juce::String (u8"測定できませんでした（遅延を検出できません。出力→入力の接続と入力chの割り当てを確認してください）"));

        return;
    }

    if (loopbackPhase == LoopbackPhase::averaging)
    {
        // 進行確認はロックフリーの平均回数のみで行う（issue #67: DSPロック＋459KBコピーを回避）
        if (measurement.getAveragesLockFree() >= requiredAverages)
            finishLoopbackMeasurement();
        else if (now > loopbackDeadline)
            stopWithError (juce::String (u8"測定できませんでした（入力に信号が届いていません。出力→入力の接続と入力chの割り当てを確認してください）"));
    }
}

void DelayIrTab::timerTickBackground()
{
    // 非表示タブ用の軽量ティック（issue #55）: ループバック測定の進行・自動停止だけを行う。
    // 励起を伴う処理がタブを離れたことで止まらず、ピンクノイズが鳴り続けることを防ぐ
    processLoopbackRanging();

    // Track は伝達関数タブを見ながら使うので、非表示でも動かす（issue #142）
    trackDelayStep();
    autoDelayStep();
}

void DelayIrTab::autoDelayStep()
{
    const auto measuring = ctx.engine.getMeasurement().isMeasuring();

    if (measuring && ! wasMeasuringForAutoDelay)
    {
        // 測定を始めた: 遅延が未設定なら、鳴り始めてから約 3 秒（30Hz × 90）で検出する
        autoDelayPending = std::abs (ctx.state.appliedDelaySamples.load()) < 0.5 && ! isLoopbackActive();
        autoDelayTicks = 0;
    }

    wasMeasuringForAutoDelay = measuring;

    if (! autoDelayPending)
        return;

    // 測定を止めた・手動で遅延を入れた・ループバック校正を始めたときはやめる
    if (! measuring || isLoopbackActive() || std::abs (ctx.state.appliedDelaySamples.load()) >= 0.5)
    {
        autoDelayPending = false;
        return;
    }

    // 内部参照なら励起が鳴っている間だけ数える（外部の Ref 入力なら常に）
    const auto refPlaying = ctx.engine.isExcitationAudible() || ctx.engine.getRefChannel() != eeq::audio::AudioEngine::internalRefChannel;

    if (! refPlaying || ++autoDelayTicks < 90)
        return;

    const auto estimate = ctx.engine.getMeasurement().estimateCurrentDelay (true);

    if (! estimate.valid)
    {
        if (autoDelayTicks > 30 * 20) // 20 秒たっても検出できなければあきらめる（D キーで手動検出できる）
            autoDelayPending = false;
        return;
    }

    autoDelayPending = false;
    lastEstimate = estimate;
    eeq::core::DelayService::markPhaseMeasured (ctx.project.currentSession().phaseMeasured);
    hasEstimate = true;
    updateDelayReadout();
    applyDelay();

    const auto ms = eeq::acoustics::delayMsForSamples (estimate.delaySamples, ctx.engine.getCurrentSampleRate());
    trackStatusLabel.setText (strings::delayAutoApplied + juce::String (ms, 2) + " ms", juce::dontSendNotification);
    eeq::log::write ("delay: auto-applied at measurement start (" + juce::String (estimate.delaySamples, 2) + " samples)");
}

void DelayIrTab::rebuildSystemList()
{
    systemList.updateContent();
}

void DelayIrTab::refreshChannelComboChoices()
{
    // 開かれている出力chから選択肢を作る（issue #15）
    juce::Array<int> indices;
    juce::StringArray names;
    ctx.engine.getOpenedOutputChannels (indices, names);

    const auto currentId = systemChannelCombo.getSelectedId();
    systemChannelCombo.clear (juce::dontSendNotification);

    for (int i = 0; i < indices.size(); ++i)
        systemChannelCombo.addItem (names[i], indices[i] + 1);

    if (currentId > 0)
        systemChannelCombo.setSelectedId (currentId, juce::dontSendNotification);

    seenDeviceGenerationForChannels = ctx.engine.getDeviceGeneration();
}

void DelayIrTab::refreshSystemEditors()
{
    const auto row = systemList.getSelectedRow();
    auto& systems = ctx.project.currentVenue().systems;

    const auto enabled = row >= 0 && row < (int) systems.size();
    systemNameEditor.setEnabled (enabled);
    systemChannelCombo.setEnabled (enabled);

    if (! enabled)
    {
        systemNameEditor.setText ({}, juce::dontSendNotification);
        return;
    }

    systemNameEditor.setText (systems[(size_t) row].name, juce::dontSendNotification);

    if (systemChannelCombo.getNumItems() == 0)
        refreshChannelComboChoices();

    systemChannelCombo.setSelectedId (systems[(size_t) row].outputChannel + 1,
                                      juce::dontSendNotification);
}

void DelayIrTab::setExciteTarget (int index)
{
    exciteTarget = index;
    auto& systems = ctx.project.currentVenue().systems;
    uint64_t mask = 0;

    if (index < 0)
    {
        // 全体（合成）: 全系統を鳴らす（仕様 3.3.4）
        for (const auto& system : systems)
            mask |= (uint64_t) 1 << juce::jlimit (0, 63, system.outputChannel);

        ctx.state.currentSystemName = strings::systemsAll;
    }
    else if (index < (int) systems.size())
    {
        mask = (uint64_t) 1 << juce::jlimit (0, 63, systems[(size_t) index].outputChannel);
        ctx.state.currentSystemName = systems[(size_t) index].name;
    }

    // 系統が1つもないときの「全体」は、現在の出力ルーティング（1+2 同時等）または出力chどおりに鳴らす（issue #140）
    if (mask == 0)
        mask = ctx.engine.getOutputRoutingMask() != 0
                   ? ctx.engine.getOutputRoutingMask()
                   : (uint64_t) 1 << juce::jlimit (0, 63, juce::jmax (0, ctx.engine.getOutputChannel()));

    ctx.engine.setOutputRoutingMask (mask);
    systemList.updateContent();
    eeq::log::write (juce::String ("excitation target: ") + (index < 0 ? "all systems" : juce::String (index)));
}

void DelayIrTab::saveSystemsToVenue()
{
    // 会場メモ（6.4）と系統は共通なので、変更のたびに保存フラグを立てる程度でよい
    ctx.state.snapshotVersion.fetch_add (1);
}

void DelayIrTab::updateCompare()
{
    auto& snapshots = ctx.project.snapshots();

    const auto indexA = compareComboA.getSelectedId() - 1;
    const auto indexB = compareComboB.getSelectedId() - 1;

    if (indexA < 0 || indexB < 0 || indexA >= (int) snapshots.size() || indexB >= (int) snapshots.size())
    {
        compareResultLabel.setText (strings::compareNoSnapshots, juce::dontSendNotification);
        proposalValid = false;
        proposalPolarityValid = false;
        proposalDelay2Valid = false;
        compareRecordButton.setEnabled (false);
        compareRecordButton.setButtonText (strings::applyRecordDelay); // H-5: 比較が変わったら文言を戻す
        compareTowerLabel.setText ({}, juce::dontSendNotification);
        comparePolarityLabel.setText ({}, juce::dontSendNotification);
        compareCrossoverLabel.setText ({}, juce::dontSendNotification);
        compareTowerEmphasised = false;
        rightContent.repaint();
        return;
    }

    const auto& snapshotA = snapshots[(size_t) indexA]; // 基準（メイン）
    const auto& snapshotB = snapshots[(size_t) indexB]; // 比較（サブ/ディレイ/モニター）
    auto& venue = ctx.project.currentVenue();

    // IR はスナップショットが変わったときだけ作る（issue #138: 微調整スライダーを動かすたびに
    // 最大 65536 点の IFFT を UI スレッドで2回実行していた）
    if (compareIrIdA != snapshotA.id || compareIrA == nullptr)
    {
        compareIrA = std::make_unique<eeq::dsp::ImpulseResponse> (eeq::dsp::buildImpulseResponse (snapshotA.frame));
        compareIrIdA = snapshotA.id;
    }

    if (compareIrIdB != snapshotB.id || compareIrB == nullptr)
    {
        compareIrB = std::make_unique<eeq::dsp::ImpulseResponse> (eeq::dsp::buildImpulseResponse (snapshotB.frame));
        compareIrIdB = snapshotB.id;
    }

    // 参考の到達時間差（IR ピーク。B − A）。提案そのものではなく、位相合わせの検索中心に使う
    const auto& irA = *compareIrA;
    const auto& irB = *compareIrB;
    const auto sampleRate = snapshotA.frame.sampleRate;
    const auto arrivalDiffMs = irB.peakTimeMs() - irA.peakTimeMs();
    const auto arrivalDiffSamples = arrivalDiffMs * sampleRate / 1000.0;
    const auto temperature = ctx.state.airTemperatureC.load();
    const auto arrivalDiffMetres = eeq::acoustics::distanceMetresForDelay (arrivalDiffMs, temperature);

    // ---- クロスオーバー周波数: 会場メモ（入力欄と双方向同期）を優先、未入力なら測定カーブの交差から自動推定 ----
    double crossoverHz = venue.subCrossoverHz;
    const bool crossoverFromVenue = crossoverHz > 0.0;

    if (! crossoverFromVenue)
        crossoverHz = dsp::align::estimateCrossover (dsp::align::makePair (snapshotA.frame, snapshotB.frame, 30.0, 600.0));

    if (crossoverHz > 0.0)
    {
        compareCrossoverLabel.setText (strings::compareCrossover + juce::String (u8": 約 ")
                                           + juce::String (juce::roundToInt (crossoverHz)) + juce::String (u8" Hz")
                                           + (crossoverFromVenue ? juce::String (u8"（会場メモの設定値）")
                                                                 : juce::String (u8"（測定カーブの交差から推定。入力欄に入れるとそちらを優先）")),
                                       juce::dontSendNotification);
    }
    else
    {
        compareCrossoverLabel.setText (strings::compareCrossover + ": "
                                           + juce::String (u8"推定できませんでした（入力欄に Hz を入れてください）"),
                                       juce::dontSendNotification);
    }

    // ---- 系統合わせ（SystemAlignment 直結）----
    // クロスオーバー付近（±1.5 オクターブ）の実時間応答で、合成が最も良くなる
    // 追加遅延（B − A）と極性を直接推定する。旧実装の「未平滑・同一 bin 比較」は廃止
    const auto fineMs = compareFineSlider.getValue(); // 微調整: 遅らせる側に追加で足す量（仕様 3.3.1）
    bool alignmentValid = false;
    bool lowCoherence = false;
    bool dipKnown = false;
    double relDelayMs = 0.0; // B − A（微調整を含む）
    bool invertB = false;
    double efficiency = 0.0;
    double worstDipDb = 0.0, worstDipHz = 0.0;

    if (crossoverHz > 0.0)
    {
        const auto pair = dsp::align::makePair (snapshotA.frame, snapshotB.frame,
                                                crossoverHz / 2.8, crossoverHz * 2.8);
        const auto result = dsp::align::alignByPhase (pair, crossoverHz, arrivalDiffMs);
        lowCoherence = result.lowCoherence;

        if (result.valid)
        {
            alignmentValid = true;
            relDelayMs = result.relDelayMs + fineMs;
            invertB = result.invertB;

            const dsp::align::SumParams params { relDelayMs, invertB };
            const auto quality = dsp::align::evaluateSum (pair, params, crossoverHz);

            if (quality.valid)
            {
                dipKnown = true;
                efficiency = quality.efficiency;
                worstDipDb = quality.worstDipDb; // コムフィルタ谷の目安（大きい方の単体より下がる dB。負の値）
                worstDipHz = quality.worstDipHz;
            }
        }
    }

    // ---- 提案（「入れる値」への記録用）----
    // 基準 A にすでに記録した遅延を保ったまま B − A = relDelayMs を作る。
    // B を A より早くしなければならないときは A の側も遅らせる（assignDelays）
    auto systemOf = [] (const eeq::core::Snapshot& snap) { return snap.systemName.isNotEmpty() ? snap.systemName : snap.name; };
    const auto systemA = systemOf (snapshotA);
    const auto systemB = systemOf (snapshotB);

    double baseAMs = 0.0;

    for (const auto& system : venue.systems)
    {
        if (system.name == systemA && system.delaySet)
        {
            baseAMs = system.delayMs;
            break;
        }
    }

    proposalDelaySystem = systemB;
    proposalDelayMs = 0.0;
    proposalDelaySystem2 = systemA;
    proposalDelayMs2 = 0.0;
    proposalDelay2Valid = false;
    proposalPolaritySystem = systemB;
    proposalPolarityValid = false;
    proposalInvert = invertB;

    if (alignmentValid)
    {
        const auto assign = dsp::align::assignDelays (baseAMs, relDelayMs);
        proposalDelayMs = assign.delayBMs;
        proposalDelay2Valid = assign.changesA;
        proposalDelayMs2 = assign.delayAMs;
        proposalPolarityValid = true;
        proposalInvert = invertB;
    }

    proposalValid = alignmentValid;

    juce::String noteMic;

    if (snapshotA.micPoint.isNotEmpty() && snapshotA.micPoint != "-")
        noteMic = juce::String (u8"（") + snapshotA.micPoint + juce::String (u8"）");

    proposalNote = systemA + juce::String (u8" と ") + systemB + juce::String (u8" の位相合わせ")
                 + (crossoverHz > 0.0 ? juce::String (u8"（クロスオーバー ")
                                            + juce::String (juce::roundToInt (crossoverHz)) + juce::String (u8" Hz）")
                                      : juce::String())
                 + juce::String (u8" 到達差 ") + juce::String (arrivalDiffMs, 2) + juce::String (u8" ms") + noteMic;

    // H-5: 新しい比較結果が出たら、文言を必ず元のラベルへ戻す（前回の「✓ 記録しました」を残さない）
    compareRecordButton.setButtonText (strings::applyRecordDelay);
    compareRecordButton.setEnabled (proposalValid);

    // ---- 詳細の表示 ----
    auto resultText = strings::compareArrivalDifference + ": "
                    + juce::String (arrivalDiffMs, 2) + " ms / "
                    + juce::String (arrivalDiffSamples, 1) + " samples / "
                    + juce::String (arrivalDiffMetres, 2) + " m / "
                    + juce::String (arrivalDiffMetres * 3.28084, 1) + " ft\n";

    if (alignmentValid)
    {
        resultText += strings::compareSuggestedDelay + ": " + juce::String (u8"「") + proposalDelaySystem
                    + juce::String (u8"」に +") + juce::String (proposalDelayMs, 1) + juce::String (u8" ms");

        if (proposalDelay2Valid)
            resultText += juce::String (u8" ／ 「") + proposalDelaySystem2 + juce::String (u8"」に +")
                        + juce::String (proposalDelayMs2, 1) + juce::String (u8" ms");

        resultText += juce::String (u8"（極性: ")
                    + (proposalInvert ? strings::comparePolarityInvert : strings::comparePolarityKeep)
                    + juce::String (u8"）");

        if (std::abs (fineMs) > 0.05)
            resultText += juce::String (u8"（微調整 +") + juce::String (fineMs, 1) + juce::String (u8"ms 含む）");

        resultText += "\n";

        if (dipKnown)
        {
            resultText += strings::compareSumPrediction + ": "
                        + juce::String (juce::roundToInt (crossoverHz)) + juce::String (u8" Hz 付近 ")
                        + juce::String (juce::roundToInt (efficiency * 100.0)) + juce::String (u8"% そろう / 最悪の打ち消し ")
                        + juce::String (worstDipDb, 1) + juce::String (u8" dB @ ")
                        + juce::String (juce::roundToInt (worstDipHz)) + juce::String (u8" Hz（コムフィルタ谷の目安）\n");
        }

        if (lowCoherence)
            resultText += juce::String (u8"（コヒーレンスが低めです。平均を増やして測り直すと信頼できます）\n");
    }
    else
    {
        resultText += strings::compareSuggestedDelay + ": " + juce::String (u8"推定できませんでした")
                    + (crossoverHz > 0.0 ? juce::String (u8"（クロスオーバー付近の平均が足りません。測定を続けて平均を増やしてください）\n")
                                         : juce::String (u8"（クロスオーバーを推定できませんでした。入力欄に Hz を入れてください）\n"));
    }

    resultText += strings::compareMicPointNote;
    compareResultLabel.setText (resultText, juce::dontSendNotification);

    // ---- 極性の表示（仕様 3.3.3。alignByPhase が両極性を評価して決める）----
    comparePolarityLabel.setText (alignmentValid
                                      ? strings::comparePolarity + ": "
                                            + (proposalInvert ? strings::comparePolarityInvert : strings::comparePolarityKeep)
                                      : strings::comparePolarity + ": " + juce::String (u8"データ不足で推定できません"),
                                  juce::dontSendNotification);

    // ---- 強調の1行表示（用途別の文言。22pt Bold。仕様 3.3.1 / 3.3.3 / 3.3.5）----
    juce::String useName;

    switch (compareUseCombo.getSelectedId())
    {
        case 2:
            useName = juce::String (u8"ディレイタワー");
            break;

        case 3:
            useName = juce::String (u8"ステージ中音");
            break;

        case 1:
        default:
            useName = juce::String (u8"サブ×メイン");
            break;
    }

    if (alignmentValid)
    {
        auto valuesText = juce::String (u8"「") + proposalDelaySystem + juce::String (u8"」 +")
                        + juce::String (proposalDelayMs, 1) + juce::String (u8" ms");

        if (proposalDelay2Valid)
            valuesText = juce::String (u8"「") + proposalDelaySystem2 + juce::String (u8"」 +")
                       + juce::String (proposalDelayMs2, 1) + juce::String (u8" ms ／ ") + valuesText;

        // P1-5 / 仕様 3.3.1: ディレイタワーの用途では、提案ディレイを距離に換算して併記する
        juce::String distanceText;

        if (compareUseCombo.getSelectedId() == 2 && std::isfinite (proposalDelayMs) && proposalDelayMs > 0.0)
        {
            const auto towerMetres = eeq::acoustics::distanceMetresForDelay (
                proposalDelayMs, ctx.state.airTemperatureC.load());
            distanceText = juce::String (u8"（約 ") + juce::String (towerMetres, 1) + juce::String (u8" m）");
        }

        compareTowerLabel.setText (useName + juce::String (u8"：") + valuesText + distanceText
                                       + juce::String (u8"／極性 ") + (proposalInvert ? juce::String (u8"反転")
                                                                                      : juce::String (u8"そのまま")),
                                   juce::dontSendNotification);
        compareTowerEmphasised = compareUseCombo.getSelectedId() == 2;
    }
    else
    {
        compareTowerLabel.setText (useName + juce::String (u8"：データ不足で推定できません"), juce::dontSendNotification);
        compareTowerEmphasised = false;
    }

    rightContent.repaint();
}

void DelayIrTab::syncCrossoverEditorFromVenue()
{
    // 会場メモ（会場タブ側）のクロスオーバーを入力欄へ反映する（双方向同期の venue → UI 向き）。
    // この入力欄を編集中は書き換えない（打ち合い防止）。UI → venue 向きは onTextChange 側
    if (compareCrossoverEditor.hasKeyboardFocus (true))
        return;

    const auto venueHz = ctx.project.currentVenue().subCrossoverHz;
    const auto expected = venueHz > 0.0 ? juce::String (juce::roundToInt (venueHz)) : juce::String();

    if (compareCrossoverEditor.getText().trim() != expected)
        compareCrossoverEditor.setText (expected, juce::dontSendNotification);
}

void DelayIrTab::resized()
{
    // 2026-12 リデザイン: セクションごとにカードへ分ける
    //   左: [インパルス応答] / [遅延（検出・適用・手動）]   右: [ループバック補正] / [系統] / [系統比較]
    // 右カラムは Viewport の中に高さ固定で上から並べる。1100×700 でも系統比較のラベルが
    // 高さ 0 に潰れず、入りきらない分は縦スクロールで見られる（安全確認ボタンも常に押せる）
    auto bounds = getLocalBounds().reduced (16);
    cardRects.clear();
    rightCardRects.clear();

    auto left = bounds.removeFromLeft ((bounds.getWidth() - 16) * 55 / 100);
    bounds.removeFromLeft (16);
    const auto rightArea = bounds;

    // ---- 左上: IR ----
    irGraphHeight = juce::jlimit (200, 380, left.getHeight() * 46 / 100);
    auto irCard = left.removeFromTop (irGraphHeight);
    cardRects.push_back (irCard);
    left.removeFromTop (14);
    auto irArea = irCard.reduced (14, 10);
    auto irHeader = irArea.removeFromTop (28);
    irExportButton.setBounds (irHeader.removeFromRight (170).withSizeKeepingCentre (170, 28));
    irTitle.setBounds (irHeader);
    auto toggles = irArea.removeFromBottom (24);
    // H-2: 「遅延補正前の位相」は長いため、右端の残り幅いっぱいに配分する（目安 175px）。
    // 幅が足りないときは自動で縮み、テキストは ToggleButton 側で省略される
    const auto togglesWidth = juce::jmax (0, toggles.getWidth());
    etcToggle.setBounds (toggles.removeFromLeft (juce::jmin (170, togglesWidth * 30 / 100)));
    peakAlignToggle.setBounds (toggles.removeFromLeft (juce::jmin (190, togglesWidth * 34 / 100)));
    rawPhaseToggle.setBounds (toggles);
    irArea.removeFromBottom (22); // 時間の目盛りの数字
    irArea.removeFromTop (4);
    irPlotArea = irArea;

    // ---- 左下: 遅延 ----
    auto delayCard = left;
    cardRects.push_back (delayCard);
    auto delayPanel = delayCard.reduced (14, 10);

    auto delayRow = delayPanel.removeFromTop (44);
    delayTitle.setBounds (delayRow.removeFromLeft (50));
    delayValueLabel.setBounds (delayRow);
    delayPanel.removeFromTop (4);

    auto buttonRow = delayPanel.removeFromTop (32);
    measureButton.setBounds (buttonRow.removeFromLeft (120));
    buttonRow.removeFromLeft (8);
    applyButton.setBounds (buttonRow.removeFromLeft (120));
    buttonRow.removeFromLeft (8);
    clearButton.setBounds (buttonRow.removeFromLeft (120));
    delayPanel.removeFromTop (8);

    // Issue #142: Delay Finder の動作
    auto extraToggles = delayPanel.removeFromTop (24);
    const auto toggleScale = juce::jmin (1.0f, (float) extraToggles.getWidth() / 500.0f);
    phatToggle.setBounds (extraToggles.removeFromLeft ((int) (130 * toggleScale)));
    autoApplyToggle.setBounds (extraToggles.removeFromLeft ((int) (150 * toggleScale)));
    trackFollowToggle.setBounds (extraToggles.removeFromLeft ((int) (120 * toggleScale)));
    irHoldToggle.setBounds (extraToggles);
    {
        auto trackRow = delayPanel.removeFromTop (26);
        trackModeCombo.setBounds (trackRow.removeFromLeft (juce::jmin (190, trackRow.getWidth() / 2)).reduced (0, 1));
        trackRow.removeFromLeft (8);
        trackStatusLabel.setBounds (trackRow);
    }
    delayPanel.removeFromTop (6);

    // 手動入力（連動欄）
    auto manualRow = delayPanel.removeFromTop (30);
    manualDelayTitle.setBounds (manualRow.removeFromLeft (80));
    manualDelayEditor.setBounds (manualRow.removeFromLeft (84));
    manualRow.removeFromLeft (12);
    manualDistanceTitle.setBounds (manualRow.removeFromLeft (70));
    manualDistanceEditor.setBounds (manualRow.removeFromLeft (84));
    manualRow.removeFromLeft (12);
    if (manualRow.getWidth() < 130) // 狭いときは次の行へ
    {
        delayPanel.removeFromTop (6);
        manualRow = delayPanel.removeFromTop (30);
    }
    manualApplyButton.setBounds (manualRow.removeFromLeft (juce::jmin (140, manualRow.getWidth())));
    manualWarnLabel.setBounds (delayPanel.removeFromTop (26));
    distanceCheckLabel.setBounds (delayPanel.removeFromTop (44));
    delayProposalLabel.setBounds (delayPanel);

    // ---- 右カラム: Viewport の中に上から固定高で並べる ----
    rightViewport.setBounds (rightArea);
    // 縦スクロールバー（8px）ぶんだけ内容の幅を狭める
    const auto contentWidth = juce::jmax (260, rightArea.getWidth() - 12);
    constexpr int cardGap = 14;
    int y = 0;

    // カードを rightContent の座標に置く（描画は rightContent.paintCards。paint() は左カラムのみ）
    auto placeCard = [&] (int height)
    {
        const juce::Rectangle<int> card (0, y, contentWidth, height);
        rightCardRects.push_back (card);
        y += height + cardGap;
        return card;
    };

    // ---- 右上: ループバック補正 ----
    {
        auto loopbackCard = placeCard (150);
        auto loopback = loopbackCard.reduced (14, 10);
        loopbackTitle.setBounds (loopback.removeFromTop (22));
        loopback.removeFromTop (4);
        auto loopbackRow = loopback.removeFromTop (30);
        loopbackClearButton.setBounds (loopbackRow.removeFromRight (juce::jmin (110, loopbackRow.getWidth() / 3)));
        loopbackRow.removeFromRight (8);
        loopbackMeasureButton.setBounds (loopbackRow);
        loopback.removeFromTop (6);
        loopbackEnableToggle.setBounds (loopback.removeFromTop (24).removeFromLeft (160));
        loopbackStatusLabel.setBounds (loopback);
    }

    // ---- 右中: 系統 ----
    {
        auto systemsCard = placeCard (220);
        auto systems = systemsCard.reduced (14, 10);
        systemsTitle.setBounds (systems.removeFromTop (22));
        systemsHint.setBounds (systems.removeFromTop (16));
        systems.removeFromTop (4);
        // ボタンは幅が足りなければ 2 段に分ける（最小ウィンドウで潰れないように）
        {
            const bool twoRows = systems.getWidth() < 420;
            auto rowA = systems.removeFromTop (28);
            auto rowB = twoRows ? (systems.removeFromTop (6), systems.removeFromTop (28)) : rowA;
            const auto half = (rowA.getWidth() - 6) / 2;

            if (twoRows)
            {
                systemsTargetButton.setBounds (rowA.removeFromLeft (half));
                rowA.removeFromLeft (6);
                systemsAllButton.setBounds (rowA);
                systemsAddButton.setBounds (rowB.removeFromLeft (half));
                rowB.removeFromLeft (6);
                systemsRemoveButton.setBounds (rowB);
            }
            else
            {
                const auto w = (rowA.getWidth() - 18) / 4;
                systemsTargetButton.setBounds (rowA.removeFromLeft (w)); rowA.removeFromLeft (6);
                systemsAllButton.setBounds (rowA.removeFromLeft (w)); rowA.removeFromLeft (6);
                systemsAddButton.setBounds (rowA.removeFromLeft (w)); rowA.removeFromLeft (6);
                systemsRemoveButton.setBounds (rowA);
            }
        }
        systems.removeFromTop (6);
        auto systemEditRow = systems.removeFromTop (28);
        systemChannelCombo.setBounds (systemEditRow.removeFromRight (96));
        systemEditRow.removeFromRight (6);
        systemNameEditor.setBounds (systemEditRow);
        systems.removeFromTop (4);
        systemList.setBounds (systems);
    }

    // ---- 右下: 系統比較 ----
    {
        auto compareCard = placeCard (392);
        auto compare = compareCard.reduced (14, 10);
        compareTitle.setBounds (compare.removeFromTop (22));
        compare.removeFromTop (4);
        auto compareRowA = compare.removeFromTop (28);
        compareARowLabel.setBounds (compareRowA.removeFromLeft (120));
        compareComboA.setBounds (compareRowA);
        compare.removeFromTop (6);
        auto compareRowB = compare.removeFromTop (28);
        compareBRowLabel.setBounds (compareRowB.removeFromLeft (120));
        compareComboB.setBounds (compareRowB);
        compare.removeFromTop (6);

        // 用途（強調1行表示の文言を切替）とクロスオーバー入力欄（会場メモと双方向同期）は
        // 系統比較カード内に直接置く（会場タブへ往復しなくてよい）
        auto useRow = compare.removeFromTop (28);
        compareUseLabel.setBounds (useRow.removeFromLeft (70));
        compareUseCombo.setBounds (useRow);
        compare.removeFromTop (6);
        auto crossoverRow = compare.removeFromTop (28);
        compareCrossoverEditor.setBounds (crossoverRow.removeFromRight (90));
        crossoverRow.removeFromRight (8);
        compareCrossoverEditorLabel.setBounds (crossoverRow);
        compare.removeFromTop (4);
        compareCrossoverLabel.setBounds (compare.removeFromTop (18));
        compare.removeFromTop (6);

        compareResultLabel.setBounds (compare.removeFromTop (88)); // 最大5行（12pt）
        compare.removeFromTop (4);
        compareTowerLabel.setBounds (compare.removeFromTop (34));  // 22pt Bold の強調1行
        compare.removeFromTop (4);
        comparePolarityLabel.setBounds (compare.removeFromTop (20));
        compare.removeFromTop (6);

        auto fineRow = compare.removeFromBottom (30);
        const auto recordWidth = juce::jmin (160, fineRow.getWidth() / 3);
        compareRecordButton.setBounds (fineRow.removeFromRight (recordWidth).withSizeKeepingCentre (recordWidth, 30));
        fineRow.removeFromRight (10);
        compareFineLabel.setBounds (fineRow.removeFromLeft (70));
        compareFineSlider.setBounds (fineRow);
    }

    // Viewport の中身の大きさを確定させる（高さが足りなければ縦スクロールが出る）
    rightContent.setBounds (0, 0, contentWidth, y - cardGap);
}

} // namespace eeq::ui
