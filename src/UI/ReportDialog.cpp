#include "ReportDialog.h"

#include "../Core/Log.h"
#include "../Core/ProjectStore.h"
#include "../Core/RoomReport.h"
#include "../Core/MicCalibration.h"
#include "../Core/Exporters.h"
#include "Strings.h"
#include "Theme.h"
#include "Buttons.h"

#include <BuildInfo.h>

#include <algorithm>
#include <filesystem>

namespace eeq::ui::report_v2
{

// ---- 定数 ----
static constexpr int kDialogWidth = 1040;
static constexpr int kDialogHeight = 720;
static constexpr int kMinDialogWidth = 860;
static constexpr int kMinDialogHeight = 580;
static constexpr int kLeftColumnWidth = 340;
static constexpr int kPreviewMargin = 8;

// ---- PresetInfo 配列 ----
static const PresetInfo kPresets[] =
{
    { u8"pa_sheet", u8"PA調整控え（既定）", u8"仕様 6.4 準拠。卓入力控え・現場引き継ぎ A4 1 枚" },
    { u8"alignment_detail", u8"系統アライメント詳細", u8"SUB×FOH・ディレイタワー・中音合わせの記録" },
    { u8"room_acoustics", u8"会場音響レポート（多地点・残響）", u8"従来の RoomReport 相当（異系統混在を防止済み）" },
    { u8"live_spl", u8"本番 SPL 監視サマリー", u8"終演後の騒音規制報告・振り返り" }
};

// ============================================================================
// PreviewCanvas
// ============================================================================

PreviewCanvas::PreviewCanvas (const ReportRenderer* rendererIn)
    : renderer (rendererIn)
{
    setOpaque (true);
}

void PreviewCanvas::setRenderer (const ReportRenderer* rendererIn)
{
    renderer = rendererIn;
    if (renderer != nullptr)
    {
        currentPage = 0;
    }
    repaint();
}

void PreviewCanvas::setCurrentPage (int pageIndex)
{
    if (renderer == nullptr)
        return;

    const int maxPage = renderer->getPageCount() - 1;
    currentPage = juce::jlimit (0, maxPage, pageIndex);
    repaint();

    if (onPageChanged)
        onPageChanged (currentPage);
}

void PreviewCanvas::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    if (renderer == nullptr)
    {
        g.setColour (theme::get (theme::ColourId::textDim));
        g.setFont (juce::FontOptions (12.0f));
        g.drawText (u8"プレビューを生成中…", getLocalBounds(), juce::Justification::centred);
        return;
    }

    // A4 ページ領域を計算（Viewport の幅に合わせてスケール）
    const auto pageSizePt = renderer->getPageSizePt();
    const float scale = std::min (1.0f,
                                  (getWidth() - 2.0f * kPreviewMargin) / pageSizePt.getWidth());

    const float drawWidth = pageSizePt.getWidth() * scale;
    const float drawHeight = pageSizePt.getHeight() * scale;

    const float x = (getWidth() - drawWidth) * 0.5f;
    const float y = kPreviewMargin;

    pageBounds = juce::Rectangle<float> (x, y, drawWidth, drawHeight);

    // ページ背景（ドロップシャドウ風）
    g.setColour (juce::Colours::black.withAlpha (0.1f));
    g.fillRoundedRectangle (pageBounds.translated (2.0f, 2.0f), 4.0f);

    // ページ描画
    renderer->paintPage (g, currentPage, pageBounds);

    // ページ枠
    g.setColour (theme::get (theme::ColourId::controlOutline));
    g.drawRoundedRectangle (pageBounds, 4.0f, 1.0f);
}

void PreviewCanvas::resized()
{
    repaint();
}

// ============================================================================
// ReportDialogComponent
// ============================================================================

ReportDialogComponent::ReportDialogComponent (UiContext& ctxIn,
                                              const eeq::core::report_v2::LiveSplSummary& liveSplIn)
    : ctx (ctxIn)
    , liveSpl (liveSplIn)
    , config (eeq::core::report_v2::ReportConfig::makePreset (u8"pa_sheet"))
    , safeThis (this)
{
    setSize (kDialogWidth, kDialogHeight);
    setOpaque (true);

    // 保存済み設定を読み込み
    loadSavedConfig();

    // ライブ SPL があれば設定に反映
    if (liveSpl.hasData)
    {
        applyLiveSplToConfig();
    }

    // UI 構築
    buildLeftColumn();
    buildRightColumn();
    buildActionBar();

    // セッションリストを初期化（buildLeftColumn で sessionCombo が作られた後）
    updateSessionCombo();

    addAndMakeVisible (leftViewport.get());
    addAndMakeVisible (rightViewport.get());
    addAndMakeVisible (statusLabel);
    addAndMakeVisible (cancelButton);
    addAndMakeVisible (exportButton);
    addAndMakeVisible (revealButton);
    revealButton.setVisible (false);

    // 初回プレビュー生成
    rebuildRendererAndLayout();
    refreshPreview (true);

    // テーマ適用（コンポーネントツリーへの再適用は親ウィンドウ側で行われる）
}

ReportDialogComponent::~ReportDialogComponent()
{
    stopTimer();
}

std::unique_ptr<juce::DocumentWindow> ReportDialogComponent::createWindow (UiContext& ctx,
                                                                           const eeq::core::report_v2::LiveSplSummary& liveSpl)
{
    auto dialog = std::make_unique<ReportDialogComponent> (ctx, liveSpl);

    auto window = std::make_unique<juce::DocumentWindow> (
        u8"レポート作成",
        theme::get (theme::ColourId::windowBackground),
        juce::DocumentWindow::allButtons,
        true // モーダルでない独立ウィンドウ
    );

    window->setContentOwned (dialog.release(), true);
    window->setResizable (true, true);
    window->setResizeLimits (kMinDialogWidth, kMinDialogHeight, 1920, 1200);
    window->centreWithSize (kDialogWidth, kDialogHeight);
    window->setVisible (true);

    return window;
}

void ReportDialogComponent::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));
}

void ReportDialogComponent::resized()
{
    auto bounds = getLocalBounds();

    // アクションバー（下部 48px）を確保
    const int actionBarHeight = 48;
    auto actionBarBounds = bounds.removeFromBottom (actionBarHeight).reduced (12, 8);

    // 左右カラムレイアウト
    layoutColumns (bounds);

    // アクションバー配置
    const int buttonWidth = 120;
    cancelButton.setBounds (actionBarBounds.removeFromRight (buttonWidth));
    actionBarBounds.removeFromRight (8);
    exportButton.setBounds (actionBarBounds.removeFromRight (buttonWidth));
    actionBarBounds.removeFromRight (8);
    revealButton.setBounds (actionBarBounds.removeFromRight (buttonWidth + 20));
    statusLabel.setBounds (actionBarBounds);
}

void ReportDialogComponent::layoutColumns (juce::Rectangle<int> bounds)
{
    // 左カラム（固定幅 340px、最小幅対応）
    const int leftWidth = juce::jmin (kLeftColumnWidth, bounds.getWidth() * 2 / 5);
    auto leftBounds = bounds.removeFromLeft (leftWidth);
    bounds.removeFromLeft (8); // 隙間

    // 右カラム（残り全幅）
    auto rightBounds = bounds;

    if (leftViewport)
        leftViewport->setBounds (leftBounds);
    if (rightViewport)
        rightViewport->setBounds (rightBounds);
}

// ---- 左カラム構築 ----
void ReportDialogComponent::buildLeftColumn()
{
    leftContent = std::make_unique<juce::Component>();
    leftViewport = std::make_unique<juce::Viewport>();
    leftViewport->setViewedComponent (leftContent.get(), false);
    leftViewport->setScrollBarsShown (true, false);

    auto& content = *leftContent;
    content.setOpaque (true);

    int y = 8;

    // ---- プリセット ----
    {
        juce::Label* label = new juce::Label();
        label->setText (u8"プリセット", juce::dontSendNotification);
        styleLabel (*label);
        label->setBounds (8, y, leftContent->getWidth() - 16, 18);
        content.addAndMakeVisible (label);
        y += 20;

        presetCombo.setBounds (8, y, leftContent->getWidth() - 16 - 60, 24);
        for (const auto& p : kPresets)
            presetCombo.addItem (p.name, presetCombo.getNumItems() + 1);
        presetCombo.setText (config.presetId.isNotEmpty() ? config.presetId : u8"PA調整控え（既定）", juce::dontSendNotification);
        presetCombo.addListener (this);
        content.addAndMakeVisible (presetCombo);

        saveDefaultButton.setBounds (presetCombo.getRight() + 4, y, 56, 24);
        saveDefaultButton.setButtonText (u8"保存");
        saveDefaultButton.onClick = [this] { saveConfigAsDefault(); };
        content.addAndMakeVisible (saveDefaultButton);

        y += 32;
    }

    // ---- 対象データ ----
    {
        juce::Label* label = new juce::Label();
        label->setText (u8"対象データ", juce::dontSendNotification);
        styleLabel (*label);
        label->setBounds (8, y, leftContent->getWidth() - 16, 18);
        content.addAndMakeVisible (label);
        y += 20;

        // セッション選択
        juce::Label* sessionLabel = new juce::Label();
        sessionLabel->setText (u8"セッション", juce::dontSendNotification);
        styleLabel (*sessionLabel);
        sessionLabel->setBounds (8, y, leftContent->getWidth() - 16, 16);
        content.addAndMakeVisible (sessionLabel);
        y += 18;

        sessionCombo.setBounds (8, y, leftContent->getWidth() - 16, 24);
        sessionCombo.addListener (this);
        content.addAndMakeVisible (sessionCombo);
        y += 30;

        // 対象系統
        systemsLabel.setText (u8"対象系統", juce::dontSendNotification);
        styleLabel (systemsLabel);
        systemsLabel.setBounds (8, y, leftContent->getWidth() - 16, 16);
        content.addAndMakeVisible (systemsLabel);
        y += 18;

        // 系統チェックボックス群（動的生成）
        const auto& systems = ctx.project.currentVenue().systems;
        for (size_t i = 0; i < systems.size(); ++i)
        {
            auto btn = std::make_unique<juce::ToggleButton> (systems[i].name);
            btn->setToggleState (config.selectedSystems.isEmpty() || config.selectedSystems.contains (systems[i].name), juce::dontSendNotification);
            btn->setBounds (8, y, leftContent->getWidth() - 16, 22);
            btn->onClick = [this] { refreshPreview (false); };
            content.addAndMakeVisible (btn.get());
            systemToggles.push_back (std::move (btn));
            y += 24;
        }
        if (systems.empty())
        {
            juce::Label* emptyLabel = new juce::Label();
            emptyLabel->setText (u8"（系統が登録されていません）", juce::dontSendNotification);
            styleLabel (*emptyLabel);
            emptyLabel->setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
            emptyLabel->setBounds (8, y, leftContent->getWidth() - 16, 20);
            content.addAndMakeVisible (emptyLabel);
            y += 22;
        }
        y += 8;

        // 対象スナップショット
        snapshotsLabel.setText (u8"対象スナップショット", juce::dontSendNotification);
        styleLabel (snapshotsLabel);
        snapshotsLabel.setBounds (8, y, leftContent->getWidth() - 16, 16);
        content.addAndMakeVisible (snapshotsLabel);
        y += 18;

        updateSnapshotList();
        for (size_t i = 0; i < snapshotToggles.size(); ++i)
        {
            snapshotToggles[i]->setBounds (8, y, leftContent->getWidth() - 16, 22);
            content.addAndMakeVisible (snapshotToggles[i].get());
            y += 24;
        }
        if (snapshotToggles.empty())
        {
            juce::Label* emptyLabel = new juce::Label();
            emptyLabel->setText (u8"（表示可能なスナップショットがありません）", juce::dontSendNotification);
            styleLabel (*emptyLabel);
            emptyLabel->setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
            emptyLabel->setBounds (8, y, leftContent->getWidth() - 16, 20);
            content.addAndMakeVisible (emptyLabel);
            y += 22;
        }
        y += 8;
    }

    // ---- 含めるセクション ----
    {
        sectionsLabel.setText (u8"含めるセクション（並替: ↑↓）", juce::dontSendNotification);
        styleLabel (sectionsLabel);
        sectionsLabel.setBounds (8, y, leftContent->getWidth() - 16, 18);
        content.addAndMakeVisible (sectionsLabel);
        y += 20;

        updateSectionList();
        for (size_t i = 0; i < sectionRows.size(); ++i)
        {
            const int rowHeight = 28;
            auto& row = sectionRows[i];

            // 有効チェック
            row.enabledToggle->setBounds (8, y, leftContent->getWidth() - 16 - 80, rowHeight);
            content.addAndMakeVisible (row.enabledToggle);

            // 上矢印
            row.upButton->setBounds (leftContent->getWidth() - 72, y, 32, rowHeight);
            content.addAndMakeVisible (row.upButton);

            // 下矢印
            row.downButton->setBounds (leftContent->getWidth() - 36, y, 32, rowHeight);
            content.addAndMakeVisible (row.downButton);

            // transferCurves の場合: 位相・コヒーレンス小トグル
            if (row.kind == eeq::core::report_v2::SectionKind::transferCurves)
            {
                y += rowHeight + 4;
                row.phaseToggle->setBounds (28, y, 100, 20);
                content.addAndMakeVisible (row.phaseToggle);
                row.coherenceToggle->setBounds (140, y, 100, 20);
                content.addAndMakeVisible (row.coherenceToggle);
            }

            y += rowHeight + 4;
        }
        y += 8;
    }

    // ---- 出力オプション ----
    {
        juce::Label* label = new juce::Label();
        label->setText (u8"出力オプション", juce::dontSendNotification);
        styleLabel (*label);
        label->setBounds (8, y, leftContent->getWidth() - 16, 18);
        content.addAndMakeVisible (label);
        y += 20;

        // 形式
        juce::Label* fmtLabel = new juce::Label();
        fmtLabel->setText (u8"形式", juce::dontSendNotification);
        styleLabel (*fmtLabel);
        fmtLabel->setBounds (8, y, leftContent->getWidth() - 16, 16);
        content.addAndMakeVisible (fmtLabel);
        y += 18;

        formatCombo.setBounds (8, y, leftContent->getWidth() - 16, 24);
        formatCombo.addItem (u8"PDF（ベクタ / ラスタ）", 1);
        formatCombo.addItem (u8"PNG (300 DPI)", 2);
        formatCombo.addItem (u8"HTML（単体・ブラウザ自動起動なし）", 3);
        formatCombo.setSelectedId (static_cast<int> (config.format) + 1, juce::dontSendNotification);
        formatCombo.addListener (this);
        content.addAndMakeVisible (formatCombo);
        y += 30;

        // 用紙向き
        juce::Label* orientLabel = new juce::Label();
        orientLabel->setText (u8"用紙向き", juce::dontSendNotification);
        styleLabel (*orientLabel);
        orientLabel->setBounds (8, y, leftContent->getWidth() - 16, 16);
        content.addAndMakeVisible (orientLabel);
        y += 18;

        orientationCombo.setBounds (8, y, leftContent->getWidth() - 16, 24);
        orientationCombo.addItem (u8"A4 縦", 1);
        orientationCombo.addItem (u8"A4 横", 2);
        orientationCombo.setSelectedId (static_cast<int> (config.orientation) + 1, juce::dontSendNotification);
        orientationCombo.addListener (this);
        content.addAndMakeVisible (orientationCombo);
        y += 30;

        // 1 ページに収める
        fitOnePageToggle.setBounds (8, y, leftContent->getWidth() - 16, 24);
        fitOnePageToggle.setButtonText (u8"1 ページに収める（比例縮小）");
        fitOnePageToggle.setToggleState (config.fitOnePage, juce::dontSendNotification);
        fitOnePageToggle.onClick = [this]
        {
            config.fitOnePage = fitOnePageToggle.getToggleState();
            refreshPreview (true);
        };
        content.addAndMakeVisible (fitOnePageToggle);
        y += 30;

        // 配色
        juce::Label* themeLabel = new juce::Label();
        themeLabel->setText (u8"配色", juce::dontSendNotification);
        styleLabel (*themeLabel);
        themeLabel->setBounds (8, y, leftContent->getWidth() - 16, 16);
        content.addAndMakeVisible (themeLabel);
        y += 18;

        themeCombo.setBounds (8, y, leftContent->getWidth() - 16, 24);
        themeCombo.addItem (u8"白地（印刷用）", 1);
        themeCombo.addItem (u8"ダーク（画面用）", 2);
        themeCombo.setSelectedId (static_cast<int> (config.theme) + 1, juce::dontSendNotification);
        themeCombo.addListener (this);
        content.addAndMakeVisible (themeCombo);
        y += 30;

        // フッターメモ
        juce::Label* footerLabel = new juce::Label();
        footerLabel->setText (u8"フッターメモ", juce::dontSendNotification);
        styleLabel (*footerLabel);
        footerLabel->setBounds (8, y, leftContent->getWidth() - 16, 16);
        content.addAndMakeVisible (footerLabel);
        y += 18;

        footerMemoEditor.setBounds (8, y, leftContent->getWidth() - 16, 40);
        footerMemoEditor.setMultiLine (true, false);
        footerMemoEditor.setReturnKeyStartsNewLine (false);
        footerMemoEditor.setText (config.footerMemo);
        footerMemoEditor.onTextChange = [this] { config.footerMemo = footerMemoEditor.getText(); };
        styleTextEditor (footerMemoEditor);
        content.addAndMakeVisible (footerMemoEditor);
        y += 48;
    }

    // コンテンツ高さを設定
    content.setSize (leftContent->getWidth(), y + 20);
}

void ReportDialogComponent::updateSnapshotList()
{
    // 既存のスナップショットトグルをクリア
    snapshotToggles.clear();
    snapshotNames.clear();
    snapshotSystemNames.clear();
    snapshotIds.clear();

    // 選択セッションのインデックス取得（sessionCombo の選択インデックスを使用）
    int sessionIdx = config.sessionIndex;
    const auto& venue = ctx.project.currentVenue();
    if (sessionIdx < 0)
        sessionIdx = (int) venue.sessions.size() - 1;
    if (sessionIdx < 0 || sessionIdx >= (int) venue.sessions.size())
        return;

    const auto& session = venue.sessions[sessionIdx];
    const auto selectedSystems = getSelectedSystemNames();

    for (const auto& snap : session.snapshots)
    {
        if (! snap.visible)
            continue;

        // 系統フィルタ
        if (! selectedSystems.isEmpty() && ! selectedSystems.contains (snap.systemName))
            continue;

        snapshotNames.push_back (snap.name);
        snapshotSystemNames.push_back (snap.systemName);
        snapshotIds.push_back (snap.id);

        juce::String btnText = snap.name + juce::String (u8" (") + snap.systemName + juce::String (u8")");
        auto btn = std::make_unique<juce::ToggleButton> (btnText);
        bool selected = config.selectedSnapshotIds.empty() ||
                        std::find (config.selectedSnapshotIds.begin(), config.selectedSnapshotIds.end(), snap.id) != config.selectedSnapshotIds.end();
        btn->setToggleState (selected, juce::dontSendNotification);
        btn->onClick = [this] { refreshPreview (false); };
        snapshotToggles.push_back (std::move (btn));
    }
}

void ReportDialogComponent::updateSessionCombo()
{
    sessionCombo.clear (juce::dontSendNotification);

    const auto& venue = ctx.project.currentVenue();
    if (venue.sessions.empty())
    {
        sessionCombo.addItem (u8"（セッションなし）", 1);
        config.sessionIndex = -1;
        return;
    }

    // startedAt 昇順（古い順）でソートしたインデックス配列を作る
    std::vector<std::pair<juce::Time, size_t>> indexed;
    indexed.reserve (venue.sessions.size());
    for (size_t i = 0; i < venue.sessions.size(); ++i)
        indexed.emplace_back (venue.sessions[i].startedAt, i);

    std::sort (indexed.begin(), indexed.end(),
               [] (const auto& a, const auto& b) { return a.first < b.first; });

    // コンボボックスに追加（古い順）
    for (size_t i = 0; i < indexed.size(); ++i)
    {
        const auto& session = venue.sessions[indexed[i].second];
        juce::String displayName = session.name;
        if (displayName.isEmpty())
            displayName = juce::String (u8"セッション ") + juce::String ((int) i + 1);
        displayName += juce::String (u8" (") + session.startedAt.toString (true, true, true, true) + juce::String (u8")");
        sessionCombo.addItem (displayName, (int) i + 1);
    }

    // 「最新」項目を最後に追加（-1 に対応）
    sessionCombo.addItem (u8"最新（自動）", (int) indexed.size() + 1);

    // 現在の config.sessionIndex に合わせて選択を復元
    int selectIndex = 0;
    if (config.sessionIndex < 0)
    {
        // -1 = 最新 → 最後の項目
        selectIndex = (int) indexed.size(); // 0-based: "最新" は最後
    }
    else if (static_cast<size_t> (config.sessionIndex) < indexed.size())
    {
        // 指定インデックス → ソート後の位置を探す
        for (size_t i = 0; i < indexed.size(); ++i)
        {
            if (indexed[i].second == static_cast<size_t> (config.sessionIndex))
            {
                selectIndex = (int) i;
                break;
            }
        }
    }
    else
    {
        // 範囲外 → 最新
        selectIndex = (int) indexed.size();
        config.sessionIndex = -1;
    }

    sessionCombo.setSelectedItemIndex (selectIndex, juce::dontSendNotification);
}

void ReportDialogComponent::updateSectionList()
{
    sectionRows.clear();

    for (size_t i = 0; i < config.sections.size(); ++i)
    {
        const auto& secConfig = config.sections[i];
        SectionRow row;
        row.kind = secConfig.kind;
        row.configIndex = static_cast<int> (i);

        // セクション名
        juce::String sectionName;
        switch (secConfig.kind)
        {
            case eeq::core::report_v2::SectionKind::venueInfo: sectionName = u8"会場情報・機材・メモ"; break;
            case eeq::core::report_v2::SectionKind::systemsAndEq: sectionName = u8"系統設定・遅延・極性・EQ表"; break;
            case eeq::core::report_v2::SectionKind::transferCurves: sectionName = u8"伝達関数カーブ（振幅/位相/γ²）"; break;
            case eeq::core::report_v2::SectionKind::delayAndAlignment: sectionName = u8"遅延・IR / 系統合わせ比較"; break;
            case eeq::core::report_v2::SectionKind::multiPointHeatmap: sectionName = u8"多地点ヒートマップ・帯域偏差"; break;
            case eeq::core::report_v2::SectionKind::reverbSummary: sectionName = u8"残響・明瞭度（T30/C80/STI）"; break;
            case eeq::core::report_v2::SectionKind::liveSplSummary: sectionName = u8"本番 SPL 監視サマリー"; break;
        }

        row.enabledToggle = new juce::ToggleButton (sectionName);
        row.enabledToggle->setToggleState (secConfig.enabled, juce::dontSendNotification);
        row.enabledToggle->onClick = [this, i] { toggleSection (static_cast<int> (i)); };

        row.upButton = new juce::TextButton (u8"↑");
        row.upButton->onClick = [this, i] { moveSection (static_cast<int> (i), -1); };

        row.downButton = new juce::TextButton (u8"↓");
        row.downButton->onClick = [this, i] { moveSection (static_cast<int> (i), 1); };

        if (secConfig.kind == eeq::core::report_v2::SectionKind::transferCurves)
        {
            row.phaseToggle = new juce::ToggleButton (u8"位相");
            row.phaseToggle->setToggleState (secConfig.includePhase, juce::dontSendNotification);
            auto* phaseTogglePtr = row.phaseToggle;
            row.phaseToggle->onClick = [this, i, phaseTogglePtr]
            {
                config.sections[i].includePhase = phaseTogglePtr->getToggleState();
                refreshPreview (true);
            };

            row.coherenceToggle = new juce::ToggleButton (u8"γ²");
            row.coherenceToggle->setToggleState (secConfig.includeCoherence, juce::dontSendNotification);
            auto* coherenceTogglePtr = row.coherenceToggle;
            row.coherenceToggle->onClick = [this, i, coherenceTogglePtr]
            {
                config.sections[i].includeCoherence = coherenceTogglePtr->getToggleState();
                refreshPreview (true);
            };
        }

        sectionRows.push_back (std::move (row));
    }

    // 左カラムの高さを再計算してリサイズ
    if (leftContent)
    {
        leftContent->resized();
        leftViewport->setViewedComponent (leftContent.get(), false);
    }
}

void ReportDialogComponent::moveSection (int index, int delta)
{
    const int newIndex = index + delta;
    if (newIndex < 0 || newIndex >= static_cast<int> (config.sections.size()))
        return;

    std::swap (config.sections[index], config.sections[newIndex]);
    updateSectionList();
    refreshPreview (true);
}

void ReportDialogComponent::toggleSection (int index)
{
    if (index < 0 || index >= static_cast<int> (config.sections.size()))
        return;

    config.sections[index].enabled = sectionRows[index].enabledToggle->getToggleState();
    refreshPreview (true);
}

// ---- 右カラム構築 ----
void ReportDialogComponent::buildRightColumn()
{
    rightViewport = std::make_unique<juce::Viewport>();

    previewCanvas = std::make_unique<PreviewCanvas> (nullptr);
    previewCanvas->onPageChanged = [this] (int /*newPage*/)
    {
        updatePageLabel();
    };
    rightViewport->setViewedComponent (previewCanvas.get(), false);
    rightViewport->setScrollBarsShown (true, true);

    // ページ切替バー（プレビュー下部に配置するため、PreviewCanvas 内ではなくここで管理）
    // ここでは previewCanvas のリサイズ時に余白を確保する
}

void ReportDialogComponent::updatePageLabel()
{
    if (currentRenderer == nullptr)
        return;

    const int total = currentRenderer->getPageCount();
    const int current = previewCanvas->getCurrentPage() + 1;
    pageLabel.setText (juce::String (current) + juce::String (u8" / ") + juce::String (total) + juce::String (u8" ページ"), juce::dontSendNotification);

    prevPageButton.setEnabled (current > 1);
    nextPageButton.setEnabled (current < total);
}

// ---- アクションバー構築 ----
void ReportDialogComponent::buildActionBar()
{
    statusLabel.setText (u8"準備完了", juce::dontSendNotification);
    statusLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::text));
    styleLabel (statusLabel);

    styleButton (cancelButton);
    cancelButton.setButtonText (u8"キャンセル");
    cancelButton.onClick = [this]
    {
        if (onDialogClosed)
            onDialogClosed (false, u8"キャンセルされました");
        // 親ウィンドウを閉じる
        if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
            window->closeButtonPressed();
    };

    styleButton (exportButton);
    exportButton.setButtonText (u8"書き出し (PDF)…");
    exportButton.onClick = [this] { performExport(); };

    styleButton (revealButton);
    revealButton.setButtonText (u8"フォルダを表示");
    revealButton.onClick = []
    {
        // 最後に書き出したファイルのフォルダを開く（実装時は exportButton のコールバックで設定）
    };
}

// ---- コールバック: ComboBox ----
void ReportDialogComponent::comboBoxChanged (juce::ComboBox* comboBoxThatHasChanged)
{
    if (comboBoxThatHasChanged == &presetCombo)
    {
        const juce::String selectedName = presetCombo.getText();
        for (const auto& p : kPresets)
        {
            if (p.name == selectedName)
            {
                loadPreset (p.id);
                break;
            }
        }
    }
    else if (comboBoxThatHasChanged == &sessionCombo)
    {
        const int selectedIndex = sessionCombo.getSelectedItemIndex();
        const auto& venue = ctx.project.currentVenue();

        // startedAt 昇順でソートしたインデックス配列を再構築
        std::vector<std::pair<juce::Time, size_t>> indexed;
        indexed.reserve (venue.sessions.size());
        for (size_t i = 0; i < venue.sessions.size(); ++i)
            indexed.emplace_back (venue.sessions[i].startedAt, i);
        std::sort (indexed.begin(), indexed.end(),
                   [] (const auto& a, const auto& b) { return a.first < b.first; });

        // 最後の項目（"最新（自動）"）なら -1、それ以外は元のインデックス
        if (selectedIndex >= 0 && static_cast<size_t> (selectedIndex) < indexed.size())
        {
            config.sessionIndex = static_cast<int> (indexed[selectedIndex].second);
        }
        else
        {
            config.sessionIndex = -1; // "最新（自動）" または範囲外
        }

        updateSnapshotList();
        if (leftContent)
            leftContent->resized();
        refreshPreview (false);
    }
    else if (comboBoxThatHasChanged == &formatCombo)
    {
        config.format = static_cast<eeq::core::report_v2::ReportFormat> (formatCombo.getSelectedItemIndex());
        updateExportButtonLabel();
    }
    else if (comboBoxThatHasChanged == &orientationCombo)
    {
        config.orientation = static_cast<eeq::core::report_v2::PaperOrientation> (orientationCombo.getSelectedItemIndex());
        refreshPreview (true);
    }
    else if (comboBoxThatHasChanged == &themeCombo)
    {
        config.theme = static_cast<eeq::core::report_v2::ReportTheme> (themeCombo.getSelectedItemIndex());
        refreshPreview (true);
    }
}

void ReportDialogComponent::updateExportButtonLabel()
{
    juce::String label;
    switch (config.format)
    {
        case eeq::core::report_v2::ReportFormat::pdf: label = u8"書き出し (PDF)…"; break;
        case eeq::core::report_v2::ReportFormat::png: label = u8"書き出し (PNG)…"; break;
        case eeq::core::report_v2::ReportFormat::html: label = u8"書き出し (HTML)…"; break;
    }
    exportButton.setButtonText (label);
}

// ---- コールバック: Button ----
void ReportDialogComponent::buttonClicked (juce::Button* /*buttonThatWasClicked*/)
{
    // sectionRows のボタンはラムダで処理済み
    // prevPageButton, nextPageButton は buildRightColumn で設定済み
}

// ---- Timer ----
void ReportDialogComponent::timerCallback()
{
    // 定期的なプレビュー更新は不要（設定変更時に即座に更新）
}

// ---- プリセット読み込み ----
void ReportDialogComponent::loadPreset (const juce::String& presetId)
{
    config = eeq::core::report_v2::ReportConfig::makePreset (presetId);

    // UI に反映
    presetCombo.setText (presetId.isEmpty() ? u8"PA調整控え（既定）" : presetId, juce::dontSendNotification);
    formatCombo.setSelectedId (static_cast<int> (config.format) + 1, juce::dontSendNotification);
    orientationCombo.setSelectedId (static_cast<int> (config.orientation) + 1, juce::dontSendNotification);
    fitOnePageToggle.setToggleState (config.fitOnePage, juce::dontSendNotification);
    themeCombo.setSelectedId (static_cast<int> (config.theme) + 1, juce::dontSendNotification);
    footerMemoEditor.setText (config.footerMemo);

    // 系統チェックボックス更新
    for (size_t i = 0; i < systemToggles.size(); ++i)
    {
        const auto& sys = ctx.project.currentVenue().systems[i];
        systemToggles[i]->setToggleState (config.selectedSystems.isEmpty() || config.selectedSystems.contains (sys.name), juce::dontSendNotification);
    }

    updateSnapshotList();
    updateSectionList();
    updateSessionCombo();

    if (leftContent)
        leftContent->resized();

    rebuildRendererAndLayout();
    refreshPreview (true);
}

// ---- 設定保存・読み込み ----
void ReportDialogComponent::saveConfigAsDefault()
{
    ctx.settings.setValue (kConfigKey, config.toVar());
    ctx.settings.saveIfNeeded();
    setStatusMessage (u8"既定設定として保存しました", false);
}

void ReportDialogComponent::loadSavedConfig()
{
    const juce::var var = ctx.settings.getValue (kConfigKey);
    if (var.isObject() || var.isArray())
    {
        config = eeq::core::report_v2::ReportConfig::fromVar (var);
    }
}

// ---- ライブ SPL 反映 ----
void ReportDialogComponent::applyLiveSplToConfig()
{
    // ライブ SPL データがある場合、liveSplSummary セクションを自動的に有効化
    for (auto& sec : config.sections)
    {
        if (sec.kind == eeq::core::report_v2::SectionKind::liveSplSummary)
        {
            sec.enabled = true;
            break;
        }
    }
    // プリセットが live_spl 以外なら、テーマをダークに（ライブ SPL 向け）
    if (config.presetId != u8"live_spl")
    {
        config.theme = eeq::core::report_v2::ReportTheme::darkScreen;
    }
}

// ---- プレビュー更新 ----
void ReportDialogComponent::refreshPreview (bool forceRelayout)
{
    if (forceRelayout)
    {
        rebuildRendererAndLayout();
    }

    if (currentRenderer && previewCanvas)
    {
        previewCanvas->setRenderer (currentRenderer.get());
        updatePageLabel();
        previewCanvas->repaint();
    }
}

void ReportDialogComponent::rebuildRendererAndLayout()
{
    // データ収集
    const auto env = buildEnvInfo();
    currentDoc = std::make_unique<eeq::core::report_v2::ReportDocument> (
        eeq::core::report_v2::collectReportData (ctx.project.currentVenue(), config, env, liveSpl)
    );

    // レイアウト計算
    currentLayout = std::make_unique<eeq::core::report_v2::LayoutResult> (
        eeq::core::report_v2::computeLayout (*currentDoc, config)
    );

    // レンダラ作成
    currentRenderer = std::make_unique<ReportRenderer> (*currentDoc, config, *currentLayout);
}

// ---- ヘルパー ----
juce::String ReportDialogComponent::getSelectedSessionName() const
{
    const auto& venue = ctx.project.currentVenue();
    int idx = config.sessionIndex;
    if (idx < 0)
        idx = (int) venue.sessions.size() - 1;
    if (idx >= 0 && idx < (int) venue.sessions.size())
        return venue.sessions[idx].name;
    return u8"（最新）";
}

juce::StringArray ReportDialogComponent::getSelectedSystemNames() const
{
    juce::StringArray result;
    for (const auto& btn : systemToggles)
    {
        if (btn->getToggleState())
            result.add (btn->getButtonText());
    }
    return result;
}

std::vector<std::uint64_t> ReportDialogComponent::getSelectedSnapshotIds() const
{
    std::vector<std::uint64_t> result;
    for (size_t i = 0; i < snapshotToggles.size(); ++i)
    {
        if (snapshotToggles[i]->getToggleState())
            result.push_back (snapshotIds[i]);
    }
    return result;
}

eeq::core::report_v2::MeasurementEnvInfo ReportDialogComponent::buildEnvInfo() const
{
    eeq::core::report_v2::MeasurementEnvInfo env;
    // correction.matches() は現在の測定フレームと比較する
    auto latestFrame = ctx.latestDisplayFrame();
    if (latestFrame != nullptr)
        env.systemCorrectionActive = ctx.correction.matches (*latestFrame, ctx.currentReferenceMode());
    else
        env.systemCorrectionActive = false;

    env.micCalibrationLoaded = ctx.state.micCalibration != nullptr;
    env.micCalibrationName = ctx.state.micCalibration ? ctx.state.micCalibration->name : u8"";
    env.splCalibrated = ctx.engine.getSplAnalyzer().getCalibrationOffsetDb() != 0.0;
    env.splCalibrationOffsetDb = ctx.engine.getSplAnalyzer().getCalibrationOffsetDb();
    env.appVersion = eeq::buildinfo::version;
    env.commitHash = eeq::buildinfo::commit;
    return env;
}

void ReportDialogComponent::setStatusMessage (const juce::String& message, bool isError)
{
    statusLabel.setText (message, juce::dontSendNotification);
    statusLabel.setColour (juce::Label::textColourId,
                           isError ? theme::get (theme::ColourId::danger) : theme::get (theme::ColourId::text));
}

// ---- 書き出し実行 ----
void ReportDialogComponent::performExport()
{
    // ファイル選択ダイアログ
    const auto& venue = ctx.project.currentVenue();
    juce::String suggestedName = eeq::core::report_v2::suggestedFileName (venue, config);

    fileChooser = std::make_unique<juce::FileChooser> (
        u8"レポートを保存",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (suggestedName),
        (config.format == eeq::core::report_v2::ReportFormat::pdf) ? u8"*.pdf"
            : (config.format == eeq::core::report_v2::ReportFormat::png) ? u8"*.png"
            : u8"*.html"
    );

    auto flags = juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles;
    fileChooser->launchAsync (flags,
        [safeThisPtr = safeThis, this] (const juce::FileChooser& fc)
        {
            if (safeThisPtr == nullptr)
                return;

            const auto file = fc.getResult();
            if (file == juce::File())
            {
                setStatusMessage (u8"キャンセルされました", false);
                return;
            }

            setStatusMessage (u8"書き出し中…", false);
            exportButton.setEnabled (false);

            // バックグラウンドで書き出し実行（ここでは同期的に実行するが、大きいレポートならスレッド化推奨）
            const auto env = buildEnvInfo();
            const auto result = eeq::core::report_v2::exportReport (ctx.project.currentVenue(), config, env, file, liveSpl);

            onExportFinished (result, file);
        });
}

void ReportDialogComponent::onExportFinished (const eeq::core::report_v2::ExportResult& result, const juce::File& destinationFile)
{
    exportButton.setEnabled (true);

    if (result.ok)
    {
        juce::String msg = u8"書き出し完了: ";
        for (int i = 0; i < result.writtenFiles.size(); ++i)
        {
            if (i > 0) msg += u8", ";
            msg += result.writtenFiles[i].getFileName();
        }
        setStatusMessage (msg, false);

        // フォルダ表示ボタンを有効化
        revealButton.setVisible (true);
        revealButton.onClick = [file = destinationFile]()
        {
            file.getParentDirectory().revealToUser();
        };

        if (onDialogClosed)
            onDialogClosed (true, msg);
    }
    else
    {
        setStatusMessage (juce::String (u8"エラー: ") + result.errorMessage, true);
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            u8"書き出しエラー", result.errorMessage, u8"OK", nullptr, nullptr);
    }
}

// ---- ReportDialog 静的ヘルパー ----
void ReportDialog::show (UiContext& ctx, const eeq::core::report_v2::LiveSplSummary& liveSpl)
{
    auto window = ReportDialogComponent::createWindow (ctx, liveSpl);
    // ウィンドウは独自にライフサイクルを管理（DocumentWindow が所有）
    // ここで window を解放せず、JUCE のウィンドウ管理に任せる
    // 必要ならグローバルリストに保持するか、Component::SafePointer で監視
    // ここでは単純化のため、モーダルでない独立ウィンドウとして表示
    (void) window; // 所有権は JUCE 側へ
    window.release(); // DocumentWindow が自分で削除する
}

} // namespace eeq::ui::report_v2