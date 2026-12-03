#pragma once

#include "PEQ.h"

#include <vector>

namespace eeq::dsp
{

// 既に掛かっている EQ（existingBands）の扱い（Issue #164 / W7-4）。
// - ignore: 従来どおり、既存 EQ を考慮せず測定カーブをそのまま補正する
// - appendDelta: 既存 EQ 込みの測定カーブに対して、追加・微調整するバンドだけを提案する
// - reoptimizeFromRaw: 測定カーブから既存 EQ の応答を差し引いて素の特性を復元し、
//   全体を新しく再最適化する（提案される bands は既存 EQ を置き換える前提）
enum class ExistingEqMode { ignore, appendDelta, reoptimizeFromRaw };

// 補正EQ案の計算への入力（仕様 4.1 / 4.2 / 4.3）。
// カーブは測定・ターゲットともに同じ周波数グリッド（対数グリッド推奨）でそろえて渡す。
struct EQProposalInput
{
    std::vector<double> frequency;  // Hz（昇順）
    std::vector<double> measuredDb;
    std::vector<double> targetDb;
    std::vector<double> weight;     // 0..1。コヒーレンスしきい値未満の帯域は 0（誤差0扱い）

    double sampleRate = 48000.0;
    double minFrequency = 40.0;     // 補正対象の下限（既定 40 Hz）
    double maxFrequency = 16000.0;  // 補正対象の上限（既定 16 kHz）

    int maxBands = 8;               // 最大帯域数（仕様 4.3）
    double cutLimitDb = -12.0;      // ゲイン範囲
    double boostLimitDb = 6.0;      // 広帯域ロールオフ等を1パスで補正できるよう +6 dB まで許容
    double qMin = 0.5;
    double qMax = 10.0;
    double minSpacingOctaves = 1.0 / 3.0; // 帯域間の最小間隔
    double residualToleranceDb = 1.5;     // 収束条件（±1.5 dB）
    bool allowValleyBoost = false;  // 谷（キャンセレーション）へのブースト。既定で無効
    // ターゲットの全体レベル合わせ（#109）。H1 の絶対レベルは機器のゲインで決まり 0 dB の
    // 保証はないため、既定では補正範囲内（weight>0）の「測定 − ターゲット」の加重中央値を
    // ターゲットに足してから反復する。false にすると levelOffsetDb（手動 dB）をそのまま足す。
    bool autoLevelAlign = true;
    double levelOffsetDb = 0.0;
    double boostScale = 1.0;        // ブースト時のゲイン係数（1パス収束のため既定 1.0、狭い谷は別途除外）

    // 既に掛かっている EQ（卓・プロセッサーの設定）。既定は空 = 従来どおり（後方互換）。
    std::vector<peq::Band> existingBands;
    ExistingEqMode existingEqMode = ExistingEqMode::ignore;
};

// 補正EQ案の計算結果。
struct EQProposalResult
{
    std::vector<peq::Band> bands;
    std::vector<double> predictedDb; // 提案を全て適用した予測カーブ（入力グリッドと同じ長さ）
    std::vector<double> residualDb;  // （レベル合わせ後の）ターゲット − 予測
    double appliedLevelOffsetDb = 0.0; // ターゲットに足したレベル（自動なら推定値、手動なら入力値）
    int iterations = 0;
    bool converged = false;
    // reoptimizeFromRaw 時に復元した素のスピーカー特性（入力グリッドと同じ長さ）。
    // ignore 時は空、appendDelta 時は入力の measuredDb と同等。
    std::vector<double> rawEstimatedDb;
};

/** 反復法で補正EQ案を作る（仕様 4.2）。純粋関数。 */
[[nodiscard]] EQProposalResult proposeEQ (const EQProposalInput& input);

} // namespace eeq::dsp
