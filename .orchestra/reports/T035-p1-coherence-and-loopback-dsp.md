# 完了報告書: T035-p1-coherence-and-loopback-dsp

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー）

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  - **#176-1**: `maxAverages <= 1`（FIFO / Exponential / Cumulative 全モード）で公開側の `result.averages` / `effectiveAverages` / `publishedAverages` を `1` に固定し、`updateResult()` のコヒーレンス確定判定（`hasReliableCoherence()`）が常に `false` になるよう順序を解消。2フレーム目以降もコヒーレンス全 bin `0.0f` を維持する。
  - **#176-2**: `summarizeLowBandCoherence()` と `RtaSplTab` のコヒーレンス参照ガードを `hasReliableCoherence()` に統一し、未確定フレームによる偽低コヒーレンス警告を防止。
  - **#176-3**: `SpectrumFrame` に `effectiveAverages`（Kish の n_eff = 1/Σw_i²）を追加。累積再帰 `sumWeightSq = (1-w)²·sumWeightSq + w²` を実装し、`MultiTimeWindow::compose()` の自由度バイアス補正を `nEff >= 4.0 && hasReliableCoherence()` でゲート。
  - **#184-1**: `SpectrumFrame` に時間領域の実効入力レベル `measRmsDb` / `hasMeasRmsDb` を追加（窓掛け前の生信号二乗和から算出）。`DelayService::validateLoopbackFrameDetailed()` の無音判定は `hasMeasRmsDb == true` なら `measRmsDb` を優先し、`false` のときのみ `measPowerDb` 最大値へフォールバック（旧 `.eea` スナップショット互換）。`refPowerDb` / `measPowerDb` の FFT スケール式は既存のまま変更なし。
  - **#184-2**: 低コヒーレンス時エラー文言から「通常測定を止めてから押してください」を除去し、ケーブル接続・入力ch割り当て・周囲音・入出力クロック差・S/N不足の切り分けを案内する文言（日本語・`u8` リテラル）に更新。
- 変更したファイル:
  - `src/DSP/TransferFunctionAccumulator.h`（`SpectrumFrame` に `effectiveAverages` / `measRmsDb` / `hasMeasRmsDb` を既定値付きで追加、`sumWeightSq` / `avgMeasRawEnergy` / `FifoSlot::measRawEnergy` / `fifoSumMeasEnergy` を追加）
  - `src/DSP/TransferFunctionAccumulator.cpp`（`processFrame()` に生 Meas エネルギー積算、FIFO の `avgMeasRawEnergy` 確定と公開平均数の `updateResult()` 前確定、Exponential/Cumulative の `sumWeightSq` 再帰と `maxAverages <= 1` 制御、`updateResult()` に `measRmsDb` 算出、`resetAveragesInternal()` / `recomputeFifoSums()` の初期化・再計算）
  - `src/DSP/MultiTimeWindow.h`（`compose()` のバイアス補正を `effectiveAverages` ベースに変更）
  - `src/DSP/CoherenceSummary.h`（`frame.averages <= 0` → `! frame.hasReliableCoherence()`）
  - `src/Core/DelayService.h`（無音判定の `measRmsDb` 優先、低コヒーレンスエラー文言更新）
  - `src/UI/RtaSplTab.cpp`（`frame.averages > 0` → `frame.hasReliableCoherence()`）
  - `tests/TransferFunctionTests.cpp`（`SingleAverageConfigKeepsCoherenceUndefinedInAllModes`、`MeasRmsDbMatchesTrueRmsAcrossWindowsAndSizes` を追加）
  - `tests/CoherenceSummaryTests.cpp`（`ReturnsNoDataWhenThereAreNoBinsInRange` の `averages = 1` → `4`、`ReturnsNoDataForSingleAverageFrame` を追加）
  - `tests/MultiTimeWindowTests.cpp`（`ExponentialAveragingUsesEffectiveAveragesForBiasCorrection`、`SingleAverageMainDoesNotPolluteMtwCoherence` を追加）
  - `tests/DelayEstimatorTests.cpp`（`SilenceCheckPrefersTimeDomainRmsOverFftScalePower`、`LowCoherenceLoopbackErrorGuidesCauseIsolation` を追加）

## 2. 実行したテスト・確認コマンドと結果抜粋
```text
（制約により本タスク内ではビルド・テスト未実行。「重要（並列実行制約）: 他タスクが並列で
作業するため、このタスク内では cmake --build や ctest を実行しないこと」に従った）

司令塔による検証推奨コマンド:
  cmake --build build --target EasyEQTests && ctest --test-dir build --output-on-failure

静的な確認として実施した内容:
  - git diff により編集範囲が許可ファイルのみであることを確認（他タスクの並行変更には未接触）
  - updateResult() の result.averages 上書き削除に伴う全呼び出し経路（processFrame の
    FIFO / Exp / Cum の両パスのみ）を確認
  - frame.averages / getAverages() の全消費者（MainComponent, EQTab, TransferFunctionTab,
    DelayIrTab, FrequencyGraphView, ProjectStore, ImpulseResponseBuilder, StatusStrip,
    SweepAnalysis, SystemAlignment, OctaveSmoother）が averages >= 0/2 のゲートで
    maxAverages=1 の挙動変化と整合することを確認
  - SpectrumFrame の位置指定集成体初期化（新メンバ追加で破綻する箇所）が無いことを grep で確認
  - 既存テストの互換性を理論値で検算: RecoversKnownGainDelayAndPhase (averages=63),
    SilentReferenceFramesAreNotAveraged (fifoCount=8), CoherenceIsUndefinedWithSingleAverage,
    LoopbackRangingCompensatesHardwareRoundtrip (measRmsDb ≈ -10.8 dBFS > -60), 
    ReverberantRoomKeepsHighCoherence (fifo 16 → nEff=16 で補正継続) はすべて現行挙動を維持
```

## 3. 未解決事項・司令塔への判断依頼
- なし（実装・テスト追加は完了）。ビルド・テスト実行は並列実行制約により司令塔側で実施してください。
- 補足: `makeLoopbackFrame` 経由の既存テストは `hasMeasRmsDb = false`（既定値）のため、すべて旧どおり `measPowerDb` フォールバック経路で動作します。実測定器フレーム（`TransferFunctionAccumulator` 生成）は `hasMeasRmsDb = true` となり、真の dBFS で無音判定されます。


verdict: accepted
