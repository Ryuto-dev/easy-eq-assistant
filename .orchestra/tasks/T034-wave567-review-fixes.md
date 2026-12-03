# タスク指示書: T034-wave567-review-fixes

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` にて `impl` 採用率 58%・手戻り 0.2・崩壊 0 で最優先。429 時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー）
- 関連タスク: `T033` レビューフォローアップ（`H-1`, `H-2` および `DelayIrTab` ループバック往復遅延合算の簡潔化）

## 1. 目的と完了条件
- 目的:
  - 独立レビュー `T033` で指摘された High 2 件（`temporaryOutputCeilingDb` と `appliedSourceAtomic` の `std::memory_order` 統一）および `DelayIrTab::finishLoopbackMeasurement()` の負小数丸め癖を最小限の差分で解消し、全体ビルド＆全テスト PASS を確認する。
- 完了条件:
  - [ ] `src/Audio/AudioEngine.h`:
    - `getOutputCeilingDb()`, `setTemporaryOutputCeilingDb()`, `clearTemporaryOutputCeilingDb()`, `hasTemporaryOutputCeiling()` の `temporaryOutputCeilingDb` の store/load を `std::memory_order_release` / `std::memory_order_acquire` に変更する（`outputCeilingDb` も同様に release/acquire に揃える）。
  - [ ] `src/Audio/AudioEngine.cpp`:
    - `appliedSourceAtomic.store(...)` 箇所（`audioDeviceIOCallbackWithContext()` および `audioDeviceAboutToStart()`）を `std::memory_order_release` に変更し、`getAppliedExcitationSource()` の `std::memory_order_acquire` とペアにする。
  - [ ] `src/UI/DelayIrTab.cpp` (`finishLoopbackMeasurement()` L1412-1420 付近):
    - `estimateCurrentDelay()` は生の Ref/Meas から全体の往復遅延を返すため、`std::max (0.0, estimate.delaySamples - frame.refDelaySamples)` の負小数丸め（例：`-0.3` サンプルを切り捨ててしまう）を避け、以下に簡潔化する：
      ```cpp
      const auto totalDelay = (estimate.valid && std::isfinite (estimate.delaySamples) && estimate.delaySamples >= 0.0)
                                  ? estimate.delaySamples
                                  : frame.refDelaySamples;
      ```
  - [ ] `.orchestra/status.md`:
    - `T032b`, `T033`, `T034` の完了記録を追記する。
  - [ ] **ビルド＆テスト検証**:
    - `cmake --build build --target EasyEQTests` がエラー 0 で成功すること。
    - `./build/EasyEQTests --gtest_brief=1` が終了コード 0（失敗 0 件、3 SKIP 除く全 PASS）となること。
    - `cmake --build build --target EasyEQAssistant` が終了コード 0 で成功すること。
  - [ ] `.orchestra/reports/T034-wave567-review-fixes.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `src/UI/DelayIrTab.cpp`
  - `.orchestra/status.md`
  - `.orchestra/reports/T034-wave567-review-fixes.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `.orchestra/reports/T033-wave567-review.md`
  - `.orchestra/templates/report.md`
- 制約:
  - 変更は上記 3 点の最小修正に留め、不要なリファクタを行わないこと。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T034-wave567-review-fixes.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T034-wave567-review-fixes.md` を作成して終了すること。
