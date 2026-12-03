# タスク指示書: T028-wave5-spl-cal-and-live-mode

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` にて `impl` 採用率 58%・手戻り 0.2・崩壊 0 で最優先。429 時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連タスク: `W5-2` (`A-2`), `W6-1` (`#162`), `W6-5` (`A-6`, `A-7`), `W7-1` (`A-13`), `W7-5` (`A-16` の RtaSpl/LiveMode 分)

## 1. 目的と完了条件
- 目的:
  1. **W5-2 / A-2**: 入力デバイス切替時に旧グローバルキーから別デバイスの SPL 校正値が漏れる不具合を修正する。
  2. **W6-1 / #162**: 本番モードのウォーターフォール表示時に SPL 推移グラフの時間軸（5 分幅）と左余白（34 px）を揃える。
  3. **W6-5 / A-6, A-7**: 本番モード SPL CSV の 1 秒間隔タイマー端数ドリフト（約 1 分に 1 回欠損）を解消し、`beginLiveMode()` 開始時に `resetSpl()` で前セッション値をリセットする。
  4. **W7-1 / A-13**: SPL 平均化時間（時定数）に `2 s`, `3 s`, `5 s`, `10 s`, `30 s` を追加し、`RtaSplTab` と `LiveModeOverlay` で同期する。
  5. **W7-5 / A-16**: `LiveModeOverlay` の `outputBadge.onClick` と `RtaSplTab` の発振開始・停止に `eeq::log::write(...)` を追加する。
- 完了条件:
  - [ ] `src/Core/SplCalibrationStore.h`:
    - `load()` で旧グローバルキー（`legacyOffsetKey` / `legacySavedAtKey` / `legacyInputDeviceKey`）からの移行は、**`settings.getValue(mapKey).trim().isEmpty()`（またはパースした JSON オブジェクトにプロパティが 0 個）の初回のみ**実行する（すでに `mapKey` に他デバイスが登録済みなら、未登録デバイスに対して必ず `{ 0.0, "" }` を返す）。
    - `save()` では `legacyOffsetKey` / `legacySavedAtKey` / `legacyInputDeviceKey` を一切書き戻さない（`mapKey` のみ更新）。
    - `clear()` も `mapKey` からのみ削除する。
  - [ ] `src/DSP/RtaSplAnalyzer.h`, `src/DSP/RtaSplAnalyzer.cpp`:
    - `TimeConstant` enum に `avg2s`, `avg3s`, `avg5s`, `avg10s`, `avg30s` を追加する（既存の `fast` (0.125 s), `slow` (1.0 s), `medium` (0.5 s) は維持）。
    - 各時定数用の平滑係数 `alpha = 1.0 - std::exp (-1.0 / (tau * sampleRate))` とエネルギー変数を保持・更新し、選択中の時定数の値を `copySplUnlocked()` で返す（リセット時も全エネルギー変数を 0 に戻す）。
  - [ ] `src/UI/RtaSplTab.h`, `src/UI/RtaSplTab.cpp`:
    - `timeConstantCombo` に全 8 項目（ID互換維持: `1=Fast, 2=Slow, 3=0.5 s, 4=2 s, 5=3 s, 6=5 s, 7=10 s, 8=30 s`）を追加し、設定保存／復元の `jlimit` を `1..8` へ広げる。
    - 校正信号ボタンや発振停止処理で開始・停止ログが欠けている箇所があれば `eeq::log::write(...)` を補完する。
  - [ ] `src/UI/LiveModeOverlay.h`, `src/UI/LiveModeOverlay.cpp`:
    - `timeConstantCombo` を `RtaSplTab` と同じ 8 項目・同じ ID・同じ設定キー `"splTimeConstantId2"` で同期し、`unit` 表記も `" Fast"`, `" Slow"`, `" 0.5s"`, `" 2s Avg"`, `" 3s Avg"`, `" 5s Avg"`, `" 10s Avg"`, `" 30s Avg"` 等として区別する（ボタン/コンボ幅も必要に応じて少し広げる）。
    - **W6-1 / #162**: `waterfallVisible == true` のとき、`historyPlotArea()` も `withTrimmedLeft (34.0f)` で左余白を `waterfallPlotArea()` と揃え、dB 目盛り数値は左 34 px 余白帯（あるいはプロット左端と重ならない位置）に描画する。`paintHistory()` では `const int spanSeconds = waterfallVisible ? waterfallSeconds : historySeconds;` とし、`historySpl` の末尾最大 `spanSeconds` 点のみをプロットする。純粋静的ヘルパー `static float historyPointX (float areaX, float areaWidth, int spanSeconds, int drawCount, int index) noexcept` を追加して単体テスト可能にする。
    - **W6-5 / A-6, A-7**: `beginLiveMode()` の先頭で `engine.getSplAnalyzer().resetSpl();` を呼ぶ。`timerTick()` の 1 秒更新では純粋静的ヘルパー `static int advanceLogSchedule (juce::int64 nowMs, juce::int64& lastLogMs)`（`nowMs - lastLogMs >= 1000` のとき `lastLogMs += 1000`、ただし `nowMs - lastLogMs >= 3000` と大きく遅延した場合のみ `lastLogMs = nowMs` に再同期して 1 ステップ進める）を使い、CSV のタイムスタンプも更新後の `lastLogTime`（`juce::Time (lastLogMs).formatted ("%H:%M:%S")`）で記録する。
    - **W7-5 / A-16**: `outputBadge.onClick` で `engine.stopExcitation()` を呼ぶ際に `eeq::log::write ("excitation: stopped from live mode badge");` を記録する。
  - [ ] `tests/RtaSplTests.cpp`:
    - `SplCalibrationStore`: デバイス A 保存後、設定の `inputDeviceName` を B に変えても `load(settings, "B")` が `0.0`（未校正）を返し、A を読み直すと A の値が維持されるテスト。
    - `RtaSplAnalyzer`: `avg2s` / `avg5s` 等のステップ応答（`t = tau` で定常エネルギー比 `1 - 1/e ≈ 0.632` 付近、つまり定常値 `-2.0 dB` 付近）と定常正弦波収束値テスト。
    - `LiveModeOverlay`: 30 Hz ジッター付き 600 秒シミュレーションで `advanceLogSchedule` が 600 回ちょうど（1 秒欠損ゼロ）発火すること、および `historyPointX` が 5 分モード（`spanSeconds = 300`）で左右に正しく配置されるテスト。
  - [ ] `.orchestra/reports/T028-wave5-spl-cal-and-live-mode.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Core/SplCalibrationStore.h`
  - `src/DSP/RtaSplAnalyzer.h`
  - `src/DSP/RtaSplAnalyzer.cpp`
  - `src/UI/RtaSplTab.h`
  - `src/UI/RtaSplTab.cpp`
  - `src/UI/LiveModeOverlay.h`
  - `src/UI/LiveModeOverlay.cpp`
  - `tests/RtaSplTests.cpp`
  - `.orchestra/reports/T028-wave5-spl-cal-and-live-mode.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `docs/IMPLEMENTATION_PLAN_2026-12-03.md` (`W5-2`, `W6-1`, `W6-5`, `W7-1`, `W7-5`, `A-2`, `A-6`, `A-7`, `A-13`, `A-16`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で同一 `build/` ディレクトリを使う衝突を防ぐため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - `RtaSplAnalyzer::resetSpl()` が `peakSample`・`slices`・`sessionEnergyTime`・`sessionSeconds`・各平滑エネルギーをすべて確実に 0 へ戻すこと（既存実装は `resetSplUnlocked(false)` で対応しているか確認し、新時定数も漏らさずリセット）。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T028-wave5-spl-cal-and-live-mode.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T028-wave5-spl-cal-and-live-mode.md` を作成して終了すること。
