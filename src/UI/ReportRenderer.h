#pragma once

#include "Core/ReportModel.h"
#include "Core/ReportLayout.h"
#include "Core/JuceModules.h"

#include <vector>
#include <string>
#include <optional>

namespace eeq::ui::report_v2
{

// ---- パレット ----

/** ReportTheme に応じた描画色セット */
struct RenderPalette
{
    juce::Colour bg;           // 背景
    juce::Colour card;         // カード/パネル
    juce::Colour border;       // 枠線
    juce::Colour text;         // 主文字
    juce::Colour textMuted;    // 補助文字
    juce::Colour accent;       // 強調
    juce::Colour warning;      // 警告
    juce::Colour danger;       // 危険

    static RenderPalette forTheme (eeq::core::report_v2::ReportTheme theme);
};

// ---- 描画層 ----

/**
 * レポート全体を純 JUCE Graphics で描画するレンダラ。
 * プレビュー UI と PDF/PNG 出力で完全に同じ結果（WYSIWYG）を生成する。
 * 座標系は A4 ポイント（1pt = 1/72 inch）、原点はページ左上。
 * paintPage() に渡される targetBounds に合わせてスケーリング＋平行移動を適用する。
 */
class ReportRenderer
{
public:
    /**
     * コンストラクタ
     * @param doc  レポート描画用の完成データ（collectReportData の戻り値）
     * @param cfg  レポート設定（テーマ・向き・有効セクションなど）
     * @param layout  改ページレイアウト結果（computeLayout の戻り値）
     */
    ReportRenderer (const eeq::core::report_v2::ReportDocument& doc,
                    const eeq::core::report_v2::ReportConfig& cfg,
                    const eeq::core::report_v2::LayoutResult& layout);

    /** 総ページ数 */
    int getPageCount() const noexcept;

    /** 用紙サイズ（ポイント） */
    juce::Rectangle<float> getPageSizePt() const noexcept;

    /**
     * 指定ページを描画する。
     * @param g              描画先 Graphics
     * @param pageIndex      0-origin ページ番号
     * @param targetBounds   描画領域（ポイント単位またはピクセル単位）。
     *                       幅・高さの比率でスケーリングし、A4 ポイント座標系で全要素を描画。
     */
    void paintPage (juce::Graphics& g, int pageIndex, juce::Rectangle<float> targetBounds) const;

private:
    // ---- 保持データ ----
    const eeq::core::report_v2::ReportDocument& doc_;
    const eeq::core::report_v2::ReportConfig& cfg_;
    const eeq::core::report_v2::LayoutResult& layout_;
    RenderPalette palette_;

    // ---- 定数 ----
    static constexpr float kHeaderHeightPt = eeq::core::report_v2::HEADER_HEIGHT_PT;
    static constexpr float kFooterHeightPt = eeq::core::report_v2::FOOTER_NOTES_HEIGHT_PT;
    static constexpr float kMarginPt = 34.0f;

    // ---- 内部ヘルパ ----

    // 座標変換
    void setupTransform (juce::Graphics& g, juce::Rectangle<float> targetBounds) const;

    // ページ共通部品
    void drawHeader (juce::Graphics& g, int pageIndex, juce::Rectangle<float> pageBounds) const;
    void drawFooter (juce::Graphics& g, int pageIndex, juce::Rectangle<float> pageBounds) const;

    // 7 セクション描画
    void drawVenueInfo (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const;
    void drawSystemsAndEq (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const;
    void drawTransferCurves (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const;
    void drawDelayAndAlignment (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const;
    void drawMultiPointHeatmap (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const;
    void drawReverbSummary (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const;
    void drawLiveSplSummary (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const;

    // 共通描画ユーティリティ
    void drawCard (juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& title = {}) const;
    void drawTableHeader (juce::Graphics& g, juce::Rectangle<float> bounds,
                          const juce::StringArray& columns, const std::vector<float>& colWidths) const;
    void drawTableRow (juce::Graphics& g, juce::Rectangle<float> bounds,
                       const juce::StringArray& cells, const std::vector<float>& colWidths,
                       bool isEvenRow, bool highlight = false) const;
    void drawSectionTitle (juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& title) const;
    void drawEmptyState (juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& message) const;

    // グラフ描画ユーティリティ
    void drawLogFreqAxis (juce::Graphics& g, juce::Rectangle<float> area,
                          double minFreq, double maxFreq, bool drawLabels) const;
    void drawLinearAxis (juce::Graphics& g, juce::Rectangle<float> area,
                         double minVal, double maxVal, bool vertical, int numTicks) const;

    // 色ユーティリティ
    juce::Colour getDeviationColour (double deviationDb) const;
    juce::Colour getSystemColour (const juce::String& systemName) const;
};

} // namespace eeq::ui::report_v2