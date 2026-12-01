#pragma once

#include "Core/ReportModel.h"

#include <vector>
#include <limits>

namespace eeq::core::report_v2
{

// ---- レイアウト構造体 ----

/** セクションの配置矩形（ポイント単位: 1pt = 1/72 inch） */
struct SectionPlacement
{
    SectionKind kind = SectionKind::venueInfo;
    juce::Rectangle<float> boundsPt;
};

/** 1 ページ分のレイアウト */
struct PageLayout
{
    int pageIndex = 0;
    std::vector<SectionPlacement> items;
};

/** レイアウト計算結果 */
struct LayoutResult
{
    float pageWidthPt = 595.28f;   // A4 Portrait 幅
    float pageHeightPt = 841.89f;  // A4 Portrait 高さ
    float marginPt = 34.0f;        // 余白
    std::vector<PageLayout> pages;
};

// ---- 定数 ----

inline constexpr float A4_PORTRAIT_WIDTH_PT  = 595.28f;
inline constexpr float A4_PORTRAIT_HEIGHT_PT = 841.89f;
inline constexpr float A4_LANDSCAPE_WIDTH_PT  = 841.89f;
inline constexpr float A4_LANDSCAPE_HEIGHT_PT = 595.28f;
inline constexpr float DEFAULT_MARGIN_PT = 34.0f;
inline constexpr float HEADER_HEIGHT_PT = 46.0f;
inline constexpr float FOOTER_NOTES_HEIGHT_PT = 34.0f;

// ---- 公開関数 ----

/** セクション種別ごとの推定必要高さ（ポイント）を返す */
float estimateSectionHeightPt (SectionKind kind, const ReportDocument& doc, float contentWidthPt);

/** レポート全体の改ページレイアウトを計算する */
LayoutResult computeLayout (const ReportDocument& doc, const ReportConfig& config);

} // namespace eeq::core::report_v2