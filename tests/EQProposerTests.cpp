#include <gtest/gtest.h>

#include "DSP/EQProposer.h"
#include "DSP/GEQ.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
constexpr double sampleRate = 48000.0;

// 対数グリッド（1/12 oct）を作る
std::vector<double> makeGrid (double fMin, double fMax)
{
    std::vector<double> grid;
    const auto octaves = std::log2 (fMax / fMin);
    const auto steps = (int) std::floor (octaves * 12.0);

    for (int i = 0; i <= steps; ++i)
        grid.push_back (fMin * std::pow (2.0, (double) i / 12.0));

    return grid;
}

eeq::dsp::EQProposalInput makeInput (const std::vector<double>& grid, const std::vector<double>& measured)
{
    eeq::dsp::EQProposalInput input;
    input.frequency = grid;
    input.measuredDb = measured;
    input.targetDb.assign (grid.size(), 0.0);
    input.weight.assign (grid.size(), 1.0);
    input.sampleRate = sampleRate;
    input.minFrequency = 40.0;
    input.maxFrequency = 16000.0;
    return input;
}
} // namespace

TEST (EQProposer, FieldProposalInConsoleOrderPreservesPrediction)
{
    std::vector<eeq::dsp::peq::Band> bands;
    for (const auto frequency : { 87.06, 130.31, 2322.50, 346.98, 490.25, 6551.08 })
    {
        eeq::dsp::peq::Band band;
        band.frequency = frequency;
        band.gainDb = frequency > 500.0 ? -5.0 : 3.0;
        bands.push_back (band);
    }
    eeq::dsp::peq::Cascade before, after;
    before.setBands (bands, sampleRate);
    eeq::dsp::peq::sortByFrequency (bands);
    after.setBands (bands, sampleRate);
    for (size_t i = 1; i < bands.size(); ++i)
        EXPECT_LE (bands[i - 1].frequency, bands[i].frequency);
    for (const auto f : makeGrid (40.0, 16000.0))
        EXPECT_NEAR (before.magnitudeDbAt (f, sampleRate), after.magnitudeDbAt (f, sampleRate), 1.e-8);
}

TEST (EQProposer, RecoversKnownPeqWithinTolerance)
{
    // 既知のPEQで作った歪み（仕様 7.2 の「意図的な変化」）
    eeq::dsp::peq::Band bump;
    bump.type = eeq::dsp::peq::Band::Type::bell;
    bump.frequency = 1000.0;
    bump.gainDb = 6.0;
    bump.q = 4.0;

    eeq::dsp::peq::Band dip;
    dip.type = eeq::dsp::peq::Band::Type::bell;
    dip.frequency = 250.0;
    dip.gainDb = -5.0;
    dip.q = 2.0;

    eeq::dsp::peq::Cascade room;
    room.setBands ({ bump, dip }, sampleRate);

    const auto grid = makeGrid (40.0, 16000.0);
    std::vector<double> measured;

    for (const auto f : grid)
        measured.push_back (room.magnitudeDbAt (f, sampleRate));

    auto input = makeInput (grid, measured);
    const auto result = eeq::dsp::proposeEQ (input);

    EXPECT_LE ((int) result.bands.size(), input.maxBands);

    // 提案を適用すると、補正範囲の残差が ±1.5 dB 以内に収まる（仕様 4.2 (6)）
    double maxResidual = 0.0;

    for (size_t i = 0; i < grid.size(); ++i)
    {
        if (grid[i] < input.minFrequency || grid[i] > input.maxFrequency)
            continue;

        maxResidual = std::max (maxResidual, std::abs (result.residualDb[i]));
    }

    EXPECT_LE (maxResidual, 1.5);
}

TEST (EQProposer, RespectsGainLimits)
{
    // 大きすぎる山はブースト上限で打ち止めになる
    eeq::dsp::peq::Band huge;
    huge.type = eeq::dsp::peq::Band::Type::bell;
    huge.frequency = 1000.0;
    huge.gainDb = 20.0;
    huge.q = 1.0;

    eeq::dsp::peq::Cascade room;
    room.setBands ({ huge }, sampleRate);

    const auto grid = makeGrid (40.0, 16000.0);
    std::vector<double> measured;

    for (const auto f : grid)
        measured.push_back (room.magnitudeDbAt (f, sampleRate));

    auto input = makeInput (grid, measured);
    const auto result = eeq::dsp::proposeEQ (input);

    ASSERT_FALSE (result.bands.empty());

    for (const auto& band : result.bands)
    {
        EXPECT_LE (band.gainDb, input.boostLimitDb + 1.0e-6);
        EXPECT_GE (band.gainDb, input.cutLimitDb - 1.0e-6);
    }
}

TEST (EQProposer, SkipsNarrowCancellationValleysByDefault)
{
    // 狭く深い谷（1/6 oct より狭い半値幅）はキャンセレーションなので既定ではブーストしない
    eeq::dsp::peq::Band narrow;
    narrow.type = eeq::dsp::peq::Band::Type::bell;
    narrow.frequency = 1000.0;
    narrow.gainDb = -12.0;
    narrow.q = 12.0; // 半値幅が 1/6 oct より十分狭い

    eeq::dsp::peq::Cascade room;
    room.setBands ({ narrow }, sampleRate);

    const auto grid = makeGrid (40.0, 16000.0);
    std::vector<double> measured;

    for (const auto f : grid)
        measured.push_back (room.magnitudeDbAt (f, sampleRate));

    auto input = makeInput (grid, measured);
    input.allowValleyBoost = false;
    const auto withoutBoost = eeq::dsp::proposeEQ (input);

    bool boostedValley = false;

    for (const auto& band : withoutBoost.bands)
        if (band.gainDb > 0.0 && std::abs (band.frequency - 1000.0) < 100.0)
            boostedValley = true;

    EXPECT_FALSE (boostedValley);

    // 設定で有効化すると提案される（仕様 4.3）
    input.allowValleyBoost = true;
    const auto withBoost = eeq::dsp::proposeEQ (input);

    bool boosted = false;

    for (const auto& band : withBoost.bands)
        if (std::abs (band.frequency - 1000.0) < 100.0)
            boosted = true;

    EXPECT_TRUE (boosted);
}

TEST (EQProposer, WeightZeroExcludesRegion)
{
    // 1kHz 帯域のコヒーレンスが低くて weight=0 なら、そこには帯域を置かない
    const auto grid = makeGrid (40.0, 16000.0);
    std::vector<double> measured (grid.size(), 0.0);

    for (size_t i = 0; i < grid.size(); ++i)
    {
        const auto distance = std::abs (grid[i] - 1000.0);

        if (distance < 100.0)
            measured[i] = 6.0 * (1.0 - distance / 100.0);
    }

    auto input = makeInput (grid, measured);

    for (size_t i = 0; i < grid.size(); ++i)
        input.weight[i] = std::abs (grid[i] - 1000.0) < 150.0 ? 0.0 : 1.0;

    const auto result = eeq::dsp::proposeEQ (input);

    for (const auto& band : result.bands)
        EXPECT_FALSE (std::abs (band.frequency - 1000.0) < 150.0);
}

TEST (EQProposer, FlatInputNeedsNoBands)
{
    const auto grid = makeGrid (40.0, 16000.0);
    auto input = makeInput (grid, std::vector<double> (grid.size(), 0.0));

    const auto result = eeq::dsp::proposeEQ (input);

    EXPECT_TRUE (result.bands.empty());
    EXPECT_TRUE (result.converged);
}

namespace
{
std::vector<double> measureCascade (const std::vector<eeq::dsp::peq::Band>& bands, const std::vector<double>& grid,
                                    double offsetDb = 0.0)
{
    eeq::dsp::peq::Cascade room;
    room.setBands (bands, sampleRate);
    std::vector<double> measured;

    for (const auto f : grid)
        measured.push_back (room.magnitudeDbAt (f, sampleRate) + offsetDb);

    return measured;
}

eeq::dsp::peq::Band bell (double f, double gainDb, double q)
{
    eeq::dsp::peq::Band b;
    b.type = eeq::dsp::peq::Band::Type::bell;
    b.frequency = f;
    b.gainDb = gainDb;
    b.q = q;
    return b;
}
} // namespace

TEST (EQProposer, FlatButAttenuatedMeasurementNeedsNoBands)
{
    // #109: フラットで全体が −12 dB の測定。レベル合わせが無いと +3 dB の帯域を量産していた
    const auto grid = makeGrid (40.0, 16000.0);
    auto input = makeInput (grid, std::vector<double> (grid.size(), -12.0));

    const auto result = eeq::dsp::proposeEQ (input);

    EXPECT_TRUE (result.bands.empty());
    EXPECT_TRUE (result.converged);
    EXPECT_NEAR (result.appliedLevelOffsetDb, -12.0, 1.0e-9);

    // 自動レベル合わせを切ると、手動オフセット（既定 0 dB）がそのまま使われる
    input.autoLevelAlign = false;
    const auto manual = eeq::dsp::proposeEQ (input);
    EXPECT_DOUBLE_EQ (manual.appliedLevelOffsetDb, 0.0);
    EXPECT_FALSE (manual.bands.empty());

    input.levelOffsetDb = -12.0;
    const auto manualMatched = eeq::dsp::proposeEQ (input);
    EXPECT_TRUE (manualMatched.bands.empty());
}

TEST (EQProposer, LevelAlignmentRecoversPeqUnderGainOffset)
{
    // #109: 既知の PEQ を −12 dB の全体ゲインの下に置いても同じ帯域が提案される
    const auto grid = makeGrid (40.0, 16000.0);
    const auto measured = measureCascade ({ bell (1000.0, 6.0, 4.0), bell (250.0, -5.0, 2.0) }, grid, -12.0);
    auto input = makeInput (grid, measured);

    const auto result = eeq::dsp::proposeEQ (input);
    const auto reference = eeq::dsp::proposeEQ (makeInput (grid, measureCascade ({ bell (1000.0, 6.0, 4.0),
                                                                                    bell (250.0, -5.0, 2.0) },
                                                                                  grid)));

    EXPECT_NEAR (result.appliedLevelOffsetDb, -12.0 + reference.appliedLevelOffsetDb, 1.0e-6);
    EXPECT_TRUE (result.converged);
    ASSERT_EQ (result.bands.size(), reference.bands.size());

    for (size_t i = 0; i < result.bands.size(); ++i)
    {
        EXPECT_NEAR (result.bands[i].frequency, reference.bands[i].frequency, 1.0e-6);
        EXPECT_NEAR (result.bands[i].gainDb, reference.bands[i].gainDb, 1.0e-6);
        EXPECT_NEAR (result.bands[i].q, reference.bands[i].q, 1.0e-6);
    }

    // 最初の帯域は 1 kHz 付近の約 −6 dB カット
    EXPECT_NEAR (result.bands[0].gainDb, -6.0, 0.3);
}

TEST (EQProposer, ValleySkipsDoNotConsumeBandBudget)
{
    // #110: 狭い −15 dB ノッチ3つ + +6 dB ピーク2つ。maxBands=3 でも、ピークへのカットは提案される
    const auto grid = makeGrid (40.0, 16000.0);
    const auto measured = measureCascade ({ bell (300.0, -15.0, 12.0), bell (1500.0, -15.0, 12.0),
                                            bell (5000.0, -15.0, 12.0), bell (120.0, 6.0, 2.0),
                                            bell (2800.0, 6.0, 2.0) },
                                          grid);
    auto input = makeInput (grid, measured);
    input.maxBands = 3;

    const auto result = eeq::dsp::proposeEQ (input);

    // 修正前は3回の試行がすべてノッチのスキップで消費され、帯域が0本だった。
    // D-6 で谷を残差判定から除外したため、2 つのピークをカットした時点で残差が
    // 許容値以内になり収束する（旧実装は谷の残差が残り、3 本目を追加していた）。
    // 重要なのはノッチのスキップが帯域予算を消費せず、ピークへのカットが提案されること。
    ASSERT_GE ((int) result.bands.size(), 2);
    ASSERT_LE ((int) result.bands.size(), 3);
    EXPECT_TRUE (result.converged);

    bool cut120 = false, cut2800 = false;

    for (const auto& band : result.bands)
    {
        if (band.gainDb < -5.0)
            cut120 = cut120 || std::abs (std::log2 (band.frequency / 120.0)) < 1.0 / 12.0;
        if (band.gainDb < -5.0)
            cut2800 = cut2800 || std::abs (std::log2 (band.frequency / 2800.0)) < 1.0 / 12.0;
    }

    EXPECT_TRUE (cut120);
    EXPECT_TRUE (cut2800);
}

// D-6: 狭帯域ディップを除外したあと、除外点の残差が許容値を超えたまま残って
// 収束判定が終わらない／不要な帯域を作るバグの回帰。250 Hz −8 dB・幅 0.15 oct の谷と
// ±0.5 dB のフラット系で、帯域 0 本・converged == true になる。
TEST (EQProposer, NarrowValleyExclusionConvergesWithoutSpuriousBands)
{
    const auto grid = makeGrid (40.0, 16000.0);

    // 半値幅 0.15 oct のベル（Q = √(f1·f2)/(f2 − f1)）
    const auto q = 1.0 / (std::pow (2.0, 0.075) - std::pow (2.0, -0.075));
    auto measured = measureCascade ({ bell (250.0, -8.0, q) }, grid);

    for (size_t i = 0; i < grid.size(); ++i)
        measured[i] += 0.5 * std::sin (3.0 * std::log2 (grid[i])); // ±0.5 dB の緩やかな凹凸

    auto input = makeInput (grid, measured);
    input.allowValleyBoost = false;
    input.residualToleranceDb = 1.5;

    const auto result = eeq::dsp::proposeEQ (input);

    EXPECT_TRUE (result.bands.empty());
    EXPECT_TRUE (result.converged);
}

TEST (EQProposer, QEstimateInterpolatesHalfGainCrossings)
{
    // #117: グリッド点上（40·2^(56/12) ≈ 1015.9 Hz）の Q=4 / Q=2 のピーク。
    // 半値点を補間しないと Q=4 が 5.93、Q=2 が 2.14 と推定されていた
    const auto grid = makeGrid (40.0, 16000.0);
    const auto fc = 40.0 * std::pow (2.0, 56.0 / 12.0);

    for (const auto trueQ : { 4.0, 2.0 })
    {
        auto input = makeInput (grid, measureCascade ({ bell (fc, 6.0, trueQ) }, grid));
        input.maxBands = 1;

        const auto result = eeq::dsp::proposeEQ (input);

        ASSERT_EQ ((int) result.bands.size(), 1);
        EXPECT_NEAR (result.bands[0].frequency, fc, 1.0e-6);
        EXPECT_NEAR (result.bands[0].gainDb, -6.0, 0.15);
        EXPECT_NEAR (result.bands[0].q, trueQ, trueQ * 0.10) << "true Q = " << trueQ;
    }
}

// 2026-12-01 §6.4(b): 狭帯域ピークで tooClose な点に残差が残るとき、maxPlaceable が
// 許容内の点へ無意味な微小ゲインバンドを量産しないこと
TEST (EQProposer, NarrowPeakDoesNotSpawnSpuriousZeroGainBands)
{
    const auto grid = makeGrid (40.0, 16000.0);
    auto input = makeInput (grid, measureCascade ({ bell (1000.0, 12.0, 12.0) }, grid));
    const auto result = eeq::dsp::proposeEQ (input);

    EXPECT_LE ((int) result.bands.size(), 2);
    for (const auto& b : result.bands)
        EXPECT_GE (std::abs (b.gainDb), 0.15);
}

// 1 パスで決まった EQ をそのまま適用して再提案しても、新たな ±3〜5 dB 提案が出ないこと
TEST (EQProposer, SinglePassProposalLeavesNoLargeFollowupCorrection)
{
    const auto grid = makeGrid (40.0, 16000.0);
    const auto measured = measureCascade ({ bell (65.0, 5.5, 2.8), bell (120.0, -4.5, 2.0),
                                            bell (460.0, 4.0, 3.5), bell (12000.0, -4.5, 0.6) },
                                          grid, -14.0);
    auto input = makeInput (grid, measured);
    const auto pass1 = eeq::dsp::proposeEQ (input);
    EXPECT_TRUE (pass1.converged);

    // pass1 を完璧に適用した状態で再提案
    auto pass2Input = makeInput (grid, pass1.predictedDb);
    const auto pass2 = eeq::dsp::proposeEQ (pass2Input);
    EXPECT_TRUE (pass2.converged);
    EXPECT_TRUE (pass2.bands.empty());
}

// H-3: weight == 0 の隣接帯域に同じ符号の大きな残差があっても、そこを「誤差 0」として扱うので
// 狭い谷の半値幅推定（Q 推定）が広がらず、不要なブーストバンドを生成しないこと。
// 修正前は weight=0 帯域まで half-gain の内側が延びて帯域幅を 0.25 oct 超と誤判定し、
// キャンセレーションの谷に +6 dB のブーストバンドを 1 本作っていた。
TEST (EQProposer, WeightZeroNeighboursDoNotSpawnSpuriousBoostBand)
{
    const auto grid = makeGrid (40.0, 16000.0);
    auto input = makeInput (grid, measureCascade ({ bell (1000.0, -12.0, 12.0) }, grid));

    for (size_t i = 0; i < grid.size(); ++i)
    {
        const auto f = grid[i];

        // 中心の谷を挟んだ両側の低コヒーレンス帯域。同じ符号（正の残差: target - measured = +12 dB）の大きな値を置く
        if ((f >= 850.0 && f <= 950.0) || (f >= 1080.0 && f <= 1200.0))
        {
            input.weight[i] = 0.0;
            input.measuredDb[i] = -12.0;
        }
    }

    input.allowValleyBoost = false;
    const auto result = eeq::dsp::proposeEQ (input);

    EXPECT_TRUE (result.bands.empty());
    EXPECT_TRUE (result.converged);
}

// W7-4 / Issue #164: 測定から既存 EQ の応答を差し引いて素特性を復元し、
// 既存 EQ を外して全体を再最適化する。復元した素特性は元の素特性と一致し、
// 既存 EQ 込みの測定をそのまま補正するより少ないバンドで目標へ収束すること。
TEST (EQProposer, ReoptimizeFromRawRecoversRawResponseAndConverges)
{
    const auto grid = makeGrid (40.0, 16000.0);

    const std::vector<eeq::dsp::peq::Band> rawBands { bell (120.0, 5.0, 2.0), bell (3000.0, -6.0, 2.0) };
    const std::vector<eeq::dsp::peq::Band> existingBands { bell (800.0, 6.0, 3.0) };

    const auto rawDb = measureCascade (rawBands, grid);
    auto measuredBands = rawBands;
    measuredBands.insert (measuredBands.end(), existingBands.begin(), existingBands.end());
    const auto measuredDb = measureCascade (measuredBands, grid);

    auto input = makeInput (grid, measuredDb);
    input.existingBands = existingBands;
    input.existingEqMode = eeq::dsp::ExistingEqMode::reoptimizeFromRaw;

    const auto result = eeq::dsp::proposeEQ (input);

    ASSERT_EQ (result.rawEstimatedDb.size(), grid.size());

    for (size_t i = 0; i < grid.size(); ++i)
        EXPECT_NEAR (result.rawEstimatedDb[i], rawDb[i], 1.0e-6);

    EXPECT_TRUE (result.converged);

    // 復元した素特性に対する直接の最適化と一致する
    const auto reference = eeq::dsp::proposeEQ (makeInput (grid, rawDb));
    ASSERT_EQ (result.bands.size(), reference.bands.size());

    for (size_t i = 0; i < result.bands.size(); ++i)
    {
        EXPECT_NEAR (result.bands[i].frequency, reference.bands[i].frequency, 1.0e-6);
        EXPECT_NEAR (result.bands[i].gainDb, reference.bands[i].gainDb, 1.0e-6);
        EXPECT_NEAR (result.bands[i].q, reference.bands[i].q, 1.0e-6);
    }

    // 既存 EQ 込みの測定をそのまま補正すると、既存ピークの分だけ余計なバンドが要る
    auto ignoreInput = makeInput (grid, measuredDb);
    const auto ignoreResult = eeq::dsp::proposeEQ (ignoreInput);
    EXPECT_GT (ignoreResult.bands.size(), result.bands.size());

    // バンド数を絞ると、素特性を復元した方が目標へよく収束する
    auto limited = input;
    limited.maxBands = 2;
    auto limitedIgnore = ignoreInput;
    limitedIgnore.maxBands = 2;

    const auto reoptimizedLimited = eeq::dsp::proposeEQ (limited);
    const auto ignoredLimited = eeq::dsp::proposeEQ (limitedIgnore);

    auto maxResidual = [] (const eeq::dsp::EQProposalResult& proposal)
    {
        double maxAbs = 0.0;

        for (const auto value : proposal.residualDb)
            maxAbs = std::max (maxAbs, std::abs (value));

        return maxAbs;
    };

    EXPECT_TRUE (reoptimizedLimited.converged);
    EXPECT_LT (maxResidual (reoptimizedLimited), maxResidual (ignoredLimited));
}

// W7-4 / Issue #164: 既存 EQ を維持したまま、既存込みの測定残差を埋める追加バンドを提案する。
TEST (EQProposer, AppendDeltaAddsCorrectionWhileKeepingMeasuredBaseline)
{
    const auto grid = makeGrid (40.0, 16000.0);
    const std::vector<eeq::dsp::peq::Band> existingBands { bell (1000.0, 6.0, 3.0) };
    const auto measuredDb = measureCascade (existingBands, grid);

    auto input = makeInput (grid, measuredDb);
    input.existingBands = existingBands;
    input.existingEqMode = eeq::dsp::ExistingEqMode::appendDelta;

    const auto result = eeq::dsp::proposeEQ (input);

    // 素特性は入力の測定カーブと同等（appendDelta は既存込みの測定を基準にする）
    ASSERT_EQ (result.rawEstimatedDb.size(), measuredDb.size());

    for (size_t i = 0; i < measuredDb.size(); ++i)
        EXPECT_NEAR (result.rawEstimatedDb[i], measuredDb[i], 1.0e-12);

    // 既存 +6 dB ピークを打ち消すカットが提案される
    ASSERT_FALSE (result.bands.empty());

    bool hasCounterCut = false;

    for (const auto& band : result.bands)
        if (band.gainDb < -4.0 && std::abs (band.frequency - 1000.0) < 150.0)
            hasCounterCut = true;

    EXPECT_TRUE (hasCounterCut);

    // 予測は既存込みの測定 + 追加バンドでフラットへ戻る
    const auto index = (size_t) (std::min_element (grid.begin(), grid.end(),
                                                   [] (double a, double b)
                                                   { return std::abs (a - 1000.0) < std::abs (b - 1000.0); })
                                  - grid.begin());
    EXPECT_NEAR (result.predictedDb[index], 0.0, 0.5);
}

// #182: ミキサー 31 バンド GEQ（Constant-Q / Proportional-Q）の提案と量子化・谷保護
TEST (EQProposer, MixerGeqConstantQAndProportionalQFlattenPeaks)
{
    const auto grid = makeGrid (40.0, 16000.0);
    const auto measured = measureCascade ({ bell (250.0, 6.0, 4.0), bell (1000.0, 5.0, 4.0), bell (4000.0, 4.5, 4.0) },
                                          grid);
    std::vector<double> residual (grid.size(), 0.0);
    for (size_t i = 0; i < grid.size(); ++i)
        residual[i] = 0.0 - measured[i];

    const std::vector<double> weights (grid.size(), 1.0);

    for (auto topo : { eeq::dsp::geq::Topology::constantQ, eeq::dsp::geq::Topology::proportionalQ })
    {
        eeq::dsp::geq::ProposalOptions opt;
        opt.topology = topo;
        opt.stepDb = 0.5;
        opt.allowValleyBoost = false;
        opt.minFreqHz = 40.0;
        opt.maxFreqHz = 16000.0;
        opt.sampleRate = sampleRate;

        const auto geq = eeq::dsp::geq::propose (grid, residual, weights, opt);
        EXPECT_TRUE (geq.enabled);
        EXPECT_TRUE (geq.hasActiveBands());

        double maxAbsAfter = 0.0;
        for (size_t i = 0; i < grid.size(); ++i)
        {
            const double after = measured[i] + eeq::dsp::geq::magnitudeDbAt (geq, grid[i], sampleRate);
            maxAbsAfter = std::max (maxAbsAfter, std::abs (after));
        }

        EXPECT_LT (maxAbsAfter, 2.0);
    }
}

TEST (EQProposer, MixerGeqQuantizesStepAndGuardsValleys)
{
    const auto grid = makeGrid (40.0, 16000.0);
    const auto measured = measureCascade ({ bell (315.0, -7.0, 4.0), bell (1000.0, 5.5, 4.0) }, grid);
    std::vector<double> residual (grid.size(), 0.0);
    for (size_t i = 0; i < grid.size(); ++i)
        residual[i] = -measured[i];

    const std::vector<double> weights (grid.size(), 1.0);

    eeq::dsp::geq::ProposalOptions opt;
    opt.topology = eeq::dsp::geq::Topology::constantQ;
    opt.stepDb = 1.0;
    opt.allowValleyBoost = false;
    opt.minFreqHz = 40.0;
    opt.maxFreqHz = 16000.0;
    opt.sampleRate = sampleRate;

    const auto geq = eeq::dsp::geq::propose (grid, residual, weights, opt);
    for (int bi = 0; bi < eeq::dsp::geq::kBandCount; ++bi)
    {
        const double g = geq.gainsDb[(size_t) bi];
        EXPECT_LE (g, 0.0);
        EXPECT_NEAR (std::fmod (std::abs (g), 1.0), 0.0, 1.0e-9);
    }
}

TEST (EQProposer, PeqFollowedByMixerGeqReducesResidual)
{
    const auto grid = makeGrid (40.0, 16000.0);
    const auto measured = measureCascade ({ bell (125.0, 5.0, 3.0), bell (500.0, 4.0, 3.0), bell (2000.0, 5.0, 3.0) },
                                          grid);
    auto input = makeInput (grid, measured);
    input.maxBands = 1; // PEQ は 1 帯域だけに制限し、残りをミキサー GEQ で整える

    const auto peqResult = eeq::dsp::proposeEQ (input);
    ASSERT_EQ (peqResult.bands.size(), 1u);

    eeq::dsp::geq::ProposalOptions opt;
    opt.topology = eeq::dsp::geq::Topology::proportionalQ;
    opt.stepDb = 0.5;
    opt.sampleRate = sampleRate;
    const auto geq = eeq::dsp::geq::propose (grid, peqResult.residualDb, input.weight, opt);
    EXPECT_TRUE (geq.hasActiveBands());

    double maxBeforeGeq = 0.0;
    double maxAfterGeq = 0.0;
    for (size_t i = 0; i < grid.size(); ++i)
    {
        maxBeforeGeq = std::max (maxBeforeGeq, std::abs (peqResult.residualDb[i]));
        const double rAfter = peqResult.residualDb[i] - eeq::dsp::geq::magnitudeDbAt (geq, grid[i], sampleRate);
        maxAfterGeq = std::max (maxAfterGeq, std::abs (rAfter));
    }
    EXPECT_LT (maxAfterGeq, maxBeforeGeq * 0.6);
}
