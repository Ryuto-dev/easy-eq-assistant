#include "EQTab.h"

#include "ApplyValues.h"

#include "../Core/Exporters.h"
#include "../Core/Log.h"
#include "../DSP/RoomAcousticsAdvisor.h"
#include "Buttons.h"
#include "Strings.h"
#include "Theme.h"

#include <algorithm>
#include <cmath>

namespace eeq::ui
{

namespace
{
// 1/12オクターブのグリッド（補正EQ案の計算用。仕様 4.1 はスムージング1/6 oct を既定とする）
std::vector<double> makeEqGrid (double fMin, double fMax)
{
    std::vector<double> grid;
    const auto steps = (int) std::floor (std::log2 (fMax / fMin) * 12.0);

    for (int i = 0; i <= steps; ++i)
        grid.push_back (fMin * std::pow (2.0, (double) i / 12.0));

    return grid;
}

// 対数周波数スケールでの線形補間（ターゲット CSV 用）
double interpolateLogFreq (double freq, const std::vector<std::pair<double, double>>& points)
{
    if (points.empty())
        return 0.0;

    // 端値クランプ: 範囲外は最近傍の値を使用
    if (freq <= points.front().first)
        return points.front().second;
    if (freq >= points.back().first)
        return points.back().second;

    // 対数周波数で線形補間
    for (size_t i = 1; i < points.size(); ++i)
    {
        if (freq <= points[i].first)
        {
            const auto& a = points[i - 1];
            const auto& b = points[i];
            const auto logFa = std::log (a.first);
            const auto logFb = std::log (b.first);
            const auto logF = std::log (freq);
            const auto t = (logF - logFa) / std::max (1.0e-9, logFb - logFa);
            return a.second + (b.second - a.second) * t;
        }
    }

    return points.back().second;
}
} // namespace

namespace
{
bool parseBandValue (const juce::String& text, double& out)
{
    const auto trimmed = text.trim();

    if (! trimmed.containsAnyOf ("0123456789"))
        return false;

    out = trimmed.getDoubleValue();
    return std::isfinite (out);
}
} // namespace

struct EQTab::ProposalOutcome
{
    std::uint64_t generation = 0;
    bool valid = false;
    std::vector<double> gridFrequencies;
    std::vector<double> measuredDb;
    std::vector<double> weight;
    eeq::dsp::EQProposalResult result;
    eeq::dsp::geq::Settings geq;
    juce::String acousticsSummary;
};

/** 31バンド ミキサー GEQ のインタラクティブ・フェーダーバンク（Issue #182） */
class EQTab::GeqFaderBank final : public juce::Component
{
public:
    GeqFaderBank (eeq::dsp::geq::Settings& settingsRef, std::function<void()> onChangedCb)
        : geq (settingsRef), onChanged (std::move (onChangedCb))
    {
        styleButton (flatButton);
        flatButton.setButtonText (juce::String (u8"GEQ フラット"));
        flatButton.setTooltip (juce::String (u8"31バンド GEQ をすべて 0 dB に戻します"));
        flatButton.onClick = [this]
        {
            geq.resetFlat();
            hoverBand = -1;
            repaint();
            if (onChanged)
                onChanged();
        };
        addAndMakeVisible (flatButton);
    }

    void resized() override
    {
        auto top = getLocalBounds().removeFromTop (22);
        flatButton.setBounds (top.removeFromRight (92));
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        g.setColour (theme::get (theme::ColourId::panelBackground));
        g.fillRoundedRectangle (area, 6.0f);
        g.setColour (theme::get (theme::ColourId::controlOutline));
        g.drawRoundedRectangle (area.reduced (0.5f), 6.0f, 1.0f);

        auto top = getLocalBounds().removeFromTop (22).reduced (6, 2);
        top.removeFromRight (96);
        g.setFont (juce::Font (juce::FontOptions (11.5f, juce::Font::bold)));
        g.setColour (theme::get (theme::ColourId::text));
        juce::String header = juce::String (u8"ミキサー 31バンド GEQ");
        if (hoverBand >= 0 && hoverBand < eeq::dsp::geq::kBandCount)
        {
            const double gain = geq.gainsDb[(size_t) hoverBand];
            header << "  [" << eeq::dsp::geq::kLabels[(size_t) hoverBand] << " Hz: "
                   << (gain >= 0.0 ? "+" : "") << juce::String (gain, 1) << " dB]";
        }
        else
        {
            header << juce::String (u8"  (左ドラッグで微調整 / ダブルクリックで 0 dB)");
        }
        g.drawText (header, top, juce::Justification::centredLeft, true);

        const auto bank = faderArea().toFloat();
        if (bank.getWidth() < 60.0f || bank.getHeight() < 30.0f)
            return;

        // 0 dB / ±6 / ±12 dB ガイド線
        const float zeroY = bank.getCentreY();
        const float plus6Y = bank.getY() + bank.getHeight() * 0.25f;
        const float minus6Y = bank.getY() + bank.getHeight() * 0.75f;
        g.setColour (theme::get (theme::ColourId::grid).withAlpha (0.55f));
        g.drawHorizontalLine ((int) std::round (plus6Y), bank.getX(), bank.getRight());
        g.drawHorizontalLine ((int) std::round (minus6Y), bank.getX(), bank.getRight());
        g.setColour (theme::get (theme::ColourId::gridText).withAlpha (0.8f));
        g.drawHorizontalLine ((int) std::round (zeroY), bank.getX(), bank.getRight());

        g.setFont (juce::Font (juce::FontOptions (9.5f)));
        g.drawText ("+12", (int) bank.getX() - 26, (int) bank.getY() - 5, 24, 12, juce::Justification::centredRight);
        g.drawText ("0",   (int) bank.getX() - 26, (int) zeroY - 6, 24, 12, juce::Justification::centredRight);
        g.drawText ("-12", (int) bank.getX() - 26, (int) bank.getBottom() - 7, 24, 12, juce::Justification::centredRight);

        const float colW = bank.getWidth() / (float) eeq::dsp::geq::kBandCount;
        for (int i = 0; i < eeq::dsp::geq::kBandCount; ++i)
        {
            const float cx = bank.getX() + colW * ((float) i + 0.5f);
            g.setColour (theme::get (theme::ColourId::controlOutline).withAlpha (0.45f));
            g.drawVerticalLine ((int) std::round (cx), bank.getY(), bank.getBottom());

            const double gain = std::clamp (geq.gainsDb[(size_t) i], -12.0, 12.0);
            const float normY = zeroY - (float) (gain / 12.0) * (bank.getHeight() * 0.5f);

            if (std::abs (gain) >= 0.05)
            {
                const float barW = juce::jmax (3.0f, colW * 0.45f);
                const float barY = std::min (zeroY, normY);
                const float barH = std::max (2.0f, std::abs (normY - zeroY));
                g.setColour (gain >= 0.0 ? theme::get (theme::ColourId::accent) : theme::get (theme::ColourId::accent2));
                g.fillRect (cx - barW * 0.5f, barY, barW, barH);
            }

            const float thumbW = juce::jmax (5.0f, colW * 0.7f);
            g.setColour (i == hoverBand ? theme::get (theme::ColourId::warn) : theme::get (theme::ColourId::text));
            g.fillRoundedRectangle (cx - thumbW * 0.5f, normY - 2.0f, thumbW, 4.0f, 1.5f);

            if (i % 3 == 0)
            {
                g.setColour (theme::get (theme::ColourId::gridText));
                g.setFont (juce::Font (juce::FontOptions (9.0f)));
                g.drawText (eeq::dsp::geq::kLabels[(size_t) i],
                            (int) std::round (cx - colW * 1.4f), (int) bank.getBottom() + 2,
                            (int) std::round (colW * 2.8f), 12, juce::Justification::centred, false);
            }
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const int band = bandAt (e.x);
        if (band != hoverBand)
        {
            hoverBand = band;
            repaint();
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoverBand != -1)
        {
            hoverBand = -1;
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragBand = bandAt (e.x);
        if (dragBand >= 0 && e.mods.isLeftButtonDown())
            applyY (dragBand, (float) e.y);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragBand >= 0 && e.mods.isLeftButtonDown())
            applyY (dragBand, (float) e.y);
    }

    void mouseUp (const juce::MouseEvent&) override { dragBand = -1; }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const int band = bandAt (e.x);
        if (band >= 0 && band < eeq::dsp::geq::kBandCount)
        {
            geq.gainsDb[(size_t) band] = 0.0;
            geq.enabled = geq.hasActiveBands();
            hoverBand = band;
            repaint();
            if (onChanged)
                onChanged();
        }
    }

private:
    juce::Rectangle<int> faderArea() const noexcept
    {
        auto area = getLocalBounds();
        area.removeFromTop (26);
        area.removeFromBottom (16);
        area.removeFromLeft (28);
        area.removeFromRight (8);
        return area;
    }

    int bandAt (int x) const noexcept
    {
        const auto area = faderArea();
        if (area.getWidth() <= 0 || x < area.getX() || x >= area.getRight())
            return -1;
        const int idx = (x - area.getX()) * eeq::dsp::geq::kBandCount / area.getWidth();
        return juce::jlimit (0, eeq::dsp::geq::kBandCount - 1, idx);
    }

    void applyY (int band, float y)
    {
        const auto area = faderArea().toFloat();
        if (area.getHeight() <= 1.0f || band < 0 || band >= eeq::dsp::geq::kBandCount)
            return;

        const double norm = 1.0 - (double) juce::jlimit (0.0f, 1.0f, (y - area.getY()) / area.getHeight());
        const double rawDb = (norm * 2.0 - 1.0) * 12.0;
        const double q = geq.quantizeGain (rawDb, true);
        geq.gainsDb[(size_t) band] = q;
        geq.enabled = geq.hasActiveBands();
        hoverBand = band;
        repaint();
        if (onChanged)
            onChanged();
    }

    eeq::dsp::geq::Settings& geq;
    std::function<void()> onChanged;
    juce::TextButton flatButton;
    int hoverBand = -1;
    int dragBand = -1;
};

// #178-1: 空間平均・対数平滑・PEQ 最適化をバックグラウンドスレッドで実行するワーカー
class EQTab::ProposalWorker final : public juce::Thread
{
public:
    struct Request
    {
        std::uint64_t generation = 0;
        std::vector<eeq::dsp::SpectrumFrame> spatialFrames; // 2点以上なら空間平均を行う
        eeq::dsp::SpectrumFrame singleFrame;
        int smoothingDenom = 6;
        double fMin = 40.0;
        double fMax = 16000.0;
        double coherenceThreshold = 0.8;
        std::vector<eeq::dsp::GridPoint> targetPoints;
        int maxBands = 8;
        int eqMode = 1; // 1: PEQ のみ, 2: PEQ + ミキサー GEQ, 3: ミキサー GEQ のみ
        eeq::dsp::geq::Topology geqTopology = eeq::dsp::geq::Topology::constantQ;
        double geqStepDb = 0.5;
        bool allowValleyBoost = false;
        bool resonanceAware = false;
        bool audiencePredict = false;
        eeq::dsp::acoustics::AudiencePredictionInput audienceInput;
        std::vector<eeq::dsp::peq::Band> existingBands;
        eeq::dsp::ExistingEqMode existingEqMode = eeq::dsp::ExistingEqMode::ignore;
        // 補正情報
        bool applySystemCorrection = false;
        const eeq::core::SystemCorrection* correction = nullptr;
        std::uint64_t correctionGeneration = 0;
        eeq::core::SystemCorrection::ReferenceMode referenceMode = eeq::core::SystemCorrection::ReferenceMode::internal;
        std::shared_ptr<const eeq::core::MicCalibration> micCal;
        juce::Component::SafePointer<EQTab> owner;
    };

    ProposalWorker() : juce::Thread ("EQ proposal worker") {}
    // タイムアウトで強制終了すると、破棄中のメンバへ run() がアクセスしてデータレースになるため、
    // run() の完了まで待つ（threadShouldExit() は run() 内の随所で確認している）。
    ~ProposalWorker() override { stopThread (-1); }

    void submit (Request req)
    {
        {
            const juce::ScopedLock sl (lock);
            pending = std::move (req);
            hasPending = true;
        }
        notify();
    }

private:
    void run() override
    {
        while (! threadShouldExit())
        {
            Request req;
            bool got = false;
            {
                const juce::ScopedLock sl (lock);
                if (hasPending)
                {
                    req = std::move (pending);
                    hasPending = false;
                    got = true;
                }
            }

            if (! got)
            {
                wait (100);
                continue;
            }

            ProposalOutcome outcome;
            outcome.generation = req.generation;

            eeq::dsp::SpectrumFrame frame = req.singleFrame;

            if (req.spatialFrames.size() >= 2)
            {
                const auto& first = req.spatialFrames.front();
                frame = first;
                const auto bins = first.transfer.size();
                const auto n = (double) req.spatialFrames.size();

                for (size_t k = 0; k < bins; ++k)
                {
                    if (threadShouldExit())
                        return;

                    double power = 0.0, coherence = 0.0, refPower = 0.0, measPower = 0.0;
                    std::complex<double> unit;

                    for (const auto& s : req.spatialFrames)
                    {
                        const std::complex<double> h (s.transfer[k].real(), s.transfer[k].imag());
                        power += std::norm (h);
                        const auto magnitude = std::abs (h);

                        if (magnitude > 0.0)
                            unit += h / magnitude;

                        coherence += s.coherence[k];
                        refPower += std::pow (10.0, s.refPowerDb[k] / 10.0);
                        measPower += std::pow (10.0, s.measPowerDb[k] / 10.0);
                    }

                    const auto magnitude = std::sqrt (power / n);
                    const auto phase = std::abs (unit) > 0.0 ? std::arg (unit) : 0.0;
                    const auto h = std::polar (magnitude, phase);
                    frame.transfer[k] = { (float) h.real(), (float) h.imag() };
                    frame.magnitudeDb[k] = (float) (20.0 * std::log10 (std::max (magnitude, 1.0e-9)));
                    frame.phaseDeg[k] = (float) (phase * 180.0 / juce::MathConstants<double>::pi);
                    frame.coherence[k] = (float) (coherence / n);
                    frame.refPowerDb[k] = (float) (10.0 * std::log10 (std::max (refPower / n, 1.0e-30)));
                    frame.measPowerDb[k] = (float) (10.0 * std::log10 (std::max (measPower / n, 1.0e-30)));
                }
                frame.averages = (int) n;
            }

            if (threadShouldExit())
                return;

            if (frame.averages >= 2)
            {
                // システム補正が有効なら補正後のカーブに対して EQ 案を作る（仕様 6.1）
                if (req.applySystemCorrection && req.correction != nullptr
                    && req.correction->isActive()
                    && req.correction->getGeneration() == req.correctionGeneration
                    && req.correction->matches (frame, req.referenceMode))
                {
                    eeq::dsp::SpectrumFrame corrected;
                    req.correction->apply (frame, corrected, true);
                    frame = std::move (corrected);
                }

                // マイク補正（表示と同じ）
                if (req.micCal != nullptr)
                    req.micCal->applyTo (frame);

                const auto smoothed = eeq::dsp::smoothToLogGrid (
                    frame, req.smoothingDenom, req.fMin, req.fMax,
                    (int) makeEqGrid (req.fMin, req.fMax).size());

                outcome.gridFrequencies.reserve (smoothed.size());
                outcome.measuredDb.reserve (smoothed.size());
                outcome.weight.reserve (smoothed.size());

                for (const auto& point : smoothed)
                {
                    outcome.gridFrequencies.push_back (point.freq);
                    outcome.measuredDb.push_back (20.0 * std::log10 (std::max (std::abs (point.h), 1.0e-9)));

                    const auto loGate = std::max (0.0, req.coherenceThreshold - 0.25);
                    double w = 1.0;
                    if ((double) point.coherence < req.coherenceThreshold)
                    {
                        if ((double) point.coherence <= loGate || req.coherenceThreshold <= loGate)
                            w = 0.0;
                        else
                        {
                            const auto t = ((double) point.coherence - loGate) / (req.coherenceThreshold - loGate);
                            w = t * t * (3.0 - 2.0 * t);
                        }
                    }
                    outcome.weight.push_back (w);
                }

                std::vector<double> targetDb (outcome.gridFrequencies.size(), 0.0);

                if ((int) req.targetPoints.size() == (int) outcome.gridFrequencies.size())
                {
                    for (size_t i = 0; i < outcome.gridFrequencies.size(); ++i)
                        targetDb[i] = 20.0 * std::log10 (std::max (std::abs (req.targetPoints[i].h), 1.0e-9));
                }
                else if (! req.targetPoints.empty())
                {
                    std::vector<std::pair<double, double>> targetPairs;
                    targetPairs.reserve (req.targetPoints.size());
                    for (const auto& tp : req.targetPoints)
                        targetPairs.push_back ({ tp.freq, 20.0 * std::log10 (std::max (std::abs (tp.h), 1.0e-9)) });

                    for (size_t i = 0; i < outcome.gridFrequencies.size(); ++i)
                        targetDb[i] = interpolateLogFreq (outcome.gridFrequencies[i], targetPairs);
                }

                if (threadShouldExit())
                    return;

                auto effectiveMeasuredDb = outcome.measuredDb;
                auto effectiveWeights = outcome.weight;
                std::vector<eeq::dsp::acoustics::ResonanceMode> detectedModes;
                juce::StringArray notes;

                if (req.resonanceAware)
                {
                    detectedModes = eeq::dsp::acoustics::detectResonances (frame, nullptr, req.fMin, req.fMax);
                    if (! detectedModes.empty())
                    {
                        effectiveWeights = eeq::dsp::acoustics::buildResonanceAwareWeights (
                            outcome.gridFrequencies, effectiveWeights, detectedModes, 2.5);
                        notes.add (juce::String (u8"共振") + juce::String ((int) detectedModes.size()) + juce::String (u8"件"));
                    }
                }

                if (req.audiencePredict && req.audienceInput.audienceCount > 0)
                {
                    const auto deltaDb = eeq::dsp::acoustics::predictAudienceDeltaDb (
                        outcome.gridFrequencies, req.audienceInput);
                    for (size_t i = 0; i < effectiveMeasuredDb.size(); ++i)
                        effectiveMeasuredDb[i] += deltaDb[i];
                    notes.add (juce::String (u8"観客") + juce::String (req.audienceInput.audienceCount) + juce::String (u8"人補正"));
                }

                outcome.weight = effectiveWeights;
                if (! notes.isEmpty())
                    outcome.acousticsSummary = " (" + notes.joinIntoString (" / ") + ")";

                eeq::dsp::EQProposalInput input;
                input.frequency = outcome.gridFrequencies;
                input.measuredDb = effectiveMeasuredDb;
                input.targetDb = targetDb;
                input.weight = effectiveWeights;
                input.sampleRate = frame.sampleRate;
                input.minFrequency = req.fMin;
                input.maxFrequency = req.fMax;
                input.maxBands = req.eqMode == 3 ? 0 : req.maxBands;
                input.allowValleyBoost = req.allowValleyBoost;
                input.existingBands = std::move (req.existingBands);
                input.existingEqMode = req.existingEqMode;

                outcome.result = eeq::dsp::proposeEQ (input);

                // ハウリングリスク帯域（±1/8 oct）では正ゲインのブーストを抑制する（#158）
                if (req.resonanceAware && ! detectedModes.empty())
                {
                    const double guardOct = 0.125;
                    for (auto& band : outcome.result.bands)
                    {
                        if (band.gainDb <= 0.0 || band.frequency <= 0.0)
                            continue;
                        for (const auto& m : detectedModes)
                        {
                            if (m.highRingRisk && std::abs (std::log2 (band.frequency / m.frequencyHz)) <= guardOct)
                            {
                                band.gainDb = 0.0;
                                band.enabled = false;
                                break;
                            }
                        }
                    }
                }

                outcome.geq.topology = req.geqTopology;
                outcome.geq.stepDb = req.geqStepDb;
                if (req.eqMode == 2 || req.eqMode == 3)
                {
                    eeq::dsp::geq::ProposalOptions geqOpt;
                    geqOpt.topology = req.geqTopology;
                    geqOpt.stepDb = req.geqStepDb;
                    geqOpt.allowValleyBoost = req.allowValleyBoost;
                    geqOpt.minFreqHz = req.fMin;
                    geqOpt.maxFreqHz = req.fMax;
                    geqOpt.sampleRate = frame.sampleRate;
                    outcome.geq = eeq::dsp::geq::propose (outcome.gridFrequencies, outcome.result.residualDb,
                                                          outcome.weight, geqOpt);

                    if (req.resonanceAware && ! detectedModes.empty())
                    {
                        const double guardOct = 0.125;
                        for (int bi = 0; bi < eeq::dsp::geq::kBandCount; ++bi)
                        {
                            if (outcome.geq.gainsDb[(size_t) bi] <= 0.0)
                                continue;
                            for (const auto& m : detectedModes)
                            {
                                if (m.highRingRisk
                                    && std::abs (std::log2 (eeq::dsp::geq::kFrequencies[(size_t) bi] / m.frequencyHz)) <= guardOct)
                                {
                                    outcome.geq.gainsDb[(size_t) bi] = 0.0;
                                    break;
                                }
                            }
                        }
                        outcome.geq.enabled = outcome.geq.hasActiveBands();
                    }

                    double maxCombinedResidual = 0.0;
                    for (size_t i = 0; i < outcome.gridFrequencies.size(); ++i)
                    {
                        const double f = outcome.gridFrequencies[i];
                        if (f < req.fMin || f > req.fMax || outcome.weight[i] <= 0.0)
                            continue;
                        const double r = outcome.result.residualDb[i]
                                         - eeq::dsp::geq::magnitudeDbAt (outcome.geq, f, frame.sampleRate);
                        maxCombinedResidual = std::max (maxCombinedResidual, std::abs (r));
                    }
                    outcome.result.converged = maxCombinedResidual <= input.residualToleranceDb;
                }
                else
                {
                    outcome.geq.resetFlat();
                }

                outcome.measuredDb = std::move (effectiveMeasuredDb);
                outcome.valid = true;
            }

            if (threadShouldExit())
                return;

            auto safeOwner = req.owner;
            auto sharedOutcome = std::make_shared<ProposalOutcome> (std::move (outcome));
            juce::MessageManager::callAsync ([safeOwner, sharedOutcome]
            {
                if (safeOwner != nullptr)
                    safeOwner->applyProposalOutcome (*sharedOutcome);
            });
        }
    }

    juce::CriticalSection lock;
    Request pending;
    bool hasPending = false;
};

EQTab::EQTab (UiContext& context)
    : ctx (context)
{
    leftViewport.setViewedComponent (&leftContent, false);
    leftViewport.setScrollBarsShown (true, false);
    leftViewport.setScrollBarThickness (8);
    addAndMakeVisible (leftViewport);

    // ---- 入力 ----
    targetTitle.setText (strings::eqTargetLabel, juce::dontSendNotification);
    styleLabel (targetTitle, 12.0f, false);
    targetTitle.setTooltip (strings::eqTooltipTarget);
    leftContent.addAndMakeVisible (targetTitle);

    targetCombo.addItem (strings::eqTargetFlat, 1);
    targetCombo.addItem (strings::eqTargetTilt, 2);
    targetCombo.addItem (strings::eqTargetCsv, 3);
    targetCombo.setSelectedId (1, juce::dontSendNotification);
    styleCombo (targetCombo);
    targetCombo.onChange = [this] { buildTargetPoints(); saveTargetToVenue(); };
    targetCombo.setTooltip (strings::eqTooltipTarget);
    leftContent.addAndMakeVisible (targetCombo);

    tiltTitle.setText (strings::eqTargetTiltLabel, juce::dontSendNotification);
    styleLabel (tiltTitle);
    tiltTitle.setTooltip (strings::eqTooltipTarget);
    leftContent.addAndMakeVisible (tiltTitle);

    styleTextEditor (tiltEditor);
    tiltEditor.setText ("-1.0", juce::dontSendNotification);
    tiltEditor.setInputRestrictions (8, "0123456789.-");
    tiltEditor.onTextChange = [this] { buildTargetPoints(); saveTargetToVenue(); };
    tiltEditor.setTooltip (strings::eqTooltipTarget);
    leftContent.addAndMakeVisible (tiltEditor);

    styleButton (targetCsvButton);
    targetCsvButton.setButtonText (strings::eqTargetCsv);
    targetCsvButton.onClick = [this] { loadTargetCsv(); };
    targetCsvButton.setTooltip (strings::eqTooltipTarget);
    leftContent.addAndMakeVisible (targetCsvButton);

    rangeTitle.setText (strings::eqRangeLabel, juce::dontSendNotification);
    styleLabel (rangeTitle);
    rangeTitle.setTooltip (strings::eqTooltipRange);
    leftContent.addAndMakeVisible (rangeTitle);

    styleTextEditor (minFreqEditor);
    styleTextEditor (maxFreqEditor);
    minFreqEditor.setText ("40", juce::dontSendNotification);
    maxFreqEditor.setText ("16000", juce::dontSendNotification);
    minFreqEditor.setInputRestrictions (7, "0123456789.");
    maxFreqEditor.setInputRestrictions (7, "0123456789.");
    minFreqEditor.setTooltip (strings::eqTooltipRange);
    maxFreqEditor.setTooltip (strings::eqTooltipRange);

    // 補正範囲を変えたらターゲットカーブも作り直す（グラフの重ね描きと提案の両方が変わる）
    minFreqEditor.onTextChange = [this] { buildTargetPoints(); updateEqGraph(); saveTargetToVenue(); };
    maxFreqEditor.onTextChange = [this] { buildTargetPoints(); updateEqGraph(); saveTargetToVenue(); };
    leftContent.addAndMakeVisible (minFreqEditor);
    leftContent.addAndMakeVisible (maxFreqEditor);

    coherenceTitle.setText (strings::eqCoherenceGateLabel, juce::dontSendNotification);
    styleLabel (coherenceTitle);
    coherenceTitle.setTooltip (strings::eqTooltipCoherence);
    leftContent.addAndMakeVisible (coherenceTitle);

    styleTextEditor (coherenceEditor);
    coherenceEditor.setText ("0.8", juce::dontSendNotification); // 既定 0.8（仕様 4.1）
    coherenceEditor.setInputRestrictions (6, "0123456789.");
    coherenceEditor.setTooltip (strings::eqTooltipCoherence);
    leftContent.addAndMakeVisible (coherenceEditor);

    maxBandsTitle.setText (strings::eqMaxBandsLabel, juce::dontSendNotification);
    styleLabel (maxBandsTitle);
    maxBandsTitle.setTooltip (strings::eqTooltipBands);
    leftContent.addAndMakeVisible (maxBandsTitle);

    styleSlider (maxBandsSlider);
    maxBandsSlider.setRange (1.0, 8.0, 1.0); // 最大 8 帯域（仕様 4.3）
    maxBandsSlider.setValue (8.0, juce::dontSendNotification);
    maxBandsSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 40, 20);
    maxBandsSlider.setTooltip (strings::eqTooltipBands);
    leftContent.addAndMakeVisible (maxBandsSlider);

    eqModeLabel.setText (juce::String (u8"提案方式"), juce::dontSendNotification);
    styleLabel (eqModeLabel);
    leftContent.addAndMakeVisible (eqModeLabel);

    eqModeCombo.addItem (juce::String (u8"PEQ のみ"), 1);
    eqModeCombo.addItem (juce::String (u8"PEQ + ミキサー GEQ"), 2);
    eqModeCombo.addItem (juce::String (u8"ミキサー GEQ のみ"), 3);
    eqModeCombo.setSelectedId (1, juce::dontSendNotification);
    styleCombo (eqModeCombo);
    eqModeCombo.setTooltip (juce::String (u8"卓のプロセッサー PEQ とミキサー 31バンド GEQ の併用方法を選びます"));
    eqModeCombo.onChange = [this]
    {
        const int mode = eqModeCombo.getSelectedId();
        maxBandsSlider.setEnabled (mode != 3);
        const bool useGeq = mode != 1;
        geqTopologyCombo.setEnabled (useGeq);
        geqStepCombo.setEnabled (useGeq);
        resized();
        repaint();
    };
    leftContent.addAndMakeVisible (eqModeCombo);

    geqOptionLabel.setText (juce::String (u8"GEQ 特性"), juce::dontSendNotification);
    styleLabel (geqOptionLabel);
    leftContent.addAndMakeVisible (geqOptionLabel);

    geqTopologyCombo.addItem ("Constant-Q", 1);
    geqTopologyCombo.addItem ("Proportional-Q", 2);
    geqTopologyCombo.setSelectedId (1, juce::dontSendNotification);
    styleCombo (geqTopologyCombo);
    geqTopologyCombo.setEnabled (false);
    geqTopologyCombo.onChange = [this]
    {
        ctx.state.proposedGeq.topology = geqTopologyCombo.getSelectedId() == 2
                                             ? eeq::dsp::geq::Topology::proportionalQ
                                             : eeq::dsp::geq::Topology::constantQ;
        updatePrediction();
    };
    leftContent.addAndMakeVisible (geqTopologyCombo);

    geqStepCombo.addItem ("0.5 dB", 1);
    geqStepCombo.addItem ("1.0 dB", 2);
    geqStepCombo.addItem (juce::String (u8"連続"), 3);
    geqStepCombo.setSelectedId (1, juce::dontSendNotification);
    styleCombo (geqStepCombo);
    geqStepCombo.setEnabled (false);
    geqStepCombo.onChange = [this]
    {
        const int sid = geqStepCombo.getSelectedId();
        ctx.state.proposedGeq.stepDb = sid == 1 ? 0.5 : (sid == 2 ? 1.0 : 0.0);
    };
    leftContent.addAndMakeVisible (geqStepCombo);

    styleToggle (valleyBoostToggle);
    valleyBoostToggle.setButtonText (strings::eqValleyBoostToggle);
    valleyBoostToggle.setTooltip (strings::eqTooltipValley);
    leftContent.addAndMakeVisible (valleyBoostToggle);

    styleToggle (resonanceAwareToggle);
    resonanceAwareToggle.setButtonText (juce::String (u8"共振・ハウリング優先カット"));
    resonanceAwareToggle.setTooltip (juce::String (u8"鋭い共振ピークを検出し、優先的なカットとブースト抑制を行います（#156/#158）"));
    leftContent.addAndMakeVisible (resonanceAwareToggle);

    styleToggle (audiencePredictToggle);
    audiencePredictToggle.setButtonText (juce::String (u8"観客入り予測補正"));
    audiencePredictToggle.setTooltip (juce::String (u8"空席測定に満席時の吸音・高域減衰予測を織り込んで EQ 案を計算します（#157）"));
    leftContent.addAndMakeVisible (audiencePredictToggle);

    styleTextEditor (audienceCountEditor);
    audienceCountEditor.setText ("200", juce::dontSendNotification);
    audienceCountEditor.setInputRestrictions (6, "0123456789");
    audienceCountEditor.setTooltip (juce::String (u8"想定観客数（人）"));
    leftContent.addAndMakeVisible (audienceCountEditor);

    styleAccentButton (createButton);
    createButton.setButtonText (strings::eqCreateButton);
    createButton.onClick = [this] { runProposal(); };
    createButton.setTooltip (strings::eqTooltipCreate);
    leftContent.addAndMakeVisible (createButton);

    // 対象トレース選択コンボ（測定停止後や空間平均後でも EQ 案を作成可能にする）
    targetTraceLabel.setText (u8"対象トレース", juce::dontSendNotification);
    styleLabel (targetTraceLabel);
    targetTraceLabel.setTooltip (u8"EQ案を作成する対象のトレースを選択");
    leftContent.addAndMakeVisible (targetTraceLabel);

    styleCombo (targetTraceCombo);
    targetTraceCombo.setTooltip (u8"EQ案を作成する対象のトレースを選択");
    targetTraceCombo.onChange = [this] { buildTargetPoints(); updateEqGraph(); };
    leftContent.addAndMakeVisible (targetTraceCombo);
    refreshTargetTraceCombo();

    // 既存 EQ（W7-4 / Issue #164）: 卓・プロセッサーに既に入っている EQ を考慮する
    existingTitle.setText (juce::String (u8"既存 EQ"), juce::dontSendNotification);
    styleLabel (existingTitle, 12.0f, false);
    existingTitle.setTooltip (juce::String (u8"測定時に既に掛かっている EQ の扱いを選びます"));
    leftContent.addAndMakeVisible (existingTitle);

    existingModeCombo.addItem (juce::String (u8"考慮しない"), 1);
    existingModeCombo.addItem (juce::String (u8"既存を維持して追加"), 2);
    existingModeCombo.addItem (juce::String (u8"既存を外して全体再計算"), 3);
    existingModeCombo.setSelectedId (1, juce::dontSendNotification);
    styleCombo (existingModeCombo);
    existingModeCombo.setTooltip (juce::String (u8"既存 EQ を無視するか、維持したまま追加するか、外して全体を再計算するか"));
    leftContent.addAndMakeVisible (existingModeCombo);

    styleButton (existingLoadButton);
    existingLoadButton.setButtonText (juce::String (u8"記録済み EQ を読込"));
    existingLoadButton.setTooltip (juce::String (u8"現在の系統に記録されている EQ を読み込みます"));
    existingLoadButton.onClick = [this] { loadExistingEqFromProject(); };
    leftContent.addAndMakeVisible (existingLoadButton);

    styleButton (existingClearButton);
    existingClearButton.setButtonText (juce::String (u8"クリア"));
    existingClearButton.setTooltip (juce::String (u8"既存 EQ の入力を消します"));
    existingClearButton.onClick = [this]
    {
        existingBands.clear();
        existingBandsEditor.clear();
        updateExistingCountLabel();
    };
    leftContent.addAndMakeVisible (existingClearButton);

    styleTextEditor (existingBandsEditor);
    existingBandsEditor.setMultiLine (true, true);
    existingBandsEditor.setReturnKeyStartsNewLine (true);
    existingBandsEditor.setScrollbarsShown (true);
    existingBandsEditor.setTextToShowWhenEmpty (juce::String (u8"freq,gain,Q（1行に1バンド）"), theme::get (theme::ColourId::textDim));
    existingBandsEditor.setTooltip (juce::String (u8"既存 EQ を 1 行に 周波数(Hz),ゲイン(dB),Q の順で入力（Q 省略時 1.0）"));
    existingBandsEditor.onTextChange = [this] { updateExistingBandsFromEditor(); };
    leftContent.addAndMakeVisible (existingBandsEditor);

    existingCountLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    existingCountLabel.setFont (juce::Font (juce::FontOptions (11.0f)));
    leftContent.addAndMakeVisible (existingCountLabel);
    updateExistingCountLabel();

    // Issue #149: EQ専用グラフ
    addAndMakeVisible (eqGraph);

    styleLabel (levelAlignLabel);
    levelAlignLabel.setTooltip (strings::eqLevelAlignTooltip);
    leftContent.addAndMakeVisible (levelAlignLabel);

    // ---- 帯域一覧 ----
    bandTitle.setText (strings::eqSection, juce::dontSendNotification);
    styleLabel (bandTitle, 12.0f, false);
    bandContent.addAndMakeVisible (bandTitle);

    // ビューポートで 1100px 見切れ対策
    bandViewport.setViewedComponent (&bandContent, false);
    bandViewport.setScrollBarsShown (true, false);
    bandViewport.setScrollBarThickness (8);
    addAndMakeVisible (bandViewport);

    bandList.setColour (juce::ListBox::backgroundColourId, theme::get (theme::ColourId::panelBackground));
    bandList.setRowHeight (22);
    bandContent.addAndMakeVisible (bandList);

    selectedLabel.setText ({}, juce::dontSendNotification);
    selectedLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    selectedLabel.setFont (juce::Font (juce::FontOptions (11.0f)));
    bandContent.addAndMakeVisible (selectedLabel);

    bandTypeCombo.addItem (strings::eqBell, 1);
    bandTypeCombo.addItem (strings::eqLowShelf, 2);
    bandTypeCombo.addItem (strings::eqHighShelf, 3);
    bandTypeCombo.addItem (strings::eqLowPass, 4);
    bandTypeCombo.addItem (strings::eqHighPass, 5);
    styleCombo (bandTypeCombo);
    bandTypeCombo.onChange = [this]
    {
        const auto selected = bandList.getSelectedRow();

        if (selected >= 0 && selected < (int) ctx.state.proposedBands.size())
        {
            auto& band = ctx.state.proposedBands[(size_t) selected];
            band.type = (eeq::dsp::peq::Band::Type) (bandTypeCombo.getSelectedId() - 1);
            updatePrediction();
        }
    };
    bandContent.addAndMakeVisible (bandTypeCombo);

    for (auto* editor : { &bandFreqEditor, &bandGainEditor, &bandQEditor })
    {
        styleTextEditor (*editor);
        bandContent.addAndMakeVisible (*editor);
    }

    // 単位が分かるよう、空欄のときに単位を出し、ツールチップでも示す（issue #140）
    bandFreqEditor.setTextToShowWhenEmpty ("Hz", theme::get (theme::ColourId::textDim));
    bandGainEditor.setTextToShowWhenEmpty ("dB", theme::get (theme::ColourId::textDim));
    bandQEditor.setTextToShowWhenEmpty ("Q", theme::get (theme::ColourId::textDim));
    bandFreqEditor.setTooltip (strings::eqBandFreqTooltip);
    bandGainEditor.setTooltip (strings::eqBandGainTooltip);
    bandQEditor.setTooltip (strings::eqBandQTooltip);

    bandFreqEditor.setInputRestrictions (9, "0123456789.");
    bandGainEditor.setInputRestrictions (8, "0123456789.-");
    bandQEditor.setInputRestrictions (8, "0123456789.");

    bandFreqEditor.onTextChange = [this]
    {
        const auto selected = bandList.getSelectedRow();

        if (selected >= 0 && selected < (int) ctx.state.proposedBands.size())
        {
            // 空欄・入力途中の値は反映しない（issue #140: 0 Hz / Q 0 になり予測が NaN になっていた）
            double value = 0.0;

            if (! parseBandValue (bandFreqEditor.getText(), value))
                return;

            ctx.state.proposedBands[(size_t) selected].frequency = juce::jlimit (10.0, ctx.engine.getCurrentSampleRate() * 0.45, value);
            // 編集中の帯域を追従させる。同じ周波数なら元の順番を保つ。
            auto& bands = ctx.state.proposedBands;
            const auto frequency = bands[(size_t) selected].frequency;
            int newRow = 0;
            for (int i = 0; i < (int) bands.size(); ++i)
                if (bands[(size_t) i].frequency < frequency || (i < selected && bands[(size_t) i].frequency == frequency))
                    ++newRow;
            if (newRow != selected)
            {
                eeq::dsp::peq::sortByFrequency (bands);
                bandList.selectRow (newRow);
                selectedLabel.setText (juce::String (u8"帯域 ") + juce::String (newRow + 1) + juce::String (u8" を編集"), juce::dontSendNotification);
            }
            updatePrediction();
        }
    };
    bandGainEditor.onTextChange = [this]
    {
        const auto selected = bandList.getSelectedRow();

        if (selected >= 0 && selected < (int) ctx.state.proposedBands.size())
        {
            // 空欄・入力途中の値は反映しない（issue #140: 0 Hz / Q 0 になり予測が NaN になっていた）
            double value = 0.0;

            if (! parseBandValue (bandGainEditor.getText(), value))
                return;

            ctx.state.proposedBands[(size_t) selected].gainDb = juce::jlimit (-24.0, 24.0, value);
            updatePrediction();
        }
    };
    bandQEditor.onTextChange = [this]
    {
        const auto selected = bandList.getSelectedRow();

        if (selected >= 0 && selected < (int) ctx.state.proposedBands.size())
        {
            // 空欄・入力途中の値は反映しない（issue #140: 0 Hz / Q 0 になり予測が NaN になっていた）
            double value = 0.0;

            if (! parseBandValue (bandQEditor.getText(), value))
                return;

            ctx.state.proposedBands[(size_t) selected].q = juce::jlimit (0.1, 30.0, value);
            updatePrediction();
        }
    };

    styleToggle (bandEnableToggle);
    bandEnableToggle.setButtonText ("ON/OFF");
    bandEnableToggle.onClick = [this]
    {
        const auto selected = bandList.getSelectedRow();

        if (selected >= 0 && selected < (int) ctx.state.proposedBands.size())
        {
            ctx.state.proposedBands[(size_t) selected].enabled = bandEnableToggle.getToggleState();
            updatePrediction();
        }
    };
    bandContent.addAndMakeVisible (bandEnableToggle);

    convergenceLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    leftContent.addAndMakeVisible (convergenceLabel);

    geqFaderBank = std::make_unique<GeqFaderBank> (ctx.state.proposedGeq, [this]
    {
        const bool canExport = ! ctx.state.proposedBands.empty() || ctx.state.proposedGeq.hasActiveBands();
        exportCsvButton.setEnabled (canExport);
        exportTextButton.setEnabled (canExport);
        recordButton.setButtonText (strings::applyRecordEq);
        recordButton.setEnabled (canExport);
        updatePrediction();
    });
    bandContent.addChildComponent (geqFaderBank.get());

    styleButton (exportCsvButton);
    exportCsvButton.setButtonText (strings::eqExportCsv);
    exportCsvButton.onClick = [this] { exportCsv(); };
    bandContent.addAndMakeVisible (exportCsvButton);
    exportCsvButton.setEnabled (! ctx.state.proposedBands.empty() || ctx.state.proposedGeq.hasActiveBands());

    styleButton (exportTextButton);
    exportTextButton.setButtonText (strings::eqExportText);
    exportTextButton.onClick = [this] { exportText(); };
    bandContent.addAndMakeVisible (exportTextButton);
    exportTextButton.setEnabled (! ctx.state.proposedBands.empty() || ctx.state.proposedGeq.hasActiveBands());

    // 「入れる値」へ記録（2026-11 リデザイン）: 測定中の系統の EQ として残す
    styleButton (recordButton, {}, "accent");
    recordButton.setButtonText (strings::applyRecordEq);
    recordButton.setTooltip (strings::applyRecordEqTooltip);
    recordButton.onClick = [this]
    {
        applyvalues::recordEqAndGeq (ctx, ctx.state.currentSystemName, ctx.state.proposedBands, ctx.state.proposedGeq);
        recordButton.setButtonText (strings::applyRecordedShort);
    };
    bandContent.addAndMakeVisible (recordButton);
    recordButton.setEnabled (! ctx.state.proposedBands.empty() || ctx.state.proposedGeq.hasActiveBands());

    buildTargetPoints();

    proposalWorker = std::make_unique<ProposalWorker>();
    proposalWorker->startThread (juce::Thread::Priority::normal);
}

EQTab::~EQTab()
{
    if (proposalWorker != nullptr)
        proposalWorker->stopThread (-1);
}

void EQTab::refreshTargetTraceCombo()
{
    targetTraceCombo.clear (juce::dontSendNotification);

    // 現在のライブ測定
    targetTraceCombo.addItem (u8"現在のライブ測定", 1);

    // スナップショット
    auto& snapshots = ctx.project.snapshots();
    for (size_t i = 0; i < snapshots.size(); ++i)
    {
        targetTraceCombo.addItem (snapshots[i].name, (int) i + 2);
    }

    // 空間平均トレース（表示中のスナップショットから作成）
    // 既に平均トレースがスナップショットとして保存されている場合はそちらが使われる
    int avgId = (int) snapshots.size() + 2;
    bool hasAverage = false;
    for (const auto& s : snapshots)
    {
        if (s.name.contains (juce::String (u8"平均")))
        {
            hasAverage = true;
            break;
        }
    }
    if (!hasAverage && snapshots.size() >= 2)
    {
        targetTraceCombo.addItem (juce::String (u8"空間平均（表示中のスナップショット）"), avgId);
    }

    targetTraceCombo.setSelectedId (1, juce::dontSendNotification);
}

eeq::dsp::ExistingEqMode EQTab::selectedExistingEqMode() const
{
    switch (existingModeCombo.getSelectedId())
    {
        case 2:  return eeq::dsp::ExistingEqMode::appendDelta;
        case 3:  return eeq::dsp::ExistingEqMode::reoptimizeFromRaw;
        default: return eeq::dsp::ExistingEqMode::ignore;
    }
}

void EQTab::updateExistingCountLabel()
{
    existingCountLabel.setText (existingBands.empty()
                                    ? juce::String (u8"未設定")
                                    : juce::String ((int) existingBands.size()) + juce::String (u8" バンド"),
                                juce::dontSendNotification);
}

void EQTab::refreshExistingBandsEditor()
{
    juce::StringArray lines;

    for (const auto& band : existingBands)
        if (band.enabled)
            lines.add (juce::String (band.frequency, 1) + "," + juce::String (band.gainDb, 2) + ","
                       + juce::String (band.q, 2));

    existingBandsEditor.setText (lines.joinIntoString ("\n"), false);
    updateExistingCountLabel();
}

void EQTab::updateExistingBandsFromEditor()
{
    existingBands.clear();

    juce::StringArray lines;
    lines.addLines (existingBandsEditor.getText());

    for (auto line : lines)
    {
        line = line.trim();

        if (line.isEmpty() || line.startsWith ("#"))
            continue;

        juce::StringArray tokens;
        tokens.addTokens (line, ",;\t", "");

        if (tokens.size() < 2)
            continue;

        const auto frequency = tokens[0].trim().getDoubleValue();
        const auto gainDb = tokens[1].trim().getDoubleValue();
        auto q = tokens.size() >= 3 ? tokens[2].trim().getDoubleValue() : 1.0;

        if (! (frequency > 0.0) || ! std::isfinite (frequency) || ! std::isfinite (gainDb))
            continue;

        if (! (q > 0.0) || ! std::isfinite (q))
            q = 1.0;

        eeq::dsp::peq::Band band;
        band.type = eeq::dsp::peq::Band::Type::bell;
        band.frequency = frequency;
        band.gainDb = gainDb;
        band.q = q;
        band.enabled = true;
        existingBands.push_back (band);
    }

    updateExistingCountLabel();
}

void EQTab::loadExistingEqFromProject()
{
    const auto wanted = ctx.state.currentSystemName;
    const auto& systems = ctx.project.currentVenue().systems;

    for (const auto& system : systems)
    {
        if (system.name != wanted)
            continue;

        existingBands = system.eqBands;
        existingBands.erase (std::remove_if (existingBands.begin(), existingBands.end(),
                                             [] (const eeq::dsp::peq::Band& band) { return ! band.enabled; }),
                             existingBands.end());
        refreshExistingBandsEditor();

        if (existingBands.empty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
                strings::eqSection,
                juce::String (u8"現在の系統に記録済みの EQ はありません。"),
                strings::okButton, this, nullptr);

        return;
    }

    existingBands.clear();
    refreshExistingBandsEditor();
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
        strings::eqSection,
        juce::String (u8"現在の系統（") + (wanted.isEmpty() ? juce::String (u8"未選択") : wanted)
            + juce::String (u8"）の記録済み EQ が見つかりません。"),
        strings::okButton, this, nullptr);
}

void EQTab::timerTick()
{
    // EQ案はユーザー操作時だけ計算する（仕様 2. の (4)）。ここでは測定の進行だけを受け取る
    juce::ignoreUnused (ctx);
}

void EQTab::buildTargetPoints()
{
    // ターゲット曲線（仕様 4.1）: フラット（既定）/ ユーザー定義（CSV）/ 高域傾斜
    const auto fMin = std::max (20.0, minFreqEditor.getText().getDoubleValue());
    const auto fMax = std::min (20000.0, maxFreqEditor.getText().getDoubleValue());

    if (! (fMax > fMin * 1.01))
        return;

    ctx.state.targetPoints.clear();
    const auto targetId = targetCombo.getSelectedId();

    if (targetId == 3)
    {
        if (! csvTargetPoints.empty())
        {
            // CSVの点をグリッドへ対数周波数補間＆端値クランプ
            for (const auto freq : makeEqGrid (fMin, fMax))
            {
                const auto db = interpolateLogFreq (freq, csvTargetPoints);

                eeq::dsp::GridPoint point;
                point.freq = freq;
                point.h = std::complex<double> (std::pow (10.0, db / 20.0), 0.0);
                point.coherence = 1.0f;
                ctx.state.targetPoints.push_back (point);
            }
        }
        else
        {
            // CSV ターゲット選択中だがデータが空 → 明示的にフラット（0 dB）へフォールバック
            for (const auto freq : makeEqGrid (fMin, fMax))
            {
                eeq::dsp::GridPoint point;
                point.freq = freq;
                point.h = { 1.0, 0.0 };
                point.coherence = 1.0f;
                ctx.state.targetPoints.push_back (point);
            }
        }
    }
    else if (targetId == 2)
    {
        // 高域を緩く下げる傾斜（dB/oct 指定。仕様 4.1）
        const auto tilt = tiltEditor.getText().getDoubleValue();

        for (const auto freq : makeEqGrid (fMin, fMax))
        {
            const auto db = tilt * std::log2 (freq / 1000.0);
            eeq::dsp::GridPoint point;
            point.freq = freq;
            point.h = std::complex<double> (std::pow (10.0, db / 20.0), 0.0);
            point.coherence = 1.0f;
            ctx.state.targetPoints.push_back (point);
        }
    }
    else
    {
        // フラット
        for (const auto freq : makeEqGrid (fMin, fMax))
        {
            eeq::dsp::GridPoint point;
            point.freq = freq;
            point.h = { 1.0, 0.0 };
            point.coherence = 1.0f;
            ctx.state.targetPoints.push_back (point);
        }
    }

    ctx.state.eqVersion.fetch_add (1);
}

void EQTab::runProposal()
{
    // 補正範囲を変えたあとでもターゲットが必ず現在の範囲で作られるようにする
    buildTargetPoints();

    ProposalWorker::Request req;
    const auto traceId = targetTraceCombo.getSelectedId();
    double sourceSampleRate = 0.0;

    if (traceId == 1)
    {
        if (const auto latest = ctx.latestDisplayFrame())
        {
            req.singleFrame = *latest;
            sourceSampleRate = req.singleFrame.sampleRate;
        }
    }
    else
    {
        auto& snapshots = ctx.project.snapshots();
        const auto snapshotIndex = traceId - 2;

        if (snapshotIndex >= 0 && snapshotIndex < (int) snapshots.size())
        {
            req.singleFrame = snapshots[(size_t) snapshotIndex].frame;
            sourceSampleRate = req.singleFrame.sampleRate;
        }
        else if (traceId == (int) snapshots.size() + 2)
        {
            std::vector<const eeq::core::Snapshot*> sources;
            for (const auto& snapshot : snapshots)
                if (snapshot.visible)
                    sources.push_back (&snapshot);

            if (sources.size() >= 2)
            {
                const auto& first = sources.front()->frame;

                for (const auto* s : sources)
                    if (s->frame.fftSize != first.fftSize || std::abs (s->frame.sampleRate - first.sampleRate) > 0.5
                        || s->frame.transfer.size() != first.transfer.size())
                    {
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, strings::eqSection,
                                                                u8"FFTサイズかサンプルレートが異なるスナップショットは平均できません。", strings::okButton, this, nullptr);
                        return;
                    }

                req.spatialFrames.reserve (sources.size());
                for (const auto* s : sources)
                    req.spatialFrames.push_back (s->frame);
                sourceSampleRate = first.sampleRate;
            }
        }
    }

    if (req.spatialFrames.size() < 2 && req.singleFrame.averages < 2)
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
            strings::eqSection,
            juce::String (u8"測定結果がありません。測定してから EQ 案を作成してください。"),
            strings::okButton, this, nullptr);
        return;
    }

    const auto fMin = std::max (20.0, minFreqEditor.getText().getDoubleValue());
    const auto fMax = std::min (sourceSampleRate * 0.45, maxFreqEditor.getText().getDoubleValue());

    if (! (fMax > fMin * 1.01))
        return;

    req.generation = ++proposalGeneration;
    req.smoothingDenom = ctx.state.smoothingDenom > 0 ? ctx.state.smoothingDenom : 6;
    req.fMin = fMin;
    req.fMax = fMax;
    req.coherenceThreshold = coherenceEditor.getText().getDoubleValue();
    req.targetPoints = ctx.state.targetPoints;
    req.maxBands = juce::jlimit (1, 8, (int) maxBandsSlider.getValue());
    req.eqMode = juce::jlimit (1, 3, eqModeCombo.getSelectedId());
    req.geqTopology = geqTopologyCombo.getSelectedId() == 2
                          ? eeq::dsp::geq::Topology::proportionalQ
                          : eeq::dsp::geq::Topology::constantQ;
    {
        const int sid = geqStepCombo.getSelectedId();
        req.geqStepDb = sid == 1 ? 0.5 : (sid == 2 ? 1.0 : 0.0);
    }
    req.allowValleyBoost = valleyBoostToggle.getToggleState();
    req.resonanceAware = resonanceAwareToggle.getToggleState();
    req.audiencePredict = audiencePredictToggle.getToggleState();
    {
        const auto& venue = ctx.project.currentVenue();
        const double vol = (venue.roomWidthM > 0.0 && venue.roomDepthM > 0.0 && venue.roomHeightM > 0.0)
                               ? (venue.roomWidthM * venue.roomDepthM * venue.roomHeightM)
                               : 500.0;
        req.audienceInput.roomVolumeM3 = vol;
        req.audienceInput.audienceCount = juce::jlimit (0, 50000, audienceCountEditor.getText().getIntValue());
        req.audienceInput.temperatureC = venue.temperatureC;
        req.audienceInput.humidityPercent = venue.humidityPercent > 0.0 ? venue.humidityPercent : 50.0;
        double rtSum = 0.0;
        int rtN = 0;
        for (const auto& rr : venue.reverbRecords)
            for (const auto& b : rr.result.bands)
                if (b.centreHz >= 450.0 && b.centreHz <= 2200.0 && b.t30 > 0.05)
                {
                    rtSum += b.t30;
                    ++rtN;
                }
        req.audienceInput.emptyRtMidSec = rtN > 0 ? (rtSum / (double) rtN) : 1.4;
    }
    req.existingBands = existingBands;
    req.existingEqMode = selectedExistingEqMode();
    req.applySystemCorrection = ctx.correction.isActive() && ctx.state.loopbackEnabled.load();
    req.correction = &ctx.correction;
    req.correctionGeneration = ctx.correction.getGeneration();
    req.referenceMode = ctx.currentReferenceMode();
    req.micCal = ctx.state.micCalibration;
    req.owner = this;

    createButton.setEnabled (false);
    createButton.setButtonText (juce::String (u8"作成中…"));

    if (proposalWorker != nullptr)
        proposalWorker->submit (std::move (req));
}

void EQTab::applyProposalOutcome (const ProposalOutcome& outcome)
{
    if (outcome.generation != proposalGeneration)
        return;

    createButton.setEnabled (true);
    createButton.setButtonText (strings::eqCreateButton);

    if (! outcome.valid)
        return;

    gridFrequencies = outcome.gridFrequencies;
    measuredDb = outcome.measuredDb;
    weight = outcome.weight;
    lastResult = outcome.result;
    hasResult = true;

    // reoptimizeFromRaw では素特性（rawEstimatedDb）を基準に予測を描く。
    // appendDelta / ignore は測定カーブそのものが基準になる
    predictionBaselineDb = lastResult.rawEstimatedDb.size() == measuredDb.size()
                               ? lastResult.rawEstimatedDb
                               : measuredDb;

    // ターゲットは測定の全体レベル（補正範囲内の中央値）に合わせてから比べている（issue #109）。
    // 表示も同じだけずらして、予測とターゲットが同じ基準で重なるようにする
    targetDisplayOffsetDb = lastResult.appliedLevelOffsetDb;
    ctx.state.targetLevelOffsetDb = targetDisplayOffsetDb;
    ctx.state.eqVersion.fetch_add (1);
    levelAlignLabel.setText (strings::eqLevelAlignedPrefix + (targetDisplayOffsetDb >= 0 ? "+" : "")
                                 + juce::String (targetDisplayOffsetDb, 1) + " dB",
                             juce::dontSendNotification);

    // 提案を共有する（TFタブが予測カーブを重ね描きする。仕様 4.4）
    ctx.state.proposedBands = lastResult.bands;
    eeq::dsp::peq::sortByFrequency (ctx.state.proposedBands);
    ctx.state.proposedGeq = outcome.geq;
    if (geqFaderBank != nullptr)
        geqFaderBank->repaint();
    resized();
    updatePrediction();

    convergenceLabel.setText ((lastResult.converged ? strings::eqConverged : strings::eqNotConverged)
                                  + outcome.acousticsSummary,
                              juce::dontSendNotification);

    refreshBandTable();

    if (! ctx.state.proposedBands.empty())
    {
        bandList.selectRow (0);
        selectBandForEditing (0);
    }
    else
    {
        bandList.deselectAllRows();
        selectedLabel.setText ({}, juce::dontSendNotification);
    }

    const auto canExport = ! ctx.state.proposedBands.empty() || ctx.state.proposedGeq.hasActiveBands();
    exportCsvButton.setEnabled (canExport);
    exportTextButton.setEnabled (canExport);
    recordButton.setButtonText (strings::applyRecordEq); // 新しい EQ 案生成時にラベルを元に戻す (H-5 解消)
    recordButton.setEnabled (canExport);
    updateEqGraph();
}

void EQTab::updatePrediction()
{
    // 予測（補正後）カーブ = 測定 + 提案フィルタの応答（仕様 4.4）
    ctx.state.predictionPoints.clear();

    if (! hasResult)
        return;

    eeq::dsp::peq::Cascade cascade;
    const double sr = ctx.engine.getCurrentSampleRate();
    cascade.setBands (ctx.state.proposedBands, sr);
    const bool useGeq = ctx.state.proposedGeq.hasActiveBands();
    if (useGeq)
        ctx.state.proposedGeq.enabled = true;

    const auto& baseline = predictionBaselineDb.size() == gridFrequencies.size() ? predictionBaselineDb
                                                                                 : measuredDb;

    for (size_t i = 0; i < gridFrequencies.size(); ++i)
    {
        const double peqDb = cascade.magnitudeDbAt (gridFrequencies[i], sr);
        const double geqDb = useGeq ? eeq::dsp::geq::magnitudeDbAt (ctx.state.proposedGeq, gridFrequencies[i], sr) : 0.0;
        const auto predicted = baseline[i] + peqDb + geqDb;

        eeq::dsp::GridPoint point;
        point.freq = gridFrequencies[i];
        point.h = std::complex<double> (std::pow (10.0, predicted / 20.0), 0.0);
        point.coherence = 1.0f;
        ctx.state.predictionPoints.push_back (point);
    }

    ctx.state.eqVersion.fetch_add (1);

    // 手動編集が一覧の行表示（Hz/dB/Q/OFF）にも反映されるようにする
    bandList.updateContent();
    updateEqGraph();
}

void EQTab::refreshBandTable()
{
    bandList.updateContent();
    bandContent.setSize (bandContent.getWidth(), bandList.getRowHeight() * getNumRows() + 200);
}

int EQTab::getNumRows()
{
    return (int) ctx.state.proposedBands.size();
}

void EQTab::paintListBoxItem (int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected)
{
    const auto& bands = ctx.state.proposedBands;

    if (rowNumber < 0 || rowNumber >= (int) bands.size())
        return;

    const auto& band = bands[(size_t) rowNumber];

    g.fillAll (rowIsSelected ? theme::get (theme::ColourId::control)
                             : theme::get (theme::ColourId::panelBackground));

    g.setColour (theme::get (theme::ColourId::text).withAlpha (band.enabled ? 1.0f : 0.4f));
    g.setFont (juce::Font (juce::FontOptions (12.5f)));

    const char* type = "Bell";

    switch (band.type)
    {
        case eeq::dsp::peq::Band::Type::bell: type = "Bell"; break;
        case eeq::dsp::peq::Band::Type::lowShelf: type = "LowShelf"; break;
        case eeq::dsp::peq::Band::Type::highShelf: type = "HighShelf"; break;
        case eeq::dsp::peq::Band::Type::lowPass: type = "LPF"; break;
        case eeq::dsp::peq::Band::Type::highPass: type = "HPF"; break;
    }

    g.drawText (juce::String (rowNumber + 1) + ": " + type, 4, 0, 90, height, juce::Justification::centredLeft);
    g.drawText (juce::String (band.frequency, 1) + " Hz", 94, 0, 90, height, juce::Justification::centredLeft);
    g.drawText ((band.gainDb > 0 ? "+" : juce::String()) + juce::String (band.gainDb, 2) + " dB",
                184, 0, 80, height, juce::Justification::centredLeft);
    g.drawText ("Q " + juce::String (band.q, 2), 264, 0, 60, height, juce::Justification::centredLeft);

    if (! band.enabled)
        g.drawText (u8"OFF", width - 40, 0, 36, height, juce::Justification::centredRight);
}

void EQTab::listBoxItemClicked (int rowNumber, const juce::MouseEvent&)
{
    selectBandForEditing (rowNumber);
}

void EQTab::selectBandForEditing (int rowNumber)
{
    const auto& bands = ctx.state.proposedBands;

    if (rowNumber < 0 || rowNumber >= (int) bands.size())
        return;

    const auto& band = bands[(size_t) rowNumber];
    selectedLabel.setText (juce::String (u8"帯域 ") + juce::String (rowNumber + 1) + juce::String (u8" を編集"),
                           juce::dontSendNotification);

    bandTypeCombo.setSelectedId ((int) band.type + 1, juce::dontSendNotification);
    bandFreqEditor.setText (juce::String (band.frequency, 1), juce::dontSendNotification);
    bandGainEditor.setText (juce::String (band.gainDb, 2), juce::dontSendNotification);
    bandQEditor.setText (juce::String (band.q, 2), juce::dontSendNotification);
    bandEnableToggle.setToggleState (band.enabled, juce::dontSendNotification);
}

void EQTab::loadTargetCsv()
{
    auto chooser = std::make_shared<juce::FileChooser> (strings::eqTargetCsv,
                                                        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                        "*.csv;*.txt");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis = juce::Component::SafePointer<EQTab> (this), chooser] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();

            if (file == juce::File() || safeThis == nullptr)
                return;

            auto& csvTargetPoints = safeThis->csvTargetPoints;
            csvTargetPoints.clear();
            juce::StringArray lines;
            lines.addLines (file.loadFileAsString());

            for (const auto& line : lines)
            {
                if (line.trim().isEmpty() || line.trimStart().startsWith ("#") || line.trimStart().startsWith ("*"))
                    continue;

                juce::StringArray tokens;
                tokens.addTokens (line, ",;\t", "");

                if (tokens.size() < 2)
                    continue;

                const auto freq = tokens[0].trim().getDoubleValue();
                const auto db = tokens[1].trim().getDoubleValue();

                if (freq > 0.0)
                    csvTargetPoints.push_back ({ freq, db });
            }

            if (! csvTargetPoints.empty())
            {
                safeThis->targetCombo.setSelectedId (3, juce::dontSendNotification);
                safeThis->buildTargetPoints();
                safeThis->saveTargetToVenue(); // CSV ターゲットも会場に保存する（issue #177-2）
            }
        });
}

// ターゲット設定を現在の会場へ書き戻す（issue #177-2 / P2-4）。
// ProjectStore が targetCurve を .eea に保存し、次回も同じターゲットで再開できる
void EQTab::saveTargetToVenue()
{
    if (syncTargetInProgress)
        return; // syncFromVenue() の復元中は書き戻さない（値の上書きループを防ぐ）

    auto& curve = ctx.project.currentVenue().targetCurve;
    curve.type = juce::jlimit (0, 2, targetCombo.getSelectedId() - 1);
    curve.tiltDbPerOct = tiltEditor.getText().getDoubleValue();
    curve.minFreqHz = minFreqEditor.getText().getDoubleValue();
    curve.maxFreqHz = maxFreqEditor.getText().getDoubleValue();
    curve.csvPoints = csvTargetPoints;
}

// 会場に保存されたターゲット曲線設定を UI へ復元する（issue #177-2 / P2-4）。
// コンボやエディタの変更通知を出さず、ガードフラグで再入時の書き戻しも防いでから
// ターゲット点列・グラフ・予測を安全に作り直す
void EQTab::syncFromVenue()
{
    const auto& curve = ctx.project.currentVenue().targetCurve;

    syncTargetInProgress = true;
    targetCombo.setSelectedId (juce::jlimit (1, 3, curve.type + 1), juce::dontSendNotification);
    tiltEditor.setText (juce::String (curve.tiltDbPerOct, 2), juce::dontSendNotification);
    minFreqEditor.setText (juce::String (curve.minFreqHz, 1), juce::dontSendNotification);
    maxFreqEditor.setText (juce::String (curve.maxFreqHz, 1), juce::dontSendNotification);
    csvTargetPoints = curve.csvPoints;
    syncTargetInProgress = false;

    buildTargetPoints();
    updatePrediction();
    updateEqGraph();
}

void EQTab::exportCsv()
{
    if (ctx.state.proposedBands.empty() && ! ctx.state.proposedGeq.hasActiveBands())
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
            strings::eqSection,
            juce::String (u8"先に EQ 案を作成してください。"),
            strings::okButton, this, nullptr);
        return;
    }

    auto chooser = std::make_shared<juce::FileChooser> ("eq_proposal.csv",
                                                        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                        "*.csv");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis = juce::Component::SafePointer<EQTab> (this), chooser] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();

            if (file == juce::File() || safeThis == nullptr)
                return;

            const auto* geqPtr = safeThis->ctx.state.proposedGeq.hasActiveBands() ? &safeThis->ctx.state.proposedGeq : nullptr;
            const auto error = eeq::core::exporters::writeEQProposalCsv (safeThis->ctx.state.proposedBands, file, geqPtr);

            if (error.isNotEmpty())
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                    strings::snapshotExportTitle, error, strings::okButton, nullptr, nullptr);
        });
}

void EQTab::exportText()
{
    if (ctx.state.proposedBands.empty() && ! ctx.state.proposedGeq.hasActiveBands())
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
            strings::eqSection,
            juce::String (u8"先に EQ 案を作成してください。"),
            strings::okButton, this, nullptr);
        return;
    }

    auto chooser = std::make_shared<juce::FileChooser> ("eq_proposal.txt",
                                                        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                        "*.txt");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis = juce::Component::SafePointer<EQTab> (this), chooser] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();

            if (file == juce::File() || safeThis == nullptr)
                return;

            const auto* geqPtr = safeThis->ctx.state.proposedGeq.hasActiveBands() ? &safeThis->ctx.state.proposedGeq : nullptr;
            const auto error = eeq::core::exporters::writeEQProposalText (safeThis->ctx.state.proposedBands, file, geqPtr);

            if (error.isNotEmpty())
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                    strings::snapshotExportTitle, error, strings::okButton, nullptr, nullptr);
        });
}

void EQTab::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));

    for (const auto& card : cardRects)
    {
        g.setColour (theme::get (theme::ColourId::raised));
        g.fillRoundedRectangle (card.toFloat(), 10.0f);
        g.setColour (theme::get (theme::ColourId::controlOutline));
        g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 10.0f, 1.0f);
    }
}

void EQTab::resized()
{
    // 2026-11 リデザイン: [条件（ターゲット・範囲・作成）] | [予測グラフ] / [帯域一覧・調整・記録]
    auto bounds = getLocalBounds().reduced (16);
    cardRects.clear();

    auto leftCard = bounds.removeFromLeft (juce::jlimit (320, 400, bounds.getWidth() * 2 / 7));
    bounds.removeFromLeft (16);
    cardRects.push_back (leftCard);
    leftViewport.setBounds (leftCard.reduced (12, 10));
    const int leftW = juce::jmax (240, leftViewport.getViewWidth() - 4);
    leftContent.setBounds (0, 0, leftW, 640);
    auto left = leftContent.getLocalBounds().reduced (4, 2);

    auto row = [&left] (int height) { auto r = left.removeFromTop (height); left.removeFromTop (6); return r; };

    targetTitle.setBounds (row (20));
    auto targetRow = row (28);
    targetCombo.setBounds (targetRow.removeFromLeft (150));
    targetRow.removeFromLeft (8);
    targetCsvButton.setBounds (targetRow);
    auto tiltRow = row (28);
    tiltTitle.setBounds (tiltRow.removeFromLeft (130));
    tiltEditor.setBounds (tiltRow.removeFromLeft (70));

    auto rangeRow = row (28);
    rangeTitle.setBounds (rangeRow.removeFromLeft (100));
    minFreqEditor.setBounds (rangeRow.removeFromLeft (76));
    rangeRow.removeFromLeft (8);
    maxFreqEditor.setBounds (rangeRow.removeFromLeft (84));

    auto gateRow = row (28);
    coherenceTitle.setBounds (gateRow.removeFromLeft (180));
    coherenceEditor.setBounds (gateRow.removeFromLeft (70));

    auto maxBandsRow = row (28);
    maxBandsTitle.setBounds (maxBandsRow.removeFromLeft (100));
    maxBandsSlider.setBounds (maxBandsRow);

    auto modeRow = row (26);
    eqModeLabel.setBounds (modeRow.removeFromLeft (80));
    eqModeCombo.setBounds (modeRow);

    auto geqOptRow = row (26);
    geqOptionLabel.setBounds (geqOptRow.removeFromLeft (80));
    geqTopologyCombo.setBounds (geqOptRow.removeFromLeft (juce::jmax (90, (geqOptRow.getWidth() - 6) * 6 / 10)));
    geqOptRow.removeFromLeft (6);
    geqStepCombo.setBounds (geqOptRow);

    valleyBoostToggle.setBounds (row (26));
    resonanceAwareToggle.setBounds (row (24));
    auto audRow = row (26);
    audiencePredictToggle.setBounds (audRow.removeFromLeft (156));
    audRow.removeFromLeft (6);
    audienceCountEditor.setBounds (audRow.removeFromLeft (72));
    left.removeFromTop (4);
    createButton.setBounds (row (36));
    convergenceLabel.setBounds (row (18));
    levelAlignLabel.setBounds (row (32));

    // 対象トレース選択
    targetTraceLabel.setBounds (row (18));
    targetTraceCombo.setBounds (row (28));

    // 既存 EQ（W7-4 / Issue #164）
    left.removeFromTop (4);
    existingTitle.setBounds (row (18));
    existingModeCombo.setBounds (row (26));
    auto existingButtonRow = row (26);
    existingLoadButton.setBounds (existingButtonRow.removeFromLeft (juce::jmin (150, existingButtonRow.getWidth() * 2 / 3)));
    existingButtonRow.removeFromLeft (6);
    existingClearButton.setBounds (existingButtonRow.removeFromLeft (juce::jmin (70, existingButtonRow.getWidth())));
    existingButtonRow.removeFromLeft (6);
    existingCountLabel.setBounds (existingButtonRow);
    existingBandsEditor.setBounds (row (48));

    leftContent.setSize (leftW, juce::jmax (leftViewport.getHeight(), leftContent.getHeight() - left.getHeight() + 8));

    // 右上: グラフ
    auto graphCard = bounds.removeFromTop (bounds.getHeight() * 52 / 100);
    bounds.removeFromTop (14);
    cardRects.push_back (graphCard);
    eqGraph.setBounds (graphCard.reduced (10, 8));

    // 右下: 帯域（Viewport で 1100px 見切れ対策）
    auto bandCard = bounds;
    cardRects.push_back (bandCard);
    bandViewport.setBounds (bandCard.reduced (16, 12));

    const bool showGeq = eqModeCombo.getSelectedId() != 1 || ctx.state.proposedGeq.hasActiveBands();
    const int geqHeight = showGeq ? 156 : 0;
    const int contentW = juce::jmax (300, bandViewport.getViewWidth());
    const int listH = bandList.getRowHeight() * juce::jmax (1, getNumRows()) + 12;
    const int neededH = juce::jmax (bandViewport.getHeight(), 22 + 30 + 18 + 32 + 30 + listH + geqHeight + 24);
    bandContent.setSize (contentW, neededH);

    auto right = bandContent.getLocalBounds();
    right.removeFromTop (4); // 上部マージン

    auto exportRow = right.removeFromBottom (32);
    recordButton.setBounds (exportRow.removeFromRight (juce::jmin (170, exportRow.getWidth() / 3)));
    exportRow.removeFromRight (8);
    exportCsvButton.setBounds (exportRow.removeFromLeft (130));
    exportRow.removeFromLeft (8);
    exportTextButton.setBounds (exportRow.removeFromLeft (150));
    right.removeFromBottom (8);

    if (geqFaderBank != nullptr)
    {
        geqFaderBank->setVisible (showGeq);
        if (showGeq)
        {
            geqFaderBank->setBounds (right.removeFromBottom (148));
            right.removeFromBottom (8);
        }
    }

    auto editRow1 = right.removeFromBottom (30);
    bandTypeCombo.setBounds (editRow1.removeFromLeft (120));
    editRow1.removeFromLeft (8);
    bandFreqEditor.setBounds (editRow1.removeFromLeft (86));
    editRow1.removeFromLeft (6);
    bandGainEditor.setBounds (editRow1.removeFromLeft (76));
    editRow1.removeFromLeft (6);
    bandQEditor.setBounds (editRow1.removeFromLeft (66));
    editRow1.removeFromLeft (10);
    bandEnableToggle.setBounds (editRow1.removeFromLeft (100));
    right.removeFromBottom (4);
    selectedLabel.setBounds (right.removeFromBottom (18));
    right.removeFromBottom (4);

    bandTitle.setBounds (right.removeFromTop (22));
    right.removeFromTop (4);
    bandList.setBounds (right);
}

void EQTab::clearDisplayedData()
{
    ++proposalGeneration;
    createButton.setEnabled (true);
    createButton.setButtonText (strings::eqCreateButton);
    hasResult = false;
    lastResult = {};
    ctx.state.proposedGeq.resetFlat();
    if (geqFaderBank != nullptr)
        geqFaderBank->repaint();
    targetDisplayOffsetDb = 0.0;
    gridFrequencies.clear();
    measuredDb.clear();
    predictionBaselineDb.clear();
    weight.clear();

    levelAlignLabel.setText ({}, juce::dontSendNotification);
    convergenceLabel.setText ({}, juce::dontSendNotification);
    selectedLabel.setText ({}, juce::dontSendNotification);
    bandList.deselectAllRows();
    bandList.updateContent();
    exportCsvButton.setEnabled (false);
    exportTextButton.setEnabled (false);
    recordButton.setButtonText (strings::applyRecordEq);
    recordButton.setEnabled (false);
    updateEqGraph();
    repaint();
}

// EQ専用グラフ（issue #149）: EQ案の計算に使った測定カーブ・ターゲット・予測を同じ周波数軸で重ねる
void EQTab::updateEqGraph()
{
    std::vector<FrequencyGraphView::OverlayTrace> traces;

    auto toColumns = [] (const std::vector<eeq::dsp::GridPoint>& points)
    {
        auto columns = std::make_shared<std::vector<FrequencyGraphView::OverlayColumn>>();
        columns->reserve (points.size());

        for (const auto& p : points)
            columns->push_back ({ p.freq, { (float) p.h.real(), (float) p.h.imag() } });

        return std::shared_ptr<const std::vector<FrequencyGraphView::OverlayColumn>> (std::move (columns));
    };

    if (hasResult && gridFrequencies.size() == measuredDb.size())
    {
        auto columns = std::make_shared<std::vector<FrequencyGraphView::OverlayColumn>>();

        for (size_t i = 0; i < gridFrequencies.size(); ++i)
            columns->push_back ({ gridFrequencies[i], { (float) std::pow (10.0, measuredDb[i] / 20.0), 0.0f } });

        FrequencyGraphView::OverlayTrace trace;
        trace.name = strings::eqGraphMeasured;
        trace.colour = theme::get (theme::ColourId::accent);
        trace.thickness = 1.4f;
        trace.columns = std::move (columns);
        traces.push_back (std::move (trace));
    }

    if (! ctx.state.targetPoints.empty())
    {
        FrequencyGraphView::OverlayTrace trace;
        trace.name = strings::eqGraphTarget;
        trace.colour = theme::get (theme::ColourId::ok);
        trace.dashed = true;
        trace.dbOffset = targetDisplayOffsetDb;
        trace.columns = toColumns (ctx.state.targetPoints);
        traces.push_back (std::move (trace));
    }

    if (! ctx.state.predictionPoints.empty())
    {
        FrequencyGraphView::OverlayTrace trace;
        trace.name = strings::eqGraphPrediction;
        trace.colour = theme::get (theme::ColourId::warn);
        trace.columns = toColumns (ctx.state.predictionPoints);
        traces.push_back (std::move (trace));
    }

    eqGraph.setViewMode (ViewMode::ampOnly);
    eqGraph.setOverlayTraces (std::move (traces));
}

} // namespace eeq::ui
