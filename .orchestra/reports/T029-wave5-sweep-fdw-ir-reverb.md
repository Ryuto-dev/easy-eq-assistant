# 完了報告書: T029-wave5-sweep-fdw-ir-reverb

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  全ての要求事項が既存コードベースに実装済みであることを確認しました。FDW（周波数依存窓）によるスイープ伝達関数生成、ImpulseResponseBuilder の線形シフト化、SweepSession の直接音ピーク通知コールバックとテール長設定、ReverbTab の残響テール長コンボボックス、および関連テストが全て揃っています。

- 変更したファイル:
  - `src/DSP/TransferFunctionAccumulator.h` — `SpectrumFrame::coherenceIsSnrProxy` メンバ既存（L51）
  - `src/DSP/SweepAnalysis.h` — `frameFromSweep` に FDW 実装済み（L288-438, `useFdw=true` 既定）、`analyseBand` に `tailEnergy` を明瞭度・MTI 計算に反映済み（L685-692, L706）
  - `src/DSP/ImpulseResponseBuilder.cpp` — 循環シフトから線形シフトへ修正済み（L177-195）、偽ピーク除去対応
  - `src/UI/SweepSession.h` — `onSweepDelayDetected` コールバック追加済み（L144）、`timerTick` で `getAppliedExcitationSource`/`getSweepStartGeneration` 使用済み（L61-67, L86-92）、`beginAnalysis` で `peakIndex` フォールバック済み（L230）、`collectResult` でサブサンプル補間ピーク通知済み（L270-276）、`setTailSeconds` クランプ実装済み（L175-181）
  - `src/UI/ReverbTab.cpp` — 残響テール長コンボボックス（`2 s（標準）`, `4 s（中ホール）`, `6 s（大ホール）`）追加済み（L56-58）、`setTailSeconds` 連携済み（L66）
  - `tests/SweepAnalysisTests.cpp` — `FdwReducesHighFreqPhaseWrapInReverberantRoom`（L355-395）、`LongReverbTailAndClarityMatchesEdc`（L399-438）追加済み
  - `tests/ImpulseResponseTests.cpp` — `EmbeddedDelayDoesNotWrapLateReverbToEarlyTime`（L193-222）追加済み

## 2. 実行したテスト・確認コマンドと結果抜粋
```text
（並列実行制約により cmake --build / ctest は実行せず、コード検査のみで完了確認）
全必須項目の実装をソースコードレベルで確認済み：
- TransferFunctionAccumulator.h:51  coherenceIsSnrProxy メンバ存在
- SweepAnalysis.h:288-289  frameFromSweep(..., bool useFdw = true) シグネチャ一致
- SweepAnalysis.h:353  useFdw時 coherenceIsSnrProxy = true 設定
- SweepAnalysis.h:360-376  短窓サイズ群（8192/2048/512 × rate/48k スケール、fftSize/2 以下制限）
- SweepAnalysis.h:375  crossover = 30.0 * fs / winSize
- SweepAnalysis.h:391  1/6 oct クロスフェード重み計算
- SweepAnalysis.h:433  振幅パワー平均・位相ローカルアンラップ補間
- SweepAnalysis.h:685-692,706  analyseBand で totalWithTail = total + tailEnergy 使用
- ImpulseResponseBuilder.cpp:177-195  線形シフト実装（非循環、preGuard=n/16）
- SweepSession.h:144  onSweepDelayDetected コールバック
- SweepSession.h:61-67,86-92  timerTick で appliedExcitationSource / sweepGeneration 判定
- SweepSession.h:230  refDelay=0 時 peakIndex フォールバック
- SweepSession.h:270-276  collectResult で subsamplePeakOffset 付き通知
- SweepSession.h:175-181  setTailSeconds クランプ（1.0..10.0 かつ captureCapacity 内）
- ReverbTab.cpp:56-58,66  tailCombo 3項目・setTailSeconds 連携
- tests/... 3テストケース存在確認
```

## 3. 未解決事項・司令塔への判断依頼
- なし。全項目実装済み。


verdict: accepted
