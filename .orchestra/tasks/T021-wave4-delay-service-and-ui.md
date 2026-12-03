# タスク指示書: T021-wave4-delay-service-and-ui

- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `P1-3` (`DelayService`), `H-1`, `H-4`, `P1-5`, `H-2` (トグル表記明確化)

## 1. 目的と完了条件
- 目的:
  1. **P1-3**: `DelayService`（`src/Core/DelayService.h`）を新設し、遅延の適用・クリア・分解計算・ループバック妥当性検証の単一エントリポイントを提供する。
  2. **H-1**: 内部参照モードでループバック補正が無いとき、OS 申告レイテンシ（バッファサイズ込みの安全側値）を「機器の往復遅延」として差し引いて空間伝播時間を過小／負に計算するバグを修正する。
  3. **H-4**: `validateLoopbackFrame` の検証閾値を緩和し、安価なオーディオインターフェースでも正しいループバック校正が通るようにする。
  4. **P1-5**: 距離妥当性チェック・10%ズレ警告およびディレイタワー強調表示（距離併記含む）を仕様 3.3.1 / 3.3.2 に沿って視認性向上させる。
  5. **H-2 (UI 表記)**: `DelayIrTab` の `rawPhaseToggle` 表記とツールチップを「遅延補正前の位相（ループバック・マイク補正は維持）」であることが分かるように明確化する。
- 完了条件:
  - [ ] `src/Core/DelayService.h`（ヘッダオンリー、`namespace eeq::core`）を作成すること。**`UiContext.h` や `UI/` ヘッダに依存させず**、`Core/`・`DSP/`・JUCE 基本型のみで完結させること（`tests/DelayEstimatorTests.cpp` から直接 `#include "Core/DelayService.h"` できるようにするため）。
    - `struct DelayDecomposition { double totalMs = 0.0; double systemMs = 0.0; double acousticMs = 0.0; double distanceMetres = 0.0; bool hasMeasuredLoopback = false; bool osLatencyUncertain = false; };`
    - `static DelayDecomposition decomposeDelay(double delaySamples, double sampleRate, double airTempC, bool internalRef, bool loopbackActiveAndEnabled, double loopbackRoundtripSamples, int reportedOsRoundtripSamples) noexcept;`
      - `internalRef == true` かつ `loopbackActiveAndEnabled == true`: `systemMs = delayMsForSamples(loopbackRoundtripSamples, sampleRate)`, `acousticMs = juce::jmax(0.0, totalMs - systemMs)`, `distanceMetres = distanceMetresForDelay(acousticMs, airTempC)`, `hasMeasuredLoopback = true`, `osLatencyUncertain = false`.
      - `internalRef == true` かつ `!loopbackActiveAndEnabled`: **OS 申告値を差し引いて距離算出を行わない**。`hasMeasuredLoopback = false`, `osLatencyUncertain = true`, `systemMs = delayMsForSamples((double) juce::jmax(0, reportedOsRoundtripSamples), sampleRate)`（参考値）, `acousticMs = 0.0`, `distanceMetres = 0.0`.
      - `internalRef == false`: `systemMs = 0.0`, `acousticMs = juce::jmax(0.0, totalMs)`, `distanceMetres = distanceMetresForDelay(acousticMs, airTempC)`, `hasMeasuredLoopback = false`, `osLatencyUncertain = false`.
    - `static int loopbackRequiredAverages(int capacity) noexcept;`
    - `static juce::String validateLoopbackFrame(const eeq::dsp::SpectrumFrame& frame, int requiredAverages);`
      - **H-4 緩和**: 検証帯域 `200.0 Hz 〜 5000.0 Hz`、コヒーレンス `>= 0.90f` が帯域内 bin の `80%` 以上、振幅レンジ `maxDb - minDb <= 12.0f`（±6 dB 以内）。無音チェック（`bestMeas < -60.0f`）および平均回数チェックは維持し、エラー文言も `±6 dB` に更新。
    - 状態更新一元化ヘルパー（`applyDelaySamples(...)` / `applyDelayMs(...)` / `clearDelay(...)` 等）を用意し、`std::atomic<double>& appliedDelaySamples`, `eeq::dsp::MeasurementEngine&`, `bool& phaseMeasured` 等を一括更新できるようにすること（`std::atomic<double>* tempAtApply = nullptr` または `double* tempAtApply` 等、任意の呼び出し元から使える形にする）。
  - [ ] `DelayIrTab.cpp` 内の遅延適用・解除・分解表示・ループバック検証をすべて `eeq::core::DelayService` 経由に統一すること（`runDelayMeasurement`, `applyDelay`, `clearDelay`, `setAppliedDelayMs`, `trackDelayStep`, `autoDelayStep`, `mouseDown`, `updateDelayReadout`, `finishLoopbackMeasurement`, `processLoopbackRanging`）。
  - [ ] **H-1 UI 表示**: `DelayIrTab::updateDelayReadout()` で `decomposition.osLatencyUncertain == true` のとき、`distanceCheckLabel` に「OS 申告遅延（上限目安）を含むため空間距離を確定できません。正確な距離確認にはループバック校正を行ってください」旨（`Strings.h` に定数追加）を表示し、`osLatencyUncertain` 中は `manualWarnLabel` の 10% ズレ誤警告を出さないこと。
  - [ ] **P1-5**:
    - `distanceCheckLabel` を `theme::ColourId::text`・13.0f（有効距離表示時は太字可）にして視認性を上げる。
    - `manualWarnLabel` を 13.0f bold、`theme::ColourId::danger`（`u8"⚠ "` 付与）で目立たせる。
    - `compareTowerLabel`（22pt Bold Accent）について、用途が「ディレイタワー」（`compareUseCombo.getSelectedId() == 2`）で `alignmentValid == true` のとき、仕様 3.3.1 に従い換算距離（例: `（約 14.5 m）`、`proposalDelayMs` と `airTemperatureC` から算出）を併記すること。また `rightContent.paintCards` 内で `compareTowerLabel` の領域に薄いアクセント背景枠を描画し強調すること。
  - [ ] **H-2 UI 表記**:
    - `src/UI/Strings.h` の `delayRawPhaseToggle` を `u8"遅延補正前の位相"` に変更し、`delayRawPhaseTooltip`（遅延補正のみ OFF にし、ループバック・マイク補正は維持すること、完全な生位相は macOS 上部メニュー「表示 > 完全な生位相」から切替可能であることを説明）を追加。
    - `DelayIrTab` コンストラクタで `rawPhaseToggle.setTooltip(strings::delayRawPhaseTooltip);` を設定し、`resized()` の `rawPhaseToggle` 幅をテキストが切れない幅（例: `175` px、`toggles` 全体の幅に応じて柔軟配分）に調整。
  - [ ] `tests/DelayEstimatorTests.cpp` に以下のテスト 3 件を追加すること:
    - `DelayService.ValidateLoopbackAcceptsBudgetInterfaceAndRejectsRoom`
    - `DelayService.DecomposeInternalRefWithoutLoopbackFlagsUncertainInsteadOfNegativeDistance`
    - `DelayService.DecomposeInternalRefWithLoopbackSubtractsMeasuredRoundtrip`
  - [ ] `.orchestra/reports/T021-wave4-delay-service-and-ui.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Core/DelayService.h`（新規）
  - `src/UI/DelayIrTab.h`
  - `src/UI/DelayIrTab.cpp`
  - `src/UI/Strings.h`
  - `tests/DelayEstimatorTests.cpp`
  - `.orchestra/reports/T021-wave4-delay-service-and-ui.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`CMakeLists.txt` や `MainComponent.cpp` は T025 で更新する）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Core/Acoustics.h`, `src/DSP/MeasurementEngine.h`, `src/DSP/TransferFunctionAccumulator.h`
  - `ISSUE_ANALYSIS.md` (`P1-3`, `H-1`, `H-4`, `P1-5`, `H-2`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクと同一 `build/` の衝突を避けるため、**このタスク内では `cmake --build build` や `ctest` を実行しないこと**。
  - `Strings.h` の既存文字列キー名（例: `delayRawPhaseToggle`, `delayDistanceCheckLabel` 等）を削除・改名しないこと（他ファイルから参照される可能性があるため）。新規追加は可。
  - UTF-8 日本語リテラルには必ず `u8"..."` を付けること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T021-wave4-delay-service-and-ui.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T021-wave4-delay-service-and-ui.md` を作成して終了すること。
