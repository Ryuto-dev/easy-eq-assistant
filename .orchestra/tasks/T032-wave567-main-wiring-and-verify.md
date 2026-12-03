# タスク指示書: T032-wave567-main-wiring-and-verify

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` にて `impl` 採用率 58%・手戻り 0.2・崩壊 0 で最優先。429 時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー）
- 関連タスク: `W5-1` (`A-1`), `W5-3`, `W7-5` (`A-16`), 全体ビルド＆テスト検証 (`T027`〜`T031` 統合)

## 1. 目的と完了条件
- 目的:
  1. **W5-1 / A-1 (`src/MainComponent.cpp`)**: `timerCallback()` の Ref 遅延補償同期で、`suspendReferenceDelay` 中に `uiState.loopbackTempRefDelaySamples > 0.5` が設定されている場合は仮遅延を優先使用するように結線する。
  2. **W5-3 (`src/MainComponent.cpp`)**: `sweepSession.onSweepDelayDetected` を `delayTab.applySweepDetectedDelay (peakSamples)` へ結線する。
  3. **W7-5 / A-16 (`src/MainComponent.cpp`, `src/UI/LimitTestTab.cpp`)**: N キー（発振トグル）、ウィザード／自動化からの開始・停止、`LimitTestTab` からの発振開始・停止すべてに起点付き `eeq::log::write(...)` を統一追加し、開始ログなし `reached idle` だけの状態を解消する（また `resetDisplayedSessionData()` で `uiState.loopbackTempRefDelaySamples.store (0.0)` もクリアする）。
  4. **全体ビルド＆テスト検証**: `T027`〜`T032` をまとめてビルドし、`EasyEQTests` 全件パスおよび `EasyEQAssistant` ビルド成功を確認し、`.orchestra/status.md` を最新化する。
- 完了条件:
  - [ ] `src/MainComponent.cpp`:
    - コンストラクタ（`context.sweep = &sweepSession;` 付近）で：
      ```cpp
      sweepSession.onSweepDelayDetected = [this] (double peakSamples)
      {
          delayTab.applySweepDetectedDelay (peakSamples);
      };
      ```
      を結線すること。
    - `timerCallback()` L1785-1796 付近の Ref 遅延同期を以下に更新すること：
      ```cpp
      const auto suspended = uiState.suspendReferenceDelay.load();
      const auto tempLoopback = uiState.loopbackTempRefDelaySamples.load();
      const auto applied = suspended
                             ? (tempLoopback > 0.5 ? tempLoopback : 0.0)
                             : uiState.appliedDelaySamples.load();
      ```
    - `keyPressed()` の `N` キー（L2017-2025 付近）および `showWizard()` / 自動化経由（L1333-1340, L1628-1641 付近）で `startExcitation()` / `stopExcitation()` を呼ぶ箇所に `eeq::log::write(...)` で起点付きログを追加すること（`N` キー開始/停止、`wizard`、`automation sweep stop` 等）。
    - `resetDisplayedSessionData()` で `uiState.loopbackTempRefDelaySamples.store (0.0);` もリセットすること。
  - [ ] `src/UI/LimitTestTab.cpp`:
    - `startExcitation()` / `stopExcitation()` を呼ぶ全箇所（L387, L400, L448, L483, L598 付近）に起点付きログ（例：`limit test: excitation started (...)`, `limit test: excitation stopped (...)`）を追加すること（オーディオスレッドからは絶対に呼ばないこと）。
  - [ ] `.orchestra/status.md`:
    - Wave 5〜7（`T027`〜`T032`）のセクションおよび状態を追記すること。
  - [ ] **全体ビルド＆テスト検証**:
    - `cmake --build build --target EasyEQTests` がエラー 0 で成功すること。
    - `./build/EasyEQTests --gtest_brief=1` が終了コード 0（失敗 0 件、実機スキップ除く全テスト PASS）となること。
    - `cmake --build build --target EasyEQAssistant`（ad-hoc `codesign` 含む）が終了コード 0 で成功すること。
  - [ ] `.orchestra/reports/T032-wave567-main-wiring-and-verify.md` を作成し、実行コマンド・テスト件数・ビルド結果を記載して状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/MainComponent.h`
  - `src/MainComponent.cpp`
  - `src/UI/LimitTestTab.cpp`
  - `.orchestra/status.md`
  - `.orchestra/reports/T032-wave567-main-wiring-and-verify.md`
- 編集禁止:
  - 上記以外のすべてのファイル（もし `T027`〜`T031` 側のファイルでビルドエラーが出た場合は、勝手に応急処置せず `blocked` として具体的なエラー内容を報告書に記録し司令塔へ返すこと）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `docs/IMPLEMENTATION_PLAN_2026-12-03.md`
  - `.orchestra/reports/T027-wave5-audio-watchdog-sweep-hotplug.md` 〜 `.orchestra/reports/T031-wave6-delay-ir-and-tf-ui.md`
  - `.orchestra/templates/report.md`
- 制約:
  - このタスクは単独実行のため、`cmake --build` と `ctest` / `./build/EasyEQTests` を必ず実行すること。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 他ワーカー担当ファイルのコンパイルエラー等、許可範囲外の変更が必要な場合は推測で直さず、状態を `blocked` にして `.orchestra/reports/T032-wave567-main-wiring-and-verify.md` に詳細エラーを報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T032-wave567-main-wiring-and-verify.md` を作成して終了すること。
