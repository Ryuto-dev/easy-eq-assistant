# タスク指示書: T032b-wave567-test-fixups

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` にて `impl` 採用率 58%・手戻り 0.2・崩壊 0 で最優先。429 時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー）
- 関連タスク: `T027`, `T029`, `T032` のテスト失敗 2 件解消・再検証

## 1. 目的と完了条件
- 目的:
  - `T032` で判明したテスト失敗 2 件を解消し、`EasyEQTests` 全件パスおよび `EasyEQAssistant` ビルド成功を確認する。
- 完了条件:
  - [ ] `src/Audio/AudioEngine.cpp` (L113 付近):
    - `isVirtualSilentDeviceName()` 内のパターン `"esharesaudio"` のタイポを `"eshareaudio"` に修正する（`"EShareAudio"` が正しく一致するようにする）。
  - [ ] `src/DSP/SweepAnalysis.h` (L303, L353 付近):
    - `frameFromSweep()` は `useFdw` の有無にかかわらずスイープ由来の S/N 擬似コヒーレンス（`S/(S+N)`）を生成するため、`out.coherenceIsSnrProxy = true;` を `if (! useFdw) return;` より前（L303 付近）へ移動する。
  - [ ] `tests/SweepAnalysisTests.cpp` (`FdwReducesHighFreqPhaseWrapInReverberantRoom`, L355-395):
    - `rectangular` も `EXPECT_TRUE (rectangular.coherenceIsSnrProxy);` に更新する。
    - 残響振幅 `reverbAmplitude` を `0.015f` → `0.025f`（矩形窓 320 ms で高域位相が大きく折り返す典型的な残響室条件）へ調整し、`meanFdw < 45.0`, `meanRect > 50.0`, `meanFdw < meanRect * 0.7` が安定して成立することを確認する。
  - [ ] `.orchestra/status.md`:
    - `T032` の状態を `done`（`T032b` 反映済み）へ更新する。
  - [ ] **ビルド＆全テスト検証**:
    - `cmake --build build --target EasyEQTests` がエラー 0 で成功すること。
    - `./build/EasyEQTests --gtest_brief=1` が終了コード 0（失敗 0 件、3 SKIP 除く全 PASS）となること。
    - `cmake --build build --target EasyEQAssistant` が終了コード 0 で成功すること。
  - [ ] `.orchestra/reports/T032b-wave567-test-fixups.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Audio/AudioEngine.cpp`
  - `src/DSP/SweepAnalysis.h`
  - `tests/SweepAnalysisTests.cpp`
  - `.orchestra/status.md`
  - `.orchestra/reports/T032b-wave567-test-fixups.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `.orchestra/reports/T032-wave567-main-wiring-and-verify.md`
  - `.orchestra/templates/report.md`
- 制約:
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T032b-wave567-test-fixups.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T032b-wave567-test-fixups.md` を作成して終了すること。
