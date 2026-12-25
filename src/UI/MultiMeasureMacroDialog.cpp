#include "MultiMeasureMacroDialog.h"
#include "Audio/AudioEngine.h"
#include "DSP/MultiMeasurementManager.h"

namespace eeq::ui
{

// ============================================================================
// MultiMeasureMacroDialogContent
// ============================================================================

MultiMeasureMacroDialogContent::MultiMeasureMacroDialogContent (eeq::audio::AudioEngine& e,
                                                                eeq::dsp::MultiMeasurementManager& m,
                                                                eeq::core::TimerMacroRunner& r,
                                                                eeq::core::MacroDefinition& md,
                                                                std::function<eeq::core::TimerMacroRunner::Callbacks()> mc,
                                                                juce::PropertiesFile* s)
    : engine (e)
    , manager (m)
    , runner (r)
    , macroDef (md)
    , makeCallbacks (std::move (mc))
    , settings (s)
{
    setSize (760, 620);
    setOpaque (true);

    // 保存済みマクロ定義を読み込む（トグル初期値より先に反映する）。
    // 値は JSON 文字列で保存されているので juce::JSON::parse で復元する。
    if (settings != nullptr)
    {
        const auto savedJson = settings->getValue ("timerMacroDefinitionJson");
        if (savedJson.isNotEmpty())
            macroDef = eeq::core::MacroDefinition::fromVar (juce::JSON::parse (savedJson));
    }

    // 安全のため、ダイアログを開くたびに全体発音許可は必ず OFF から始める
    //（二重オプトインの原則。保存値が true でも無確認で復元しない: T052 H-2）
    macroDef.globalAllowExcitation = false;

    tabbedComponent = std::make_unique<juce::TabbedComponent> (juce::TabbedButtonBar::TabsAtTop);
    tabbedComponent->setOutline (0);
    addAndMakeVisible (tabbedComponent.get());

    buildTab1_MultiMeasure (*tabbedComponent);
    buildTab2_TimerMacro (*tabbedComponent);

    rebuildEngineList();
    rebuildMacroStepsList();

    // 10 Hz タイマー開始
    startTimerHz (10);
}

MultiMeasureMacroDialogContent::~MultiMeasureMacroDialogContent()
{
    stopTimer();
}

void MultiMeasureMacroDialogContent::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));
}

void MultiMeasureMacroDialogContent::resized()
{
    tabbedComponent->setBounds (getLocalBounds().reduced (8));
}

// ============================================================================
// UI 構築
// ============================================================================

void MultiMeasureMacroDialogContent::buildTab1_MultiMeasure (juce::TabbedComponent& tabs)
{
    auto* tab1 = new juce::Component();
    tabs.addTab (juce::String (u8"マルチ測定"), theme::get (theme::ColourId::panelBackground), tab1, true);

    auto area = tab1->getLocalBounds().reduced (12);
    const int ctrlH = 28;
    const int vGap = 8;
    const int labelW = 90;
    const int gap = 8;

    // ---- 上部サマリ ----
    summaryLabel.setText (juce::String (u8"稼働エンジン: 0 / 8 (上限 8)  推定 CPU 負荷: 0.0%"), juce::dontSendNotification);
    styleLabel (summaryLabel, 12.0f, false);
    summaryLabel.setBounds (area.removeFromTop (ctrlH));
    tab1->addAndMakeVisible (summaryLabel);
    area.removeFromTop (vGap);

    // ---- 追加フォーム ----
    auto formArea = area.removeFromTop (ctrlH * 3 + vGap * 2);
    auto row = formArea.removeFromTop (ctrlH);

    // 名前
    {
        tab1NameLabel.setText (juce::String (u8"名前"), juce::dontSendNotification);
        tab1NameLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab1NameLabel, 12.0f, false);
        tab1->addAndMakeVisible (tab1NameLabel);
        engineNameEdit.setBounds (row.removeFromLeft (150).reduced (0, 2));
        styleTextEditor (engineNameEdit);
        setPlaceholderText (engineNameEdit, juce::String (u8"Engine_1"));
        tab1->addAndMakeVisible (engineNameEdit);
    }

    row = formArea.removeFromTop (ctrlH + vGap);
    // Ref ch
    {
        tab1RefChLabel.setText (juce::String (u8"Ref ch"), juce::dontSendNotification);
        tab1RefChLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab1RefChLabel, 12.0f, false);
        tab1->addAndMakeVisible (tab1RefChLabel);
        refChCombo.addItem (juce::String (u8"内部参照 (-1)"), 1); // ID 1 以上
        for (int ch = 1; ch <= 16; ++ch)
            refChCombo.addItem (juce::String (u8"In ") + juce::String (ch), ch + 1);
        refChCombo.setSelectedItemIndex (0, juce::dontSendNotification);
        styleCombo (refChCombo);
        refChCombo.setBounds (row.removeFromLeft (150).reduced (0, 2));
        tab1->addAndMakeVisible (refChCombo);
    }

    // Meas ch
    {
        tab1MeasChLabel.setText (juce::String (u8"Meas ch"), juce::dontSendNotification);
        tab1MeasChLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab1MeasChLabel, 12.0f, false);
        tab1->addAndMakeVisible (tab1MeasChLabel);
        for (int ch = 1; ch <= 16; ++ch)
            measChCombo.addItem (juce::String (u8"In ") + juce::String (ch), ch); // ID 1 以上
        measChCombo.setSelectedItemIndex (0, juce::dontSendNotification);
        styleCombo (measChCombo);
        measChCombo.setBounds (row.removeFromLeft (150).reduced (0, 2));
        tab1->addAndMakeVisible (measChCombo);
    }

    row = formArea.removeFromTop (ctrlH + vGap);
    // FFT
    {
        tab1FftLabel.setText (juce::String (u8"FFT"), juce::dontSendNotification);
        tab1FftLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab1FftLabel, 12.0f, false);
        tab1->addAndMakeVisible (tab1FftLabel);
        fftSizeCombo.addItem (juce::String (u8"4096"), 1); // ID 1 以上
        fftSizeCombo.addItem (juce::String (u8"8192"), 2);
        fftSizeCombo.addItem (juce::String (u8"16384"), 3);
        fftSizeCombo.setSelectedItemIndex (1, juce::dontSendNotification);
        styleCombo (fftSizeCombo);
        fftSizeCombo.setBounds (row.removeFromLeft (150).reduced (0, 2));
        tab1->addAndMakeVisible (fftSizeCombo);
    }

    // MTW
    {
        tab1MtLabel.setText (juce::String (u8"MTW"), juce::dontSendNotification);
        tab1MtLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab1MtLabel, 12.0f, false);
        tab1->addAndMakeVisible (tab1MtLabel);
        mtwToggle.setButtonText (juce::String());
        mtwToggle.setToggleState (true, juce::dontSendNotification);
        styleToggle (mtwToggle);
        mtwToggle.setBounds (row.removeFromLeft (80).reduced (0, 2));
        tab1->addAndMakeVisible (mtwToggle);
    }

    // ボタン群
    addEngineButton.setButtonText (juce::String (u8"スロット追加"));
    styleAccentButton (addEngineButton);
    addEngineButton.setBounds (row.removeFromLeft (120 + gap).reduced (0, 2));
    addEngineButton.onClick = [this] { onAddEngine(); };
    tab1->addAndMakeVisible (addEngineButton);

    startAllButton.setButtonText (juce::String (u8"全て開始"));
    styleButton (startAllButton);
    startAllButton.setBounds (row.removeFromLeft (100 + gap).reduced (0, 2));
    startAllButton.onClick = [this] { onStartAll(); };
    tab1->addAndMakeVisible (startAllButton);

    stopAllButton.setButtonText (juce::String (u8"全て停止"));
    styleButton (stopAllButton);
    stopAllButton.setBounds (row.removeFromLeft (100 + gap).reduced (0, 2));
    stopAllButton.onClick = [this] { onStopAll(); };
    tab1->addAndMakeVisible (stopAllButton);

    area.removeFromTop (vGap);

    // ---- スロット一覧（Viewport 内）----
    engineContainer = std::make_unique<juce::Component>();
    engineContainer->setBounds (0, 0, 700, 300); // 高さは rebuildEngineList で調整
    tab1->addAndMakeVisible (engineContainer.get());

    engineViewport = std::make_unique<juce::Viewport>();
    engineViewport->setViewedComponent (engineContainer.get(), false);
    engineViewport->setScrollBarsShown (true, false);
    engineViewport->setBounds (area);
    tab1->addAndMakeVisible (engineViewport.get());
}

void MultiMeasureMacroDialogContent::buildTab2_TimerMacro (juce::TabbedComponent& tabs)
{
    auto* tab2 = new juce::Component();
    tabs.addTab (juce::String (u8"タイマーマクロ"), theme::get (theme::ColourId::panelBackground), tab2, true);

    auto area = tab2->getLocalBounds().reduced (12);
    const int ctrlH = 28;
    const int vGap = 8;
    const int labelW = 110;
    const int gap = 8;

    // ---- 安全確認付き全体オプトイン ----
    auto optinRow = area.removeFromTop (ctrlH);
    globalAllowExcitationToggle.setButtonText (juce::String (u8"全体の発音許可 (globalAllowExcitation)"));
    styleToggle (globalAllowExcitationToggle);
    globalAllowExcitationToggle.setToggleState (macroDef.globalAllowExcitation, juce::dontSendNotification);
    globalAllowExcitationToggle.setBounds (optinRow.removeFromLeft (300));
    globalAllowExcitationToggle.onClick = [this] { onGlobalAllowExcitationChanged(); };
    tab2->addAndMakeVisible (globalAllowExcitationToggle);

    globalAllowNoteLabel.setText (juce::String (u8"ON のときのみ個別ステップの発音許可が有効になります"), juce::dontSendNotification);
    styleLabelWithColour (globalAllowNoteLabel, theme::ColourId::textDim, 11.0f, false);
    globalAllowNoteLabel.setBounds (optinRow.removeFromLeft (350).reduced (4, 4));
    tab2->addAndMakeVisible (globalAllowNoteLabel);

    area.removeFromTop (vGap);

    // ---- ステップ追加・編集フォーム ----
    auto formArea = area.removeFromTop (ctrlH * 3 + vGap * 2);
    auto row = formArea.removeFromTop (ctrlH);

    // ステップ名
    {
        tab2StepNameLabel.setText (juce::String (u8"ステップ名"), juce::dontSendNotification);
        tab2StepNameLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab2StepNameLabel, 12.0f, false);
        tab2->addAndMakeVisible (tab2StepNameLabel);
        stepNameEdit.setBounds (row.removeFromLeft (150).reduced (0, 2));
        styleTextEditor (stepNameEdit);
        setPlaceholderText (stepNameEdit, juce::String (u8"Step 1"));
        tab2->addAndMakeVisible (stepNameEdit);
    }

    // モード
    {
        tab2ModeLabel.setText (juce::String (u8"モード"), juce::dontSendNotification);
        tab2ModeLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab2ModeLabel, 12.0f, false);
        tab2->addAndMakeVisible (tab2ModeLabel);
        stepModeCombo.addItem (juce::String (u8"伝達関数"), 1); // ID 1 以上
        stepModeCombo.addItem (juce::String (u8"RTA・SPL"), 2);
        stepModeCombo.setSelectedItemIndex (0, juce::dontSendNotification);
        styleCombo (stepModeCombo);
        stepModeCombo.setBounds (row.removeFromLeft (130).reduced (0, 2));
        tab2->addAndMakeVisible (stepModeCombo);
    }

    row = formArea.removeFromTop (ctrlH + vGap);
    // 秒数
    {
        tab2DurationLabel.setText (juce::String (u8"秒数"), juce::dontSendNotification);
        tab2DurationLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab2DurationLabel, 12.0f, false);
        tab2->addAndMakeVisible (tab2DurationLabel);
        stepDurationEdit.setText (juce::String (u8"5.0"));
        styleTextEditor (stepDurationEdit);
        stepDurationEdit.setBounds (row.removeFromLeft (80).reduced (0, 2));
        tab2->addAndMakeVisible (stepDurationEdit);
    }

    // FFT
    {
        tab2FftLabel.setText (juce::String (u8"FFT"), juce::dontSendNotification);
        tab2FftLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab2FftLabel, 12.0f, false);
        tab2->addAndMakeVisible (tab2FftLabel);
        stepFftCombo.addItem (juce::String (u8"4096"), 1); // ID 1 以上
        stepFftCombo.addItem (juce::String (u8"8192"), 2);
        stepFftCombo.addItem (juce::String (u8"16384"), 3);
        stepFftCombo.setSelectedItemIndex (1, juce::dontSendNotification);
        styleCombo (stepFftCombo);
        stepFftCombo.setBounds (row.removeFromLeft (130).reduced (0, 2));
        tab2->addAndMakeVisible (stepFftCombo);
    }

    row = formArea.removeFromTop (ctrlH + vGap);
    // 個別発音許可
    {
        stepAllowExcitationToggle.setButtonText (juce::String (u8"個別発音許可"));
        styleToggle (stepAllowExcitationToggle);
        stepAllowExcitationToggle.setToggleState (false, juce::dontSendNotification);
        stepAllowExcitationToggle.setBounds (row.removeFromLeft (130).reduced (0, 2));
        tab2->addAndMakeVisible (stepAllowExcitationToggle);
    }

    stepAllowNoteLabel.setText (juce::String (u8"globalAllowExcitation && step.allowExcitation 両方 ON のときのみ発音"), juce::dontSendNotification);
    styleLabelWithColour (stepAllowNoteLabel, theme::ColourId::warn, 10.0f, false);
    stepAllowNoteLabel.setBounds (row.removeFromLeft (400).reduced (4, 4));
    tab2->addAndMakeVisible (stepAllowNoteLabel);

    // レベル dB
    {
        tab2LevelLabel.setText (juce::String (u8"レベル dB"), juce::dontSendNotification);
        tab2LevelLabel.setBounds (row.removeFromLeft (labelW));
        styleLabel (tab2LevelLabel, 12.0f, false);
        tab2->addAndMakeVisible (tab2LevelLabel);
        stepLevelEdit.setText (juce::String (u8"-30.0"));
        styleTextEditor (stepLevelEdit);
        stepLevelEdit.setBounds (row.removeFromLeft (80).reduced (0, 2));
        tab2->addAndMakeVisible (stepLevelEdit);
    }

    // スナップショット保存
    {
        stepSaveSnapshotToggle.setButtonText (juce::String (u8"完了時スナップショット保存"));
        styleToggle (stepSaveSnapshotToggle);
        stepSaveSnapshotToggle.setToggleState (true, juce::dontSendNotification);
        stepSaveSnapshotToggle.setBounds (row.removeFromLeft (200).reduced (0, 2));
        tab2->addAndMakeVisible (stepSaveSnapshotToggle);
    }

    // ボタン群
    addStepButton.setButtonText (juce::String (u8"ステップ追加"));
    styleAccentButton (addStepButton);
    addStepButton.setBounds (row.removeFromLeft (120 + gap).reduced (0, 2));
    addStepButton.onClick = [this] { onAddMacroStep(); };
    tab2->addAndMakeVisible (addStepButton);

    deleteStepButton.setButtonText (juce::String (u8"末尾削除"));
    styleButton (deleteStepButton);
    deleteStepButton.setBounds (row.removeFromLeft (120 + gap).reduced (0, 2));
    deleteStepButton.onClick = [this] { onDeleteSelectedOrLastStep(); };
    tab2->addAndMakeVisible (deleteStepButton);

    area.removeFromTop (vGap);

    // ---- ステップ一覧 ----
    stepContainer = std::make_unique<juce::Component>();
    stepContainer->setBounds (0, 0, 700, 200);
    tab2->addAndMakeVisible (stepContainer.get());

    stepViewport = std::make_unique<juce::Viewport>();
    stepViewport->setViewedComponent (stepContainer.get(), false);
    stepViewport->setScrollBarsShown (true, false);
    auto listArea = area.removeFromTop (220);
    stepViewport->setBounds (listArea);
    tab2->addAndMakeVisible (stepViewport.get());

    area.removeFromTop (vGap);

    // ---- 操作バー ----
    auto barArea = area.removeFromTop (ctrlH);
    startMacroButton.setButtonText (juce::String (u8"開始"));
    styleAccentButton (startMacroButton);
    startMacroButton.setBounds (barArea.removeFromLeft (100).reduced (0, 2));
    startMacroButton.onClick = [this] { onStartMacro(); };
    tab2->addAndMakeVisible (startMacroButton);

    pauseResumeMacroButton.setButtonText (juce::String (u8"一時停止"));
    styleButton (pauseResumeMacroButton);
    pauseResumeMacroButton.setBounds (barArea.removeFromLeft (100 + gap).reduced (0, 2));
    pauseResumeMacroButton.onClick = [this] { onPauseResumeMacro(); };
    tab2->addAndMakeVisible (pauseResumeMacroButton);

    abortMacroButton.setButtonText (juce::String (u8"緊急停止"));
    styleDangerButton (abortMacroButton);
    abortMacroButton.setBounds (barArea.removeFromLeft (100 + gap).reduced (0, 2));
    abortMacroButton.onClick = [this] { onAbortMacro(); };
    tab2->addAndMakeVisible (abortMacroButton);

    saveSettingsButton.setButtonText (juce::String (u8"設定保存"));
    styleButton (saveSettingsButton);
    saveSettingsButton.setBounds (barArea.removeFromLeft (100 + gap).reduced (0, 2));
    saveSettingsButton.onClick = [this] { onSaveMacroSettings(); };
    tab2->addAndMakeVisible (saveSettingsButton);

    area.removeFromTop (vGap);

    // ---- 進行表示 ----
    auto progArea = area.removeFromTop (ctrlH * 3 + vGap * 2);

    // 状態
    auto r = progArea.removeFromTop (ctrlH);
    stateTitleLabel.setText (juce::String (u8"状態"), juce::dontSendNotification);
    styleLabel (stateTitleLabel, 12.0f, false);
    stateTitleLabel.setBounds (r.removeFromLeft (labelW));
    tab2->addAndMakeVisible (stateTitleLabel);
    stateLabel.setText (juce::String (u8"アイドル"), juce::dontSendNotification);
    styleLabelWithColour (stateLabel, theme::ColourId::text, 12.0f, true);
    stateLabel.setBounds (r.removeFromLeft (150));
    tab2->addAndMakeVisible (stateLabel);

    // ステップ進捗
    r = progArea.removeFromTop (ctrlH + vGap);
    stepTitleLabel.setText (juce::String (u8"ステップ"), juce::dontSendNotification);
    styleLabel (stepTitleLabel, 12.0f, false);
    stepTitleLabel.setBounds (r.removeFromLeft (labelW));
    tab2->addAndMakeVisible (stepTitleLabel);
    stepProgressLabel.setText (juce::String (u8"0 / 0"), juce::dontSendNotification);
    styleLabel (stepProgressLabel, 12.0f, false);
    stepProgressLabel.setBounds (r.removeFromLeft (100));
    tab2->addAndMakeVisible (stepProgressLabel);

    remTitleLabel.setText (juce::String (u8"残り"), juce::dontSendNotification);
    styleLabel (remTitleLabel, 12.0f, false);
    remTitleLabel.setBounds (r.removeFromLeft (labelW));
    tab2->addAndMakeVisible (remTitleLabel);
    remainingLabel.setText (juce::String (u8"0.0 s"), juce::dontSendNotification);
    styleLabel (remainingLabel, 12.0f, false);
    remainingLabel.setBounds (r.removeFromLeft (100));
    tab2->addAndMakeVisible (remainingLabel);

    // プログレスバー
    r = progArea.removeFromTop (ctrlH + vGap);
    progTitleLabel.setText (juce::String (u8"進捗"), juce::dontSendNotification);
    styleLabel (progTitleLabel, 12.0f, false);
    progTitleLabel.setBounds (r.removeFromLeft (labelW));
    tab2->addAndMakeVisible (progTitleLabel);
    progressBar = std::make_unique<juce::ProgressBar> (macroProgressValue);
    progressBar->setPercentageDisplay (true);
    progressBar->setBounds (r.reduced (0, 4));
    tab2->addAndMakeVisible (progressBar.get());

    // 失敗/中断理由
    r = progArea.removeFromTop (ctrlH);
    failTitleLabel.setText (juce::String (u8"失敗理由"), juce::dontSendNotification);
    styleLabel (failTitleLabel, 12.0f, false);
    failTitleLabel.setBounds (r.removeFromLeft (labelW));
    tab2->addAndMakeVisible (failTitleLabel);
    failureLabel.setText (juce::String(), juce::dontSendNotification);
    styleLabelWithColour (failureLabel, theme::ColourId::danger, 11.0f, false);
    failureLabel.setBounds (r);
    tab2->addAndMakeVisible (failureLabel);
}

// ============================================================================
// 再構築
// ============================================================================

void MultiMeasureMacroDialogContent::rebuildEngineList()
{
    // 既存のウィジェットをクリア
    engineRows.clear();

    const auto configs = manager.toVar();
    if (auto* arr = configs.getArray())
    {
        for (const auto& item : *arr)
        {
            if (auto* obj = item.getDynamicObject())
            {
                EngineRowWidgets* w = new EngineRowWidgets();
                w->engineId = obj->getProperty ("id").toString();
                w->nameLabel.setText (obj->getProperty ("name").toString(), juce::dontSendNotification);
                styleLabel (w->nameLabel, 11.0f, false);

                const int refCh = (int) obj->getProperty ("refChannel");
                const int measCh = (int) obj->getProperty ("measChannel");
                juce::String refStr = (refCh < 0) ? juce::String (u8"内部") : juce::String (u8"In ") + juce::String (refCh + 1);
                w->refMeasLabel.setText (juce::String (u8"Ref: ") + refStr + juce::String (u8" / Meas: In ") + juce::String (measCh + 1), juce::dontSendNotification);
                styleLabel (w->refMeasLabel, 11.0f, true);

                w->averagesLabel.setText (juce::String (u8"平均: 0"), juce::dontSendNotification);
                styleLabel (w->averagesLabel, 11.0f, true);

                w->splLabel.setText (juce::String (u8"SPL: -"), juce::dontSendNotification);
                styleLabel (w->splLabel, 11.0f, true);

                w->startButton.setButtonText (juce::String (u8"開始"));
                styleAccentButton (w->startButton);
                w->startButton.onClick = [this, id = w->engineId] { onEngineStart (id); };

                w->stopButton.setButtonText (juce::String (u8"停止"));
                styleButton (w->stopButton);
                w->stopButton.onClick = [this, id = w->engineId] { onEngineStop (id); };

                w->pauseResumeButton.setButtonText (juce::String (u8"一時停止"));
                styleButton (w->pauseResumeButton);
                w->pauseResumeButton.onClick = [this, id = w->engineId, w]()
                {
                    if (w->isPaused)
                        onEngineResume (id);
                    else
                        onEnginePause (id);
                };

                w->deleteButton.setButtonText (juce::String (u8"削除"));
                styleDangerButton (w->deleteButton);
                w->deleteButton.onClick = [this, id = w->engineId] { onEngineDelete (id); };

                engineRows.add (w);
            }
        }

        // レイアウト
        if (engineContainer != nullptr)
        {
            int y = 0;
            const int rowHeight = 30;
            for (auto* w : engineRows)
            {
                auto row = juce::Rectangle<int> (0, y, 700, rowHeight);
                w->nameLabel.setBounds (row.removeFromLeft (150).reduced (4, 2));
                w->refMeasLabel.setBounds (row.removeFromLeft (200).reduced (4, 2));
                w->averagesLabel.setBounds (row.removeFromLeft (100).reduced (4, 2));
                w->splLabel.setBounds (row.removeFromLeft (120).reduced (4, 2));
                w->startButton.setBounds (row.removeFromLeft (70 + 4).reduced (0, 2));
                w->stopButton.setBounds (row.removeFromLeft (70 + 4).reduced (0, 2));
                w->pauseResumeButton.setBounds (row.removeFromLeft (80 + 4).reduced (0, 2));
                w->deleteButton.setBounds (row.removeFromLeft (70 + 4).reduced (0, 2));

                w->nameLabel.setVisible (true);
                w->refMeasLabel.setVisible (true);
                w->averagesLabel.setVisible (true);
                w->splLabel.setVisible (true);
                w->startButton.setVisible (true);
                w->stopButton.setVisible (true);
                w->pauseResumeButton.setVisible (true);
                w->deleteButton.setVisible (true);

                engineContainer->addAndMakeVisible (w->nameLabel);
                engineContainer->addAndMakeVisible (w->refMeasLabel);
                engineContainer->addAndMakeVisible (w->averagesLabel);
                engineContainer->addAndMakeVisible (w->splLabel);
                engineContainer->addAndMakeVisible (w->startButton);
                engineContainer->addAndMakeVisible (w->stopButton);
                engineContainer->addAndMakeVisible (w->pauseResumeButton);
                engineContainer->addAndMakeVisible (w->deleteButton);

                y += rowHeight;
            }
            engineContainer->setSize (engineContainer->getWidth(), y + 10);
        }
    }
}

void MultiMeasureMacroDialogContent::rebuildMacroStepsList()
{
    // 既存のウィジェットをクリア
    stepRows.clear();

    int y = 0;
    const int rowHeight = 28;

    for (size_t i = 0; i < macroDef.steps.size(); ++i)
    {
        const auto& step = macroDef.steps[i];
        StepRowWidgets* w = new StepRowWidgets();

        w->indexLabel.setText (juce::String ((int) i + 1), juce::dontSendNotification);
        styleLabel (w->indexLabel, 11.0f, true);

        w->nameLabel.setText (step.name, juce::dontSendNotification);
        styleLabel (w->nameLabel, 11.0f, false);

        w->modeLabel.setText (step.mode == eeq::core::MacroStep::Mode::transferFunction ? juce::String (u8"伝達関数") : juce::String (u8"RTA・SPL"), juce::dontSendNotification);
        styleLabel (w->modeLabel, 11.0f, true);

        w->durationLabel.setText (juce::String (step.durationSeconds, 1) + juce::String (u8" s"), juce::dontSendNotification);
        styleLabel (w->durationLabel, 11.0f, true);

        w->fftLabel.setText (juce::String (step.fftSize), juce::dontSendNotification);
        styleLabel (w->fftLabel, 11.0f, true);

        w->allowExcitationToggle.setButtonText (juce::String());
        w->allowExcitationToggle.setToggleState (step.allowExcitation, juce::dontSendNotification);
        styleToggle (w->allowExcitationToggle);
        // トグル変更時は macroDef を更新
        size_t idx = i;
        w->allowExcitationToggle.onClick = [this, idx]()
        {
            if (idx < macroDef.steps.size())
            {
                macroDef.steps[idx].allowExcitation = stepRows[idx]->allowExcitationToggle.getToggleState();
            }
        };

        w->levelLabel.setText (juce::String (step.excitationLevelDb, 1) + juce::String (u8" dB"), juce::dontSendNotification);
        styleLabel (w->levelLabel, 11.0f, true);

        w->saveSnapshotToggle.setButtonText (juce::String());
        w->saveSnapshotToggle.setToggleState (step.saveSnapshotOnFinish, juce::dontSendNotification);
        styleToggle (w->saveSnapshotToggle);
        w->saveSnapshotToggle.onClick = [this, idx]()
        {
            if (idx < macroDef.steps.size())
            {
                macroDef.steps[idx].saveSnapshotOnFinish = stepRows[idx]->saveSnapshotToggle.getToggleState();
            }
        };

        stepRows.add (w);
    }

    // レイアウト
    if (stepContainer != nullptr)
    {
        y = 0;
        for (auto* w : stepRows)
        {
            auto r = juce::Rectangle<int> (0, y, 700, rowHeight);
            w->indexLabel.setBounds (r.removeFromLeft (30).reduced (4, 2));
            w->nameLabel.setBounds (r.removeFromLeft (120).reduced (4, 2));
            w->modeLabel.setBounds (r.removeFromLeft (80).reduced (4, 2));
            w->durationLabel.setBounds (r.removeFromLeft (70).reduced (4, 2));
            w->fftLabel.setBounds (r.removeFromLeft (70).reduced (4, 2));
            w->allowExcitationToggle.setBounds (r.removeFromLeft (30).reduced (4, 2));
            w->levelLabel.setBounds (r.removeFromLeft (80).reduced (4, 2));
            w->saveSnapshotToggle.setBounds (r.removeFromLeft (30).reduced (4, 2));

            w->indexLabel.setVisible (true);
            w->nameLabel.setVisible (true);
            w->modeLabel.setVisible (true);
            w->durationLabel.setVisible (true);
            w->fftLabel.setVisible (true);
            w->allowExcitationToggle.setVisible (true);
            w->levelLabel.setVisible (true);
            w->saveSnapshotToggle.setVisible (true);

            stepContainer->addAndMakeVisible (w->indexLabel);
            stepContainer->addAndMakeVisible (w->nameLabel);
            stepContainer->addAndMakeVisible (w->modeLabel);
            stepContainer->addAndMakeVisible (w->durationLabel);
            stepContainer->addAndMakeVisible (w->fftLabel);
            stepContainer->addAndMakeVisible (w->allowExcitationToggle);
            stepContainer->addAndMakeVisible (w->levelLabel);
            stepContainer->addAndMakeVisible (w->saveSnapshotToggle);

            y += rowHeight;
        }
        stepContainer->setSize (stepContainer->getWidth(), y + 10);
    }
}

// ============================================================================
// タイマー（10 Hz）
// ============================================================================

void MultiMeasureMacroDialogContent::timerCallback()
{
    // タブ1: マルチ測定サマリ更新
    const int totalEngines = manager.engineCount();
    const int activeEngines = manager.activeEngineCount();
    const double cpuLoad = manager.estimatedCpuLoadPercent();

    summaryLabel.setText (juce::String (u8"稼働エンジン: ") + juce::String (activeEngines) + juce::String (u8" / ") + juce::String (totalEngines)
                          + juce::String (u8" (上限 8)  推定 CPU 負荷: ") + juce::String (cpuLoad, 1) + juce::String (u8"%"),
                          juce::dontSendNotification);

    // 各エンジン行の更新
    for (auto* w : engineRows)
    {
        const int averages = manager.getAverages (w->engineId);
        w->averagesLabel.setText (juce::String (u8"平均: ") + juce::String (averages), juce::dontSendNotification);

        const auto splOpt = manager.getSplSnapshot (w->engineId);
        w->splLabel.setText (juce::String (u8"SPL: ") + formatSplSnapshot (splOpt), juce::dontSendNotification);

        // 実行状態の確認（内部状態は取得できないため、UI側のフラグで管理）
        w->startButton.setVisible (! w->isRunning);
        w->stopButton.setVisible (w->isRunning);
        w->pauseResumeButton.setVisible (w->isRunning);
        w->pauseResumeButton.setButtonText (w->isPaused ? juce::String (u8"再開") : juce::String (u8"一時停止"));
    }

    // タブ2: タイマーマクロ進行表示更新
    const auto state = runner.state();
    juce::String stateStr;
    switch (state)
    {
        case eeq::core::TimerMacroRunner::State::idle:       stateStr = juce::String (u8"アイドル"); break;
        case eeq::core::TimerMacroRunner::State::running:    stateStr = juce::String (u8"実行中"); break;
        case eeq::core::TimerMacroRunner::State::paused:     stateStr = juce::String (u8"一時停止"); break;
        case eeq::core::TimerMacroRunner::State::completed:  stateStr = juce::String (u8"完了"); break;
        case eeq::core::TimerMacroRunner::State::aborted:    stateStr = juce::String (u8"中断"); break;
        case eeq::core::TimerMacroRunner::State::failed:     stateStr = juce::String (u8"失敗"); break;
    }
    stateLabel.setText (stateStr, juce::dontSendNotification);

    // 状態に応じた色
    theme::ColourId stateColour = theme::ColourId::text;
    if (state == eeq::core::TimerMacroRunner::State::running)
        stateColour = theme::ColourId::ok;
    else if (state == eeq::core::TimerMacroRunner::State::paused)
        stateColour = theme::ColourId::warn;
    else if (state == eeq::core::TimerMacroRunner::State::failed || state == eeq::core::TimerMacroRunner::State::aborted)
        stateColour = theme::ColourId::danger;
    styleLabelWithColour (stateLabel, stateColour, 12.0f, true);

    // ステップ進捗
    const size_t currentIdx = runner.currentStepIndex();
    const size_t totalSteps = runner.totalSteps();
    stepProgressLabel.setText (juce::String ((int) currentIdx + 1) + juce::String (u8" / ") + juce::String ((int) totalSteps), juce::dontSendNotification);

    // 残り時間
    remainingLabel.setText (juce::String (runner.remainingStepSeconds(), 1) + juce::String (u8" s"), juce::dontSendNotification);

    // プログレスバー
    macroProgressValue = runner.progress();

    // 失敗/中断理由
    if (state == eeq::core::TimerMacroRunner::State::failed || state == eeq::core::TimerMacroRunner::State::aborted)
    {
        failureLabel.setText (runner.failureReason(), juce::dontSendNotification);
        failureLabel.setVisible (true);
    }
    else
    {
        failureLabel.setVisible (false);
    }

    // ボタン状態更新
    const bool isRunning = (state == eeq::core::TimerMacroRunner::State::running);
    const bool isPaused = (state == eeq::core::TimerMacroRunner::State::paused);
    const bool canRun = (state == eeq::core::TimerMacroRunner::State::idle
                      || state == eeq::core::TimerMacroRunner::State::completed
                      || state == eeq::core::TimerMacroRunner::State::failed
                      || state == eeq::core::TimerMacroRunner::State::aborted);

    startMacroButton.setEnabled (canRun);
    pauseResumeMacroButton.setEnabled (isRunning || isPaused);
    pauseResumeMacroButton.setButtonText (isPaused ? juce::String (u8"再開") : juce::String (u8"一時停止"));
    abortMacroButton.setEnabled (isRunning || isPaused);
}

// ============================================================================
// タブ1: マルチ測定 イベント
// ============================================================================

void MultiMeasureMacroDialogContent::onAddEngine()
{
    juce::String name = engineNameEdit.getText().trim();
    if (name.isEmpty())
        name = juce::String (u8"Engine_") + juce::String (manager.engineCount() + 1);

    const int refCh = refChCombo.getSelectedItemIndex() == 0 ? -1 : refChCombo.getSelectedItemIndex() - 1;
    const int measCh = measChCombo.getSelectedItemIndex(); // 0-based
    const int fftSize = [&]() -> int
    {
        switch (fftSizeCombo.getSelectedItemIndex())
        {
            case 0: return 4096;
            case 1: return 8192;
            case 2: return 16384;
            default: return 8192;
        }
    }();
    const bool mtw = mtwToggle.getToggleState();

    eeq::dsp::MultiEngineConfig cfg;
    cfg.id = juce::String::toHexString (juce::Random::getSystemRandom().nextInt64());
    cfg.name = name;
    cfg.refChannel = refCh;
    cfg.measChannel = measCh;
    cfg.fftSize = fftSize;
    cfg.mtwEnabled = mtw;

    juce::String error;
    if (manager.addEngine (cfg, engine.getCurrentSampleRate(), error))
    {
        rebuildEngineList();
        engineNameEdit.clear();
    }
    else
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            juce::String (u8"エラー"), juce::String (u8"エンジン追加に失敗: ") + error);
    }
}

void MultiMeasureMacroDialogContent::onStartAll()
{
    manager.startAll();
    for (auto* w : engineRows)
    {
        w->isRunning = true;
        w->isPaused = false;
    }
}

void MultiMeasureMacroDialogContent::onStopAll()
{
    manager.stopAll();
    for (auto* w : engineRows)
    {
        w->isRunning = false;
        w->isPaused = false;
    }
}

void MultiMeasureMacroDialogContent::onEngineStart (const juce::String& id)
{
    if (manager.startEngine (id))
    {
        for (auto* w : engineRows)
        {
            if (w->engineId == id)
            {
                w->isRunning = true;
                w->isPaused = false;
                break;
            }
        }
    }
}

void MultiMeasureMacroDialogContent::onEngineStop (const juce::String& id)
{
    if (manager.stopEngine (id))
    {
        for (auto* w : engineRows)
        {
            if (w->engineId == id)
            {
                w->isRunning = false;
                w->isPaused = false;
                break;
            }
        }
    }
}

void MultiMeasureMacroDialogContent::onEnginePause (const juce::String& id)
{
    if (manager.pauseEngine (id))
    {
        for (auto* w : engineRows)
        {
            if (w->engineId == id)
            {
                w->isPaused = true;
                break;
            }
        }
    }
}

void MultiMeasureMacroDialogContent::onEngineResume (const juce::String& id)
{
    if (manager.resumeEngine (id))
    {
        for (auto* w : engineRows)
        {
            if (w->engineId == id)
            {
                w->isPaused = false;
                break;
            }
        }
    }
}

void MultiMeasureMacroDialogContent::onEngineDelete (const juce::String& id)
{
    if (manager.removeEngine (id))
    {
        rebuildEngineList();
    }
}

// ============================================================================
// タブ2: タイマーマクロ イベント
// ============================================================================

void MultiMeasureMacroDialogContent::onGlobalAllowExcitationChanged()
{
    const bool newState = globalAllowExcitationToggle.getToggleState();

    if (newState)
    {
        // まず即座に OFF に巻き戻す（キャンセル時は確実に OFF のままになる）
        globalAllowExcitationToggle.setToggleState (false, juce::dontSendNotification);
        macroDef.globalAllowExcitation = false;

        // 確認ダイアログを表示し、OK のときだけ ON にする
        auto safeThis = juce::Component::SafePointer<MultiMeasureMacroDialogContent> (this);
        confirmThen (this,
            juce::String (u8"発音許可の確認"),
            juce::String (u8"全体の発音許可を有効にすると、個別ステップで「発音許可」が ON の場合に励起音が出力されます。\nスピーカーや聴覚への影響にご注意ください。\n\n本当に有効にしますか？"),
            juce::String (u8"はい"), juce::String (u8"キャンセル"),
            [safeThis]()
            {
                if (safeThis != nullptr)
                {
                    safeThis->macroDef.globalAllowExcitation = true;
                    safeThis->globalAllowExcitationToggle.setToggleState (true, juce::dontSendNotification);
                }
            });
    }
    else
    {
        // OFF のときは即座に反映
        macroDef.globalAllowExcitation = false;
    }
}

void MultiMeasureMacroDialogContent::onAddMacroStep()
{
    juce::String name = stepNameEdit.getText().trim();
    if (name.isEmpty())
        name = juce::String (u8"Step ") + juce::String (macroDef.steps.size() + 1);

    eeq::core::MacroStep step;
    step.name = name;
    step.mode = (stepModeCombo.getSelectedItemIndex() == 0)
        ? eeq::core::MacroStep::Mode::transferFunction
        : eeq::core::MacroStep::Mode::rtaSpl;

    const double dur = stepDurationEdit.getText().getDoubleValue();
    step.durationSeconds = std::isfinite (dur) && dur > 0.0 ? dur : 5.0;

    step.fftSize = [&]() -> int
    {
        switch (stepFftCombo.getSelectedItemIndex())
        {
            case 0: return 4096;
            case 1: return 8192;
            case 2: return 16384;
            default: return 8192;
        }
    }();

    step.allowExcitation = stepAllowExcitationToggle.getToggleState();

    const double lvl = stepLevelEdit.getText().getDoubleValue();
    step.excitationLevelDb = std::isfinite (lvl) ? (float) juce::jlimit (-60.0, -6.0, lvl) : -30.0f;

    step.saveSnapshotOnFinish = stepSaveSnapshotToggle.getToggleState();

    macroDef.steps.push_back (step);
    rebuildMacroStepsList();
    stepNameEdit.clear();
}

void MultiMeasureMacroDialogContent::onDeleteSelectedOrLastStep()
{
    if (macroDef.steps.empty())
        return;

    // 簡易実装: 末尾を削除
    macroDef.steps.pop_back();
    rebuildMacroStepsList();
}

void MultiMeasureMacroDialogContent::onStartMacro()
{
    if (runner.state() != eeq::core::TimerMacroRunner::State::idle
        && runner.state() != eeq::core::TimerMacroRunner::State::completed
        && runner.state() != eeq::core::TimerMacroRunner::State::failed
        && runner.state() != eeq::core::TimerMacroRunner::State::aborted)
        return;

    juce::String error;
    const auto callbacks = makeCallbacks();
    if (runner.start (macroDef, callbacks, error))
    {
        // 開始成功
    }
    else
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            juce::String (u8"開始失敗"), juce::String (u8"マクロ開始に失敗: ") + error);
    }
}

void MultiMeasureMacroDialogContent::onPauseResumeMacro()
{
    const auto state = runner.state();
    if (state == eeq::core::TimerMacroRunner::State::running)
    {
        const auto callbacks = makeCallbacks();
        runner.pause (callbacks);
    }
    else if (state == eeq::core::TimerMacroRunner::State::paused)
    {
        const auto callbacks = makeCallbacks();
        runner.resume (callbacks);
    }
}

void MultiMeasureMacroDialogContent::onAbortMacro()
{
    if (runner.state() == eeq::core::TimerMacroRunner::State::running
        || runner.state() == eeq::core::TimerMacroRunner::State::paused)
    {
        const auto callbacks = makeCallbacks();
        runner.abort (juce::String (u8"ユーザーによる緊急停止"), callbacks);
    }
}

void MultiMeasureMacroDialogContent::onSaveMacroSettings()
{
    if (settings != nullptr)
    {
        auto saved = macroDef;
        saved.globalAllowExcitation = false;

        // var オブジェクトをそのまま setValue すると toString() が "Object 0x..." を
        // 保存してしまうため、必ず JSON 文字列へ変換してから永続化する
        settings->setValue ("timerMacroDefinitionJson", juce::JSON::toString (saved.toVar()));
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
            juce::String (u8"保存完了"), juce::String (u8"マクロ定義を保存しました。"));
    }
}

// ============================================================================
// ヘルパー
// ============================================================================

juce::String MultiMeasureMacroDialogContent::formatSplSnapshot (const std::optional<eeq::dsp::RtaSplAnalyzer::SplSnapshot>& snap) const
{
    if (! snap.has_value() || ! snap->hasSignal)
        return juce::String (u8"-");

    return juce::String (snap->currentDb, 1) + juce::String (u8" dB");
}

// ============================================================================
// 静的 show()
// ============================================================================

void MultiMeasureMacroDialogContent::show (juce::Component* parent,
                                           eeq::audio::AudioEngine& engine,
                                           eeq::dsp::MultiMeasurementManager& manager,
                                           eeq::core::TimerMacroRunner& runner,
                                           eeq::core::MacroDefinition& macroDef,
                                           std::function<eeq::core::TimerMacroRunner::Callbacks()> makeCallbacks,
                                           juce::PropertiesFile* settings)
{
    auto* content = new MultiMeasureMacroDialogContent (engine, manager, runner, macroDef, std::move (makeCallbacks), settings);
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned (content);
    opts.dialogTitle = juce::String (u8"マルチポイント測定 / タイマーマクロ");
    opts.dialogBackgroundColour = theme::get (theme::ColourId::windowBackground);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = true;
    opts.componentToCentreAround = parent;
    opts.launchAsync();
}

} // namespace eeq::ui