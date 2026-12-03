# タスク指示書: T031-wave6-delay-ir-and-tf-ui

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` にて `impl` 採用率 58%・手戻り 0.2・崩壊 0 で最優先。429 時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連タスク: `W5-1` (`#163`, `A-1` UiState 分), `W5-3` (UI 表示/遅延自動適用), `W6-2` (`A-4`, `A-10`, `A-11`), `W7-2` (`A-14`)

## 1. 目的と完了条件
- 目的:
  1. **W5-1 / #163 / A-1**: ループバック校正を「ハードウェア往復遅延の自動推定・仮適用 → 16回平均・検証 → 合算保存」の 2 段階化し、集約デバイス遅延環境でも部屋の音と誤判定されないようにする。
  2. **W5-3 & W6-2 / A-4, A-10, A-11**: `DelayIrTab` にスイープ自動遅延適用メソッドを追加し、IR クリック／手動適用／クリア時の即時 `repaint()`、スナップ半幅の縮小（`1.0 ms`＋`Shift/Alt` でバイパス）、`ピークを 0 ms に揃える` 時の相対時間軸目盛りを実装する。
  3. **W5-3 & W7-2 / A-14**: `FrequencyGraphView` でスイープ由来フレーム（`coherenceIsSnrProxy == true`）時に下段ラベルを「S/N 指標（スイープ）」等として区別し、`TransferFunctionTab` のコヒーレンス既定閾値を `0.5` に緩和（`0.3, 0.4` も追加）、異クロック集約デバイス・デュアル出力時の非モーダル注意文を表示する。
- 完了条件:
  - [ ] `src/UI/UiContext.h`:
    - `UiState` に `std::atomic<double> loopbackTempRefDelaySamples { 0.0 };` を追加する。
  - [ ] `src/Core/DelayService.h`:
    - `LoopbackValidationDetail` 構造体（`juce::String error; double medianCoherence = 0.0; float bandRangeDb = 0.0f;` 等）と詳細を返す検証関数 `validateLoopbackFrameDetailed (...)` を追加し、既存の `validateLoopbackFrame(...)` はそれを呼んで互換維持する。
    - 不合格時に実測の中央値 $\gamma^2$ や帯域レンジを診断文字列へ含められるようにする。
  - [ ] `src/UI/Strings.h`:
    - `loopbackMeasuring` を自動完了に合う文言（例：`u8"測定中…（遅延検出後に自動で検証・保存します）"`）へ更新する。
    - スイープ S/N 指標ラベル（例：`graphSnrCaption { u8"S/N 指標 (スイープ)" }`）および異クロック／デュアル出力注意文言（すべて `u8"..."`）を追加する。
  - [ ] `src/UI/DelayIrTab.h`, `src/UI/DelayIrTab.cpp`:
    - `loopbackRanging` bool を `enum class LoopbackPhase { idle, rangingDelay, averaging }; LoopbackPhase loopbackPhase = LoopbackPhase::idle;` へ置き換える（`loopbackDeadline`, `loopbackPhaseStartMs` 等を持たせる）。
    - `startLoopbackMeasurement()`: `suspendReferenceDelay.store(true)`、`loopbackTempRefDelaySamples.store(0.0)` の状態で励起＋測定を開始し、`LoopbackPhase::rangingDelay` へ入る。
    - `processLoopbackRanging()`（`timerTick()` と `timerTickBackground()` の両方から呼ばれる）：
      - `rangingDelay`: 開始から約 `0.9 s`（フェードイン完了＋バッファ充填待ち）経過後に `estimateCurrentDelay (false)`（無効なら `true` PHAT）を実行。有効な遅延 $D_{\text{hw}} \ge 0$ が取れたら `ctx.state.loopbackTempRefDelaySamples.store (D_hw)` を設定し、`ctx.engine.getMeasurement().setReferenceDelaySamples ((int) std::lround (D_hw))` を呼んで `measurement.resetAverages()` してから `LoopbackPhase::averaging` へ進む。期限超過時は `rangingDelay` でもそのままエラー終了する。
      - `averaging`: `avg >= loopbackRequiredAverages(...)` で `finishLoopbackMeasurement()` を呼ぶ。
    - `finishLoopbackMeasurement()` / `cancelLoopback()` / タイムアウト時：必ず `ctx.state.loopbackTempRefDelaySamples.store (0.0)` と `ctx.state.suspendReferenceDelay.store (false)` に戻す。
    - `finishLoopbackMeasurement()` 合格時：`const auto totalDelay = frame.refDelaySamples + (estimate.valid ? estimate.delaySamples : 0.0);`（`ctx.correction.setCorrection (frame, totalDelay, refMode)` で往復遅延 $D_{\text{hw}} + \text{残差}$ を合算保存すること！`frame` の位相からすでに引かれている `frame.refDelaySamples` に注意し、`SystemCorrection::setCorrection` の仕様を確認して二重引き／引き忘れにならないようにすること）。不合格時は実測中央値 $\gamma^2$ と推定遅延を `eeq::log::write()` と `loopbackStatusLabel` へ表示。
    - **W6-2 / A-4, A-10, A-11**:
      - `setAppliedDelayMs()`, `applyDelay()`, `clearDelay()`, `manualApplyButton.onClick` の末尾に `repaint();` を追加。
      - `mouseDown()` の `halfWindowMs` 上限を `3.0` → `1.0` に変更し、`if (! event.mods.isShiftDown() && ! event.mods.isAltDown())` のときだけスナップを実行（修飾キー押下時はクリック座標の `ms` をそのまま適用）。
      - `paint()`（L862-868 付近）の X 軸目盛り数字描画で、`peakAligned == true` のときは `juce::String (juce::roundToInt (ms - peakMs))`（相対 0 ms 基準）を描画する。
    - **W5-3 スイープ遅延自動適用**：`public` メソッド `void applySweepDetectedDelay (double peakSamples);` を追加する。`std::abs (ctx.state.appliedDelaySamples.load()) < 0.5 || autoApplyDelay` のときに `DelayService::applyDelaySamples` 経由で適用し、手動入力欄・`lastEstimate`・`updateDelayReadout()`・`repaint()` を更新する（`MainComponent.cpp` 側の結線は `T032` で行う）。
  - [ ] `src/UI/FrequencyGraphView.h`, `src/UI/FrequencyGraphView.cpp`:
    - ライブフレームの `coherenceIsSnrProxy` 状態をメンバ `bool liveCoherenceIsSnrProxy = false;` に保持（`setLiveFrame` / `setLiveFrameCached` で `frame->coherenceIsSnrProxy` を反映、`clearLive()` で `false`）。
    - `paint()` の下段エリア（コヒーレンスエリア）のタイトル／ラベル描画にて、`liveCoherenceIsSnrProxy == true` のときは `strings::graphSnrCaption`（`S/N 指標 (スイープ)`）等を表示し、通常の `γ²` と区別する。
  - [ ] `src/UI/TransferFunctionTab.h`, `src/UI/TransferFunctionTab.cpp`:
    - `coherenceThresholds` を `{ 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f }` に拡張し、`setSelectedId` / `settings->getIntValue ("tfCoherenceThreshold", 3)`（`0.5f` が既定）に変更（配列サイズ `7` に合わせて `jlimit(1, 7, ...)` 更新）。
    - `timerTick()` で、異クロック集約デバイス＋内部 Ref 状態（`ctx.engine.getSelectedInputDeviceName() != ctx.engine.getSelectedOutputDeviceName() && ctx.engine.isRefInternal()`）や、デュアル出力状態（`std::popcount(ctx.engine.getOutputChannelMask()) >= 2`、メソッド名は `AudioEngine.h` を確認して正確な名前を使用）を検出したとき、既存の `notices` 配列へ非モーダル注意文を追加する（テスト可能な純粋判定ヘルパーを `TransferFunctionTab` に持たせると良い）。
  - [ ] テスト追加:
    - `tests/DelayEstimatorTests.cpp`:
      - 往復遅延 `2400` サンプルの純電気遅延系で、仮遅延（`refDelaySamples = 2400` 等）を合わせた状態で `validateLoopbackFrame` が合格し、合算遅延が `2400 ± 0.1` サンプルとして扱えること。
      - 実部屋相当の拡散残響では `validateLoopbackFrame` が不合格になること。
    - `tests/TransferFunctionTests.cpp`:
      - `coherenceThresholds` の既定値（`0.5`）および SNR 指標フラグ／注意文判定ヘルパーの回帰テスト。
  - [ ] `.orchestra/reports/T031-wave6-delay-ir-and-tf-ui.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/UiContext.h`
  - `src/Core/DelayService.h`
  - `src/UI/Strings.h`
  - `src/UI/DelayIrTab.h`
  - `src/UI/DelayIrTab.cpp`
  - `src/UI/FrequencyGraphView.h`
  - `src/UI/FrequencyGraphView.cpp`
  - `src/UI/TransferFunctionTab.h`
  - `src/UI/TransferFunctionTab.cpp`
  - `tests/DelayEstimatorTests.cpp`
  - `tests/TransferFunctionTests.cpp`
  - `.orchestra/reports/T031-wave6-delay-ir-and-tf-ui.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`MainComponent.cpp` は次タスク `T032` で結線）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Core/SystemCorrection.h`（`setCorrection` と `refDelaySamples` の扱いを必ず確認すること）
  - `src/Audio/AudioEngine.h`（`getOutputChannelMask()` 等の正確なメソッド名を確認すること）
  - `docs/IMPLEMENTATION_PLAN_2026-12-03.md` (`W5-1`, `W5-3`, `W6-2`, `W7-2`, `A-1`, `A-4`, `A-10`, `A-11`, `A-14`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で同一 `build/` ディレクトリを使う衝突を防ぐため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**（構文・型確認の `-fsyntax-only` のみ可）。
  - すべての UI 文字列リテラルには `u8"..."` プレフィックスを付けること。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T031-wave6-delay-ir-and-tf-ui.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T031-wave6-delay-ir-and-tf-ui.md` を作成して終了すること。
