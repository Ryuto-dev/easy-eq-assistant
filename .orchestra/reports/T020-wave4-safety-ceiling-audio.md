# 完了報告書: T020-wave4-safety-ceiling-audio

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー）

## 1. 結果の要約と変更ファイル一覧

- 要約（1〜3行）:
  - `AudioEngine` に一時天井 API（set/clear/has）と `maxSafeNoiseLevelDbForCeiling()` を追加し、`getOutputCeilingDb()` とオーディオスレッドの `ceilingGain` を一時天井優先にした。`saveSettings()` は従来どおりベースラインのみ保存するようコメントで明示。
  - `LimitTestTab` のテスト開始を一時天井 API に切り替え、`restoreCeilingAfterTest()` で解除。終了/破棄用に `restoreForShutdown()` を追加し、`~LimitTestTab()` もこれを使う。
  - `BottomBar` のレベルスライダー上限を天井に動的追従（ドラッグ中は更新しない）。`consumeDeviceError()` / `checkInputHealth()` で停止デバイス時に `noiseState` を idle へ戻す。単体テスト 3 件を追加。

- 変更したファイル:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `src/UI/LimitTestTab.h`
  - `src/UI/LimitTestTab.cpp`
  - `src/UI/BottomBar.h`
  - `src/UI/BottomBar.cpp`
  - `tests/AudioTests.cpp`
  - `.orchestra/reports/T020-wave4-safety-ceiling-audio.md`

## 2. 実行したテスト・確認コマンドと結果抜粋

指示書の並列実行制約（他タスクと `build/` を共有）により、このタスク内では
`cmake --build build` / `ctest` は実行していません。ソース精読で型・ロジックを確認しました。

```text
（ビルド・テストは司令塔がバッチ完了後に一括実行）
```

追加した単体テスト（`tests/AudioTests.cpp`）:
```text
Audio.TemporaryCeilingIsNotPersistedBySaveSettings
Audio.MaxSafeNoiseLevelRespectsCeilingAndCrest
Audio.DeviceErrorWithoutRunningDeviceClearsAudibleState
```

## 3. 未解決事項・司令塔への判断依頼

- なし。
- 補足: `MainComponent.cpp` のスナップショット保存（`o->setProperty("outputCeilingDb", engine.getOutputCeilingDb())`）は
  一時天井中だと一時値を記録します。`MainComponent` は編集禁止のため未変更で、終了時結線は別タスク T025 の範囲と理解しています。

verdict: accepted
