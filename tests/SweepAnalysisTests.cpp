#include <gtest/gtest.h>

#include "DSP/SweepAnalysis.h"
#include "DSP/SweepGenerator.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

// スイープ測定（2026-11）: 鳴らし終わってから全体を割る方式で、
//  - ゲイン・遅延が正しく出る、コヒーレンス（S/N から）が帯域全体で高い
//  - 指数減衰の残響（RT = 0.8 s）の T20 / T30 が ±10 % に入る
namespace
{
struct Room
{
    std::vector<float> ref, meas;
    std::vector<float> ir; // 部屋の IR（直接音は 480 サンプル目）
};

// 直接音（遅延 480 サンプル、ゲイン 0.5）＋ RT 0.8 s の拡散残響（指数減衰する白色雑音）＋ 背景雑音
Room makeRoom (double fs, double sweepSeconds, double rt, double noiseLevel, float reverbAmplitude = 0.02f)
{
    const auto sweep = eeq::dsp::LogSweepGenerator::generate (fs, sweepSeconds, 20.0, 20000.0, 1.0f);
    const auto tail = (int) (fs * 2.0);
    const auto pre = (int) (fs * 0.3);
    const auto length = pre + (int) sweep.size() + tail;

    Room room;
    room.ref.assign ((size_t) length, 0.0f);
    std::copy (sweep.begin(), sweep.end(), room.ref.begin() + pre);

    // 部屋の IR
    std::mt19937 rng (7);
    std::normal_distribution<float> gauss (0.0f, 1.0f);
    const auto irLength = (int) (fs * 1.5);
    std::vector<float> ir ((size_t) irLength, 0.0f);
    ir[480] = 0.5f;
    const auto decay = std::log (1000.0) / rt; // 振幅で 60 dB / rt
    for (int i = 480 + (int) (fs * 0.005); i < irLength; ++i)
        ir[(size_t) i] += reverbAmplitude * gauss (rng) * (float) std::exp (-decay * (double) (i - 480) / fs);

    room.ir = ir;

    // 畳み込み（FFT で）
    const auto n = eeq::dsp::sweepdetail::nextPow2 (length + irLength);
    auto X = eeq::dsp::sweepdetail::forward (room.ref, n);
    const auto Hs = eeq::dsp::sweepdetail::forward (ir, n);
    for (size_t k = 0; k < X.size(); ++k)
        X[k] *= Hs[k];
    auto y = eeq::dsp::sweepdetail::inverse (X, n);

    room.meas.assign ((size_t) length, 0.0f);
    for (int i = 0; i < length; ++i)
        room.meas[(size_t) i] = y[(size_t) i] + noiseLevel * gauss (rng);

    return room;
}
}

TEST (SweepAnalysis, RecoversGainDelayAndHighCoherence)
{
    const double fs = 48000.0;
    const auto room = makeRoom (fs, 5.0, 0.8, 1.0e-4f, 0.002f); // 残響は直接音より 15 dB ほど小さい

    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (room.ref, room.meas, fs, impulse));
    EXPECT_EQ (impulse.peakIndex, 480);

    // 時間合わせ 480 サンプルでフレームにすると、直接音が t = 0 に来る
    eeq::dsp::SpectrumFrame frame;
    eeq::dsp::frameFromSweep (impulse, 16384, 480, frame);
    ASSERT_EQ (frame.fftSize, 16384);
    ASSERT_EQ (frame.transfer.size(), 8193u);
    EXPECT_TRUE (frame.hasReliableCoherence());

    // 1/4 oct 程度で平均したレベルは直接音の −6 dB（残響ぶん +0.2 dB）
    const auto binHz = fs / frame.fftSize;
    for (const double f : { 100.0, 1000.0, 8000.0 })
    {
        double power = 0.0, coherence = 0.0;
        int count = 0;
        for (size_t k = 1; k < frame.magnitudeDb.size(); ++k)
        {
            const auto fk = (double) k * binHz;
            if (fk < f / 1.12 || fk > f * 1.12)
                continue;
            power += std::pow (10.0, frame.magnitudeDb[k] / 10.0);
            coherence += frame.coherence[k];
            ++count;
        }
        const auto levelDb = 10.0 * std::log10 (power / count);
        EXPECT_NEAR (levelDb, -5.8, 1.0) << f << " Hz";
        EXPECT_GT (coherence / count, 0.9) << f << " Hz";
    }
}

TEST (SweepAnalysis, ReverbTimeOfExponentialDecay)
{
    const double fs = 48000.0;
    const double rt = 0.8;
    const auto room = makeRoom (fs, 5.0, rt, 1.0e-5f);

    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (room.ref, room.meas, fs, impulse));
    const auto reverb = eeq::dsp::analyseReverb (impulse);
    ASSERT_GE (reverb.bands.size(), 8u);

    for (const auto& band : reverb.bands)
    {
        if (band.centreHz > 0.0 && band.centreHz < 250.0)
            continue; // 低域は 1.5 秒の IR では帯域フィルタの立ち上がりが長いので判定しない
        SCOPED_TRACE (band.centreHz);
        EXPECT_GT (band.dynamicRangeDb, 45.0);
        EXPECT_NEAR (band.t20, rt, rt * 0.1);
        EXPECT_NEAR (band.t30, rt, rt * 0.1);
    }
}

TEST (SweepAnalysis, NoisyRoomGivesNoT30)
{
    const double fs = 48000.0;
    const auto room = makeRoom (fs, 3.0, 0.6, 0.3f); // 背景雑音が大きい（スイープは長いほど雑音に強いので、かなり大きくする）

    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (room.ref, room.meas, fs, impulse));
    const auto reverb = eeq::dsp::analyseReverb (impulse);
    const auto& broadband = reverb.bands.back();
    EXPECT_LT (broadband.dynamicRangeDb, 45.0);
    EXPECT_EQ (broadband.t30, 0.0); // S/N が足りないときは出さない
}

// 10 秒スイープの解析が実用的な時間で終わる（鳴り終わって 2 秒待ったあと、すぐ結果を出したい）
TEST (SweepAnalysis, TenSecondSweepAnalysesQuickly)
{
    const double fs = 48000.0;
    const auto sweep = eeq::dsp::LogSweepGenerator::generate (fs, 10.0, 20.0, 20000.0, 1.0f);
    std::vector<float> ref (sweep.size() + (size_t) (fs * 2.3), 0.0f), meas (ref.size(), 0.0f);
    std::copy (sweep.begin(), sweep.end(), ref.begin() + 14400);
    for (size_t i = 480; i < ref.size(); ++i)
        meas[i] = 0.5f * ref[i - 480];

    const auto t0 = std::chrono::steady_clock::now();
    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (ref, meas, fs, impulse));
    const auto t1 = std::chrono::steady_clock::now();
    eeq::dsp::SpectrumFrame frame;
    eeq::dsp::frameFromSweep (impulse, 16384, 0, frame);
    const auto reverb = eeq::dsp::analyseReverb (impulse);
    const auto t2 = std::chrono::steady_clock::now();

    const auto ms = [] (auto a, auto b) { return std::chrono::duration<double, std::milli> (b - a).count(); };
    std::printf ("sweep analysis: n=%zu deconvolve %.0f ms, frame+reverb %.0f ms\n", impulse.ir.size(), ms (t0, t1), ms (t1, t2));
#if defined(__SANITIZE_ADDRESS__)
    constexpr double limitMs = 15000.0;
#elif defined(__has_feature)
 #if __has_feature(address_sanitizer)
    constexpr double limitMs = 15000.0;
 #else
    constexpr double limitMs = 10000.0;
 #endif
#else
    constexpr double limitMs = 10000.0;
#endif
    EXPECT_LT (ms (t0, t2), limitMs);
}

// 明瞭度（C50 / C80 / D50）と STI を、合成した部屋の IR から直接計算した値と比べる
TEST (SweepAnalysis, ClarityAndStiMatchTheRoomImpulse)
{
    const double fs = 48000.0;
    const auto room = makeRoom (fs, 5.0, 0.8, 1.0e-5f, 0.01f);

    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (room.ref, room.meas, fs, impulse));
    const auto reverb = eeq::dsp::analyseReverb (impulse);
    const auto& broadband = reverb.bands.back();
    ASSERT_TRUE (broadband.hasClarity);

    // 期待値: IR のエネルギーを直接音から 50 / 80 ms で分ける
    double e50 = 0.0, e80 = 0.0, total = 0.0;
    std::complex<double> m[14];
    const double modulation[] = { 0.63, 0.8, 1.0, 1.25, 1.6, 2.0, 2.5, 3.15, 4.0, 5.0, 6.3, 8.0, 10.0, 12.5 };
    for (size_t i = 480; i < room.ir.size(); ++i)
    {
        const auto e = (double) room.ir[i] * room.ir[i];
        const auto t = (double) (i - 480) / fs;
        total += e;
        if (t < 0.050) e50 += e;
        if (t < 0.080) e80 += e;
        for (int k = 0; k < 14; ++k)
            m[k] += e * std::polar (1.0, -2.0 * juce::MathConstants<double>::pi * modulation[k] * t);
    }
    EXPECT_NEAR (broadband.c50, 10.0 * std::log10 (e50 / (total - e50)), 0.5);
    EXPECT_NEAR (broadband.c80, 10.0 * std::log10 (e80 / (total - e80)), 0.5);
    EXPECT_NEAR (broadband.d50, e50 / total, 0.03);

    // 直接音と残響の比はどの帯域でも同じ（どちらも白色）なので、STI は広帯域の MTI と一致するはず
    double ti = 0.0;
    for (int k = 0; k < 14; ++k)
    {
        const auto mk = std::abs (m[k]) / total;
        ti += (juce::jlimit (-15.0, 15.0, 10.0 * std::log10 (mk / (1.0 - mk))) + 15.0) / 30.0;
    }
    const auto expectedSti = ti / 14.0;
    ASSERT_GE (reverb.sti, 0.0);
    EXPECT_NEAR (reverb.sti, expectedSti, 0.03);
    std::printf ("C50 %.2f dB, C80 %.2f dB, D50 %.2f, STI %.3f (expected %.3f)\n",
                 broadband.c50, broadband.c80, broadband.d50, reverb.sti, expectedSti);
}

TEST (SweepAnalysis, NoClarityWhenTooNoisy)
{
    const double fs = 48000.0;
    const auto room = makeRoom (fs, 2.0, 0.6, 1.5f); // S/N が 30 dB に届かない
    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (room.ref, room.meas, fs, impulse));
    const auto reverb = eeq::dsp::analyseReverb (impulse);
    const auto& broadband = reverb.bands.back();
    EXPECT_LT (broadband.dynamicRangeDb, 30.0);
    EXPECT_FALSE (broadband.hasClarity);
    EXPECT_LT (reverb.sti, 0.0);
}

// D-8: 高ノイズ下でも T30 / C80 / STI が NaN・負値・暴走値にならず安全に計算または無効判定されること
TEST (SweepAnalysis, HighNoiseDoesNotProduceNaNOrRunawayValues)
{
    const double fs = 48000.0;
    // 極端に大きいノイズレベル（SNR が負になるレベル）
    const auto room = makeRoom (fs, 1.0, 0.5, 10.0f);

    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (room.ref, room.meas, fs, impulse));
    const auto reverb = eeq::dsp::analyseReverb (impulse);

    // 全帯域で T30 / C80 / STI が NaN または無限大にならないこと
    for (const auto& band : reverb.bands)
    {
        if (band.t30 > 0.0)
        {
            EXPECT_FALSE (std::isnan (band.t30)) << "T30 is NaN at " << band.centreHz << " Hz";
            EXPECT_FALSE (std::isinf (band.t30)) << "T30 is infinite at " << band.centreHz << " Hz";
            EXPECT_GT (band.t30, 0.0) << "T30 is not positive at " << band.centreHz << " Hz";
            // 暴走値チェック: 物理的にありえない大きさ（> 30 秒）ではないこと
            EXPECT_LE (band.t30, 30.0) << "T30 is unreasonably large at " << band.centreHz << " Hz";
        }

        if (band.hasClarity)
        {
            EXPECT_FALSE (std::isnan (band.c80)) << "C80 is NaN at " << band.centreHz << " Hz";
            EXPECT_FALSE (std::isinf (band.c80)) << "C80 is infinite at " << band.centreHz << " Hz";
            // C80 の範囲チェック: -30 dB 〜 +30 dB 程度が現実的
            EXPECT_GE (band.c80, -30.0) << "C80 is unreasonably low at " << band.centreHz << " Hz";
            EXPECT_LE (band.c80, 30.0) << "C80 is unreasonably high at " << band.centreHz << " Hz";
        }
    }

    // STI も NaN/無限大/負値にならないこと
    if (reverb.sti >= 0.0)
    {
        EXPECT_FALSE (std::isnan (reverb.sti)) << "STI is NaN";
        EXPECT_FALSE (std::isinf (reverb.sti)) << "STI is infinite";
        EXPECT_GE (reverb.sti, 0.0) << "STI is negative";
        EXPECT_LE (reverb.sti, 1.0) << "STI exceeds 1.0";
    }
    else
    {
        // 無効判定（負値）も許容される
        EXPECT_LT (reverb.sti, 0.0);
    }
}

// 2026-12-01 §6.4(c): 10 ms 付近で一旦床近くまで落ちたあと 100 ms に強い反射がある IR で、
// 単発の +10 dB 交差打ち切りによって反射が除外され C80 が 60 dB に張り付かないこと
TEST (SweepAnalysis, LateReflectionIsNotTruncatedFromC80)
{
    const double fs = 48000.0;
    const int n = (int) (fs * 0.25); // 250 ms
    std::vector<float> bandIr ((size_t) n, 0.0f);
    bandIr[0] = 1.0f;
    // 1..149 ms: -53 dB の平坦床（振幅 ~0.0022）
    for (int i = 1; i < (int) (fs * 0.15); ++i)
        bandIr[(size_t) i] = (i % 2 == 0 ? 1.0f : -1.0f) * 0.0022f;
    // 100 ms に 0.7 の強い反射（80 ms 以降なので C80 を下げるはず）
    bandIr[(int) (fs * 0.10)] = 0.7f;
    // 150..250 ms: 雑音区間（-53 dB）
    for (int i = (int) (fs * 0.15); i < n; ++i)
        bandIr[(size_t) i] = (i % 2 == 0 ? 1.0f : -1.0f) * 0.0022f;

    const auto band = eeq::dsp::sweepdetail::analyseBand (
        bandIr, (int) (fs * 0.01), (int) (fs * 0.15), n, fs, 1000.0);
    ASSERT_TRUE (band.hasClarity);
    EXPECT_LT (band.c80, 10.0); // 0.7² = 0.49 が後期にあるので C80 ≈ 3 dB 程度になるはず（60 dB にならない）
}

TEST (SweepAnalysis, DoublePeakDirectSoundKeepsBroadbandRtStable)
{
    const double fs = 48000.0;
    const int n = (int) (fs * 2.5);
    auto runDoublePeak = [&] (float firstAmp, float secondAmp)
    {
        std::mt19937 rng (123);
        std::normal_distribution<float> gauss (0.0f, 1.0f);
        std::vector<float> ir ((size_t) n, 0.0f);
        const int p1 = 2635;
        const int p2 = 2662; // 0.56 ms 離れた 2 峰（本日の実測と同条件）
        ir[(size_t) p1] = firstAmp;
        ir[(size_t) p2] = secondAmp;
        const double decay = std::log (1000.0) / 0.5;
        for (int i = p2 + 120; i < (int) (fs * 1.5); ++i)
            ir[(size_t) i] = 0.025f * gauss (rng) * (float) std::exp (-decay * (double) (i - p1) / fs);
        // 末尾 1.5..2.5 s は極小雑音床
        for (int i = (int) (fs * 1.5); i < n; ++i)
            ir[(size_t) i] = 1.0e-5f * gauss (rng);

        const int peakSearchEnd = 3000;
        return eeq::dsp::sweepdetail::analyseBand (ir, peakSearchEnd, (int) (fs * 1.6), (int) (fs * 2.3), fs, 0.0);
    };

    const auto bandA = runDoublePeak (1.0f, 0.96f); // 前峰が最大
    const auto bandB = runDoublePeak (0.96f, 1.0f); // 後峰が最大
    ASSERT_GT (bandA.t20, 0.0);
    ASSERT_GT (bandB.t20, 0.0);
    EXPECT_NEAR (bandA.t20, bandB.t20, bandA.t20 * 0.05);
    ASSERT_TRUE (bandA.hasClarity && bandB.hasClarity);
    EXPECT_NEAR (bandA.c80, bandB.c80, 1.0);
}

TEST (SweepAnalysis, ModerateSnrLundebyTailReducesTruncationBias)
{
    const double fs = 48000.0;
    const double rt = 0.6;
    // S/N ≈ 40 dB 相当の中程度雑音（打ち切り崖のバイアスが出やすい条件）
    const auto room = makeRoom (fs, 5.0, rt, 0.004f, 0.04f);

    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (room.ref, room.meas, fs, impulse));
    const auto reverb = eeq::dsp::analyseReverb (impulse);
    ASSERT_GE (reverb.bands.size(), 8u);

    for (const auto& band : reverb.bands)
    {
        if (band.centreHz < 250.0)
            continue;
        SCOPED_TRACE (band.centreHz);
        if (band.t20 > 0.0)
            EXPECT_NEAR (band.t20, rt, rt * 0.15);
    }
}

// W5-3 / A-8: 残響室（RT60 = 0.5 s）のスイープ IR で、FDW（周波数依存窓）が矩形窓より
// 高域（1〜10 kHz）の位相崩壊を大幅に抑え、擬似コヒーレンス（S/N 指標）を明示すること
TEST (SweepAnalysis, FdwReducesHighFreqPhaseWrapInReverberantRoom)
{
    const double fs = 48000.0;
    // 直接音に対して残響が大きめ（矩形 320 ms 窓では位相が折り返す）の部屋
    const auto room = makeRoom (fs, 5.0, 0.5, 1.0e-5f, 0.025f);

    eeq::dsp::SweepImpulse impulse;
    ASSERT_TRUE (eeq::dsp::deconvolveSweep (room.ref, room.meas, fs, impulse));

    eeq::dsp::SpectrumFrame fdw, rectangular;
    eeq::dsp::frameFromSweep (impulse, 16384, impulse.peakIndex, fdw, true);
    eeq::dsp::frameFromSweep (impulse, 16384, impulse.peakIndex, rectangular, false);

    EXPECT_TRUE (fdw.coherenceIsSnrProxy);
    EXPECT_TRUE (rectangular.coherenceIsSnrProxy);

    const auto binHz = fs / (double) fdw.fftSize;
    double sumFdw = 0.0, sumRect = 0.0;
    int count = 0;

    for (size_t k = 1; k < fdw.phaseDeg.size(); ++k)
    {
        const auto f = (double) k * binHz;

        if (f < 1000.0 || f > 10000.0)
            continue;

        sumFdw += std::abs ((double) fdw.phaseDeg[k]);
        sumRect += std::abs ((double) rectangular.phaseDeg[k]);
        ++count;
    }

    ASSERT_GT (count, 100);
    const auto meanFdw = sumFdw / (double) count;
    const auto meanRect = sumRect / (double) count;
    std::printf ("FDW phase error %.1f deg (rect %.1f deg)\n", meanFdw, meanRect);

    EXPECT_LT (meanFdw, 45.0);              // 直接音位相（0°）から大きく崩れない
    EXPECT_GT (meanRect, 50.0);             // 矩形窓は残響で折り返す
    EXPECT_LT (meanFdw, meanRect * 0.7);    // FDW で大幅に改善
}

// W7-3 / A-15: 大ホール想定（RT = 3.0 s、テール 5 s）で T20 / T30 が ±10 % に入り、
// 打ち切りテール補正を入れても明瞭度（C50 / D50）が IR からの直接計算と整合すること
TEST (SweepAnalysis, LongReverbTailAndClarityMatchesEdc)
{
    const double fs = 48000.0;
    const double rt = 3.0;
    const int n = (int) (fs * 5.0); // 5 s の取り込み（2 s では足りない大ホール）

    std::mt19937 rng (17);
    std::normal_distribution<float> gauss (0.0f, 1.0f);

    std::vector<float> ir ((size_t) n, 0.0f);
    ir[0] = 0.5f;
    const auto decay = std::log (1000.0) / rt; // 振幅で 60 dB / rt
    for (int i = (int) (fs * 0.005); i < n; ++i)
        ir[(size_t) i] += 0.02f * gauss (rng) * (float) std::exp (-decay * (double) i / fs);
    for (int i = 0; i < n; ++i)
        ir[(size_t) i] += 1.0e-5f * gauss (rng); // 極小の雑音床

    // 雑音区間は残響が十分落ちた最後の 300 ms（analyseReverb の雑音区間では大ホールの残響と重なる）
    const int noiseStart = (int) (fs * 4.7);
    const auto band = eeq::dsp::sweepdetail::analyseBand (ir, (int) (fs * 0.01), noiseStart, n, fs, 0.0);

    EXPECT_NEAR (band.t20, rt, rt * 0.10);
    EXPECT_NEAR (band.t30, rt, rt * 0.10);
    ASSERT_TRUE (band.hasClarity);

    // IR から直接数えた明瞭度（テール補正は打ち切り以降の外挿で、5 s 取り込みでは残余が小さい）
    double e50 = 0.0, total = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const auto e = (double) ir[(size_t) i] * ir[(size_t) i];
        total += e;
        if ((double) i / fs < 0.050)
            e50 += e;
    }

    EXPECT_NEAR (band.d50, e50 / total, 0.03);
    EXPECT_NEAR (band.c50, 10.0 * std::log10 (e50 / (total - e50)), 0.5);
    std::printf ("RT3s: T20 %.2f s, T30 %.2f s, C50 %.2f dB, D50 %.3f\n",
                 band.t20, band.t30, band.c50, band.d50);
}

// #186-1: 直接音ピークが整数サンプルからずれている（480.4 サンプル）IR でも、frameFromSweep が
// サブサンプルの位相傾きを取り除き、refDelaySamples に小数部を残すこと
TEST (SweepAnalysis, SubSamplePeakIsRemovedFromPhase)
{
    const double fs = 48000.0;
    const int n = 32768; // frameFromSweep の上限 fftSize <= n / 2 で 16384 が維持される長さ
    const double trueDelay = 480.4;

    eeq::dsp::SweepImpulse impulse;
    impulse.sampleRate = fs;
    impulse.ir.assign ((size_t) n, 0.0f);

    // 480.4 サンプル目を中心にした帯域制限インパルス（Hann 窓付き sinc）
    for (int i = 0; i < n; ++i)
    {
        const auto x = (double) i - trueDelay;

        if (std::abs (x) <= 33.0)
        {
            const auto sinc = std::abs (x) < 1.0e-12
                                ? 1.0
                                : std::sin (juce::MathConstants<double>::pi * x) / (juce::MathConstants<double>::pi * x);
            const auto window = 0.5 * (1.0 + std::cos (juce::MathConstants<double>::pi * x / 33.0));
            impulse.ir[(size_t) i] = (float) (0.5 * sinc * window);
        }
    }

    impulse.peakIndex = 480; // 切り出しは整数サンプル。真のピークは 480.4
    impulse.recordedLength = n;
    impulse.sweepStart = 0;
    impulse.sweepLength = 12000;
    impulse.refPowerDb.assign ((size_t) n / 2 + 1, -120.0f);
    impulse.measPowerDb.assign ((size_t) n / 2 + 1, -120.0f);

    eeq::dsp::SpectrumFrame frame;
    eeq::dsp::frameFromSweep (impulse, 16384, impulse.peakIndex, frame, false);
    ASSERT_EQ (frame.fftSize, 16384);

    // 整数部 480 と小数部 0.4 の両方が位相補正に使われる
    EXPECT_NEAR (frame.refDelaySamples, trueDelay, 0.05);

    // 補正前は位相が周波数に比例して傾く（k = 6000 で約 −53°）。補正後は 0° 近くに戻る
    for (const size_t k : { (size_t) 500, (size_t) 1000, (size_t) 4000, (size_t) 6000 })
        EXPECT_LT (std::abs (frame.phaseDeg[k]), 2.0) << "k=" << k;

    // 振幅は変えない（0.5 の直接音 → パワー 0.25 → −6.02 dB）
    EXPECT_NEAR (frame.magnitudeDb[1000], 10.0 * std::log10 (0.25), 0.1);

    // FDW 合成後にも同じ補正が掛かる（k = 1000 は補正前で約 −115°）
    eeq::dsp::SpectrumFrame fdw;
    eeq::dsp::frameFromSweep (impulse, 16384, impulse.peakIndex, fdw, true);
    EXPECT_NEAR (fdw.refDelaySamples, trueDelay, 0.05);
    EXPECT_LT (std::abs (fdw.phaseDeg[1000]), 6.0);
}

// #186-2: 外挿テール（Lundeby）が大きくなる条件（取り込み 1.5 s に対して T60 = 6 s）＋中程度の
// S/N でも、MTI / STI が解析的な MTF(F) = 1 / sqrt(1 + (2πFτ)²) から過大評価されないこと。
// 旧実装はテールを |Σ| に同相加算していたため、高い変調周波数ほど m(F) が持ち上がっていた
TEST (SweepAnalysis, LundebyTailMtiMatchesAnalyticMtf)
{
    const double fs = 48000.0;
    const double rt = 6.0;
    const double captured = 1.5;
    const int signalEnd = (int) (fs * captured);
    const int n = signalEnd + (int) (fs * 0.4);
    const int noiseStart = signalEnd;

    std::mt19937 rng (11);
    std::normal_distribution<float> gauss (0.0f, 1.0f);

    std::vector<float> ir ((size_t) n, 0.0f);
    const auto decay = std::log (1000.0) / rt;
    for (int i = 0; i < signalEnd; ++i)
        ir[(size_t) i] = 0.5f * (float) std::exp (-decay * (double) i / fs);

    // 中程度の S/N（約 40 dB）の雑音床は、信号の切れた後ろ 0.4 s から推定させる
    for (int i = noiseStart; i < n; ++i)
        ir[(size_t) i] += 0.005f * gauss (rng);

    const auto band = eeq::dsp::sweepdetail::analyseBand (ir, (int) (fs * 0.01), noiseStart, n, fs, 1000.0);
    ASSERT_TRUE (band.hasClarity);

    // 解析値: エネルギーは exp(-t/τ)、τ = T60 / (6 ln 10)
    const auto tau = rt / (6.0 * std::log (10.0));
    const double modulation[] = { 0.63, 0.8, 1.0, 1.25, 1.6, 2.0, 2.5, 3.15, 4.0, 5.0, 6.3, 8.0, 10.0, 12.5 };
    double expected = 0.0;
    for (const auto F : modulation)
    {
        const auto m = 1.0 / std::sqrt (1.0 + std::pow (2.0 * juce::MathConstants<double>::pi * F * tau, 2.0));
        const auto snr = juce::jlimit (-15.0, 15.0, 10.0 * std::log10 (m / (1.0 - m)));
        expected += (snr + 15.0) / 30.0;
    }
    expected /= 14.0;

    std::printf ("Lundeby tail MTI %.3f (analytic %.3f)\n", band.mti, expected);
    EXPECT_NEAR (band.mti, expected, 0.02);
    EXPECT_LT (band.mti, expected + 0.02); // 過大評価しない

    // 7 帯域が同じ MTI なら STI も一致する（α の合計 − β の合計 = 1）
    eeq::dsp::ReverbResult result;
    for (const double fc : { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 })
    {
        eeq::dsp::ReverbBand replica = band;
        replica.centreHz = fc;
        result.bands.push_back (replica);
    }
    const auto sti = eeq::dsp::speechTransmissionIndex (result);
    ASSERT_GE (sti, 0.0);
    EXPECT_NEAR (sti, expected, 0.02);
}

// issue #177-4: 約 9.5 s の長残響テール（RT ≈ 4 s）の解析で、積分が 8.0 s で打ち切られないこと。
// 旧実装は直接音ピークから 8.0 s で blocks を切っていたため、雑音区間が 8 s より先にあると
// EDC が 8.0 s で打ち切られていた（analyseBand の上限は 10.5 s に引き上げ済み）
TEST (SweepAnalysis, NineAndHalfSecondTailIsNotTruncatedAtEightSeconds)
{
    const double fs = 48000.0;
    const double rt = 4.0;
    const int n = (int) (fs * 11.0); // 9.5 s の減衰 + 1.5 s の雑音区間

    std::mt19937 rng (23);
    std::normal_distribution<float> gauss (0.0f, 1.0f);

    std::vector<float> ir ((size_t) n, 0.0f);
    ir[0] = 0.5f;
    const auto decay = std::log (1000.0) / rt; // 振幅で 60 dB / rt
    for (int i = (int) (fs * 0.005); i < (int) (fs * 9.5); ++i)
        ir[(size_t) i] += 0.02f * gauss (rng) * (float) std::exp (-decay * (double) i / fs);
    for (int i = (int) (fs * 9.5); i < n; ++i)
        ir[(size_t) i] += 6.5e-10f * gauss (rng); // 極小の雑音床（解析範囲がここまで伸びても減衰が見える）

    // 雑音区間を減衰の終わり（9.5 s）より後に取ることで、blocks が 9.5 s まで続く
    const int noiseStart = (int) (fs * 9.5);
    const auto band = eeq::dsp::sweepdetail::analyseBand (ir, (int) (fs * 0.01), noiseStart, n, fs, 1000.0);

    EXPECT_GT (band.dynamicRangeDb, 45.0);
    EXPECT_NEAR (band.t20, rt, rt * 0.10);
    EXPECT_NEAR (band.t30, rt, rt * 0.10);
    ASSERT_TRUE (band.hasClarity);

    // EDC は Lundeby の交差（雑音床 +10 dB、約 9.3 s）まで続く。8.0 s で打ち切られていたらこの判定は落ちる
    const auto stepSeconds = (double) juce::jmax (1, (int) std::lround (fs * 0.001)) / fs;
    ASSERT_FALSE (band.edcDb.empty());
    const auto edcSeconds = (double) band.edcDb.size() * stepSeconds;
    EXPECT_GT (edcSeconds, 8.2);
    std::printf ("RT4s analyseBand: T20 %.2f s, T30 %.2f s, EDC %.2f s\n", band.t20, band.t30, edcSeconds);
}

// issue #177-4: analyseReverb でも 9.5 s のテール（RT ≈ 4 s）が 8.0 s で打ち切られないこと。
// sweepNoiseWindow は ir サイズの半分までしか伸びないので、雑音区間（= blocks の終わり）を
// 8 s より後ろに置くために IR を 2^21 サンプル（48 kHz で 43.7 s）取る
TEST (SweepAnalysis, LongTailReverbAnalysisUsesFullTail)
{
    const double fs = 48000.0;
    const double rt = 4.0;
    const int irSize = 1 << 21; // analyseReverb は 2 の冪の IR を FFT する
    const int peak = 480;

    std::mt19937 rng (31);
    std::normal_distribution<float> gauss (0.0f, 1.0f);

    eeq::dsp::SweepImpulse impulse;
    impulse.sampleRate = fs;
    impulse.ir.assign ((size_t) irSize, 0.0f);
    impulse.ir[(size_t) peak] = 0.5f;
    const auto decay = std::log (1000.0) / rt;
    for (int i = peak + (int) (fs * 0.005); i < (int) (fs * 9.5); ++i)
        impulse.ir[(size_t) i] += 0.02f * gauss (rng) * (float) std::exp (-decay * (double) (i - peak) / fs);
    for (int i = (int) (fs * 9.5); i < irSize; ++i)
        impulse.ir[(size_t) i] += 4.5e-10f * gauss (rng);

    impulse.peakIndex = peak;
    impulse.recordedLength = irSize;
    impulse.sweepStart = 0;
    impulse.sweepLength = 96000; // 2 s のスイープ → 雑音区間の終端は ir/2（21.8 s）で止まる

    const auto reverb = eeq::dsp::analyseReverb (impulse);
    ASSERT_GE (reverb.bands.size(), 8u);

    const auto& broadband = reverb.bands.back();
    EXPECT_GT (broadband.dynamicRangeDb, 45.0);
    EXPECT_NEAR (broadband.t20, rt, rt * 0.10);
    EXPECT_NEAR (broadband.t30, rt, rt * 0.10);

    // 雑音区間の開始（ピーク + 13.1 s）は 8 s を超えるので、積分は 10.5 s の上限（この IR では
    // ピーク + 10.5 s）か雑音区間の開始まで続く。8.0 s で打ち切られていたらどちらの判定も落ちる
    const auto stepSeconds = (double) juce::jmax (1, (int) std::lround (fs * 0.001)) / fs;
    ASSERT_FALSE (broadband.edcDb.empty());
    ASSERT_FALSE (broadband.envelopeDb.empty());
    EXPECT_GT ((double) broadband.envelopeDb.size() * stepSeconds, 10.4); // 上限 10.5 s まで積分できている
    EXPECT_GT ((double) broadband.edcDb.size() * stepSeconds, 8.2);       // EDC も 8 s を超えて続いている

    // 中高域の帯域も同じ雑音区間になるので、帯域フィルタ後も同じ RT に出る
    for (const auto& band : reverb.bands)
    {
        if (band.centreHz < 250.0)
            continue;
        SCOPED_TRACE (band.centreHz);
        EXPECT_NEAR (band.t20, rt, rt * 0.12);
    }

    std::printf ("RT4s analyseReverb: broadband T20 %.2f s, T30 %.2f s, EDC %.2f s\n",
                 broadband.t20, broadband.t30, (double) broadband.edcDb.size() * stepSeconds);
}
