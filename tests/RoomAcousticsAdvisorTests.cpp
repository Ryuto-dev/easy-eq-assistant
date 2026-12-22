#include <gtest/gtest.h>

#include "DSP/RoomAcousticsAdvisor.h"

#include <cmath>
#include <vector>

TEST (RoomAcousticsAdvisor, DetectsNarrowResonanceModeAndIgnoresFlatSpectrum)
{
    constexpr int fftSize = 4096;
    constexpr double fs = 48000.0;
    const int bins = fftSize / 2 + 1;

    eeq::dsp::SpectrumFrame flat;
    flat.fftSize = fftSize;
    flat.sampleRate = fs;
    flat.averages = 8;
    flat.magnitudeDb.assign ((size_t) bins, 0.0f);
    flat.coherence.assign ((size_t) bins, 1.0f);

    EXPECT_TRUE (eeq::dsp::acoustics::detectResonances (flat, nullptr, 40.0, 8000.0).empty());

    // 250 Hz 付近に鋭い +9 dB ピーク (Q≈8) を作る
    eeq::dsp::peq::Band resBand;
    resBand.type = eeq::dsp::peq::Band::Type::bell;
    resBand.frequency = 250.0;
    resBand.gainDb = 9.0;
    resBand.q = 8.0;
    resBand.enabled = true;
    const auto coeffs = eeq::dsp::peq::coeffsFor (resBand, fs);

    eeq::dsp::SpectrumFrame resonant = flat;
    for (int k = 1; k < bins; ++k)
    {
        const double f = (double) k * fs / (double) fftSize;
        resonant.magnitudeDb[(size_t) k] = (float) eeq::dsp::peq::magnitudeDb (coeffs, f, fs);
    }

    const auto modes = eeq::dsp::acoustics::detectResonances (resonant, nullptr, 40.0, 8000.0, 3.5);
    ASSERT_FALSE (modes.empty());
    EXPECT_NEAR (modes[0].frequencyHz, 250.0, 20.0);
    EXPECT_GT (modes[0].prominenceDb, 7.0);
    EXPECT_TRUE (modes[0].highRingRisk);

    // 共振重み付けとハウリングノッチ提案の検証
    std::vector<double> freqs { 63.0, 125.0, 250.0, 1000.0, 4000.0 };
    std::vector<double> baseW (freqs.size(), 1.0);
    const auto boostedW = eeq::dsp::acoustics::buildResonanceAwareWeights (freqs, baseW, modes, 2.5);
    EXPECT_GT (boostedW[2], 2.0);
    EXPECT_DOUBLE_EQ (boostedW[3], 1.0);

    const auto notches = eeq::dsp::acoustics::suggestFeedbackNotches (modes, 2);
    ASSERT_FALSE (notches.empty());
    EXPECT_NEAR (notches[0].frequency, 250.0, 20.0);
    EXPECT_LT (notches[0].gainDb, -2.0);
    EXPECT_GE (notches[0].q, 5.0);
}

TEST (RoomAcousticsAdvisor, AudiencePredictionAttenuatesMoreWithCountAndHighFrequency)
{
    const std::vector<double> freqs { 63.0, 250.0, 1000.0, 4000.0, 12000.0 };

    eeq::dsp::acoustics::AudiencePredictionInput smallCrowd;
    smallCrowd.roomVolumeM3 = 800.0;
    smallCrowd.audienceCount = 50;
    smallCrowd.emptyRtMidSec = 1.6;

    eeq::dsp::acoustics::AudiencePredictionInput fullCrowd = smallCrowd;
    fullCrowd.audienceCount = 400;

    const auto deltaSmall = eeq::dsp::acoustics::predictAudienceDeltaDb (freqs, smallCrowd);
    const auto deltaFull = eeq::dsp::acoustics::predictAudienceDeltaDb (freqs, fullCrowd);

    ASSERT_EQ (deltaFull.size(), freqs.size());
    for (size_t i = 0; i < freqs.size(); ++i)
    {
        EXPECT_LT (deltaFull[i], 0.0);
        EXPECT_LT (deltaFull[i], deltaSmall[i]);
    }
    // 中高域（4 kHz）は超低域（63 Hz）より大きく減衰する
    EXPECT_LT (deltaFull[3], deltaFull[0]);
}
