# タスク指示書: T020-wave4-safety-ceiling-audio

- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `P0-4` (`M-3`, `C-2`), `M-1`

## 1. 目的と完了条件
- 目的:
  1. **M-3 / P0-4**: `LimitTestTab` がテスト中に一時上書きした `outputCeilingDb` が、アプリ通常終了時の `AudioEngine::saveSettings()` によって設定ファイルへ永続化されてしまう破棄順序バグを解消する。
  2. **C-2 / P0-4**: `outputCeilingDb < 0` が設定されている場合にも、ピンクノイズ等のクレストファクタ（`excitationCrestDb = 14.3f`）を考慮した安全レベル上限を `BottomBar` スライダおよび `AudioEngine` のヘルパーで担保する。
  3. **M-1**: `audioDeviceError()` やコールバック停止状態で `noiseState` が古い状態のまま残り UI に「発振中」表示が残留する境界ケースを解消する。
- 完了条件:
  - [ ] `AudioEngine` に一時天井 API（`setTemporaryOutputCeilingDb(float)` / `clearTemporaryOutputCeilingDb()` / `hasTemporaryOutputCeiling() const`）を追加し、`getOutputCeilingDb()` およびオーディオスレッドの `ceilingGain` 計算は一時天井優先、かつ `AudioEngine::saveSettings()` は常にベースラインの `outputCeilingDb` のみを保存する（一時天井は保存しない）こと。
  - [ ] `AudioEngine::maxSafeNoiseLevelDbForCeiling(float ceilingDb) noexcept`（`juce::jmax(-60.0f, ceilingDb - excitationCrestDb)`）を追加すること。
  - [ ] `LimitTestTab` がテスト開始時に `setTemporaryOutputCeilingDb()` を使い、`restoreCeilingAfterTest()` で `clearTemporaryOutputCeilingDb()` を呼ぶこと。また `public` メソッド `void restoreForShutdown()` を追加し、実行中のテストを停止した上で即座に `restoreCeilingAfterTest()` を実行してレベル・一時天井を戻すこと（`~LimitTestTab()` でも同様に安全に復元）。
  - [ ] `BottomBar` が `update()` で `engine.getOutputCeilingDb()` の変化を監視し、`levelSlider` の上限を `juce::jmax(-60.0, (double) AudioEngine::maxSafeNoiseLevelDbForCeiling(engine.getOutputCeilingDb()))` に動的追従させること（ドラッグ中は範囲を書き換えない。上限が `-20 dBFS` より高い場合の確認ダイアログ挙動は維持）。
  - [ ] `AudioEngine::consumeDeviceError()` でデバイスが存在しないか `!device->isPlaying()` の場合に `noiseState` を `NoiseState::idle` へ戻し、`checkInputHealth()` で `state == 2`（コールバック停止）かつ `excitationRequest == 0` の場合も `NoiseState::idle` へ戻すこと（`audioDeviceError()` 自身からは `noiseState` を直接書かず、`stopExcitation()` のままとする）。
  - [ ] `tests/AudioTests.cpp` に以下の単体テスト 3 件を追加すること:
    - `Audio.TemporaryCeilingIsNotPersistedBySaveSettings`
    - `Audio.MaxSafeNoiseLevelRespectsCeilingAndCrest`
    - `Audio.DeviceErrorWithoutRunningDeviceClearsAudibleState`
  - [ ] `.orchestra/reports/T020-wave4-safety-ceiling-audio.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `src/UI/LimitTestTab.h`
  - `src/UI/LimitTestTab.cpp`
  - `src/UI/BottomBar.h`
  - `src/UI/BottomBar.cpp`
  - `tests/AudioTests.cpp`
  - `.orchestra/reports/T020-wave4-safety-ceiling-audio.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`MainComponent.cpp` 等は別タスク T025 で結線する）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `ISSUE_ANALYSIS.md` (`M-3`, `C-2`, `M-1`, `P0-4`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で同一 `build/` ディレクトリを使う衝突を防ぐため、**このタスク内では `cmake --build build` や `ctest` を実行しないこと**（構文・型・ロジックをソース精読で厳密確認し、ビルドは司令塔がバッチ完了後に一括実行する）。
  - オーディオスレッド（`audioDeviceIOCallbackWithContext` 内）ではロック・確保・ログ出力を絶対に行わないこと。
  - `AudioEngine::setTemporaryOutputCeilingDb` / `clearTemporaryOutputCeilingDb` / `hasTemporaryOutputCeiling` は `std::atomic`（`NaN`/`Inf` は `-60.0f` へ、有効値は `[-60.0f, 0.0f]` へクランプ）で実装すること。
  - `BottomBar::update()` で `levelSlider.setRange(...)` を呼ぶ際は `lastCeilingDb` で変化時のみ更新し、`juce::dontSendNotification` または無限再帰に注意すること（スライダの現在値が新しい上限を超えていたら `juce::jmin` で下げる）。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T020-wave4-safety-ceiling-audio.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T020-wave4-safety-ceiling-audio.md` を作成して終了すること。
