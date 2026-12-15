#include "ReverbTab.h"

#include "../Core/Log.h"
#include "../Core/ProjectStore.h"
#include "Buttons.h"
#include "Strings.h"
#include "Theme.h"

#include <cmath>

namespace eeq::ui
{

namespace
{
    juce::String bandName (double hz)
    {
        if (hz <= 0.0)
            return strings::reverbBroadband;
        return hz >= 1000.0 ? juce::String (hz / 1000.0, 0) + "k" : juce::String (juce::roundToInt (hz));
    }

    juce::String seconds (double value)
    {
        return value > 0.0 ? juce::String (value, 2) : juce::String (u8"—");
    }
}

ReverbTab::ReverbTab (UiContext& context, SweepSession& session) : ctx (context), sweep (session)
{
    titleLabel.setText (strings::reverbTitle, juce::dontSendNotification);
    styleLabel (titleLabel, 16.0f, false);
    addAndMakeVisible (titleLabel);

    hintLabel.setText (strings::reverbHint, juce::dontSendNotification);
    styleLabel (hintLabel, 13.0f, true);
    hintLabel.setJustificationType (juce::Justification::topLeft);
    addAndMakeVisible (hintLabel);

    lengthLabel.setText (strings::reverbSweepLength, juce::dontSendNotification);
    styleLabel (lengthLabel, 13.0f, true);
    addAndMakeVisible (lengthLabel);

    lengthCombo.addItem (u8"5 秒", 5);
    lengthCombo.addItem (u8"10 秒", 10);
    lengthCombo.addItem (u8"20 秒", 20);
    lengthCombo.setSelectedId (10, juce::dontSendNotification);
    styleCombo (lengthCombo);
    // スイープ長を変えたら、取り込み容量に収まる残響テールを選び直す（issue #177-4）
    lengthCombo.onChange = [this] { updateTailOptionsForCapacity(); };
    addAndMakeVisible (lengthCombo);

    // 残響テールの待ち時間（W7-3）。大ホール（RT60 > 2 s）でも雑音区間に残響が残らないようにする
    tailLabel.setText (juce::String (u8"残響テール"), juce::dontSendNotification);
    styleLabel (tailLabel, 13.0f, true);
    addAndMakeVisible (tailLabel);

    tailCombo.addItem (u8"2 s（標準）", 2);
    tailCombo.addItem (u8"4 s（中ホール）", 4);
    tailCombo.addItem (u8"6 s（大ホール）", 6);
    tailCombo.addItem (u8"8 s（超大ホール）", 8);
    tailCombo.addItem (u8"10 s（残響室・大聖堂）", 10);
    {
        const auto current = juce::roundToInt (sweep.tailSeconds);
        tailCombo.setSelectedId (current >= 9 ? 10 : current >= 7 ? 8 : current >= 5 ? 6
                                                                                    : (current >= 3 ? 4 : 2),
                                 juce::dontSendNotification);
    }
    styleCombo (tailCombo);
    tailCombo.onChange = [this]
    {
        sweep.setTailSeconds ((double) tailCombo.getSelectedId());
        eeq::log::write ("reverb: tail seconds = " + juce::String (sweep.tailSeconds, 1));
    };
    addAndMakeVisible (tailCombo);

    styleButton (measureButton, {}, "primary");
    measureButton.setButtonText (strings::reverbMeasureButton);
    measureButton.onClick = [this]
    {
        if (ctx.engine.isExcitationAudible())
            ctx.engine.stopExcitation();
        else
            sweep.startSweep ((double) lengthCombo.getSelectedId());
    };
    addAndMakeVisible (measureButton);

    statusLabel.setText (strings::reverbIdle, juce::dontSendNotification);
    styleLabel (statusLabel, 13.0f, false);
    addAndMakeVisible (statusLabel);

    // 測定点（会場のマイクポイント）。選んで測ると部屋レポート（issue #99）に記録される
    pointLabel.setText (juce::String (u8"測定点（レポートに記録）"), juce::dontSendNotification);
    styleLabel (pointLabel, 13.0f, true);
    addAndMakeVisible (pointLabel);
    pointCombo.addItem (juce::String (u8"（記録しない）"), 1);
    pointCombo.setSelectedId (1, juce::dontSendNotification);
    styleCombo (pointCombo);
    addAndMakeVisible (pointCombo);
    refreshMicPoints();

    // 起動時に既にサンプルレートが分かっているなら、選べるテール長をそろえる（issue #177-4）
    updateTailOptionsForCapacity();
}

void ReverbTab::refreshMicPoints()
{
    const auto version = ctx.state.snapshotVersion.load();

    if (version == seenVenueVersion && pointCombo.getNumItems() > 1)
        return;

    seenVenueVersion = version;
    const auto selected = pointCombo.getText();

    pointCombo.clear (juce::dontSendNotification);
    pointCombo.addItem (juce::String (u8"（記録しない）"), 1);

    for (const auto& point : ctx.project.currentVenue().micPoints)
        pointCombo.addItem (point.name, pointCombo.getNumItems() + 1);

    if (selected.isNotEmpty())
        pointCombo.setText (selected, juce::dontSendNotification);
}

// 取り込み容量（MeasurementEngine::captureCapacity）には、スイープ本体 + 0.3 s のプリロール +
// 残響テールが一緒に入らなければならない（SweepSession::beginAnalysis）。現在のサンプルレートと
// スイープ長で収まらないテール長の項目は無効にし、選択中が上限を超えているときは有効な最大項目へ
// 自動でクランプして理由をツールチップとステータスに出す（issue #177-4）
void ReverbTab::updateTailOptionsForCapacity()
{
    const auto rate = ctx.engine.getCurrentSampleRate();

    if (! (rate > 0.0))
        return; // デバイスの起動前。制約が不明なうちは全項目を選べるままにする

    const auto capacitySeconds = (double) eeq::dsp::MeasurementEngine::captureCapacity / rate;
    const auto sweepSeconds = (double) lengthCombo.getSelectedId();
    const auto availableTailSec = capacitySeconds - sweepSeconds - 0.3;

    int largestAvailableId = 0;
    for (const int id : { 2, 4, 6, 8, 10 })
    {
        const auto available = (double) id <= availableTailSec;
        tailCombo.setItemEnabled (id, available);

        if (available)
            largestAvailableId = id;
    }

    if (largestAvailableId == 0)
    {
        // スイープ自体が容量を超えている。選択は動かさず理由だけ出す
        tailCapacityNote = juce::String (u8"スイープが長く、残響テールを確保できる容量がありません");
        tailCombo.setTooltip (tailCapacityNote);
        return;
    }

    if (! tailCombo.isItemEnabled (tailCombo.getSelectedId()))
    {
        // 選択中のテール長が容量に収まらないので、有効な最大項目へクランプする。
        // 通知付きで変えるので tailCombo.onChange が SweepSession へも反映する
        tailCombo.setSelectedId (largestAvailableId, juce::sendNotification);
        tailCapacityNote = juce::String (u8"残響テールは ") + juce::String (largestAvailableId)
                         + juce::String (u8" s まで（サンプルレート ") + juce::String (rate / 1000.0, 1)
                         + juce::String (u8" kHz ではスイープ＋テールが取り込み容量に収まりません）");
    }
    else if (largestAvailableId < 10)
    {
        tailCapacityNote = juce::String (u8"残響テールは ") + juce::String (largestAvailableId)
                         + juce::String (u8" s まで（取り込み容量 ") + juce::String (capacitySeconds, 1)
                         + juce::String (u8" 秒）");
    }
    else
    {
        tailCapacityNote = {};
    }

    tailCombo.setTooltip (juce::String (u8"スイープが鳴り終わってから待つ残響の長さ。取り込み容量（約 ")
                              + juce::String (capacitySeconds, 1)
                              + juce::String (u8" 秒）からスイープと 0.3 秒のプリロールを引いた長さまで選択できます"));
}

void ReverbTab::saveRecordIfNew()
{
    using P = SweepSession::Phase;

    if (sweep.getPhase() != P::done || savedVersion == sweep.getResultVersion())
        return;

    const auto micPoint = pointCombo.getText();
    savedVersion = sweep.getResultVersion();

    if (pointCombo.getSelectedId() <= 1 || micPoint.trim().isEmpty())
        return; // 「記録しない」

    const auto reverb = sweep.getReverb();

    if (reverb == nullptr || reverb->bands.empty())
        return;

    auto& venue = ctx.project.currentVenue();
    venue.reverbRecords.push_back (eeq::core::ReverbRecord::fromResult (*reverb, micPoint.trim(),
                                                                        ctx.engine.getCurrentSampleRate(),
                                                                        sweep.getResultTime()));
    eeq::log::write ("reverb record saved: point=" + micPoint.trim()
                     + " bands=" + juce::String ((int) reverb->bands.size()));
}

void ReverbTab::timerTick()
{
    using P = SweepSession::Phase;
    const auto phase = sweep.getPhase();

    refreshMicPoints();

    // サンプルレートが変わったら、取り込み容量に収まるテール長を見直す（issue #177-4）
    if (const auto rate = ctx.engine.getCurrentSampleRate(); std::abs (rate - seenTailSampleRate) > 0.5)
    {
        seenTailSampleRate = rate;
        updateTailOptionsForCapacity();
    }

    const auto recordsBefore = (int) ctx.project.currentVenue().reverbRecords.size();
    saveRecordIfNew();
    const auto justSaved = (int) ctx.project.currentVenue().reverbRecords.size() > recordsBefore;

    juce::String status;
    switch (phase)
    {
        case P::playing:   status = strings::reverbPlaying + juce::String (juce::roundToInt (sweep.getProgress() * 100.0)) + "%"; break;
        case P::tail:      status = strings::reverbTail; break;
        case P::analysing: status = strings::reverbAnalysing; break;
        case P::failed:    status = strings::reverbFailed + sweep.getFailureText(); break;
        case P::done:      status = strings::reverbDone + sweep.getResultTime().formatted ("%H:%M:%S"); break;
        case P::idle:
        default:           status = sweep.getReverb() != nullptr ? strings::reverbDone + sweep.getResultTime().formatted ("%H:%M:%S")
                                                                 : strings::reverbIdle; break;
    }

    if (justSaved)
        status = strings::reverbDone + sweep.getResultTime().formatted ("%H:%M:%S")
                 + juce::String (u8"　→ 部屋レポートに記録: ") + pointCombo.getText();

    if (tailCapacityNote.isNotEmpty())
        status += juce::String (u8"　※ ") + tailCapacityNote;

    if (statusLabel.getText() != status)
        statusLabel.setText (status, juce::dontSendNotification);

    const auto busy = phase == P::playing || phase == P::tail || phase == P::analysing;
    measureButton.setButtonText (ctx.engine.isExcitationAudible() ? strings::reverbStopButton : strings::reverbMeasureButton);
    measureButton.setEnabled (! (busy && ! ctx.engine.isExcitationAudible()));

    if (sweep.getResultVersion() != seenVersion || phase != lastPhase)
    {
        seenVersion = sweep.getResultVersion();
        lastPhase = phase;
        repaint();
    }
    else if (busy)
    {
        repaint (tableArea.getUnion (decayArea));
    }
}

void ReverbTab::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    for (const auto& card : cardRects)
    {
        g.setColour (theme::get (theme::ColourId::raised));
        g.fillRoundedRectangle (card.toFloat(), 10.0f);
        g.setColour (theme::get (theme::ColourId::controlOutline));
        g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 10.0f, 1.0f);
    }

    // 進み具合のバー
    if (const auto phase = sweep.getPhase();
        phase == SweepSession::Phase::playing || phase == SweepSession::Phase::tail || phase == SweepSession::Phase::analysing)
    {
        auto bar = statusLabel.getBounds().withY (statusLabel.getBottom() + 2).withHeight (4).toFloat();
        g.setColour (theme::get (theme::ColourId::control));
        g.fillRoundedRectangle (bar, 2.0f);
        g.setColour (theme::get (theme::ColourId::accent));
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * (float) sweep.getProgress()), 2.0f);
    }

    drawTable (g, tableArea);
    drawDecay (g, decayArea);
}

void ReverbTab::drawTable (juce::Graphics& g, juce::Rectangle<int> area)
{
    bandCells.clear();
    const auto dim = theme::get (theme::ColourId::textDim);
    const auto text = theme::get (theme::ColourId::text);
    const auto accent = theme::get (theme::ColourId::accent);
    const auto reverb = sweep.getReverb();

    g.setColour (text);
    g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
    g.drawText (strings::reverbTableTitle, area.removeFromTop (26), juce::Justification::centredLeft);

    if (reverb == nullptr || reverb->bands.empty())
    {
        g.setColour (dim);
        g.setFont (juce::Font (juce::FontOptions (14.0f)));
        g.drawText (strings::reverbNoResult, area, juce::Justification::centred);
        return;
    }

    const auto& bands = reverb->bands;
    const auto rowLabelWidth = 110;
    const auto columns = (int) bands.size();
    const auto cellWidth = (area.getWidth() - rowLabelWidth) / juce::jmax (1, columns);

    // STI（表の見出しの右）
    if (reverb->sti >= 0.0)
    {
        const auto sti = reverb->sti;
        const auto rating = sti >= 0.75 ? strings::stiExcellent : sti >= 0.60 ? strings::stiGood : sti >= 0.45 ? strings::stiFair
                          : sti >= 0.30 ? strings::stiPoor : strings::stiBad;
        g.setColour (sti >= 0.60 ? theme::get (theme::ColourId::ok) : sti >= 0.45 ? theme::get (theme::ColourId::warn)
                                                                     : theme::get (theme::ColourId::danger));
        g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
        g.drawText ("STI " + juce::String (sti, 2) + "  " + rating, area.withY (area.getY() - 26).withHeight (26),
                    juce::Justification::centredRight);
    }

    // 棒グラフ（T20、無ければ EDT）。上 4 割
    auto chart = area.removeFromTop (area.getHeight() * 38 / 100);
    double maxRt = 0.2;
    for (const auto& b : bands)
        maxRt = std::max ({ maxRt, b.t20, b.t30, b.edt });
    // 目盛りは 4〜6 本になる「きりのいい」間隔
    double tickStep = 0.1;
    for (const auto candidate : { 0.1, 0.2, 0.5, 1.0, 2.0, 5.0 })
        if (maxRt / candidate <= 6.0) { tickStep = candidate; break; }
    maxRt = std::ceil (maxRt / tickStep - 1.0e-9) * tickStep;

    auto plot = chart.withTrimmedLeft (rowLabelWidth).reduced (0, 6);
    g.setFont (juce::Font (juce::FontOptions (11.0f)));
    for (double v = tickStep; v <= maxRt + 1.0e-6; v += tickStep)
    {
        const auto y = plot.getBottom() - (float) (v / maxRt) * plot.getHeight();
        g.setColour (theme::get (theme::ColourId::grid));
        g.drawHorizontalLine ((int) y, (float) plot.getX(), (float) plot.getRight());
        g.setColour (dim);
        g.drawText (juce::String (v, 1) + " s", chart.getX(), (int) y - 8, rowLabelWidth - 8, 16, juce::Justification::centredRight);
    }

    for (int i = 0; i < columns; ++i)
    {
        const auto& b = bands[(size_t) i];
        const auto value = b.t20 > 0.0 ? b.t20 : (b.t30 > 0.0 ? b.t30 : b.edt);
        auto column = juce::Rectangle<int> (plot.getX() + i * cellWidth, plot.getY(), cellWidth, plot.getHeight());
        const auto selected = (selectedBand < 0 ? columns - 1 : selectedBand) == i;

        if (value > 0.0)
        {
            const auto h = (float) (value / maxRt) * plot.getHeight();
            auto bar = column.toFloat().reduced ((float) cellWidth * 0.22f, 0.0f).withTop (plot.getBottom() - h);
            g.setColour (b.t20 > 0.0 ? accent.withAlpha (selected ? 1.0f : 0.7f) : dim.withAlpha (0.6f));
            g.fillRoundedRectangle (bar, 3.0f);
        }
    }

    // 表（帯域 / EDT / T20 / T30 / C50 / C80 / D50 / S/N）
    area.removeFromTop (6);
    constexpr int rowCount = 8;
    const auto rowHeight = juce::jmin (24, (area.getHeight() - 30) / rowCount);
    const juce::String rowNames[] = { strings::reverbBand, "EDT", "T20", "T30", "C50", "C80", "D50", strings::reverbDynamicRange };
    auto clarity = [] (const eeq::dsp::ReverbBand& b, double value, bool percent)
    {
        if (! b.hasClarity)
            return juce::String (u8"—");
        if (percent)
            return juce::String (juce::roundToInt (value * 100.0)) + "%";
        return value > 30.0 ? juce::String ("> 30 dB") : juce::String (value, 1) + " dB"; // 30 dB を超える差は実用上どれも「直接音だけ」
    };

    for (int row = 0; row < rowCount; ++row)
    {
        auto line = area.removeFromTop (rowHeight);
        g.setColour (dim);
        g.setFont (juce::Font (juce::FontOptions (13.0f, row == 0 ? juce::Font::bold : juce::Font::plain)));
        g.drawText (rowNames[row], line.removeFromLeft (rowLabelWidth), juce::Justification::centredLeft);

        for (int i = 0; i < columns; ++i)
        {
            const auto& b = bands[(size_t) i];
            auto cell = line.removeFromLeft (cellWidth);
            const auto selected = (selectedBand < 0 ? columns - 1 : selectedBand) == i;
            juce::String value;
            auto colour = text;

            switch (row)
            {
                case 0: value = bandName (b.centreHz); colour = selected ? accent : dim; break;
                case 1: value = seconds (b.edt); break;
                case 2:
                    value = seconds (b.t20);
                    if (b.t20 > 0.0 && b.r2T20 > 0.0 && b.r2T20 < 0.95)
                        colour = theme::get (theme::ColourId::warn);
                    break;
                case 3:
                    value = seconds (b.t30);
                    if (b.t30 > 0.0 && b.r2T30 > 0.0 && b.r2T30 < 0.95)
                        colour = theme::get (theme::ColourId::warn);
                    break;
                case 4: value = clarity (b, b.c50, false); break;
                case 5: value = clarity (b, b.c80, false); break;
                case 6: value = clarity (b, b.d50, true); break;
                case 7:
                    value = juce::String (juce::roundToInt (b.dynamicRangeDb)) + " dB";
                    colour = b.dynamicRangeDb >= 45.0 ? dim : (b.dynamicRangeDb >= 35.0 ? theme::get (theme::ColourId::warn)
                                                                                     : theme::get (theme::ColourId::danger));
                    break;
                default: break;
            }

            g.setColour (colour);
            g.drawText (value, cell, juce::Justification::centred);

            if (row == 0)
                bandCells.push_back (juce::Rectangle<int> (cell.getX(), chart.getY(), cell.getWidth(), line.getBottom() + rowHeight * (rowCount - 1) - chart.getY()));
        }
    }

    g.setColour (dim);
    g.setFont (juce::Font (juce::FontOptions (12.0f)));
    g.drawFittedText (strings::reverbTableNote, area.withTrimmedTop (4), juce::Justification::topLeft, 3);
}

void ReverbTab::drawDecay (juce::Graphics& g, juce::Rectangle<int> area)
{
    const auto dim = theme::get (theme::ColourId::textDim);
    const auto text = theme::get (theme::ColourId::text);
    const auto reverb = sweep.getReverb();

    auto header = area.removeFromTop (26);
    g.setColour (text);
    g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
    juce::String title = strings::reverbDecayTitle;
    if (reverb != nullptr && ! reverb->bands.empty())
    {
        const auto index = selectedBand < 0 ? (int) reverb->bands.size() - 1 : juce::jmin (selectedBand, (int) reverb->bands.size() - 1);
        const auto hz = reverb->bands[(size_t) index].centreHz;
        title << juce::String (u8"（") << (hz > 0.0 ? bandName (hz) + " Hz" : bandName (hz)) << juce::String (u8"）");
    }
    g.drawText (title, header, juce::Justification::centredLeft);

    auto plot = area.reduced (0, 4).withTrimmedLeft (44).withTrimmedBottom (20);
    g.setColour (theme::get (theme::ColourId::graphBackground));
    g.fillRoundedRectangle (plot.toFloat(), 6.0f);

    if (reverb == nullptr || reverb->bands.empty())
        return;

    const auto index = selectedBand < 0 ? (int) reverb->bands.size() - 1 : juce::jmin (selectedBand, (int) reverb->bands.size() - 1);
    const auto& band = reverb->bands[(size_t) index];
    const auto step = reverb->stepSeconds;

    // 時間軸: 減衰曲線の長さに合わせる（最低 0.5 秒）
    const auto span = std::max (0.5, std::max (band.envelopeDb.size(), band.edcDb.size()) * step);
    const auto minDb = -80.0;
    auto toX = [&] (double t) { return (float) plot.getX() + (float) (t / span) * (float) plot.getWidth(); };
    auto toY = [&] (double db) { return (float) plot.getY() + (float) (juce::jlimit (minDb, 0.0, db) / minDb) * (float) plot.getHeight(); };

    g.setFont (juce::Font (juce::FontOptions (11.0f)));
    for (int db = 0; db >= (int) minDb; db -= 20)
    {
        g.setColour (theme::get (theme::ColourId::grid));
        g.drawHorizontalLine ((int) toY (db), (float) plot.getX(), (float) plot.getRight());
        g.setColour (dim);
        g.drawText (juce::String (db), area.getX(), (int) toY (db) - 8, 40, 16, juce::Justification::centredRight);
    }

    const auto tick = span > 3.0 ? 1.0 : (span > 1.2 ? 0.5 : 0.1);
    for (double t = 0.0; t <= span + 1.0e-9; t += tick)
    {
        g.setColour (theme::get (theme::ColourId::grid));
        g.drawVerticalLine ((int) toX (t), (float) plot.getY(), (float) plot.getBottom());
        g.setColour (dim);
        g.drawText (juce::String (t, tick < 0.5 ? 1 : 1) + " s", (int) toX (t) - 30, plot.getBottom() + 2, 60, 16, juce::Justification::centred);
    }

    // IR の包絡（薄く）と減衰曲線（主役）
    auto drawCurve = [&] (const std::vector<float>& values, juce::Colour colour, float thickness)
    {
        juce::Path path;
        for (size_t i = 0; i < values.size(); ++i)
        {
            const auto x = toX ((double) i * step), y = toY (values[i]);
            if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
        }
        g.setColour (colour);
        g.strokePath (path, juce::PathStrokeType (thickness));
    };

    g.saveState();
    g.reduceClipRegion (plot);
    drawCurve (band.envelopeDb, dim.withAlpha (0.55f), 1.0f);
    drawCurve (band.edcDb, theme::get (theme::ColourId::accent), 2.0f);

    // T20 の当てはめ範囲（−5 / −25 dB）
    g.setColour (theme::get (theme::ColourId::warn).withAlpha (0.5f));
    for (const auto db : { -5.0, -25.0, -35.0 })
    {
        const auto y = toY (db);
        g.drawHorizontalLine ((int) y, (float) plot.getX(), (float) plot.getRight());
    }
    g.restoreState();

    g.setColour (dim);
    g.setFont (juce::Font (juce::FontOptions (12.0f)));
    g.drawText (strings::reverbDecayLegend, plot.reduced (8, 6), juce::Justification::topRight);
}

void ReverbTab::mouseDown (const juce::MouseEvent& event)
{
    const auto reverb = sweep.getReverb();
    if (reverb == nullptr)
        return;

    for (int i = 0; i < (int) bandCells.size(); ++i)
        if (bandCells[(size_t) i].contains (event.getPosition()))
        {
            selectedBand = i == (int) reverb->bands.size() - 1 ? -1 : i;
            repaint();
            return;
        }
}

void ReverbTab::resized()
{
    auto bounds = getLocalBounds().reduced (16);
    cardRects.clear();

    // 上: 測り方と操作
    auto top = bounds.removeFromTop (168);
    cardRects.push_back (top);
    bounds.removeFromTop (14);
    auto inner = top.reduced (16, 12);
    auto controls = inner.removeFromRight (juce::jmin (360, inner.getWidth() / 2));
    titleLabel.setBounds (inner.removeFromTop (26));
    hintLabel.setBounds (inner);

    auto row = controls.removeFromTop (36);
    measureButton.setBounds (row.removeFromRight (180));
    row.removeFromRight (8);
    lengthCombo.setBounds (row.removeFromRight (90).withSizeKeepingCentre (90, 30));
    lengthLabel.setBounds (row);
    controls.removeFromTop (6);
    auto tailRow = controls.removeFromTop (30);
    tailCombo.setBounds (tailRow.removeFromRight (juce::jmin (170, tailRow.getWidth() / 2))
                             .withSizeKeepingCentre (juce::jmin (170, tailRow.getWidth() / 2), 28));
    tailLabel.setBounds (tailRow);
    controls.removeFromTop (6);
    auto pointRow = controls.removeFromTop (30);
    pointCombo.setBounds (pointRow.removeFromRight (juce::jmin (190, pointRow.getWidth() / 2)).withSizeKeepingCentre (juce::jmin (190, pointRow.getWidth() / 2), 28));
    pointLabel.setBounds (pointRow);
    controls.removeFromTop (6);
    statusLabel.setBounds (controls.removeFromTop (24));

    // 下: 左に表、右に減衰曲線（狭いときは縦に並べる）
    const auto narrow = bounds.getWidth() < 1000;
    auto tableCard = narrow ? bounds.removeFromTop (bounds.getHeight() / 2 - 7) : bounds.removeFromLeft (bounds.getWidth() * 55 / 100);
    (narrow ? bounds.removeFromTop (14) : bounds.removeFromLeft (14));
    auto decayCard = bounds;
    cardRects.push_back (tableCard);
    cardRects.push_back (decayCard);
    tableArea = tableCard.reduced (16, 12);
    decayArea = decayCard.reduced (16, 12);
}

} // namespace eeq::ui
