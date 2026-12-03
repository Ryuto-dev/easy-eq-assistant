# タスク指示書: T027-wave5-audio-watchdog-sweep-hotplug

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` にて `impl` 採用率 58%・手戻り 0.2・崩壊 0 で最優先。429 時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連タスク: `W5-4` (`A-9`), `W6-3` (`A-5`), `W6-4` (`A-12`), `W7-5` (`A-16` の BottomBar 分)

## 1. 目的と完了条件
- 目的:
  1. **W5-4 / A-9**: UI Watchdog タイムアウト（0.5 s）を 3.0 s へ引き上げ、macOS の WAV ファイル選択ダイアログ（iCloud Drive 等）で誤発動しないようにする。
  2. **W6-3 / A-5**: ピンクノイズ発振中に `setSweep()` を呼んだ際、フェードアウト中の残響状態でスイープ再生開始と誤認されないようオーディオスレッドの実効ソース・開始世代を公開する。
  3. **W6-4 / A-12**: ホットアンプラグ時のフォールバック先選択で、集約デバイス除外前インデックスをそのまま使うズレを解消し、仮想無音デバイス（`VB-Cable` 等）を後回しにする名前ベースの解決ヘルパーを導入する。
  4. **W7-5 / A-16**: `BottomBar.cpp` の発振開始・停止経路にログ出力漏れがあれば補完する。
- 完了条件:
  - [ ] `src/Audio/AudioEngine.h`:
    - `uiWatchdogSilenceBudgetSeconds` を `0.5` → `3.0` に変更すること。
    - `appliedSourceAtomic` (`std::atomic<ExcitationSource>`) と `ExcitationSource getAppliedExcitationSource() const noexcept` を追加すること。
    - `sweepStartGeneration` (`std::atomic<std::uint64_t> { 0 }`) と `std::uint64_t getSweepStartGeneration() const noexcept` を追加すること。
    - `[[nodiscard]] static juce::String selectFallbackDeviceName (const juce::StringArray& rawNames, int defaultIndex, const juce::StringArray& physicalNames);` および仮想無音デバイス判定ヘルパーを追加すること。
  - [ ] `src/Audio/AudioEngine.cpp`:
    - `audioDeviceIOCallbackWithContext()` で `appliedSource` が確定したとき `appliedSourceAtomic.store (appliedSource, std::memory_order_relaxed)` を更新し、`audioDeviceAboutToStart()` でも同期すること。
    - `audioDeviceIOCallbackWithContext()` で `appliedSource == ExcitationSource::sweep` かつ `state` が `NoiseState::fadeIn` へ遷移した（実際にスイープ再生を開始した）ときだけ `sweepStartGeneration.fetch_add (1, std::memory_order_release)` すること（`setSweep()` によるフェードアウト中の `pinkNoise` → `idle` では増やさない）。
    - `rescanDevices()` のフォールバック先決定（L1287-1296 付近）を `type->getDeviceNames(true/false)`（除外前リスト）と `type->getDefaultDeviceIndex(true/false)` を渡して `selectFallbackDeviceName(...)` で解決する実装に置換すること（`VB-Cable`, `BlackHole`, `Loopback Audio`, `EShareAudio`, `Soundflower` 等の仮想ケーブル系は他に物理デバイスがあれば後回しにする）。
  - [ ] `src/UI/BottomBar.cpp`:
    - WAV ファイル選択（`applyExcitationSource` の `case 3`）で `FileChooser` を起動する前に、現在励起中（`engine.isExcitationAudible()`）であれば安全側で `engine.stopExcitation()` を呼び、`eeq::log::write ("excitation: stopped before WAV file chooser");` を記録すること。ユーザーがキャンセルした場合も安全に元の選択（例：`lastExcitationId = 1` / `excitationCombo.setSelectedId(1, ...)` 等、既存動作を壊さず整合）へ戻し、励起開始ボタン・停止ボタンやショートカットと整合するログが欠けないようにすること。
  - [ ] `tests/AudioTests.cpp`:
    - Watchdog 3.0s テスト: 既存 Watchdog テストがある場合は 3.0s 仕様に合わせて更新・拡充し、0.5s〜2.5s 相当の遅延では停止せず、3.0s 超過で停止することを検証すること。
    - `Audio.SetSweepDuringPinkFadeOutDoesNotAdvanceSweepStartGeneration`: ピンクノイズ再生中に `setSweep()` を呼んでもフェードアウト完了まで `getAppliedExcitationSource()` が `sweep` にならず `getSweepStartGeneration()` も増えないことを検証すること。
    - `Audio.SelectFallbackDeviceNameAvoidsAggregateIndexShiftAndVirtualDevices`: 集約デバイス（`"EasyEQ I/O 4"` 等）が混在し `VB-Cable` が先頭にあるリストで、インデックスずれせず正しい物理デバイス名を選ぶことを検証すること。
  - [ ] `.orchestra/reports/T027-wave5-audio-watchdog-sweep-hotplug.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `src/UI/BottomBar.cpp`
  - `tests/AudioTests.cpp`
  - `.orchestra/reports/T027-wave5-audio-watchdog-sweep-hotplug.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`MainComponent.cpp` や `SweepSession.h` は別タスクで対応）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `docs/IMPLEMENTATION_PLAN_2026-12-03.md` (`W5-4`, `W6-3`, `W6-4`, `W7-5`, `A-5`, `A-9`, `A-12`, `A-16`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で同一 `build/` ディレクトリを使う衝突を防ぐため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**（構文・型・`#include`・既存テストとの整合をソース精読で厳密確認し、ビルドは後続タスクで一括実行する）。
  - オーディオスレッド（`audioDeviceIOCallbackWithContext` 内）ではロック・ヒープ確保・ログ出力を絶対に行わないこと。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T027-wave5-audio-watchdog-sweep-hotplug.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T027-wave5-audio-watchdog-sweep-hotplug.md` を作成して終了すること。
