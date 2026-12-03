# タスク指示書: T026-wave4-review

- 担当ワーカー: `reviewer`
- ブランチ / worktree: `main`（読み取り専用レビュー）
- 対象: Wave 4（`T020`〜`T025`）の変更すべて

## 1. 目的と完了条件
- 目的:
  - 実装ワーカー（`deepseek-v4.1-flash-free`）とは別系統の `reviewer` モデルで、`T020`〜`T025` の全差分・報告書・テスト整合性を独立監査する。
- 完了条件:
  - [ ] 以下のファイルを検査し、バグ・競合状態・RT スレッド安全性・寿命/破棄順・セキュリティ漏れ・仕様逸脱の有無を確認すること:
    - `src/Audio/AudioEngine.h`, `src/Audio/AudioEngine.cpp`
    - `src/Automation/AutomationServer.h`, `src/Automation/AutomationServer.cpp`
    - `src/Core/DelayService.h`
    - `src/DSP/EQProposer.cpp`
    - `src/UI/BottomBar.h`, `src/UI/BottomBar.cpp`
    - `src/UI/LimitTestTab.h`, `src/UI/LimitTestTab.cpp`
    - `src/UI/DelayIrTab.h`, `src/UI/DelayIrTab.cpp`, `src/UI/Strings.h`
    - `src/UI/UiContext.h`, `src/UI/TransferFunctionTab.h`, `src/UI/TransferFunctionTab.cpp`
    - `src/MainComponent.h`, `src/MainComponent.cpp`, `CMakeLists.txt`
    - `tests/AudioTests.cpp`, `tests/AutomationServerTests.cpp`, `tests/DelayEstimatorTests.cpp`, `tests/TransferFunctionTests.cpp`, `tests/EQProposerTests.cpp`
    - `.orchestra/reports/T020`〜`T025`, `docs/DESIGN_PA_REDESIGN_2026-12.md`, `ISSUE_ANALYSIS.md`, `.orchestra/status.md`
  - [ ] 特に以下を重点検証すること:
    1. **RT 安全性**: `AudioEngine::audioDeviceIOCallbackWithContext()` で新規ロック・ヒープ確保・非 RT 安全関数が追加されていないか。一時天井 (`temporaryOutputCeilingDb`) の `NaN` センチネルと `std::isfinite` 判定が安全か。
    2. **破棄順・ライフサイクル**: `MainComponent::~MainComponent()` で `setMacMainMenu(nullptr)` が最先頭か、`limitTab.restoreForShutdown()` が `saveSettings()` より前か、`BottomBar::update()` のスライダ上限更新が無限再帰やドラッグ中の飛躍を起こさないか。
    3. **セキュリティ (`AutomationServer` / `MainComponent`)**: トークンの平文保存廃止（XML 削除 & `0600` ファイル）、`readOnlyToken` のスコープ判定漏れ、レートリミットの並行アクセス、`noise{start}` / `sweep{start}` 時の `-20 dBFS` & 天井チェック。
    4. **数学/DSP/状態**: `DelayService::decomposeDelay`（H-1）・`validateLoopbackFrame`（H-4）・`mergeMagnitudeWithRawPhase`（H-2）・`refSilentTicks`（M-4）・`EQProposer`（H-3）。
  - [ ] `.orchestra/reports/T026-wave4-review.md` を作成し、重大度順（Critical / High / Medium / Low）の指摘および判定（`approve` または `changes-requested`）を明記すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `.orchestra/reports/T026-wave4-review.md`（レビュー報告書の作成のみ）
- 編集禁止:
  - 上記以外のすべてのファイル（ソースコード・テスト・設定ファイルは絶対に編集しない）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `.orchestra/templates/report.md`
  - `.opencode/agents/reviewer.md`
- 制約:
  - 読み取り専用で検査すること。

## 4. 詰まったときの扱い
- 確認不能な箇所があれば推測せず、未解決事項として `.orchestra/reports/T026-wave4-review.md` に明記すること。
