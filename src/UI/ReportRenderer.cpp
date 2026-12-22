#include "UI/ReportRenderer.h"
#include "Core/Idw.h"
#include "Core/RoomReport.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace eeq::ui::report_v2
{

// ---- RenderPalette ----

RenderPalette RenderPalette::forTheme (eeq::core::report_v2::ReportTheme theme)
{
    if (theme == eeq::core::report_v2::ReportTheme::lightPrint)
    {
        return RenderPalette
        {
            juce::Colour (0xFFFFFFFF), // bg
            juce::Colour (0xFFF8FAFC), // card
            juce::Colour (0xFFCBD5E1), // border
            juce::Colour (0xFF0F172A), // text
            juce::Colour (0xFF475569), // textMuted
            juce::Colour (0xFF0369A1), // accent
            juce::Colour (0xFFB45309), // warning
            juce::Colour (0xFFB91C1C)  // danger
        };
    }
    else
    {
        return RenderPalette
        {
            juce::Colour (0xFF0F172A), // bg
            juce::Colour (0xFF1E293B), // card
            juce::Colour (0xFF334155), // border
            juce::Colour (0xFFF1F5F9), // text
            juce::Colour (0xFF94A3B8), // textMuted
            juce::Colour (0xFF38BDF8), // accent
            juce::Colour (0xFFFBBF24), // warning
            juce::Colour (0xFFF87171)  // danger
        };
    }
}

// ---- ReportRenderer ----

ReportRenderer::ReportRenderer (const eeq::core::report_v2::ReportDocument& doc,
                                const eeq::core::report_v2::ReportConfig& cfg,
                                const eeq::core::report_v2::LayoutResult& layout)
    : doc_ (doc)
    , cfg_ (cfg)
    , layout_ (layout)
    , palette_ (RenderPalette::forTheme (cfg.theme))
{
}

int ReportRenderer::getPageCount() const noexcept
{
    return static_cast<int> (layout_.pages.size());
}

juce::Rectangle<float> ReportRenderer::getPageSizePt() const noexcept
{
    return juce::Rectangle<float> (layout_.pageWidthPt, layout_.pageHeightPt);
}

void ReportRenderer::paintPage (juce::Graphics& g, int pageIndex, juce::Rectangle<float> targetBounds) const
{
    if (pageIndex < 0 || pageIndex >= static_cast<int> (layout_.pages.size()))
        return;

    const auto& page = layout_.pages[pageIndex];
    const auto pageWidthPt = layout_.pageWidthPt;
    const auto pageHeightPt = layout_.pageHeightPt;

    // Save state
    g.saveState();

    // Setup transform: scale from A4 points to targetBounds
    setupTransform (g, targetBounds);

    // Clip to page bounds
    g.reduceClipRegion (juce::Rectangle<float> (0.0f, 0.0f, pageWidthPt, pageHeightPt).toNearestInt());

    // Background
    g.fillAll (palette_.bg);

    // Header
    drawHeader (g, pageIndex, juce::Rectangle<float> (0.0f, 0.0f, pageWidthPt, pageHeightPt));

    // Footer
    drawFooter (g, pageIndex, juce::Rectangle<float> (0.0f, 0.0f, pageWidthPt, pageHeightPt));

    // Content area
    const auto contentTop = kHeaderHeightPt;
    const auto contentBottom = pageHeightPt - kFooterHeightPt;
    const auto contentHeight = contentBottom - contentTop;

    // Draw each section
    for (const auto& sp : page.items)
    {
        g.saveState();
        g.reduceClipRegion (sp.boundsPt.toNearestInt());

        switch (sp.kind)
        {
            case eeq::core::report_v2::SectionKind::venueInfo:
                drawVenueInfo (g, sp);
                break;
            case eeq::core::report_v2::SectionKind::systemsAndEq:
                drawSystemsAndEq (g, sp);
                break;
            case eeq::core::report_v2::SectionKind::transferCurves:
                drawTransferCurves (g, sp);
                break;
            case eeq::core::report_v2::SectionKind::delayAndAlignment:
                drawDelayAndAlignment (g, sp);
                break;
            case eeq::core::report_v2::SectionKind::multiPointHeatmap:
                drawMultiPointHeatmap (g, sp);
                break;
            case eeq::core::report_v2::SectionKind::reverbSummary:
                drawReverbSummary (g, sp);
                break;
            case eeq::core::report_v2::SectionKind::liveSplSummary:
                drawLiveSplSummary (g, sp);
                break;
            default:
                break;
        }

        g.restoreState();
    }

    g.restoreState();
}

// ---- 座標変換 ----

void ReportRenderer::setupTransform (juce::Graphics& g, juce::Rectangle<float> targetBounds) const
{
    const auto pageWidthPt = layout_.pageWidthPt;
    const auto pageHeightPt = layout_.pageHeightPt;

    const auto scaleX = targetBounds.getWidth() / pageWidthPt;
    const auto scaleY = targetBounds.getHeight() / pageHeightPt;
    const auto scale = std::min (scaleX, scaleY);

    const auto offsetX = targetBounds.getX() + (targetBounds.getWidth() - pageWidthPt * scale) * 0.5f;
    const auto offsetY = targetBounds.getY() + (targetBounds.getHeight() - pageHeightPt * scale) * 0.5f;

    g.addTransform (juce::AffineTransform::translation (offsetX, offsetY).scaled (scale, scale));
}

// ---- ページ共通部品 ----

void ReportRenderer::drawHeader (juce::Graphics& g, int pageIndex, juce::Rectangle<float> pageBounds) const
{
    const auto headerRect = juce::Rectangle<float> (0.0f, 0.0f, pageBounds.getWidth(), kHeaderHeightPt);

    // Header background
    g.setColour (palette_.card);
    g.fillRect (headerRect);

    // Header border bottom
    g.setColour (palette_.border);
    g.drawHorizontalLine (static_cast<int> (kHeaderHeightPt), 0.0f, pageBounds.getWidth());

    // Title
    g.setColour (palette_.text);
    g.setFont (juce::Font (juce::FontOptions (14.0f, juce::Font::bold)));
    g.drawText (juce::String (u8"Easy EQ Assistant \u2014 PA 調整レポート"),
                headerRect.reduced (12.0f, 4.0f).withTrimmedRight (200.0f),
                juce::Justification::centredLeft);

    // Venue info (right side)
    g.setColour (palette_.textMuted);
    g.setFont (juce::Font (juce::FontOptions (9.0f)));

    const auto venueInfo = juce::String (doc_.venueName)
                           + juce::String (u8"  \u00B7  ")
                           + doc_.venueDate.toString (true, true)
                           + (doc_.temperatureC != 0.0 ? (juce::String (u8"  \u00B7  ") + juce::String (doc_.temperatureC, 1) + juce::String (u8"\u00B0C")) : juce::String())
                           + (doc_.humidityPercent > 0.0 ? (juce::String (u8"  \u00B7  ") + juce::String (doc_.humidityPercent, 0) + juce::String (u8"%")) : juce::String())
                           + (doc_.subCrossoverHz > 0.0
                                  ? (juce::String (u8"  \u00B7  XO: ")
                                     + (doc_.subCrossoverHz < 1000.0
                                            ? juce::String (juce::roundToInt (doc_.subCrossoverHz)) + juce::String (u8" Hz")
                                            : juce::String (doc_.subCrossoverHz / 1000.0, 1) + juce::String (u8" kHz")))
                                  : juce::String());

    g.drawText (venueInfo,
                headerRect.reduced (12.0f, 4.0f).withTrimmedLeft (headerRect.getWidth() - 280.0f).withTrimmedRight (68.0f),
                juce::Justification::centredRight);

    // Page number
    g.setColour (palette_.text);
    g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
    const auto pageNumStr = juce::String (pageIndex + 1) + juce::String (u8" / ") + juce::String (getPageCount());
    g.drawText (pageNumStr,
                headerRect.reduced (12.0f, 4.0f).withTrimmedLeft (headerRect.getWidth() - 80.0f).withTrimmedRight (12.0f),
                juce::Justification::centredRight);
}

void ReportRenderer::drawFooter (juce::Graphics& g, int pageIndex, juce::Rectangle<float> pageBounds) const
{
    const auto footerRect = juce::Rectangle<float> (0.0f, pageBounds.getHeight() - kFooterHeightPt, pageBounds.getWidth(), kFooterHeightPt);

    // Footer border top
    g.setColour (palette_.border);
    g.drawHorizontalLine (static_cast<int> (pageBounds.getHeight() - kFooterHeightPt), 0.0f, pageBounds.getWidth());

    // Notices (left side, wrapped)
    if (!doc_.notices.isEmpty())
    {
        g.setColour (palette_.textMuted);
        g.setFont (juce::Font (juce::FontOptions (7.5f)));

        juce::String noticeText;
        for (int i = 0; i < doc_.notices.size(); ++i)
        {
            if (i > 0) noticeText += juce::String (u8"  |  ");
            noticeText += doc_.notices[i];
        }

        juce::AttributedString attrNotice;
        attrNotice.setText (noticeText);
        attrNotice.setFont (juce::Font (juce::FontOptions (7.5f)));
        juce::TextLayout layout;
        layout.createLayout (attrNotice, footerRect.getWidth() * 0.65f);
        layout.draw (g, footerRect.reduced (12.0f, 3.0f).withHeight (kFooterHeightPt - 6.0f));
    }

    // Footer memo + generated time (right side)
    g.setColour (palette_.textMuted);
    g.setFont (juce::Font (juce::FontOptions (7.5f)));

    const auto genTimeStr = doc_.generatedAt.toString (true, true, true, true);
    const auto footerRight = (doc_.footerMemo.isNotEmpty() ? (doc_.footerMemo + juce::String (u8"  \u00B7  ")) : juce::String()) + genTimeStr;

    g.drawText (footerRight,
                footerRect.reduced (12.0f, 3.0f).withTrimmedLeft (footerRect.getWidth() * 0.65f).withHeight (kFooterHeightPt - 6.0f),
                juce::Justification::centredRight);
}

// ---- 7 セクション描画 ----

void ReportRenderer::drawVenueInfo (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const
{
    drawCard (g, sp.boundsPt, juce::String (u8"会場情報"));

    const auto contentRect = sp.boundsPt.reduced (10.0f, 18.0f);
    g.setColour (palette_.text);
    g.setFont (juce::Font (juce::FontOptions (9.0f)));

    juce::StringArray lines;
    lines.add (juce::String (u8"会場名: ") + doc_.venueName);
    lines.add (juce::String (u8"日付: ") + doc_.venueDate.toString (true, true));
    lines.add (juce::String (u8"温度: ") + (doc_.temperatureC != 0.0 ? juce::String (doc_.temperatureC, 1) + juce::String (u8"\u00B0C") : juce::String (u8"未入力")));
    lines.add (juce::String (u8"湿度: ") + (doc_.humidityPercent > 0.0 ? juce::String (doc_.humidityPercent, 0) + juce::String (u8"%") : juce::String (u8"未入力")));

    if (doc_.roomWidthM > 0.0 || doc_.roomDepthM > 0.0 || doc_.roomHeightM > 0.0)
    {
        lines.add (juce::String (u8"部屋寸法: ") + juce::String (doc_.roomWidthM, 1) + juce::String (u8" \u00D7 ") + juce::String (doc_.roomDepthM, 1) + juce::String (u8" \u00D7 ") + juce::String (doc_.roomHeightM, 1) + juce::String (u8" m (幅\u00D7奥行\u00D7高さ)"));
    }

    if (doc_.equipment.isNotEmpty())
        lines.add (juce::String (u8"機材: ") + doc_.equipment);

    if (doc_.notes.isNotEmpty())
        lines.add (juce::String (u8"メモ: ") + doc_.notes);

    const auto lineHeight = 14.0f;
    for (int i = 0; i < lines.size(); ++i)
    {
        const auto y = contentRect.getY() + i * lineHeight;
        if (y + lineHeight > contentRect.getBottom()) break;
        g.drawText (lines[i],
                    juce::Rectangle<float> (contentRect.getX(), y, contentRect.getWidth(), lineHeight),
                    juce::Justification::centredLeft);
    }
}

void ReportRenderer::drawSystemsAndEq (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const
{
    if (doc_.systems.empty())
    {
        drawEmptyState (g, sp.boundsPt, juce::String (u8"系統データなし"));
        return;
    }

    drawCard (g, sp.boundsPt, juce::String (u8"系統と EQ"));

    auto contentRect = sp.boundsPt.reduced (10.0f, 18.0f);

    // System table
    const auto sysColWidths = std::vector<float> { 80.0f, 20.0f, 40.0f, 55.0f, 40.0f, 50.0f, 60.0f };
    juce::StringArray sysHeaders;
    sysHeaders.add (juce::String (u8"系統名"));
    sysHeaders.add (juce::String (u8"色"));
    sysHeaders.add (juce::String (u8"ch"));
    sysHeaders.add (juce::String (u8"ディレイ"));
    sysHeaders.add (juce::String (u8"極性"));
    sysHeaders.add (juce::String (u8"EQ"));
    sysHeaders.add (juce::String (u8"入力済"));

    drawSectionTitle (g, contentRect.removeFromTop (16.0f), juce::String (u8"系統一覧"));
    drawTableHeader (g, contentRect.removeFromTop (20.0f), sysHeaders, sysColWidths);

    auto rowHeight = 22.0f;
    for (size_t i = 0; i < doc_.systems.size(); ++i)
    {
        if (contentRect.getHeight() < rowHeight) break;

        const auto& sys = doc_.systems[i];
        const auto rowRect = contentRect.removeFromTop (rowHeight);

        juce::StringArray cells;
        cells.add (sys.name);
        cells.add (juce::String (u8"")); // colour chip
        cells.add (juce::String (sys.outputChannel + 1)); // 1-based
        cells.add (sys.delaySet ? (juce::String (sys.delayMs, 1) + juce::String (u8" ms")) : juce::String (u8"-"));
        cells.add (sys.polaritySet ? (sys.invertPolarity ? juce::String (u8"反転") : juce::String (u8"正常")) : juce::String (u8"-"));
        {
            const bool hasPeq = sys.eqSet && ! sys.eqBands.empty();
            const bool hasGeq = sys.geqSet && sys.geqSettings.hasActiveBands();
            juce::String eqCell = juce::String (u8"-");
            if (hasPeq && hasGeq)
                eqCell = "PEQ " + juce::String ((int) sys.eqBands.size())
                       + " + GEQ " + juce::String (sys.geqSettings.activeBandCount());
            else if (hasGeq)
                eqCell = "GEQ " + juce::String (sys.geqSettings.activeBandCount());
            else if (hasPeq)
                eqCell = "PEQ " + juce::String ((int) sys.eqBands.size());
            else if (sys.eqSet)
                eqCell = juce::String (u8"フラット");
            cells.add (eqCell);
        }
        cells.add (sys.entered ? juce::String (u8"\u2713") : juce::String (u8""));

        drawTableRow (g, rowRect, cells, sysColWidths, i % 2 == 0);

        // Colour chip (2nd column)
        auto chipArea = rowRect;
        chipArea.removeFromLeft (sysColWidths[0]); // skip column 0
        auto chipRect = chipArea.removeFromLeft (sysColWidths[1]).reduced (4.0f, 4.0f);
        g.setColour (sys.colour);
        g.fillRoundedRectangle (chipRect, 3.0f);
    }

    // EQ tables for each system
    if (contentRect.getHeight() > 30.0f)
    {
        contentRect.removeFromTop (8.0f); // spacing

        for (size_t sysIdx = 0; sysIdx < doc_.systems.size(); ++sysIdx)
        {
            const auto& sys = doc_.systems[sysIdx];
            const bool hasPeq = sys.eqSet && ! sys.eqBands.empty();
            const bool hasGeq = sys.geqSet && sys.geqSettings.hasActiveBands();
            if (! hasPeq && ! hasGeq)
                continue;

            if (contentRect.getHeight() < 56.0f) break;

            if (hasPeq)
            {
                drawSectionTitle (g, contentRect.removeFromTop (16.0f), juce::String (u8"EQ: ") + sys.name);

                const auto eqColWidths = std::vector<float> { 60.0f, 80.0f, 70.0f, 70.0f, 60.0f };
                juce::StringArray eqHeaders;
                eqHeaders.add (juce::String (u8"有効"));
                eqHeaders.add (juce::String (u8"種別"));
                eqHeaders.add (juce::String (u8"周波数"));
                eqHeaders.add (juce::String (u8"ゲイン"));
                eqHeaders.add (juce::String (u8"Q"));
                drawTableHeader (g, contentRect.removeFromTop (18.0f), eqHeaders, eqColWidths);

                for (size_t b = 0; b < sys.eqBands.size(); ++b)
                {
                    if (contentRect.getHeight() < rowHeight) break;

                    const auto& band = sys.eqBands[b];
                    const auto rowRect = contentRect.removeFromTop (rowHeight);

                    // Local lambda to convert Band::Type to string
                    auto bandTypeToString = [] (eeq::dsp::peq::Band::Type t) -> juce::String
                    {
                        switch (t)
                        {
                            case eeq::dsp::peq::Band::Type::bell:      return juce::String (u8"ベル");
                            case eeq::dsp::peq::Band::Type::lowShelf:  return juce::String (u8"ロウシェルフ");
                            case eeq::dsp::peq::Band::Type::highShelf: return juce::String (u8"ハイシェルフ");
                            case eeq::dsp::peq::Band::Type::lowPass:   return juce::String (u8"ロウパス");
                            case eeq::dsp::peq::Band::Type::highPass:  return juce::String (u8"ハイパス");
                            default: return juce::String (u8"不明");
                        }
                    };

                    juce::StringArray eqCells;
                    eqCells.add (band.enabled ? juce::String (u8"\u2713") : juce::String (u8""));
                    eqCells.add (bandTypeToString (band.type));
                    eqCells.add (juce::String (band.frequency, 1) + juce::String (u8" Hz"));
                    eqCells.add (juce::String (band.gainDb, 1) + juce::String (u8" dB"));
                    eqCells.add (juce::String (band.q, 2));

                    drawTableRow (g, rowRect, eqCells, eqColWidths, b % 2 == 0);
                }
            }

            if (hasGeq && contentRect.getHeight() >= 64.0f)
            {
                const char* topoName = sys.geqSettings.topology == eeq::dsp::geq::Topology::constantQ
                                           ? "Constant-Q" : "Proportional-Q";
                drawSectionTitle (g, contentRect.removeFromTop (16.0f),
                                  juce::String (u8"ミキサー GEQ (") + topoName + "): " + sys.name);

                auto strip = contentRect.removeFromTop (30.0f).reduced (8.0f, 2.0f);
                g.setColour (palette_.card);
                g.fillRect (strip);
                g.setColour (palette_.border);
                g.drawRect (strip, 0.5f);
                const float zeroY = strip.getCentreY();
                g.drawHorizontalLine ((int) std::round (zeroY), strip.getX(), strip.getRight());

                const float barSlot = strip.getWidth() / (float) eeq::dsp::geq::kBandCount;
                for (int bi = 0; bi < eeq::dsp::geq::kBandCount; ++bi)
                {
                    const double gain = std::clamp (sys.geqSettings.gainsDb[(size_t) bi], -12.0, 12.0);
                    if (std::abs (gain) < 0.05)
                        continue;
                    const float h = (float) (std::abs (gain) / 12.0) * (strip.getHeight() * 0.45f);
                    const float x = strip.getX() + barSlot * ((float) bi + 0.15f);
                    const float w = juce::jmax (2.0f, barSlot * 0.7f);
                    const float y = gain >= 0.0 ? zeroY - h : zeroY;
                    g.setColour (sys.colour.isTransparent() ? palette_.accent : sys.colour);
                    g.fillRect (x, y, w, std::max (1.5f, h));
                }

                juce::String listText;
                for (int bi = 0; bi < eeq::dsp::geq::kBandCount; ++bi)
                {
                    const double gain = sys.geqSettings.gainsDb[(size_t) bi];
                    if (std::abs (gain) < 0.05)
                        continue;
                    if (listText.isNotEmpty())
                        listText << "  ";
                    listText << eeq::dsp::geq::kLabels[(size_t) bi] << ":" << (gain >= 0.0 ? "+" : "")
                             << juce::String (gain, 1) << "dB";
                }
                g.setColour (palette_.text);
                g.setFont (juce::Font (juce::FontOptions (7.5f)));
                g.drawFittedText (listText, contentRect.removeFromTop (20.0f).reduced (8.0f, 0.0f).toNearestInt(),
                                  juce::Justification::centredLeft, 2);
            }

            if (sys.tuningNote.isNotEmpty() && contentRect.getHeight() > 14.0f)
            {
                g.setColour (palette_.textMuted);
                g.setFont (juce::Font (juce::FontOptions (8.0f, juce::Font::italic)));
                g.drawText (juce::String (u8"メモ: ") + sys.tuningNote,
                            contentRect.removeFromTop (14.0f).reduced (10.0f, 0.0f),
                            juce::Justification::centredLeft);
            }

            contentRect.removeFromTop (8.0f); // spacing between systems
        }
    }
}

void ReportRenderer::drawTransferCurves (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const
{
    if (doc_.curves.empty())
    {
        drawEmptyState (g, sp.boundsPt, juce::String (u8"曲線データなし"));
        return;
    }

    drawCard (g, sp.boundsPt, juce::String (u8"伝達関数 / 周波数特性"));

    auto contentRect = sp.boundsPt.reduced (10.0f, 18.0f);

    // Determine if we need phase/coherence from SectionConfig
    bool showPhase = false;
    bool showCoherence = true;
    for (const auto& sec : cfg_.sections)
    {
        if (sec.kind == eeq::core::report_v2::SectionKind::transferCurves)
        {
            showPhase = sec.includePhase;
            showCoherence = sec.includeCoherence;
            break;
        }
    }

    // Count graphs needed
    int numGraphs = 1; // magnitude always
    if (showCoherence) numGraphs++;
    if (showPhase) numGraphs++;

    const auto graphHeight = (contentRect.getHeight() - 16.0f * (numGraphs - 1)) / numGraphs;

    // ---- Magnitude Graph ----
    drawSectionTitle (g, contentRect.removeFromTop (16.0f), juce::String (u8"振幅特性 (|H| dB)"));

    auto magRect = contentRect.removeFromTop (graphHeight);
    drawLogFreqAxis (g, magRect, 20.0, 20000.0, true);

    // Auto-scale Y: center around 0 dB, range +/- 18 dB
    const auto magMin = -18.0;
    const auto magMax = 18.0;

    // Draw grid
    g.setColour (palette_.border.withAlpha (0.3f));
    for (int db = -18; db <= 18; db += 6)
    {
        const auto y = magRect.getY() + magRect.getHeight() * (1.0 - (db - magMin) / (magMax - magMin));
        g.drawHorizontalLine (static_cast<int> (y), magRect.getX(), magRect.getRight());
    }

    // Draw curves
    for (const auto& curve : doc_.curves)
    {
        if (curve.magPoints.empty()) continue;

        juce::Path path;
        bool first = true;

        for (const auto& pt : curve.magPoints)
        {
            const auto hz = pt.first;
            const auto db = pt.second;

            if (hz < 20.0 || hz > 20000.0) continue;

            const auto x = magRect.getX() + magRect.getWidth() * (std::log10 (hz / 20.0) / std::log10 (20000.0 / 20.0));
            const auto y = magRect.getY() + magRect.getHeight() * (1.0 - (db - magMin) / (magMax - magMin));

            if (first)
            {
                path.startNewSubPath (x, y);
                first = false;
            }
            else
            {
                path.lineTo (x, y);
            }
        }

        g.setColour (curve.colour.withAlpha (0.9f));
        g.strokePath (path, juce::PathStrokeType (1.5f));
    }

    contentRect.removeFromTop (8.0f); // spacing

    // ---- Coherence Graph ----
    if (showCoherence)
    {
        drawSectionTitle (g, contentRect.removeFromTop (16.0f), juce::String (u8"コヒーレンス (\u03B3\u00B2)"));

        auto cohRect = contentRect.removeFromTop (graphHeight);
        drawLogFreqAxis (g, cohRect, 20.0, 20000.0, true);

        g.setColour (palette_.border.withAlpha (0.3f));
        for (double v = 0.0; v <= 1.0; v += 0.2)
        {
            const auto y = cohRect.getY() + cohRect.getHeight() * (1.0 - v);
            g.drawHorizontalLine (static_cast<int> (y), cohRect.getX(), cohRect.getRight());
        }

        for (const auto& curve : doc_.curves)
        {
            if (curve.cohPoints.empty()) continue;

            juce::Path path;
            bool first = true;

            for (const auto& pt : curve.cohPoints)
            {
                const auto hz = pt.first;
                const auto val = pt.second;

                if (hz < 20.0 || hz > 20000.0) continue;

                const auto x = cohRect.getX() + cohRect.getWidth() * (std::log10 (hz / 20.0) / std::log10 (20000.0 / 20.0));
                const auto y = cohRect.getY() + cohRect.getHeight() * (1.0 - val);

                if (first)
                {
                    path.startNewSubPath (x, y);
                    first = false;
                }
                else
                {
                    path.lineTo (x, y);
                }
            }

            g.setColour (curve.colour.withAlpha (0.9f));
            g.strokePath (path, juce::PathStrokeType (1.5f));
        }

        contentRect.removeFromTop (8.0f);
    }

    // ---- Phase Graph ----
    if (showPhase)
    {
        drawSectionTitle (g, contentRect.removeFromTop (16.0f), juce::String (u8"位相 (\u00B1180\u00B0)"));

        auto phaseRect = contentRect.removeFromTop (graphHeight);
        drawLogFreqAxis (g, phaseRect, 20.0, 20000.0, true);

        g.setColour (palette_.border.withAlpha (0.3f));
        for (int deg = -180; deg <= 180; deg += 90)
        {
            const auto y = phaseRect.getY() + phaseRect.getHeight() * (1.0 - (deg + 180.0) / 360.0);
            g.drawHorizontalLine (static_cast<int> (y), phaseRect.getX(), phaseRect.getRight());
        }

        for (const auto& curve : doc_.curves)
        {
            if (curve.phasePoints.empty()) continue;

            juce::Path path;
            bool first = true;

            for (const auto& pt : curve.phasePoints)
            {
                const auto hz = pt.first;
                const auto deg = pt.second;

                if (hz < 20.0 || hz > 20000.0) continue;

                const auto x = phaseRect.getX() + phaseRect.getWidth() * (std::log10 (hz / 20.0) / std::log10 (20000.0 / 20.0));
                const auto y = phaseRect.getY() + phaseRect.getHeight() * (1.0 - (deg + 180.0) / 360.0);

                if (first)
                {
                    path.startNewSubPath (x, y);
                    first = false;
                }
                else
                {
                    path.lineTo (x, y);
                }
            }

            g.setColour (curve.colour.withAlpha (0.9f));
            g.strokePath (path, juce::PathStrokeType (1.5f));
        }
    }
}

void ReportRenderer::drawDelayAndAlignment (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const
{
    drawCard (g, sp.boundsPt, juce::String (u8"遅延とアライメント"));

    auto contentRect = sp.boundsPt.reduced (10.0f, 18.0f);

    // Delay table
    const auto delayColWidths = std::vector<float> { 100.0f, 70.0f, 70.0f, 60.0f, 80.0f, 100.0f };
    juce::StringArray delayHeaders;
    delayHeaders.add (juce::String (u8"系統名"));
    delayHeaders.add (juce::String (u8"ディレイ (ms)"));
    delayHeaders.add (juce::String (u8"距離 (m)"));
    delayHeaders.add (juce::String (u8"極性"));
    delayHeaders.add (juce::String (u8"到達差 (ms)"));
    delayHeaders.add (juce::String (u8"メモ"));

    drawSectionTitle (g, contentRect.removeFromTop (16.0f), juce::String (u8"系統ごとの遅延・極性"));
    drawTableHeader (g, contentRect.removeFromTop (20.0f), delayHeaders, delayColWidths);

    auto rowHeight = 22.0f;
    double refDelayMs = 0.0;
    bool hasRef = false;

    // Find reference (first system with delaySet)
    for (const auto& sys : doc_.systems)
    {
        if (sys.delaySet)
        {
            refDelayMs = sys.delayMs;
            hasRef = true;
            break;
        }
    }

    const double tempC = doc_.temperatureC != 0.0 ? doc_.temperatureC : 20.0;
    const double speedMetresPerMs = (331.3 + 0.606 * tempC) / 1000.0;

    for (size_t i = 0; i < doc_.systems.size(); ++i)
    {
        if (contentRect.getHeight() < rowHeight) break;

        const auto& sys = doc_.systems[i];
        const auto rowRect = contentRect.removeFromTop (rowHeight);

        juce::StringArray cells;
        cells.add (sys.name);
        cells.add (sys.delaySet ? juce::String (sys.delayMs, 1) : juce::String (u8"-"));
        cells.add (sys.delaySet ? juce::String (sys.delayMs * speedMetresPerMs, 2) : juce::String (u8"-"));
        cells.add (sys.polaritySet ? (sys.invertPolarity ? juce::String (u8"反転") : juce::String (u8"正常")) : juce::String (u8"-"));
        cells.add (sys.delaySet && hasRef ? juce::String (sys.delayMs - refDelayMs, 1) : juce::String (u8"-"));
        cells.add (sys.tuningNote.isNotEmpty() ? sys.tuningNote : juce::String (u8""));

        drawTableRow (g, rowRect, cells, delayColWidths, i % 2 == 0);
    }

    // Crossover note
    if (doc_.subCrossoverHz > 0.0 && contentRect.getHeight() > 20.0f)
    {
        contentRect.removeFromTop (8.0f);
        g.setColour (palette_.textMuted);
        g.setFont (juce::Font (juce::FontOptions (8.5f)));
        const auto xoText = doc_.subCrossoverHz < 1000.0
                                ? juce::String (juce::roundToInt (doc_.subCrossoverHz)) + juce::String (u8" Hz")
                                : juce::String (doc_.subCrossoverHz / 1000.0, 1) + juce::String (u8" kHz");
        g.drawText (juce::String (u8"クロスオーバー周波数: ") + xoText,
                    contentRect.removeFromTop (16.0f).reduced (10.0f, 0.0f),
                    juce::Justification::centredLeft);
    }
}

void ReportRenderer::drawMultiPointHeatmap (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const
{
    drawCard (g, sp.boundsPt, juce::String (u8"多地点ヒートマップ"));

    auto contentRect = sp.boundsPt.reduced (10.0f, 18.0f);

    // Check if we have position data and room dimensions
    int pointsWithPos = 0;
    for (const auto& pt : doc_.points)
    {
        if (pt.hasPosition) pointsWithPos++;
    }

    const bool hasRoomDims = doc_.roomWidthM > 0.0 && doc_.roomDepthM > 0.0;

    if (pointsWithPos < 2 || !hasRoomDims)
    {
        drawEmptyState (g, contentRect, juce::String (u8"多地点データなし（座標付きポイントが2点以上、かつ部屋寸法が必要です）"));
        return;
    }

    // Split area: heatmap on left, table on right
    const auto heatmapWidth = contentRect.getWidth() * 0.55f;

    auto heatmapRect = contentRect.removeFromLeft (heatmapWidth);
    contentRect.removeFromLeft (10.0f); // gap
    auto tableRect = contentRect;

    // ---- Heatmap ----
    drawSectionTitle (g, heatmapRect.removeFromTop (16.0f), juce::String (u8"1 kHz 偏差ヒートマップ"));

    // Collect samples for IDW (1 kHz deviation: octaveBandsHz = {63, 125, 250, 500, 1000, 2000, 4000, 8000})
    std::vector<eeq::core::idw::Sample> samples;
    for (const auto& pt : doc_.points)
    {
        if (!pt.hasPosition || pt.bandDeviationDb.size() <= 4) continue; // 1 kHz is index 4
        const auto dev = pt.bandDeviationDb[4];
        if (std::isfinite (dev))
            samples.push_back ({ pt.x, pt.y, dev });
    }

    if (!samples.empty())
    {
        // Room bounds
        const auto grid = eeq::core::idw::makeGrid (samples,
                                                    0.0, 0.0,
                                                    doc_.roomWidthM, doc_.roomDepthM,
                                                    80, 60);

        // Draw grid as colored rectangles
        const auto cw = heatmapRect.getWidth() / grid.cols;
        const auto ch = heatmapRect.getHeight() / grid.rows;

        for (int r = 0; r < grid.rows; ++r)
        {
            for (int c = 0; c < grid.cols; ++c)
            {
                const auto val = grid.values[(size_t) (r * grid.cols + c)];
                if (!std::isfinite (val)) continue;

                const auto col = getDeviationColour (val);
                const auto x = heatmapRect.getX() + c * cw;
                const auto y = heatmapRect.getY() + r * ch;

                g.setColour (col);
                g.fillRect (x, y, cw + 1.0f, ch + 1.0f); // +1 to avoid gaps
            }
        }

        // Draw measurement points
        g.setColour (palette_.text);
        for (const auto& pt : doc_.points)
        {
            if (!pt.hasPosition) continue;

            const auto px = heatmapRect.getX() + (pt.x / doc_.roomWidthM) * heatmapRect.getWidth();
            const auto py = heatmapRect.getY() + (pt.y / doc_.roomDepthM) * heatmapRect.getHeight();

            g.drawEllipse (px - 4.0f, py - 4.0f, 8.0f, 8.0f, 2.0f);
            g.setFont (juce::Font (juce::FontOptions (7.0f)));
            g.drawText (pt.name, px - 20.0f, py - 20.0f, 40.0f, 14.0f, juce::Justification::centred);
        }
    }

    // Color legend
    if (heatmapRect.getHeight() > 40.0f)
    {
        auto legendRect = heatmapRect.removeFromBottom (30.0f);
        g.setFont (juce::Font (juce::FontOptions (7.0f)));

        const double legendStops[] = { -6.0, -3.0, 0.0, 3.0, 6.0 };
        const int numStops = 5;
        const auto sw = legendRect.getWidth() / numStops;

        for (int i = 0; i < numStops; ++i)
        {
            const auto x = legendRect.getX() + i * sw;
            const auto stopRect = juce::Rectangle<float> (x, legendRect.getY(), sw, 12.0f);

            // Gradient fill
            juce::ColourGradient grad (getDeviationColour (legendStops[i]), x, legendRect.getY(),
                                       getDeviationColour (legendStops[std::min (i + 1, numStops - 1)]), x + sw, legendRect.getY(), false);
            g.setGradientFill (grad);
            g.fillRect (stopRect);

            g.setColour (palette_.text);
            g.drawText (juce::String (legendStops[i], 1) + juce::String (u8" dB"),
                        stopRect.withHeight (12.0f).translated (0.0f, 14.0f),
                        juce::Justification::centred);
        }
    }

    // ---- Deviation Table ----
    if (tableRect.getWidth() > 100.0f)
    {
        drawSectionTitle (g, tableRect.removeFromTop (16.0f), juce::String (u8"オクターブ帯域偏差 (\u00B1dB)"));

        const auto octCols = std::vector<float> { 60.0f, 45.0f, 45.0f, 45.0f, 45.0f, 45.0f, 45.0f, 45.0f, 45.0f };
        juce::StringArray octHeaders;
        octHeaders.add (juce::String (u8"ポイント"));
        octHeaders.add (juce::String (u8"63"));
        octHeaders.add (juce::String (u8"125"));
        octHeaders.add (juce::String (u8"250"));
        octHeaders.add (juce::String (u8"500"));
        octHeaders.add (juce::String (u8"1k"));
        octHeaders.add (juce::String (u8"2k"));
        octHeaders.add (juce::String (u8"4k"));
        octHeaders.add (juce::String (u8"8k"));

        drawTableHeader (g, tableRect.removeFromTop (18.0f), octHeaders, octCols);

        for (size_t i = 0; i < doc_.points.size(); ++i)
        {
            if (tableRect.getHeight() < 20.0f) break;

            const auto& pt = doc_.points[i];
            const auto rowRect = tableRect.removeFromTop (20.0f);

            juce::StringArray cells;
            cells.add (pt.name);
            for (size_t b = 0; b < std::min<size_t> (8, pt.bandDeviationDb.size()); ++b)
            {
                const auto dev = pt.bandDeviationDb[b];
                cells.add (std::isfinite (dev) ? juce::String (dev, 1) : juce::String (u8"-"));
            }
            // Pad if fewer bands
            while (cells.size() < 9) cells.add (juce::String (u8"-"));

            drawTableRow (g, rowRect, cells, octCols, i % 2 == 0);

            // Color code deviation cells
            for (size_t b = 0; b < std::min<size_t> (8, pt.bandDeviationDb.size()); ++b)
            {
                const auto dev = pt.bandDeviationDb[b];
                if (!std::isfinite (dev)) continue;

                float colX = rowRect.getX() + octCols[0];
                for (size_t c = 1; c <= b; ++c) colX += octCols[c];
                const auto cellRect = juce::Rectangle<float> (colX, rowRect.getY(), octCols[b + 1], rowRect.getHeight());
                g.setColour (getDeviationColour (dev).withAlpha (0.3f));
                g.fillRect (cellRect);
            }
        }
    }
}

void ReportRenderer::drawReverbSummary (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const
{
    drawCard (g, sp.boundsPt, juce::String (u8"残響サマリー"));

    auto contentRect = sp.boundsPt.reduced (10.0f, 18.0f);

    if (doc_.reverbRecords.empty())
    {
        drawEmptyState (g, contentRect, juce::String (u8"残響記録なし"));
        return;
    }

    // Table: Point | T30 125 | T30 250 | T30 500 | T30 1k | T30 2k | T30 4k | C80 | STI
    const auto revColWidths = std::vector<float> { 80.0f, 55.0f, 55.0f, 55.0f, 55.0f, 55.0f, 55.0f, 50.0f, 50.0f };
    juce::StringArray revHeaders;
    revHeaders.add (juce::String (u8"ポイント"));
    revHeaders.add (juce::String (u8"125"));
    revHeaders.add (juce::String (u8"250"));
    revHeaders.add (juce::String (u8"500"));
    revHeaders.add (juce::String (u8"1k"));
    revHeaders.add (juce::String (u8"2k"));
    revHeaders.add (juce::String (u8"4k"));
    revHeaders.add (juce::String (u8"C80"));
    revHeaders.add (juce::String (u8"STI"));

    drawTableHeader (g, contentRect.removeFromTop (20.0f), revHeaders, revColWidths);

    auto rowHeight = 22.0f;
    for (size_t i = 0; i < doc_.reverbRecords.size(); ++i)
    {
        if (contentRect.getHeight() < rowHeight) break;

        const auto& rec = doc_.reverbRecords[i];
        const auto rowRect = contentRect.removeFromTop (rowHeight);

        juce::StringArray cells;
        cells.add (rec.micPoint.isNotEmpty() ? rec.micPoint : rec.id.substring (0, 8));

        // T30 bands: match exact centreHz { 125, 250, 500, 1000, 2000, 4000 }
        static constexpr double targetCentresHz[] = { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0 };
        for (double targetHz : targetCentresHz)
        {
            double t30 = -1.0;
            for (const auto& band : rec.result.bands)
            {
                if (std::abs (band.centreHz - targetHz) < 1.0)
                {
                    t30 = band.t30;
                    break;
                }
            }
            cells.add (std::isfinite (t30) && t30 > 0.0 ? juce::String (t30, 2) : juce::String (u8"-"));
        }

        // C80 は広帯域（centreHz <= 0.0 の帯域）の値。S/N 30 dB 未満では測れない（hasClarity 参照）
        const eeq::dsp::ReverbBand* broadband = nullptr;
        for (const auto& band : rec.result.bands)
            if (band.centreHz <= 0.0)
                broadband = &band;

        cells.add (broadband != nullptr && broadband->hasClarity && std::isfinite (broadband->c80)
                       ? juce::String (broadband->c80, 1)
                       : juce::String (u8"-"));
        cells.add (std::isfinite (rec.result.sti) && rec.result.sti >= 0.0
                       ? juce::String (rec.result.sti, 2)
                       : juce::String (u8"-"));

        drawTableRow (g, rowRect, cells, revColWidths, i % 2 == 0);
    }
}

void ReportRenderer::drawLiveSplSummary (juce::Graphics& g, const eeq::core::report_v2::SectionPlacement& sp) const
{
    drawCard (g, sp.boundsPt, juce::String (u8"ライブ SPL サマリー"));

    auto contentRect = sp.boundsPt.reduced (10.0f, 18.0f);

    if (!doc_.liveSpl.hasData)
    {
        drawEmptyState (g, contentRect, juce::String (u8"ライブ SPL データなし"));
        return;
    }

    // Calibration warning
    if (!doc_.liveSpl.calibrated)
    {
        auto warnRect = contentRect.removeFromTop (24.0f);
        g.setColour (palette_.warning);
        g.fillRoundedRectangle (warnRect.reduced (4.0f), 4.0f);
        g.setColour (palette_.bg);
        g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        g.drawText (juce::String (u8"\u26A0 SPL 未校正\u2014絶対値は参考値です"), warnRect.reduced (8.0f), juce::Justification::centred);
        contentRect.removeFromTop (8.0f);
    }

    // Metrics cards
    const auto cardWidth = (contentRect.getWidth() - 30.0f) / 4.0f;
    const auto cardHeight = 50.0f;

    struct MetricCard { juce::String label, value, unit; juce::Colour colour; };
    std::vector<MetricCard> cards =
    {
        { juce::String (u8"Leq"), juce::String (doc_.liveSpl.leqSessionDb, 1), juce::String (u8"dB"), palette_.accent },
        { juce::String (u8"Max"), juce::String (doc_.liveSpl.maxSplDb, 1), juce::String (u8"dB"), palette_.text },
        { juce::String (u8"Peak"), juce::String (doc_.liveSpl.peakDb, 1), juce::String (u8"dB"), palette_.danger },
        { juce::String (u8"超過"), juce::String (doc_.liveSpl.limitExceedCount), juce::String (u8"回"), palette_.warning }
    };

    for (size_t i = 0; i < cards.size(); ++i)
    {
        const auto cardRect = contentRect.removeFromLeft (cardWidth + (i < 3 ? 10.0f : 0.0f));
        if (i < 3) contentRect.removeFromLeft (10.0f);

        auto c = cardRect.withHeight (cardHeight);
        g.setColour (cards[i].colour.withAlpha (0.15f));
        g.fillRoundedRectangle (c, 6.0f);
        g.setColour (cards[i].colour);
        g.drawRoundedRectangle (c, 6.0f, 1.0f);

        g.setColour (palette_.textMuted);
        g.setFont (juce::Font (juce::FontOptions (8.0f)));
        g.drawText (cards[i].label, c.reduced (8.0f, 6.0f).withHeight (14.0f), juce::Justification::centred);

        g.setColour (cards[i].colour);
        g.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::bold)));
        g.drawText (cards[i].value, c.reduced (8.0f, 20.0f).withHeight (24.0f), juce::Justification::centred);

        g.setColour (palette_.textMuted);
        g.setFont (juce::Font (juce::FontOptions (7.0f)));
        g.drawText (cards[i].unit, c.reduced (8.0f, 42.0f).withHeight (10.0f), juce::Justification::centred);
    }

    contentRect.removeFromTop (cardHeight + 12.0f);

    // History graph
    if (!doc_.liveSpl.historyPoints.empty() && contentRect.getHeight() > 80.0f)
    {
        drawSectionTitle (g, contentRect.removeFromTop (16.0f), juce::String (u8"SPL 時系列"));

        auto graphRect = contentRect.removeFromTop (contentRect.getHeight());

        // Find min/max time and dB
        double minTime = std::numeric_limits<double>::max();
        double maxTime = -std::numeric_limits<double>::max();
        double minDb = std::numeric_limits<double>::max();
        double maxDb = -std::numeric_limits<double>::max();

        for (const auto& pt : doc_.liveSpl.historyPoints)
        {
            minTime = std::min (minTime, pt.first);
            maxTime = std::max (maxTime, pt.first);
            minDb = std::min (minDb, pt.second);
            maxDb = std::max (maxDb, pt.second);
        }

        const auto timeRange = std::max (1.0, maxTime - minTime);
        const auto dbRange = std::max (10.0, maxDb - minDb);
        const auto dbPad = dbRange * 0.1;

        // Grid
        g.setColour (palette_.border.withAlpha (0.3f));
        for (int t = static_cast<int> (std::floor (minTime)); t <= static_cast<int> (std::ceil (maxTime)); t += 5)
        {
            const auto x = graphRect.getX() + graphRect.getWidth() * (t - minTime) / timeRange;
            g.drawVerticalLine (static_cast<int> (x), graphRect.getY(), graphRect.getBottom());
        }
        for (int db = static_cast<int> (std::floor (minDb - dbPad)); db <= static_cast<int> (std::ceil (maxDb + dbPad)); db += 10)
        {
            const auto y = graphRect.getY() + graphRect.getHeight() * (1.0 - (db - (minDb - dbPad)) / (dbRange + 2.0 * dbPad));
            g.drawHorizontalLine (static_cast<int> (y), graphRect.getX(), graphRect.getRight());
        }

        // Draw line
        juce::Path path;
        bool first = true;

        for (const auto& pt : doc_.liveSpl.historyPoints)
        {
            const auto x = graphRect.getX() + graphRect.getWidth() * (pt.first - minTime) / timeRange;
            const auto y = graphRect.getY() + graphRect.getHeight() * (1.0 - (pt.second - (minDb - dbPad)) / (dbRange + 2.0 * dbPad));

            if (first)
            {
                path.startNewSubPath (x, y);
                first = false;
            }
            else
            {
                path.lineTo (x, y);
            }
        }

        g.setColour (palette_.accent);
        g.strokePath (path, juce::PathStrokeType (2.0f));
    }
}

// ---- 共通描画ユーティリティ ----

void ReportRenderer::drawCard (juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& title) const
{
    g.setColour (palette_.card);
    g.fillRoundedRectangle (bounds, 4.0f);

    g.setColour (palette_.border);
    g.drawRoundedRectangle (bounds, 4.0f, 1.0f);

    if (title.isNotEmpty())
    {
        g.setColour (palette_.text);
        g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
        g.drawText (title,
                    bounds.reduced (10.0f, 6.0f).withHeight (18.0f),
                    juce::Justification::centredLeft);
    }
}

void ReportRenderer::drawTableHeader (juce::Graphics& g, juce::Rectangle<float> bounds,
                                      const juce::StringArray& columns, const std::vector<float>& colWidths) const
{
    g.setColour (palette_.card.darker (0.2f));
    g.fillRect (bounds);

    g.setColour (palette_.border);
    g.drawHorizontalLine (static_cast<int> (bounds.getBottom()), bounds.getX(), bounds.getRight());

    g.setColour (palette_.text);
    g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));

    float x = bounds.getX() + 4.0f;
    for (size_t i = 0; i < columns.size() && i < colWidths.size(); ++i)
    {
        const auto colRect = juce::Rectangle<float> (x, bounds.getY(), colWidths[i] - 4.0f, bounds.getHeight());
        g.drawText (columns[i], colRect, juce::Justification::centredLeft);
        x += colWidths[i];
    }
}

void ReportRenderer::drawTableRow (juce::Graphics& g, juce::Rectangle<float> bounds,
                                   const juce::StringArray& cells, const std::vector<float>& colWidths,
                                   bool isEvenRow, bool highlight) const
{
    if (isEvenRow)
    {
        g.setColour (palette_.bg);
    }
    else
    {
        g.setColour (palette_.card);
    }
    if (highlight)
        g.setColour (palette_.accent.withAlpha (0.1f));

    g.fillRect (bounds);

    g.setColour (palette_.border.withAlpha (0.3f));
    g.drawHorizontalLine (static_cast<int> (bounds.getBottom()), bounds.getX(), bounds.getRight());

    g.setColour (palette_.text);
    g.setFont (juce::Font (juce::FontOptions (8.0f)));

    float x = bounds.getX() + 4.0f;
    for (size_t i = 0; i < cells.size() && i < colWidths.size(); ++i)
    {
        const auto colRect = juce::Rectangle<float> (x, bounds.getY(), colWidths[i] - 4.0f, bounds.getHeight());
        g.drawText (cells[i], colRect, juce::Justification::centredLeft);
        x += colWidths[i];
    }
}

void ReportRenderer::drawSectionTitle (juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& title) const
{
    g.setColour (palette_.text);
    g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
    g.drawText (title, bounds.reduced (4.0f, 2.0f), juce::Justification::centredLeft);
}

void ReportRenderer::drawEmptyState (juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& message) const
{
    g.setColour (palette_.textMuted);
    g.setFont (juce::Font (juce::FontOptions (10.0f)));
    g.drawText (message, bounds.reduced (16.0f), juce::Justification::centred);
}

// ---- グラフ描画ユーティリティ ----

void ReportRenderer::drawLogFreqAxis (juce::Graphics& g, juce::Rectangle<float> area,
                                      double minFreq, double maxFreq, bool drawLabels) const
{
    const double logMin = std::log10 (minFreq);
    const double logMax = std::log10 (maxFreq);
    const double logRange = logMax - logMin;

    // Vertical grid lines
    g.setColour (palette_.border.withAlpha (0.3f));

    const double majorTicks[] = { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 };

    for (double f : majorTicks)
    {
        if (f < minFreq || f > maxFreq) continue;
        const auto x = area.getX() + area.getWidth() * (std::log10 (f) - logMin) / logRange;
        g.drawVerticalLine (static_cast<int> (x), area.getY(), area.getBottom());
    }

    if (!drawLabels) return;

    g.setColour (palette_.textMuted);
    g.setFont (juce::Font (juce::FontOptions (7.0f)));

    for (double f : majorTicks)
    {
        if (f < minFreq || f > maxFreq) continue;
        const auto x = area.getX() + area.getWidth() * (std::log10 (f) - logMin) / logRange;

        juce::String label;
        if (f >= 1000.0)
            label = juce::String (f / 1000.0, f >= 10000.0 ? 0 : 1) + juce::String (u8"k");
        else
            label = juce::String (static_cast<int> (f));

        g.drawText (label,
                    juce::Rectangle<float> (x - 20.0f, area.getBottom() + 2.0f, 40.0f, 12.0f),
                    juce::Justification::centredTop);
    }
}

void ReportRenderer::drawLinearAxis (juce::Graphics& g, juce::Rectangle<float> area,
                                     double minVal, double maxVal, bool vertical, int numTicks) const
{
    const auto range = maxVal - minVal;
    if (range <= 0.0) return;

    g.setFont (juce::Font (juce::FontOptions (7.0f)));

    for (int i = 0; i <= numTicks; ++i)
    {
        const auto v = minVal + range * i / numTicks;
        if (vertical)
        {
            const auto y = area.getY() + area.getHeight() * (1.0 - (v - minVal) / range);
            g.setColour (palette_.border.withAlpha (0.3f));
            g.drawHorizontalLine (static_cast<int> (y), area.getX(), area.getRight());
            g.setColour (palette_.textMuted);
            g.drawText (juce::String (v, 1),
                        juce::Rectangle<float> (area.getX() - 40.0f, y - 7.0f, 36.0f, 14.0f),
                        juce::Justification::centredRight);
        }
        else
        {
            const auto x = area.getX() + area.getWidth() * (v - minVal) / range;
            g.setColour (palette_.border.withAlpha (0.3f));
            g.drawVerticalLine (static_cast<int> (x), area.getY(), area.getBottom());
            g.setColour (palette_.textMuted);
            g.drawText (juce::String (v, 1),
                        juce::Rectangle<float> (x - 20.0f, area.getBottom() + 2.0f, 40.0f, 12.0f),
                        juce::Justification::centredTop);
        }
    }
}

// ---- 色ユーティリティ ----

juce::Colour ReportRenderer::getDeviationColour (double deviationDb) const
{
    // Diverging: blue (negative) -> white (0) -> red (positive)
    const double clamped = std::clamp (deviationDb, -6.0, 6.0);
    const auto t = static_cast<float> ((clamped + 6.0) / 12.0); // 0..1

    if (t < 0.5f)
    {
        // Blue to white
        const auto u = t * 2.0f;
        return juce::Colour::fromFloatRGBA (0.2f + 0.8f * u, 0.4f + 0.6f * u, 0.8f + 0.2f * u, 1.0f);
    }
    else
    {
        // White to red
        const auto u = (t - 0.5f) * 2.0f;
        return juce::Colour::fromFloatRGBA (1.0f, 1.0f - 0.8f * u, 1.0f - 0.8f * u, 1.0f);
    }
}

juce::Colour ReportRenderer::getSystemColour (const juce::String& systemName) const
{
    for (const auto& sys : doc_.systems)
    {
        if (sys.name == systemName)
            return sys.colour;
    }
    return palette_.accent;
}

} // namespace eeq::ui::report_v2