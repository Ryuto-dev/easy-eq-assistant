#pragma once

#include "Core/JuceModules.h"
#include "Core/ReportModel.h"
#include "Core/ReportLayout.h"
#include "Core/ReportExporter.h"
#include "UI/ReportRenderer.h"
#include "UI/UiContext.h"

#include <vector>
#include <functional>
#include <memory>

namespace eeq::ui::report_v2
{

// ---- 前方宣言 ----
class ReportDialogComponent;
class PreviewCanvas;

// ---- プリセット情報構造体 ----
struct PresetInfo
{
    juce::String id;
    juce::String name;
    juce::String description;
};

// ---- メインエントリポイント: ReportDialog ----
/**
 * レポート作成ダイアログをモーダルまたは独立ウィンドウで表示する静的ヘルパー。
 * @param ctx           UiContext（設定・プロジェクト・オーディオエンジンへのアクセス用）
 * @param liveSpl       ライブ SPL サマリー（LiveModeOverlay から取得可能。空なら hasData=false）
 */
class ReportDialog
{
public:
    static void show (UiContext& ctx, const eeq::core::report_v2::LiveSplSummary& liveSpl = {});

private:
    // インスタンス化禁止（静的ヘルパーのみ）
    ReportDialog() = delete;
};

// ---- プレビューキャンバス（右カラム） ----
/**
 * A4 比率を維持しながらレンダラの描画を行う Viewport 内のコンポーネント。
 * ReportRenderer::paintPage をそのまま呼び出すことで WYSIWYG を実現。
 */
class PreviewCanvas : public juce::Component
{
public:
    explicit PreviewCanvas (const ReportRenderer* rendererIn = nullptr);

    void setRenderer (const ReportRenderer* rendererIn);
    void setCurrentPage (int pageIndex);
    int getCurrentPage() const noexcept { return currentPage; }

    void paint (juce::Graphics& g) override;
    void resized() override;

    /** ページ切替コールバック */
    std::function<void (int newPage)> onPageChanged;

private:
    const ReportRenderer* renderer = nullptr;
    int currentPage = 0;
    juce::Rectangle<float> pageBounds; // A4 ポイント単位での描画領域
    juce::Image cachedPreview;         // オフスクリーンキャッシュ（任意）

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreviewCanvas)
};

// ---- レポートダイアログ本体（2 カラム構成） ----
/**
 * 左カラム: 設定パネル（プリセット、対象データ、含めるセクション、出力オプション）
 * 右カラム: A4 比率ライブプレビュー（Viewport 内）
 * 最下部: アクションバー（ステータス / キャンセル / 書き出し）
 */
class ReportDialogComponent : public juce::Component,
                              private juce::ComboBox::Listener,
                              private juce::Button::Listener,
                              private juce::Timer
{
public:
    explicit ReportDialogComponent (UiContext& ctxIn,
                                    const eeq::core::report_v2::LiveSplSummary& liveSplIn);
    ~ReportDialogComponent() override;

    // 非モーダルウィンドウとして表示するためのファクトリ
    static std::unique_ptr<juce::DocumentWindow> createWindow (UiContext& ctx,
                                                               const eeq::core::report_v2::LiveSplSummary& liveSpl);

    // juce::Component
    void paint (juce::Graphics& g) override;
    void resized() override;

    // juce::ComboBox::Listener
    void comboBoxChanged (juce::ComboBox* comboBoxThatHasChanged) override;

    // juce::Button::Listener
    void buttonClicked (juce::Button* buttonThatWasClicked) override;

    // juce::Timer
    void timerCallback() override;

    // コールバック: ダイアログが閉じられたとき（キャンセル・書き出し完了）
    std::function<void (bool exported, const juce::String& message)> onDialogClosed;

private:
    // ---- 内部 UI 構築 ----
    void buildLeftColumn();
    void buildRightColumn();
    void buildActionBar();
    void layoutColumns (juce::Rectangle<int> bounds);

    // ---- データ・設定操作 ----
    void loadPreset (const juce::String& presetId);
    void saveConfigAsDefault();
    void loadSavedConfig();
    void refreshPreview (bool forceRelayout = true);
    void rebuildRendererAndLayout();
    void updateSessionCombo();
    void updateSectionList();
    void updateSnapshotList();
    void moveSection (int index, int delta);
    void toggleSection (int index);
    void updateTransferCurvesOptions();
    void updatePageLabel();
    void updateExportButtonLabel();

    // ---- ライブ SPL 反映 ----
    void applyLiveSplToConfig();

    // ---- 書き出し実行 ----
    void performExport();
    void onExportFinished (const eeq::core::report_v2::ExportResult& result, const juce::File& destinationFile);

    // ---- ヘルパー ----
    juce::String getSelectedSessionName() const;
    juce::StringArray getSelectedSystemNames() const;
    std::vector<std::uint64_t> getSelectedSnapshotIds() const;
    eeq::core::report_v2::MeasurementEnvInfo buildEnvInfo() const;
    void setStatusMessage (const juce::String& message, bool isError = false);

    // ---- UI コンポーネント ----
    UiContext& ctx;
    const eeq::core::report_v2::LiveSplSummary liveSpl;

    // 設定（UI 操作で更新され、書き出し時に使用）
    eeq::core::report_v2::ReportConfig config;

    // 左カラム
    std::unique_ptr<juce::Viewport> leftViewport;
    std::unique_ptr<juce::Component> leftContent;

    // プリセット
    juce::ComboBox presetCombo;
    juce::TextButton saveDefaultButton;

    // 対象データ
    juce::ComboBox sessionCombo;
    juce::Label systemsLabel;
    std::vector<std::unique_ptr<juce::ToggleButton>> systemToggles;
    juce::Label snapshotsLabel;
    std::vector<std::unique_ptr<juce::ToggleButton>> snapshotToggles;
    std::vector<juce::String> snapshotNames;
    std::vector<juce::String> snapshotSystemNames;
    std::vector<std::uint64_t> snapshotIds;

    // 含めるセクション
    struct SectionRow
    {
        juce::ToggleButton* enabledToggle = nullptr;
        juce::TextButton* upButton = nullptr;
        juce::TextButton* downButton = nullptr;
        juce::ToggleButton* phaseToggle = nullptr;
        juce::ToggleButton* coherenceToggle = nullptr;
        eeq::core::report_v2::SectionKind kind;
        int configIndex = -1; // config.sections 内のインデックス
    };
    std::vector<SectionRow> sectionRows;
    juce::Label sectionsLabel;

    // 出力オプション
    juce::ComboBox formatCombo;
    juce::ComboBox orientationCombo;
    juce::ToggleButton fitOnePageToggle;
    juce::ComboBox themeCombo;
    juce::TextEditor footerMemoEditor;

    // 右カラム
    std::unique_ptr<juce::Viewport> rightViewport;
    std::unique_ptr<PreviewCanvas> previewCanvas;

    // ページ切替バー
    juce::TextButton prevPageButton;
    juce::Label pageLabel;
    juce::TextButton nextPageButton;

    // アクションバー
    juce::Label statusLabel;
    juce::TextButton cancelButton;
    juce::TextButton exportButton;
    juce::TextButton revealButton;

    // 描画用データ
    std::unique_ptr<eeq::core::report_v2::ReportDocument> currentDoc;
    std::unique_ptr<eeq::core::report_v2::LayoutResult> currentLayout;
    std::unique_ptr<ReportRenderer> currentRenderer;

    // 非同期書き出し用
    juce::Component::SafePointer<ReportDialogComponent> safeThis;
    std::unique_ptr<juce::FileChooser> fileChooser;

    // 設定キー
    static constexpr const char* kConfigKey = "reportConfigJson";

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReportDialogComponent)
};

} // namespace eeq::ui::report_v2