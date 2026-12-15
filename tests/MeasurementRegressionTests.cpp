// 監査（issue #127〜#150）で見つかった「部品は正しいのにつなぐと間違う」種類の不具合の回帰テスト。
// 値を範囲ではなく数値で固定する。

#include "gtest/gtest.h"

#include "../src/Core/ProjectStore.h"
#include "../src/DSP/OctaveSmoother.h"
#include "../src/DSP/TransferFunctionAccumulator.h"
#include "../src/UI/Buttons.h"
#include "../src/UI/FrequencyGraphView.h"

#include <cmath>
#include <complex>
#include <random>
#include <vector>

using namespace eeq::dsp;

namespace
{
constexpr double pi = juce::MathConstants<double>::pi;

// 遅延 D サンプル・ゲイン 1 の理想的な系のフレーム（bin ごとに H = e^{-j2πkD/N}）
SpectrumFrame makeDelayFrame (int fftSize, double sampleRate, double delaySamples)
{
    SpectrumFrame frame;
    frame.fftSize = fftSize;
    frame.sampleRate = sampleRate;
    frame.averages = 16;
    const auto bins = (size_t) fftSize / 2 + 1;
    frame.transfer.resize (bins);
    frame.magnitudeDb.assign (bins, 0.0f);
    frame.phaseDeg.resize (bins);
    frame.coherence.assign (bins, 1.0f);
    frame.refPowerDb.assign (bins, 0.0f);
    frame.measPowerDb.assign (bins, 0.0f);

    for (size_t k = 0; k < bins; ++k)
    {
        const auto phase = -2.0 * pi * (double) k * delaySamples / (double) fftSize;
        frame.transfer[k] = std::polar (1.0f, (float) phase);
        frame.phaseDeg[k] = (float) (std::remainder (phase, 2.0 * pi) * 180.0 / pi);
    }

    return frame;
}
} // namespace

// ---- issue #107: 位相は平滑化の「前」に遅延補正する ----
TEST (MeasurementRegression, SmoothingWithDelayCompensationKeepsPhaseFlat)
{
    // 10 ms の遅延（1/6 oct 帯域の中で位相が何回転もする）
    const auto frame = makeDelayFrame (32768, 48000.0, 480.0);
    const auto compensated = smoothToLogGrid (frame, 6, 100.0, 16000.0, 200, 80.0f, 480.0);

    for (const auto& p : compensated)
    {
        ASSERT_GT (p.count, 0);
        EXPECT_NEAR (p.phaseDeg, 0.0f, 0.5f) << "f=" << p.freq;
        EXPECT_NEAR (p.magnitudeDb, 0.0f, 0.01f) << "f=" << p.freq;
        EXPECT_NEAR (std::abs (p.h), 1.0, 1.0e-3) << "f=" << p.freq;
    }

    // 補正しないで平均すると、10 kHz では単位ベクトルの平均がほぼ打ち消し合う
    // （旧実装は平均後に中心周波数だけ回していたので、位相表示が崩れていた）
    const auto raw = smoothToLogGrid (frame, 6, 9000.0, 11000.0, 4);
    const auto& mid = raw[2];
    const auto rotated = std::arg (mid.h * std::polar (1.0, 2.0 * pi * mid.freq * 480.0 / 48000.0)) * 180.0 / pi;
    EXPECT_GT (std::abs (rotated), 2.0); // 後から回しても 0° に戻らない（=補正の順序が重要）
}

// ---- issue #119 (5): 帯域が 1 bin より狭いときは最も近い bin を使う ----
TEST (MeasurementRegression, NarrowBandUsesNearestBin)
{
    SpectrumFrame frame = makeDelayFrame (8192, 48000.0, 0.0);
    const auto binWidth = 48000.0 / 8192.0; // 5.86 Hz

    // 振幅を bin 番号で区別できるようにする
    for (size_t k = 0; k < frame.transfer.size(); ++k)
        frame.transfer[k] = { (float) k, 0.0f };

    // 1/48 oct・20〜40 Hz は帯域幅 < 1 bin。中心 fc に最も近い bin を使っていること
    const auto points = smoothToLogGrid (frame, 48, 20.0, 40.0, 10);

    for (const auto& p : points)
    {
        const auto expectedBin = std::lround (p.freq / binWidth);
        const auto gotBin = std::lround (std::sqrt (std::pow (10.0, p.magnitudeDb / 10.0)));
        EXPECT_EQ (gotBin, expectedBin) << "fc=" << p.freq;
    }
}

// ---- issue #147: FIFO 平均は直近 N フレームの等重み平均 ----
TEST (MeasurementRegression, FifoAveragingForgetsOldFramesExactly)
{
    constexpr int fftSize = 1024;
    TransferFunctionAccumulator acc;
    AveragingConfig config;
    config.mode = AveragingConfig::Mode::fifo;
    config.maxAverages = 4;
    acc.configure (fftSize, 48000.0, config, juce::dsp::WindowingFunction<float>::hann);

    std::mt19937 rng (1);
    std::normal_distribution<float> noise (0.0f, 0.3f);
    std::vector<float> ref (fftSize / 2), meas (fftSize / 2);

    auto feedHop = [&] (float gain)
    {
        for (int i = 0; i < fftSize / 2; ++i)
        {
            ref[(size_t) i] = noise (rng);
            meas[(size_t) i] = gain * ref[(size_t) i];
        }

        acc.feedSamples (ref.data(), meas.data(), fftSize / 2);
    };

    // ゲイン 0.25 のフレームを十分に流したあと、ゲイン 1 に切り替える
    for (int i = 0; i < 20; ++i)
        feedHop (0.25f);

    SpectrumFrame before;
    acc.copyResult (before);
    EXPECT_EQ (before.averages, 4);
    EXPECT_NEAR (std::abs (before.transfer[100]), 0.25, 1.0e-3);

    // 切り替え後、窓がまたがるフレーム（1つ）を含めて N+1 回で古いフレームが完全に抜ける
    for (int i = 0; i < 6; ++i)
        feedHop (1.0f);

    SpectrumFrame after;
    acc.copyResult (after);
    EXPECT_EQ (after.averages, 4);
    EXPECT_NEAR (std::abs (after.transfer[100]), 1.0, 1.0e-3);
    EXPECT_NEAR (after.coherence[100], 1.0f, 1.0e-3f);

    // 指数平均では同じ回数では抜けきらない（FIFO との違いを固定する）
    TransferFunctionAccumulator expo;
    config.mode = AveragingConfig::Mode::exponential;
    expo.configure (fftSize, 48000.0, config, juce::dsp::WindowingFunction<float>::hann);
    rng.seed (1);

    auto feedExpo = [&] (float gain)
    {
        for (int i = 0; i < fftSize / 2; ++i)
        {
            ref[(size_t) i] = noise (rng);
            meas[(size_t) i] = gain * ref[(size_t) i];
        }

        expo.feedSamples (ref.data(), meas.data(), fftSize / 2);
    };

    for (int i = 0; i < 20; ++i)
        feedExpo (0.25f);

    for (int i = 0; i < 6; ++i)
        feedExpo (1.0f);

    SpectrumFrame expoAfter;
    expo.copyResult (expoAfter);
    EXPECT_LT (std::abs (expoAfter.transfer[100]), 0.9);
}

TEST (MeasurementRegression, FifoAveragingStaysExactOverManyFrames)
{
    // 加算と減算を繰り返しても丸め誤差が溜まらない（一巡ごとに総和を取り直す）
    constexpr int fftSize = 512;
    TransferFunctionAccumulator acc;
    AveragingConfig config;
    config.mode = AveragingConfig::Mode::fifo;
    config.maxAverages = 8;
    acc.configure (fftSize, 48000.0, config, juce::dsp::WindowingFunction<float>::hann);

    std::mt19937 rng (7);
    std::normal_distribution<float> noise (0.0f, 1.0f);
    std::vector<float> ref (4096), meas (4096);

    for (int block = 0; block < 200; ++block)
    {
        for (size_t i = 0; i < ref.size(); ++i)
        {
            ref[i] = noise (rng) * (block % 2 == 0 ? 100.0f : 0.01f); // 大きさが極端に違うフレームを交互に
            meas[i] = 0.5f * ref[i];
        }

        acc.feedSamples (ref.data(), meas.data(), (int) ref.size());
    }

    SpectrumFrame result;
    acc.copyResult (result);

    for (size_t k = 5; k < result.transfer.size() - 5; k += 17)
        EXPECT_NEAR (std::abs (result.transfer[k]), 0.5, 1.0e-3) << "bin " << k;
}

// ---- issue #143: スナップショットの表示属性が .eea を往復する ----
TEST (MeasurementRegression, SnapshotDisplayFieldsRoundTrip)
{
    eeq::core::ProjectStore store;
    eeq::core::Snapshot snap;
    snap.name = "Main @FOH";
    snap.colour = juce::Colours::red;
    snap.dbOffset = 1.5;
    snap.delayOffset = 48.0;
    snap.smoothingOverride = 12;
    snap.showPhase = true;
    snap.visible = false;
    snap.frame = makeDelayFrame (1024, 48000.0, 3.0);
    store.snapshots().push_back (snap);

    const auto file = juce::File::createTempFile (".eea");
    ASSERT_TRUE (store.saveToFile (file).isEmpty());

    eeq::core::ProjectStore loaded;
    ASSERT_TRUE (loaded.loadFromFile (file).isEmpty());
    file.deleteFile();

    ASSERT_EQ (loaded.snapshots().size(), 1u);
    const auto& s = loaded.snapshots().front();
    EXPECT_EQ (s.name, snap.name);
    EXPECT_EQ (s.colour, snap.colour);
    EXPECT_DOUBLE_EQ (s.dbOffset, 1.5);
    EXPECT_DOUBLE_EQ (s.delayOffset, 48.0);
    EXPECT_EQ (s.smoothingOverride, 12);
    EXPECT_TRUE (s.showPhase);
    EXPECT_FALSE (s.visible);
    EXPECT_EQ (s.frame.fftSize, 1024);
    EXPECT_NE (s.id, snap.id); // 読み込んだスナップショットは新しい id（表示キャッシュを取り違えない）
}

// ---- UI: グラフの段構成（issue #144）と重ね描き（issue #127）、パン（issue #129） ----
class GraphTest : public ::testing::Test
{
protected:
    juce::ScopedJuceInitialiser_GUI gui;
};

TEST_F (GraphTest, ThreePanelLayoutHasNonEmptyPhaseAndCoherence)
{
    eeq::ui::FrequencyGraphView graph;
    graph.setSize (800, 500);

    graph.setViewMode (eeq::ui::ViewMode::ampPhaseCoh);
    const auto amp = graph.getAmplitudeAreaForTest();
    const auto phase = graph.getPhaseAreaForTest();
    const auto coh = graph.getCoherenceAreaForTest();

    EXPECT_GT (amp.getHeight(), 200.0f);
    EXPECT_GT (phase.getHeight(), 80.0f); // 旧実装では高さ 0 になり位相が消えていた
    EXPECT_GT (coh.getHeight(), 50.0f);
    EXPECT_LE (amp.getBottom(), phase.getY());
    EXPECT_LE (phase.getBottom(), coh.getY());

    graph.setViewMode (eeq::ui::ViewMode::ampPhase);
    EXPECT_GT (graph.getPhaseAreaForTest().getHeight(), 150.0f);
    EXPECT_TRUE (graph.getCoherenceAreaForTest().isEmpty());

    graph.setViewMode (eeq::ui::ViewMode::ampOnly);
    EXPECT_TRUE (graph.getPhaseAreaForTest().isEmpty());
    EXPECT_FLOAT_EQ (graph.getAmplitudeAreaForTest().getHeight(), graph.getPlotAreaForTest().getHeight());
}

TEST_F (GraphTest, OverlayTracesAreDrawableWithoutLiveData)
{
    eeq::ui::FrequencyGraphView graph;
    graph.setSize (800, 500);
    EXPECT_FALSE (graph.hasAnythingToDraw());

    auto columns = std::make_shared<std::vector<eeq::ui::FrequencyGraphView::OverlayColumn>>();
    columns->push_back ({ 100.0, { 1.0f, 0.0f } });
    columns->push_back ({ 1000.0, { 0.5f, 0.0f } });

    eeq::ui::FrequencyGraphView::OverlayTrace trace;
    trace.name = "Before";
    trace.colour = juce::Colours::orange;
    trace.columns = columns;
    graph.setOverlayTraces ({ trace });

    // ライブ測定がなくても、保存済みスナップショットは表示される（issue #130）
    EXPECT_EQ (graph.getNumOverlayTraces(), 1u);
    EXPECT_TRUE (graph.hasAnythingToDraw());

    // 描画しても落ちない（列は周波数で配置される）
    juce::Image image (juce::Image::ARGB, 800, 500, true);
    juce::Graphics g (image);
    graph.paintEntireComponent (g, false);
}

TEST_F (GraphTest, HorizontalDragPansByTheDraggedDistanceOnly)
{
    eeq::ui::FrequencyGraphView graph;
    graph.setSize (1000, 500);
    auto& axis = graph.getAxisForTest();
    axis.viewMin = 100.0;
    axis.viewMax = 10000.0;

    const auto plot = graph.getPlotAreaForTest();
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto y = plot.getCentreY();
    const auto startX = plot.getCentreX();

    auto event = [&] (float x)
    {
        return juce::MouseEvent (source, { x, y }, juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                 &graph, &graph, juce::Time::getCurrentTime(), { startX, y },
                                 juce::Time::getCurrentTime(), 1, false);
    };

    graph.mouseDown (event (startX));

    // 10 px ずつ 10 回ドラッグ = 合計 100 px。旧実装は毎回「開始点からの累積」を足していたので加速した
    for (int i = 1; i <= 10; ++i)
        graph.mouseDrag (event (startX + 10.0f * (float) i));

    graph.mouseUp (event (startX + 100.0f));

    const auto octavesPerPixel = std::log2 (100.0) / plot.getWidth();
    const auto expectedShiftOctaves = -100.0 * octavesPerPixel;
    EXPECT_NEAR (std::log2 (axis.viewMin / 100.0), expectedShiftOctaves, 1.0e-6);
    EXPECT_NEAR (std::log2 (axis.viewMax / axis.viewMin), std::log2 (100.0), 1.0e-9);
}

// ---- issue #101: 入力欄は Esc を消費しない（緊急停止が親へ届く） ----
TEST_F (GraphTest, StyledTextEditorDoesNotSwallowEscape)
{
    juce::TextEditor editor;
    eeq::ui::styleTextEditor (editor);
    editor.setText ("12.5");

    EXPECT_FALSE (editor.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
    EXPECT_FALSE (editor.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
}

#include "../src/Core/SystemCorrection.h"

// ---- issue #108: ループバック補正と「遅延を適用」を併用しても往復遅延を二重に引かない ----
TEST (MeasurementRegression, CorrectionAndAppliedDelayGiveFlatPhase)
{
    constexpr int n = 8192;
    constexpr double fs = 48000.0;
    constexpr double loopDelay = 240.0;   // L: インターフェースの往復遅延
    constexpr double totalDelay = 720.0;  // T: 出力→スピーカー→マイク→入力の全遅延（L を含む）

    // ループバック校正: Ref 遅延補償なし（R_loop = 0）で測った H_loop = e^{-jωL}
    auto loop = makeDelayFrame (n, fs, loopDelay);
    loop.refDelaySamples = 0.0;
    eeq::core::SystemCorrection correction;
    correction.setCorrection (loop, loopDelay);

    // 本測定: 遅延を適用（A = T）して Ref を T だけ遅らせたフレーム。位相は残り 0
    auto measured = makeDelayFrame (n, fs, 0.0);
    measured.refDelaySamples = totalDelay;

    eeq::dsp::SpectrumFrame corrected;
    correction.apply (measured, corrected, true);

    // 補正後のフレームに織り込み済みの遅延は R − R_loop + L
    EXPECT_DOUBLE_EQ (corrected.refDelaySamples, totalDelay - 0.0 + loopDelay);

    // 表示: 適用中の全遅延 A = T から残りを求めて平滑化の前に回すと、位相は平ら
    const auto points = smoothToLogGrid (corrected, 6, 100.0, 15000.0, 100, 80.0f,
                                         corrected.residualDelayFor (totalDelay));

    for (const auto& p : points)
        EXPECT_NEAR (p.phaseDeg, 0.0f, 0.5f) << "f=" << p.freq;
}

// ---- D-7: ループバック補正は参照モードが同じときだけ一致する（外部参照 vs 内部参照） ----
// 外部参照で校正した補正は内部参照の測定に適用すると位相がずれるので、matches() は
// 参照モードも照合して「要再測定」にする。既定引数（0 = 内部参照）で既存の呼び出しは
// 従来どおり動く。
TEST (MeasurementRegression, CorrectionMatchesOnlyTheSameReferenceMode)
{
    auto frame = makeDelayFrame (8192, 48000.0, 240.0);

    // 外部参照で校正した補正は、内部参照とは一致しない
    eeq::core::SystemCorrection external;
    external.setCorrection (frame, 240.0, eeq::core::SystemCorrection::ReferenceMode::external);
    EXPECT_TRUE (external.matches (frame, eeq::core::SystemCorrection::ReferenceMode::external));
    EXPECT_FALSE (external.matches (frame, eeq::core::SystemCorrection::ReferenceMode::internal));
    EXPECT_EQ (external.getReferenceMode(), eeq::core::SystemCorrection::ReferenceMode::external);

    // 既定（0 = 内部参照）で保存した補正は内部参照と一致する
    eeq::core::SystemCorrection internal;
    internal.setCorrection (frame, 240.0);
    EXPECT_TRUE (internal.matches (frame, eeq::core::SystemCorrection::ReferenceMode::internal));
    EXPECT_FALSE (internal.matches (frame, eeq::core::SystemCorrection::ReferenceMode::external));

    // シリアライズで参照モードが保存・復元される
    const auto saved = external.toVar();
    eeq::core::SystemCorrection restored;
    ASSERT_TRUE (restored.fromVar (saved));
    EXPECT_TRUE (restored.matches (frame, eeq::core::SystemCorrection::ReferenceMode::external));
    EXPECT_FALSE (restored.matches (frame, eeq::core::SystemCorrection::ReferenceMode::internal));

    // 旧形式（referenceMode プロパティがない保存データ）は内部参照とみなす
    auto oldFormat = internal.toVar();
    if (auto* o = oldFormat.getDynamicObject())
        o->removeProperty ("referenceMode");
    eeq::core::SystemCorrection legacy;
    ASSERT_TRUE (legacy.fromVar (oldFormat));
    EXPECT_EQ (legacy.getReferenceMode(), eeq::core::SystemCorrection::ReferenceMode::internal);
    EXPECT_TRUE (legacy.matches (frame, eeq::core::SystemCorrection::ReferenceMode::internal));
}

// ---- D-5: 帯域内で位相が 360°〜720° 回っても 180° 反転しない ----
// 2 kHz・1/3 oct・2.5 ms 未補正遅延（帯域内で約 415° 回転）で、中心位相が真値と
// ±10° 以内になる。旧実装はアンラップ後に sin/cos の円平均を取っていたため
// アンラップが無効化され、2 kHz で約 168°（真値 0°）に反転していた。
TEST (MeasurementRegression, SmoothingPhaseDoesNotFlipWithinRotatingBand)
{
    constexpr double delaySamples = 120.0; // 2.5 ms @ 48 kHz
    const auto frame = makeDelayFrame (32768, 48000.0, delaySamples);
    const auto points = smoothToLogGrid (frame, 3, 1900.0, 2100.0, 21);

    int checked = 0;

    // 1/3 oct 帯域は幾何対称なので、bin を等重みで算術平均した位相は「帯域の線形平均周波数」
    // （fc·(r + 1/r)/2, r = 2^(1/6)）での真値に一致する。±10° は bin 丸め（< 1 bin ≈ 1.3°）を
    // 含んでも十分な余裕がある（180° 反転なら 100° 以上ずれる）。
    const auto bandRatio = std::pow (2.0, 1.0 / 6.0);
    const auto linearCenter = 0.5 * (bandRatio + 1.0 / bandRatio);

    for (const auto& p : points)
    {
        if (p.count <= 0)
            continue;

        const auto meanFreq = p.freq * linearCenter;
        const auto expected = std::remainder (-2.0 * pi * meanFreq * delaySamples / 48000.0, 2.0 * pi)
                            * 180.0 / pi;

        EXPECT_NEAR (p.phaseDeg, expected, 10.0) << "f=" << p.freq;
        ++checked;
    }

    EXPECT_GT (checked, 10);
}

// ---- #185-1: 低コヒーレンスノッチ・非最小位相ディップ越えでも位相反転しない ----
TEST (MeasurementRegression, SmoothingPhaseDoesNotInvertAcrossLowCoherenceNotch)
{
    // 帯域先頭 bin が低コヒーレンス（coh=0.05）かつ帯域中央に非最小位相ディップ（coh=0.45、位相跳び）
    // がある場合でも、高コヒーレンス bin 群の真位相（0° 付近）から ±180° 反転しないこと。
    constexpr int fftSize = 8192;
    constexpr double fs = 48000.0;
    SpectrumFrame frame;
    frame.fftSize = fftSize;
    frame.sampleRate = fs;
    frame.averages = 16;
    const auto bins = (size_t) fftSize / 2 + 1;
    frame.transfer.resize (bins);
    frame.magnitudeDb.assign (bins, 0.0f);
    frame.phaseDeg.resize (bins);
    frame.coherence.resize (bins);
    frame.refPowerDb.assign (bins, 0.0f);
    frame.measPowerDb.assign (bins, 0.0f);

    // 100 Hz 〜 400 Hz の帯域でテスト（1/3 oct 相当）
    // bin 17 (≈105 Hz) から bin 68 (≈398 Hz) 程度
    // 全 bin は基本的に 0 位相、振幅 1
    for (size_t k = 0; k < bins; ++k)
    {
        frame.transfer[k] = { 1.0f, 0.0f };
        frame.phaseDeg[k] = 0.0f;
        frame.coherence[k] = 0.95f;
    }

    // 先頭付近の bin を低コヒーレンスに（ランダム位相）
    frame.coherence[17] = 0.05f;
    frame.transfer[17] = { 0.01f, 0.0f }; // 振幅小さめ

    // 中央付近に非最小位相ディップ（位相跳び ±180° 相当、コヒーレンス中程度）
    frame.coherence[40] = 0.45f;
    frame.transfer[40] = { -0.5f, 0.0f }; // 位相 180°

    const auto points = smoothToLogGrid (frame, 3, 100.0, 400.0, 30);

    // 中心周波数付近の点で位相が真値（0°）から ±180° 離れていないことを確認
    for (const auto& p : points)
    {
        if (p.count <= 0 || p.freq < 150.0 || p.freq > 350.0)
            continue;

        // 真位相は 0°。±180° 反転していなければ ±30° 以内に収まるはず
        EXPECT_NEAR (p.phaseDeg, 0.0, 30.0) << "f=" << p.freq << " phase=" << p.phaseDeg;
    }
}

// ---- #185-2: コヒーレンス平滑化が measPowerDb 重み付き平均になっている ----
TEST (MeasurementRegression, SmoothingCoherenceUsesMeasPowerWeighting)
{
    // 帯域内に狭いディップ（-30 dB, coh=0.05）が少数あっても、
    // 主エネルギー帯（0 dB, coh=0.95）により平滑化コヒーレンスが > 0.90 に保たれること。
    // また measPowerDb が空のときは単純平均へフォールバックすること。
    constexpr int fftSize = 32768;
    constexpr double fs = 48000.0;

    // ケース 1: measPowerDb あり
    {
        SpectrumFrame frame;
        frame.fftSize = fftSize;
        frame.sampleRate = fs;
        frame.averages = 16;
        const auto bins = (size_t) fftSize / 2 + 1;
        frame.transfer.resize (bins);
        frame.magnitudeDb.assign (bins, 0.0f);
        frame.phaseDeg.resize (bins);
        frame.refPowerDb.assign (bins, 0.0f);
        frame.measPowerDb.assign (bins, 0.0f);
        frame.coherence.assign (bins, 0.95f);

        // 100 Hz 〜 200 Hz 帯域
        for (size_t k = 0; k < bins; ++k)
        {
            frame.transfer[k] = { 1.0f, 0.0f };
            frame.phaseDeg[k] = 0.0f;
        }

        // 狭いディップ bin（150 Hz 付近の 2 bin: -30 dB, 低コヒーレンス）
        for (int k = 102; k <= 103; ++k)
        {
            frame.magnitudeDb[k] = -30.0f;
            frame.measPowerDb[k] = -30.0f;
            frame.coherence[k] = 0.05f;
            frame.transfer[k] = { 0.0316f, 0.0f }; // -30 dB
        }

        const auto points = smoothToLogGrid (frame, 3, 100.0, 200.0, 20);

        for (const auto& p : points)
        {
            if (p.count <= 0)
                continue;

            // 主エネルギー帯が支配的なのでコヒーレンスは 0.90 以上を維持
            EXPECT_GT (p.coherence, 0.90f) << "f=" << p.freq << " coh=" << p.coherence;
        }
    }

    // ケース 2: measPowerDb が空（サイズ不一致）-> 単純平均へフォールバック
    {
        SpectrumFrame frame;
        frame.fftSize = fftSize;
        frame.sampleRate = fs;
        frame.averages = 16;
        const auto bins = (size_t) fftSize / 2 + 1;
        frame.transfer.resize (bins);
        frame.magnitudeDb.assign (bins, 0.0f);
        frame.phaseDeg.resize (bins);
        frame.refPowerDb.assign (bins, 0.0f);
        // measPowerDb を空にする（サイズ 0）
        frame.coherence.assign (bins, 0.95f);

        for (size_t k = 0; k < bins; ++k)
        {
            frame.transfer[k] = { 1.0f, 0.0f };
            frame.phaseDeg[k] = 0.0f;
        }

        // 半分を低コヒーレンスに
        for (int k = 20; k <= 40; ++k)
            frame.coherence[k] = 0.1f;

        const auto points = smoothToLogGrid (frame, 6, 100.0, 200.0, 20);

        for (const auto& p : points)
        {
            if (p.count <= 0)
                continue;

            // 単純平均なので、低コヒーレンス bin の影響を受けて値が下がる
            // （重み付きなら 0.90 以上だが、単純平均ならもっと低い）
            // このテストではフォールバックが動作すること（クラッシュしない、値が有限）を確認
            EXPECT_TRUE (std::isfinite (p.coherence)) << "f=" << p.freq;
            EXPECT_GE (p.coherence, 0.0f);
            EXPECT_LE (p.coherence, 1.0f);
        }
    }
}

// ---- #185-3: 生位相パスで refDelaySamples が復元される ----
TEST (MeasurementRegression, RawPhaseRestoresRefDelaySamples)
{
    // 解析時に Ref 遅延線（refDelaySamples = 100.0）を差し引き済みで transfer = 1 のフレームに対し、
    // smoothToLogGrid(..., frame.residualDelayFor(0.0)) が -100.0 サンプル分の遅延位相傾きを復元すること。
    constexpr int fftSize = 32768;
    constexpr double fs = 48000.0;
    constexpr double refDelay = 100.0;

    auto frame = makeDelayFrame (fftSize, fs, 0.0);
    frame.refDelaySamples = refDelay;

    const auto points = smoothToLogGrid (frame, 6, 100.0, 4000.0, 50, 80.0f, frame.residualDelayFor (0.0));
    const auto bandRatio = std::pow (2.0, 1.0 / 12.0);
    const auto linearCenter = 0.5 * (bandRatio + 1.0 / bandRatio);
    int checked = 0;

    for (const auto& p : points)
    {
        if (p.count <= 0)
            continue;

        const auto meanFreq = p.freq * linearCenter;
        const auto expected = std::remainder (-2.0 * pi * meanFreq * refDelay / fs, 2.0 * pi) * 180.0 / pi;
        const auto diff = std::abs (std::remainder ((double) p.phaseDeg - expected, 360.0));
        EXPECT_LT (diff, 5.0) << "f=" << p.freq << " got=" << p.phaseDeg << " expected=" << expected;
        EXPECT_NEAR (p.magnitudeDb, 0.0f, 0.01f) << "f=" << p.freq;
        ++checked;
    }

    EXPECT_GT (checked, 40);
}
