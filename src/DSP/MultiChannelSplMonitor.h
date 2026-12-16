#pragma once

#include "../Core/ReportPdfBackend.h"
#include "RtaSplAnalyzer.h"

#include "Core/JuceModules.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace eeq::dsp
{

/** ユーザー設定可能な SPL 警報ルール（ヒステリシス付き。Issue #75） */
struct SplAlarmRule
{
    enum class Metric
    {
        current,
        leq1min,
        leq15min,
        peak
    };

    Metric metric = Metric::current;
    double thresholdDb = 100.0;
    double releaseDb = 97.0;
    juce::Colour colour = juce::Colours::red;
    bool enabled = true;
};

/** 独立入力チャンネル単位の SPL 監視設定（Issue #75） */
struct MultiSplChannelConfig
{
    int inputChannel = 0;
    juce::String label;
    double calibrationOffsetDb = 0.0;
    RtaSplAnalyzer::Weighting weighting = RtaSplAnalyzer::Weighting::aWeighted;
    RtaSplAnalyzer::TimeConstant timeConstant = RtaSplAnalyzer::TimeConstant::slow;
    bool enabled = true;
    std::vector<SplAlarmRule> alarms;
};

/** 1 チャンネル分の現在監視状態スナップショット */
struct MultiSplChannelStatus
{
    MultiSplChannelConfig config;
    RtaSplAnalyzer::SplSnapshot spl;
    std::vector<bool> alarmActive;
    std::vector<float> historyDb;
};

/** 複数入力チャンネルを独立校正・独立警報・独立履歴で同時監視し、PDF レポートを生成する（Issue #75） */
class MultiChannelSplMonitor
{
public:
    static constexpr int maxChannels = 8;
    static constexpr size_t maxHistoryPoints = 3600;

    void configure (double newSampleRate, const std::vector<MultiSplChannelConfig>& configs)
    {
        const std::lock_guard<std::mutex> sl (lock);
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
        slots.clear();

        const int count = std::min ((int) configs.size(), maxChannels);
        slots.reserve ((size_t) count);

        for (int i = 0; i < count; ++i)
        {
            Slot slot;
            slot.config = configs[(size_t) i];
            if (slot.config.label.isEmpty())
                slot.config.label = juce::String ("CH ") + juce::String (slot.config.inputChannel + 1);

            slot.analyzer = std::make_unique<RtaSplAnalyzer>();
            slot.analyzer->configure (sampleRate, 3, 1.0);
            slot.analyzer->setWeighting (slot.config.weighting);
            slot.analyzer->setTimeConstant (slot.config.timeConstant);
            slot.analyzer->setCalibrationOffsetDb (slot.config.calibrationOffsetDb);
            slot.alarmLatches.assign (slot.config.alarms.size(), false);
            slots.push_back (std::move (slot));
        }
    }

    void processBlock (const float* const* inputChannelData, int numInputChannels, int numSamples)
    {
        if (inputChannelData == nullptr || numInputChannels <= 0 || numSamples <= 0)
            return;

        std::unique_lock<std::mutex> ul (lock, std::try_to_lock);
        if (! ul.owns_lock())
            return;
        for (auto& slot : slots)
        {
            if (! slot.config.enabled || slot.analyzer == nullptr)
                continue;

            const int ch = slot.config.inputChannel;
            if (ch < 0 || ch >= numInputChannels || inputChannelData[ch] == nullptr)
                continue;

            slot.analyzer->process (inputChannelData[ch], numSamples);

            RtaSplAnalyzer::SplSnapshot snap;
            slot.analyzer->copySpl (snap);

            for (size_t a = 0; a < slot.config.alarms.size() && a < slot.alarmLatches.size(); ++a)
            {
                const auto& rule = slot.config.alarms[a];
                if (! rule.enabled || ! snap.hasSignal)
                {
                    slot.alarmLatches[a] = false;
                    continue;
                }

                double val = snap.currentDb;
                switch (rule.metric)
                {
                    case SplAlarmRule::Metric::leq1min:  val = snap.leq1minDb; break;
                    case SplAlarmRule::Metric::leq15min: val = snap.leq15minDb; break;
                    case SplAlarmRule::Metric::peak:     val = snap.peakDb; break;
                    case SplAlarmRule::Metric::current:
                    default:                             val = snap.currentDb; break;
                }

                if (! slot.alarmLatches[a] && val >= rule.thresholdDb)
                    slot.alarmLatches[a] = true;
                else if (slot.alarmLatches[a] && val <= std::min (rule.releaseDb, rule.thresholdDb))
                    slot.alarmLatches[a] = false;
            }

            slot.samplesSinceHistory += numSamples;
            if (slot.samplesSinceHistory >= std::max (1.0, sampleRate) && snap.hasSignal)
            {
                slot.samplesSinceHistory -= sampleRate;
                slot.historyDb.push_back ((float) snap.currentDb);
                while (slot.historyDb.size() > maxHistoryPoints)
                    slot.historyDb.pop_front();
            }
        }
    }

    [[nodiscard]] std::vector<MultiSplChannelStatus> snapshotAll() const
    {
        const std::lock_guard<std::mutex> sl (lock);
        std::vector<MultiSplChannelStatus> out;
        out.reserve (slots.size());

        for (const auto& slot : slots)
        {
            MultiSplChannelStatus status;
            status.config = slot.config;
            if (slot.analyzer != nullptr)
                slot.analyzer->copySpl (status.spl);
            status.alarmActive = slot.alarmLatches;
            status.historyDb.assign (slot.historyDb.begin(), slot.historyDb.end());
            out.push_back (std::move (status));
        }

        return out;
    }

    [[nodiscard]] juce::var toSummaryJson() const
    {
        const auto list = snapshotAll();
        auto* root = new juce::DynamicObject();
        root->setProperty ("readOnly", true);
        juce::Array<juce::var> channels;

        for (const auto& ch : list)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("label", ch.config.label);
            o->setProperty ("inputChannel", ch.config.inputChannel);
            o->setProperty ("calibrated", std::abs (ch.config.calibrationOffsetDb) > 1.0e-6);
            o->setProperty ("hasSignal", ch.spl.hasSignal);
            o->setProperty ("currentDb", ch.spl.currentDb);
            o->setProperty ("leq1minDb", ch.spl.leq1minDb);
            o->setProperty ("leq15minDb", ch.spl.leq15minDb);
            o->setProperty ("leqSessionDb", ch.spl.leqSessionDb);
            o->setProperty ("peakDb", ch.spl.peakDb);
            o->setProperty ("cMinusADb", ch.spl.cMinusADb);
            o->setProperty ("l10Db", ch.spl.l10Db);
            o->setProperty ("l50Db", ch.spl.l50Db);
            o->setProperty ("l90Db", ch.spl.l90Db);
            o->setProperty ("oshaDosePercent", ch.spl.oshaDosePercent);
            o->setProperty ("nioshDosePercent", ch.spl.nioshDosePercent);

            bool anyAlarm = false;
            for (bool a : ch.alarmActive)
                anyAlarm = anyAlarm || a;
            o->setProperty ("alarmActive", anyAlarm);

            juce::Array<juce::var> hist;
            const size_t start = ch.historyDb.size() > 120 ? ch.historyDb.size() - 120 : 0;
            for (size_t i = start; i < ch.historyDb.size(); ++i)
                hist.add (ch.historyDb[i]);
            o->setProperty ("historyDb", hist);
            channels.add (juce::var (o));
        }

        root->setProperty ("channels", channels);
        return juce::var (root);
    }

    [[nodiscard]] juce::String exportPdfReport (const juce::File& destinationFile,
                                                const juce::String& title = "Multi-Channel SPL Report") const
    {
        const auto statuses = snapshotAll();
        eeq::core::report_pdf::PageSpec spec;
        spec.widthPt = 595.28f;
        spec.heightPt = 841.89f;
        spec.pageCount = 1;
        spec.title = title;
        spec.author = "Easy EQ Assistant";

        return eeq::core::report_pdf::writeRasterPdf (
            destinationFile, spec,
            [&statuses, &title] (juce::Graphics& g, int /*pageIndex*/, juce::Rectangle<float> bounds)
            {
                g.fillAll (juce::Colours::white);
                auto area = bounds.reduced (32.0f);

                g.setColour (juce::Colours::black);
                g.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::bold)));
                g.drawText (title, area.removeFromTop (24.0f), juce::Justification::centredLeft);

                g.setFont (juce::Font (juce::FontOptions (9.5f)));
                g.setColour (juce::Colours::darkgrey);
                g.drawText (juce::Time::getCurrentTime().toString (true, true, false),
                            area.removeFromTop (16.0f), juce::Justification::centredLeft);
                area.removeFromTop (12.0f);

                const float cols[8] = { 90.0f, 36.0f, 62.0f, 62.0f, 62.0f, 58.0f, 96.0f, 65.0f };
                const char* headers[8] = { "Channel", "In", "Current", "Leq 1m", "Leq 15m", "Peak", "L10/L50/L90", "Alarm" };

                auto headerRow = area.removeFromTop (20.0f);
                g.setColour (juce::Colour (0xffe8edf2));
                g.fillRect (headerRow);
                g.setColour (juce::Colours::black);
                g.setFont (juce::Font (juce::FontOptions (9.0f, juce::Font::bold)));
                {
                    auto r = headerRow;
                    for (int c = 0; c < 8; ++c)
                        g.drawText (headers[c], r.removeFromLeft (cols[c]).reduced (2.0f, 0.0f),
                                    juce::Justification::centredLeft);
                }

                g.setFont (juce::Font (juce::FontOptions (9.0f)));
                for (size_t i = 0; i < statuses.size() && area.getHeight() >= 22.0f; ++i)
                {
                    const auto& s = statuses[i];
                    auto r = area.removeFromTop (22.0f);
                    if (i % 2 == 1)
                    {
                        g.setColour (juce::Colour (0xfff6f8fa));
                        g.fillRect (r);
                    }

                    bool alarmed = false;
                    for (bool a : s.alarmActive)
                        alarmed = alarmed || a;

                    const auto fmt = [&] (double v) -> juce::String
                    { return (s.spl.hasSignal && v > -200.0) ? juce::String (v, 1) : juce::String ("-"); };

                    const juce::String lStats = fmt (s.spl.l10Db) + "/" + fmt (s.spl.l50Db) + "/" + fmt (s.spl.l90Db);
                    const juce::String cells[8] = {
                        s.config.label,
                        juce::String (s.config.inputChannel + 1),
                        fmt (s.spl.currentDb),
                        fmt (s.spl.leq1minDb),
                        fmt (s.spl.leq15minDb),
                        fmt (s.spl.peakDb),
                        lStats,
                        alarmed ? juce::String ("ALARM") : juce::String ("OK")
                    };

                    g.setColour (juce::Colours::black);
                    auto cr = r;
                    for (int c = 0; c < 8; ++c)
                    {
                        if (c == 7 && alarmed)
                            g.setColour (juce::Colours::red);
                        g.drawText (cells[c], cr.removeFromLeft (cols[c]).reduced (2.0f, 0.0f),
                                    juce::Justification::centredLeft, true);
                        g.setColour (juce::Colours::black);
                    }
                }
            },
            150.0f);
    }

private:
    struct Slot
    {
        MultiSplChannelConfig config;
        std::unique_ptr<RtaSplAnalyzer> analyzer;
        std::vector<bool> alarmLatches;
        std::deque<float> historyDb;
        double samplesSinceHistory = 0.0;
    };

    mutable std::mutex lock;
    double sampleRate = 48000.0;
    std::vector<Slot> slots;
};

} // namespace eeq::dsp
