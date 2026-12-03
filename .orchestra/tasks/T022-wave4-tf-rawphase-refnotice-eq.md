# タスク指示書: T022-wave4-tf-rawphase-refnotice-eq

- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `H-2` (完全な生位相のバックエンド/ワーカー対応), `M-4` (フェードイン中 Ref 無音警告の誤発火抑制), `H-3` (`estimateBumpShape` コヒーレンス配慮)

## 1. 目的と完了条件
- 目的:
  1. **H-2**: `UiState::showUncorrectedRawPhase` フラグを追加し、有効時は `TransferFunctionTab` のライブ位相表示で遅延補正だけでなくループバック補正・マイク補正位相もバイパスした「完全な生位相」を表示できるようにする（振幅グラフにはループバック・マイク補正を維持）。既存の `showRawPhase`（遅延補正のみ OFF）と両立させる。
  2. **M-4**: 内部参照モードで発振開始直後のフェードイン（0.3 秒）中に `refPeak < 1.0e-4f` で「Ref が鳴っていません」警告が誤表示されるのを防ぐ。
  3. **H-3 (軽微 hygiene)**: `EQProposer.cpp` の `estimateBumpShape()` に渡す `points[i].error` について、`weight == 0` の帯域は誤差 `0.0` として渡すよう統一する。
- 完了条件:
  - [ ] `src/UI/UiContext.h` の `UiState` に `std::atomic<bool> showUncorrectedRawPhase { false };` を追加すること。
  - [ ] `src/UI/TransferFunctionTab.h` / `TransferFunctionTab.cpp` にて:
    - 振幅列と生位相列を合成する純粋関数（例: `mergeMagnitudeWithRawPhase(const std::vector<eeq::dsp::GridPoint>& magPoints, const std::vector<eeq::dsp::GridPoint>& rawPhasePoints)`）をテスト可能な場所（例: `src/DSP/OctaveSmoother.h` ではなく許可ファイル内、例えば `TransferFunctionTab.h` の `static` メソッドか `src/UI/UiContext.h` 等 — ただし `EasyEQTests` がリンクしやすいよう `src/UI/UiContext.h` 内の `eeq::ui` または `eeq::dsp` inline 関数として定義すると `tests/TransferFunctionTests.cpp` が追加リンク不要で `#include "UI/UiContext.h"` またはヘッダ単体で呼べるので推奨。`UiContext.h` は `Core/JuceModules.h`, `AudioEngine.h`, `ProjectStore.h`, `SystemCorrection.h`, `OctaveSmoother.h`, `PEQ.h`, `Theme.h` のみインクルードしておりヘッダオンリーなので、`tests/TransferFunctionTests.cpp` から `mergeMagnitudeWithRawPhase` を直接テスト可能か確認すること）に実装すること。もし `UiContext.h` が `EasyEQTests` でインクルードすると重いか不要な依存（`AudioEngine.h` は既に `EasyEQTests` にある）を引くかを確認し、問題なければ `UiContext.h` 内の `inline std::vector<eeq::dsp::GridPoint> mergeMagnitudeWithRawPhase(...)` とする。
    - `LiveSmoothingWorker::Request` に `bool bypassPhaseCorrections = false;` を追加。
    - `TransferFunctionTab::timerTick()` で `const bool bypassPhase = ctx.state.showUncorrectedRawPhase.load();` を取得し、`settingsChanged` 判定（`requestedBypassPhaseCorrections`）へ含める。また `delaySamples = (bypassPhase || ctx.state.showRawPhase.load()) ? 0.0 : ctx.state.appliedDelaySamples.load();` とする。
    - `LiveSmoothingWorker::run()` で `request.bypassPhaseCorrections` が `true` のときは、`displayFrame`（ループバック・マイク補正済み）で `magPoints` を計算し、`*request.frame`（未補正フレーム）に対して `residualDelayFor(0.0)` で `rawPhasePoints` を計算し、`mergeMagnitudeWithRawPhase(magPoints, rawPhasePoints)` を結果の `points` とすること（振幅は補正済み・位相は完全な生位相）。
    - `TransferFunctionTab::timerTick()` の `notices` で、`bypassPhase` が `true` のときは `juce::String(u8"完全な生位相を表示中（遅延・ループバック・マイク位相補正をバイパス）")` を追加すること。
  - [ ] **M-4**: `TransferFunctionTab` に `int refSilentTicks = 0;` を追加し、`clearDisplayedData()` および `!measurement.isMeasuring()` 時に `0` リセットする。`measurement.isMeasuring()` 中、`refPeak < 1.0e-4f` なら `++refSilentTicks`、そうでなければ `refSilentTicks = 0` とし、内部参照かつ `ctx.engine.isExcitationAudible()` のときは `refSilentTicks >= 18`（30 Hz で約 0.6 秒）、それ以外は `refSilentTicks >= 3` を満たしたときだけ `strings::noticeRefSilent` を追加すること。
  - [ ] **H-3**: `src/DSP/EQProposer.cpp:285-291` で `points[(size_t) i].error = (weightAt(i) > 0.0) ? result.residualDb[(size_t) i] : 0.0;` にすること。
  - [ ] 単体テストを追加すること:
    - `tests/TransferFunctionTests.cpp`: `mergeMagnitudeWithRawPhase` が振幅を保持しつつ位相だけ生位相側に差し替えることを検証するテスト 1 件。
    - `tests/EQProposerTests.cpp`: `weight == 0` の隣接低コヒーレンス帯域が Q 推定や不要バンド生成を歪めないことを検証するテスト 1 件。
  - [ ] `.orchestra/reports/T022-wave4-tf-rawphase-refnotice-eq.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/UiContext.h`
  - `src/UI/TransferFunctionTab.h`
  - `src/UI/TransferFunctionTab.cpp`
  - `src/DSP/EQProposer.cpp`
  - `tests/TransferFunctionTests.cpp`
  - `tests/EQProposerTests.cpp`
  - `.orchestra/reports/T022-wave4-tf-rawphase-refnotice-eq.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`MainComponent` の macOS メニューバー結線は T025 で実装する）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `ISSUE_ANALYSIS.md` (`H-2`, `M-4`, `H-3`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクと同一 `build/` の衝突を避けるため、**このタスク内では `cmake --build build` や `ctest` を実行しないこと**。
  - `mergeMagnitudeWithRawPhase` を `UiContext.h` に置く場合、`EasyEQTests` のコンパイルが通るよう（`EasyEQTests` には `AudioEngine.cpp`, `ProjectStore.cpp` 等がリンクされているが `Strings.h` 等は未依存）不要な UI ソースへのシンボル依存を作らないこと（インライン関数のみならリンク不要で安全）。
  - `EQProposerTests.cpp` の既存テストがすべて引き続き期待通り動くよう注意すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T022-wave4-tf-rawphase-refnotice-eq.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T022-wave4-tf-rawphase-refnotice-eq.md` を作成して終了すること。
