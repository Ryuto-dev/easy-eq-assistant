# タスク指示書: T038-p1-delay-ir-and-limit-test-ui

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、並列実行時の UI 実装・安定性が高いため選定）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `#187`（項目 1, 2）, `#186`（項目 3）, `#184`（項目 3, 4）

## 1. 目的と完了条件
- 目的:
  1. **#187-1**: `DelayIrTab` の `irClipHold`（IR 保持）を正しいフリーズ動作へ修正する（トグル ON 時に `cachedIr` を 1 回スナップショット保存し、`checkIrRebuildResult()` では `heldIr` が既にあれば上書きしない。OFF 時に `repaint()` し、`irExportButton` も保持中 IR を優先書き出しする）。
  2. **#186-3**: スイープ結果表示中の `DelayIrTab` の IR 描画・WAV エクスポートで、FDW 適用済み `heldFrame` の逆 FFT ではなく、`ctx.sweep.getImpulse()` の生デコンボリューション IR（正の因果時間へトリミング済み）を使うようにする。また `paint()` の ETC 計算を可視範囲サンプルへ限定して大 IR でも UI が固まらないようにする。
  3. **#184-3**: ループバック校正の 12 秒固定タイムアウトを `fftSize` / `sampleRate` / `requiredAverages` に基づく動的値へ変更し（`rangingDelay` → `averaging` 遷移時にも十分時間を確保）、さらに FIFO `maxAverages` が 1 または 2 のとき `requiredAverages = 4` でデッドロックするのを開始前ガードで防ぐ。
  4. **#184-4**: ループバック校正のピンクノイズ遅延推定を `processLoopbackRanging()` と `finishLoopbackMeasurement()` の**両方**で PHAT（`estimateCurrentDelay(true)`）優先・非 PHAT フォールバックにする。
  5. **#187-2**: `LimitTestTab` 実行時に `MeasurementEngine::startMeasurement()` / `stopMeasurement()` を呼ばないようにし、直前のスイープ `heldFrame` や伝達関数タブのライブ測定フレームが上書き破棄されないようにする（ステップテスト中の低域コヒーレンス監視は `LimitTestTab` 内のローカル `TransferFunctionAccumulator` と `copyRecentSamples()` で独立実行し、`ctx.sweep.setExternalTestActive(true/false)` で `SweepSession` による THD スイープ横取り・`heldFrame` 解除を防ぐ）。
- 完了条件:
  - [ ] `src/UI/DelayIrTab.h` & `src/UI/DelayIrTab.cpp`:
    - **#187-1**:
      - `irHoldToggle.onClick`（L159-164）: `irClipHold = irHoldToggle.getToggleState();` 後、`irClipHold` が `true` なら `if (cachedIr) heldIr = std::make_unique<eeq::dsp::ImpulseResponse>(*cachedIr);`、`false` なら `heldIr.reset();` とし、必ず `repaint();` を呼ぶ。
      - `checkIrRebuildResult()`（L670-671）: `if (irClipHold && ! heldIr && cachedIr)` へ変更し、既に保持中の `heldIr` を上書きしない。
      - `irExportButton.onClick`（L237-270）: `irClipHold && heldIr && ! heldIr->samples.empty()` のときは `MeasurementEngine` のフレームから再構築せず `*heldIr` をそのまま `writeImpulseResponseWav(*heldIr, file)` で書き出す（未測定チェックも通す）。
    - **#186-3**:
      - `DelayIrTab.h` に `int lastSweepIrVersion = -1;` を追加する（`clearDisplayedData()` で `-1` にリセット）。
      - `timerTick()` で `ctx.sweep.isShowingResult()` かつ `auto sweepImp = ctx.sweep.getImpulse()` が有効（`sweepImp != nullptr && ! sweepImp->ir.empty()`）な場合:
        - `ctx.sweep.getResultVersion() != lastSweepIrVersion` のときのみ生 IR から `cachedIr` を構築して `lastSweepIrVersion = ctx.sweep.getResultVersion();` を更新する（`IrRebuildWorker` は経由しない）：
          - **重要（Farina 負時間高調波歪みの除外）**: `halfN = (int) sweepImp->ir.size() / 2;` とし、`causalLen = juce::jlimit (1, halfN, sweepImp->peakIndex + (int) std::lround (sweepImp->sampleRate * std::max (2.0, ctx.sweep.tailSeconds)));` の区間 `0 .. causalLen - 1` だけを `ir->samples` にコピーする。
          - `ir->sampleRate = sweepImp->sampleRate;`、`ir->peakValue`（`0..causalLen-1` の絶対値最大）を設定し、`ir->peakTimeSamples = (double) sweepImp->peakIndex + eeq::dsp::subsamplePeakOffset (sweepImp->ir.data(), causalLen, sweepImp->peakIndex);`（`../DSP/DelayEstimator.h` をインクルード）を設定する。
          - `cachedIr = std::move (ir);` とし、`if (irClipHold && ! heldIr && cachedIr) heldIr = std::make_unique<eeq::dsp::ImpulseResponse> (*cachedIr);` として `repaint();`。
      - `! ctx.sweep.isShowingResult()` のときは `lastSweepIrVersion = -1;` とし、従来通り `requestIrRebuild (*framePtr)` を呼ぶ。
      - `irExportButton.onClick`: `heldIr` 保持中でなく、かつ `ctx.sweep.isShowingResult()` で `cachedIr && ! cachedIr->samples.empty()` な場合は `*cachedIr`（生の因果スイープ IR）を WAV 書き出しする。
      - **重要（UI 描画負荷対策）**: `DelayIrTab::paint()`（L882-909 付近）の `showEtc` 分岐で、全 `ir.samples` に対して `std::vector<float> etc` を確保・`log10` するのをやめ、表示範囲 `[t0, t1]` に対応するサンプル範囲 `[startSample, endSample)` だけを走査して `columnMax` と `maxDb` を計算する（`maxDb` 基準用に `ir.peakValue` または可視範囲最大を使い、`minDb = maxDb - 80.0f` で描画すれば 1M サンプル IR でも一瞬で描画できる）。
    - **#184-3**:
      - `startLoopbackMeasurement()` で `cap = measurement.getAverageCapacity()`, `req = DelayService::loopbackRequiredAverages (cap)` を確認し、`cap < req`（FIFO 設定が 1 または 2）のときは励起を開始せず、`loopbackStatusLabel` にエラー（`u8"ループバック校正には平均回数 4 以上（FIFO 4 以上、または指数・累積平均）が必要です"`）を表示して return する。
      - 動的タイムアウト計算: `avgSeconds = (double) (req + 1) * ((double) measurement.getFftSize() * 0.5) / std::max (1.0, measurement.getSampleRate());` を用いて、開始時は `now + RelativeTime::seconds (std::max (12.0, 4.0 + avgSeconds * 1.6 + 3.0))`、さらに `processLoopbackRanging()` で `rangingDelay` → `averaging` へ遷移する際（L1525）にも `loopbackDeadline = now + RelativeTime::seconds (std::max (10.0, avgSeconds * 1.6 + 3.0));` を再設定する。
    - **#184-4**:
      - `finishLoopbackMeasurement()`（L1390-1393）と `processLoopbackRanging()`（L1514-1517）の両方で `estimateCurrentDelay (true)` を先に呼び、`! estimate.valid` の場合のみ `estimateCurrentDelay (false)` へフォールバックする。
  - [ ] `src/UI/LimitTestTab.h` & `src/UI/LimitTestTab.cpp` (**#187-2**):
    - `overrideCeilingForTest()` / `restoreCeilingAfterTest()` で `savedExcitationSource`（`ctx.engine.getExcitationSource()`）を退避・復元し、`startStepTest()` / `startThdTest()` / `startThermalTest()` 開始時に `ctx.sweep.setExternalTestActive (true)`、`restoreCeilingAfterTest()`（およびデストラクタ/シャットダウン復元時）に `ctx.sweep.setExternalTestActive (false)` を呼ぶ（注: `SweepSession::setExternalTestActive(bool)` は並列タスク `T036` が追加する契約メソッド）。
    - `startStepTest()`（L388）と `startThdTest()`（L450）から `ctx.engine.getMeasurement().startMeasurement()` を削除し、`stopTest()`（L401）および L601 付近の `ctx.engine.getMeasurement().stopMeasurement()` も削除する（通常の TF 平均・スイープ `heldFrame` を破壊しないため）。
    - ステップテスト中の低域コヒーレンス監視（`updateCoherenceNote()`）を維持するため、`LimitTestTab` 内にプライベートメンバ `eeq::dsp::TransferFunctionAccumulator limitCoherenceAcc;` と補助サンプル読み取り用の状態を追加し、`startStepTest()` 開始時に `limitCoherenceAcc.configure (4096, sampleRate, { AveragingConfig::Mode::fifo, 8 }, WindowingMethod::hann)` でリセット・初期化、`stepPhase == Phase::measuring`（または `stepPhase != Phase::idle`）中に `ctx.engine.getMeasurement().copyRecentSamples (4096 * 4, refBuf, measBuf)` 等で直近ブロックを取り込んで `limitCoherenceAcc` へ供給し（重複投入を避けるか `resetAverages()` + 直近ブロック投入でフレーム算出）、`limitCoherenceAcc.copyResult (localFrame)` を `updateCoherenceNote (&localFrame)` へ渡す。`timerTick()` 冒頭で `MeasurementEngine::getLatestFrame()` を購読して上書きする既存コードは削除し、ステップテストで得たローカル状態のみを表示するようにする。
  - [ ] `.orchestra/reports/T038-p1-delay-ir-and-limit-test-ui.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/DelayIrTab.h`
  - `src/UI/DelayIrTab.cpp`
  - `src/UI/LimitTestTab.h`
  - `src/UI/LimitTestTab.cpp`
  - `.orchestra/reports/T038-p1-delay-ir-and-limit-test-ui.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`SweepSession.h` は別タスクが編集するため触らないこと）

## 3. 参考ファイル・制約
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で作業するため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - `DelayIrTab` の系統管理 CRUD UI 整理は後続フェーズで行うため、このタスクでは系統管理部分に触れないこと。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使うこと。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T038-p1-delay-ir-and-limit-test-ui.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T038-p1-delay-ir-and-limit-test-ui.md` を作成して終了すること。
