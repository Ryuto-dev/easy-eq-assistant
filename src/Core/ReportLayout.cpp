#include "Core/ReportLayout.h"

#include <algorithm>
#include <cmath>

namespace eeq::core::report_v2
{

// ---- 内部ヘルパー ----

/** 有効なセクションのみを順序保持で抽出 */
static std::vector<SectionKind> getEnabledSections (const ReportConfig& config)
{
    std::vector<SectionKind> result;
    for (const auto& s : config.sections)
    {
        if (s.enabled)
            result.push_back (s.kind);
    }
    return result;
}

/** コンテンツ領域の高さを計算 */
static float computeContentHeightPt (const ReportConfig& config)
{
    const float pageHeight = (config.orientation == PaperOrientation::portrait)
                             ? A4_PORTRAIT_HEIGHT_PT : A4_LANDSCAPE_HEIGHT_PT;
    return pageHeight - 2.0f * DEFAULT_MARGIN_PT - HEADER_HEIGHT_PT - FOOTER_NOTES_HEIGHT_PT;
}

/** コンテンツ領域の幅を計算 */
static float computeContentWidthPt (const ReportConfig& config)
{
    const float pageWidth = (config.orientation == PaperOrientation::portrait)
                            ? A4_PORTRAIT_WIDTH_PT : A4_LANDSCAPE_WIDTH_PT;
    return pageWidth - 2.0f * DEFAULT_MARGIN_PT;
}

// ---- セクション高さ推定 ----

float estimateSectionHeightPt (SectionKind kind, const ReportDocument& doc, float contentWidthPt)
{
    // 基本高さ（ヘッダ含む最小高さ）
    float baseHeight = 30.0f; // セクションタイトル分の余白

    switch (kind)
    {
        case SectionKind::venueInfo:
        {
            // 会場名、日時、備考、環境条件、部屋寸法
            float h = baseHeight + 60.0f; // 基本情報
            if (doc.notes.isNotEmpty()) h += 20.0f;
            if (doc.equipment.isNotEmpty()) h += 20.0f;
            if (doc.roomWidthM > 0 || doc.roomDepthM > 0 || doc.roomHeightM > 0) h += 25.0f;
            return std::max (h, 80.0f);
        }

        case SectionKind::systemsAndEq:
        {
            // 上下カード余白 (36) + タイトル (16) + ヘッダ (20) + 余白 (8) = 80 pt に各行と EQ 表を足す
            float h = 80.0f + 22.0f * (float) std::max<size_t> (1, doc.systems.size());
            for (const auto& sys : doc.systems)
            {
                if (sys.eqSet && ! sys.eqBands.empty())
                    h += 42.0f + 22.0f * (float) std::min (8, (int) sys.eqBands.size());
                if (sys.geqSet && sys.geqSettings.hasActiveBands())
                    h += 76.0f;
            }
            return std::max (h, 102.0f);
        }

        case SectionKind::transferCurves:
        {
            // 周波数特性グラフ（マグニチュード＋位相＋コヒーレンス）
            const bool hasPhase = ! doc.curves.empty() && doc.curves[0].phasePoints.size() > 0;
            const bool hasCoherence = ! doc.curves.empty() && doc.curves[0].cohPoints.size() > 0;
            
            float h = baseHeight + 120.0f; // マグニチュードグラフ基本高さ
            if (hasPhase) h += 80.0f;       // 位相グラフ
            if (hasCoherence) h += 50.0f;   // コヒーレンスグラフ
            // 凡例スペース
            h += 10.0f * std::min (8, (int) doc.curves.size());
            return std::max (h, 150.0f);
        }

        case SectionKind::delayAndAlignment:
        {
            // 遅延表＋アライメント合成予測
            float h = baseHeight + 40.0f; // 遅延テーブル
            if (doc.systems.size() >= 2)
                h += 100.0f; // 合成予測グラフ
            return std::max (h, 80.0f);
        }

        case SectionKind::multiPointHeatmap:
        {
            // 多地点ヒートマップ（3D/平面図＋偏差テーブル）
            float h = baseHeight + 140.0f; // 図の基本高さ
            h += 15.0f * std::min (8, (int) doc.points.size()); // ポイント数に応じて
            return std::max (h, 160.0f);
        }

        case SectionKind::reverbSummary:
        {
            // 残響サマリー（T20/T30/EDT/STI）
            float h = baseHeight + 50.0f; // 概要テーブル
            if (! doc.reverbRecords.empty())
            {
                // 帯域ごとの値
                h += 15.0f * 9; // 8オクターブ＋広帯域
                // 減衰曲線プレビュー
                h += 60.0f;
            }
            return std::max (h, 100.0f);
        }

        case SectionKind::liveSplSummary:
        {
            // ライブ SPL サマリー（経過グラフ＋統計）
            float h = baseHeight + 80.0f; // 経過グラフ
            h += 40.0f; // 統計テーブル
            return std::max (h, 100.0f);
        }
    }

    return baseHeight;
}

// ---- レイアウト計算 ----

LayoutResult computeLayout (const ReportDocument& doc, const ReportConfig& config)
{
    LayoutResult result;
    result.pageWidthPt = (config.orientation == PaperOrientation::portrait)
                         ? A4_PORTRAIT_WIDTH_PT : A4_LANDSCAPE_WIDTH_PT;
    result.pageHeightPt = (config.orientation == PaperOrientation::portrait)
                          ? A4_PORTRAIT_HEIGHT_PT : A4_LANDSCAPE_HEIGHT_PT;
    result.marginPt = DEFAULT_MARGIN_PT;

    const float contentWidth = computeContentWidthPt (config);
    const float contentHeight = computeContentHeightPt (config);
    const auto enabledSections = getEnabledSections (config);

    // 有効セクションが 0 件でも空の 1 ページを返す
    if (enabledSections.empty())
    {
        PageLayout page;
        page.pageIndex = 0;
        result.pages.push_back (page);
        return result;
    }

    // 各セクションの高さを計算
    struct SectionHeight
    {
        SectionKind kind;
        float heightPt;
    };

    std::vector<SectionHeight> sectionHeights;
    float totalHeight = 0.0f;
    float maxSingleHeight = 0.0f;

    for (const auto& kind : enabledSections)
    {
        const float h = estimateSectionHeightPt (kind, doc, contentWidth);
        sectionHeights.push_back ({ kind, h });
        totalHeight += h;
        maxSingleHeight = std::max (maxSingleHeight, h);
    }

    // fitOnePage == true の場合: 1 ページに収める（比例縮小）
    if (config.fitOnePage)
    {
        PageLayout page;
        page.pageIndex = 0;

        float yPos = 0.0f;

        // 比例係数を計算
        float scale = 1.0f;
        if (totalHeight > contentHeight)
        {
            // 最小高さ下限を考慮した縮小
            float minTotalHeight = 0.0f;
            for (const auto& sh : sectionHeights)
                minTotalHeight += std::min (sh.heightPt, 40.0f); // 最小40pt保証
            
            if (contentHeight > minTotalHeight)
                scale = contentHeight / totalHeight;
            else
                scale = 1.0f; // どうしても収まらない場合は縮小せず（2ページ目へ送られる可能性）
        }

        // 配置
        for (const auto& sh : sectionHeights)
        {
            float scaledHeight = sh.heightPt * scale;
            
            // コンテンツ領域内に収まるようクランプ
            if (yPos + scaledHeight > contentHeight)
            {
                // 収まらない場合は残りスペースに収める（最小高さ保証）
                scaledHeight = std::max (contentHeight - yPos, 40.0f);
            }

            SectionPlacement placement;
            placement.kind = sh.kind;
            placement.boundsPt = juce::Rectangle<float> (
                DEFAULT_MARGIN_PT,
                DEFAULT_MARGIN_PT + HEADER_HEIGHT_PT + yPos,
                contentWidth,
                scaledHeight
            );
            page.items.push_back (placement);
            yPos += scaledHeight;

            if (yPos >= contentHeight)
                break;
        }

        result.pages.push_back (page);
    }
    else
    {
        // fitOnePage == false: 自然な改ページ
        PageLayout currentPage;
        currentPage.pageIndex = 0;
        float yPos = 0.0f;
        int pageIndex = 0;

        for (const auto& sh : sectionHeights)
        {
            float h = sh.heightPt;

            // 次のセクションが現在のページに収まるかチェック
            if (yPos + h > contentHeight && yPos > 0.0f)
            {
                // 改ページ
                result.pages.push_back (currentPage);
                pageIndex++;
                currentPage = PageLayout();
                currentPage.pageIndex = pageIndex;
                yPos = 0.0f;
            }

            SectionPlacement placement;
            placement.kind = sh.kind;
            placement.boundsPt = juce::Rectangle<float> (
                DEFAULT_MARGIN_PT,
                DEFAULT_MARGIN_PT + HEADER_HEIGHT_PT + yPos,
                contentWidth,
                h
            );
            currentPage.items.push_back (placement);
            yPos += h;
        }

        // 最後のページを追加
        if (! currentPage.items.empty() || result.pages.empty())
        {
            result.pages.push_back (currentPage);
        }
    }

    return result;
}

} // namespace eeq::core::report_v2