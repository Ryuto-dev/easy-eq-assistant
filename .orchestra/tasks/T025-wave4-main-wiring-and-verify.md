# タスク指示書: T025-wave4-main-wiring-and-verify

- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー）
- 関連 Issue: `M-3`/`P0-4`, `P0-1`/`C-3`, `P1-3`, `H-2` (macOS メニュー), `M-2`, ドキュメント更新 (`ISSUE_ANALYSIS.md`, `.orchestra/status.md`)

## 1. 目的と完了条件
- 目的:
  - Batch 1（`T020`〜`T024`）で実装した各モジュールを `MainComponent` と `CMakeLists.txt` へ結線し、残課題（`M-2` 権限復帰・`P0-1` 自動化開始時検証 & XML トークン整理・`M-3` 終了時復元・`H-2` macOS メニューバー・`P1-3` DelayService 経由化）を完了し、テスト・本体ビルドの全体検証を行う。
- 完了条件:
  - [ ] **`CMakeLists.txt`**: `EasyEQAssistant` の `target_sources` に `src/Core/DelayService.h` を追加すること（ヘッダ一覧管理のため）。
  - [ ] **M-3 / P0-4 (`src/MainComponent.cpp`)**: `MainComponent::~MainComponent()` にて、`engine.fadeOutAndWait (400);` の直後・`engine.saveSettings();` の**前**に `limitTab.restoreForShutdown();` を呼び出すこと。
  - [ ] **P0-1 / C-3 (`src/MainComponent.cpp`)**:
    - トークン管理（`L.327-357` 付近）:
      1. `EEA_AUTOMATION_TOKEN` が空なら、まず `automationTokenFile`（`settings->getFile().getParentDirectory().getChildFile ("automation.token")`）が存在する場合その内容をトリムして読み込む。
      2. なお空なら後方互換移行として `settings->getValue ("automationToken")` を読み、それでも空なら `juce::Uuid().toDashedString()` を新規生成する。
      3. `settings->removeValue ("automationToken");`（`EasyEQAssistant.xml` への平文トークン保存を廃止）を呼んで `settings->saveIfNeeded();`。
      4. `automation.token` へ書き込み、`chmod 0600` を適用する。
      5. `EEA_AUTOMATION_RO_TOKEN` 環境変数が非空なら `automationServer.setReadOnlyToken (roToken);` を呼ぶ。
    - `handleAutomationCommand`:
      - `noise` コマンドで `action == "start"` のとき（`levelDb` 引数が**省略された場合も含む**）: `engine.getNoiseLevelDb()` が `AudioEngine::outputLevelLimitDb` (`-20.0f`) を超えている、または `AudioEngine::maxSafeNoiseLevelDbForCeiling (engine.getOutputCeilingDb())` を超えている場合は、開始せずに `makeError(...)` を返すこと。
      - `sweep` コマンドで `action == "start"` のとき: `engine.getNoiseLevelDb()` が `AudioEngine::outputLevelLimitDb` を超えている、または `engine.getOutputCeilingDb() - 3.5f` を超えている場合は、開始せずに `makeError(...)` を返すこと。
      - `state` コマンドの戻りオブジェクトに `"showUncorrectedRawPhase"` (`uiState.showUncorrectedRawPhase.load()`) を追加すること。
  - [ ] **P1-3 (`src/MainComponent.cpp`)**:
    - `#include "Core/DelayService.h"` を追加。
    - `handleAutomationCommand` の `delay` コマンドおよび `delayDetect`（`apply == true` 時）で、`eeq::core::DelayService::applyDelaySamples(...)` / `markPhaseMeasured(...)` を使うこと。
    - `resetDisplayedSessionData()` の遅延クリア部分でも `eeq::core::DelayService::clearDelay(...)` を使うこと。
  - [ ] **H-2 macOS メニューバー (`src/MainComponent.h`, `src/MainComponent.cpp`)**:
    - `MainComponent` に `private juce::MenuBarModel` を継承し、`getMenuBarNames()`, `getMenuForIndex(...)`, `menuItemSelected(...)` を実装する。
      - トップメニュー名: `{ juce::String (u8"表示") }`
      - インデックス 0 のメニューに項目 ID `1`: `juce::String (u8"完全な生位相（ループバック・マイク補正もバイパス）")`（`uiState.showUncorrectedRawPhase.load()` が `true` のときチェックマーク付き）。
      - `menuItemSelected (1, ...)` で `uiState.showUncorrectedRawPhase` を反転し、ユーザー設定キー `"showUncorrectedRawPhase"` へ保存（`saveIfNeeded()`）し、`menuItemsChanged()` を呼ぶ。
    - コンストラクタで設定 `"showUncorrectedRawPhase"`（既定 `false`）を `uiState.showUncorrectedRawPhase` に復元し、`#if JUCE_MAC` で `juce::MenuBarModel::setMacMainMenu (this);` を呼ぶ。
    - `~MainComponent()` の**先頭**（`automationServer.stop()` 等より前）で `#if JUCE_MAC` `juce::MenuBarModel::setMacMainMenu (nullptr);` `#endif` を呼び、ダングリングポインタを確実に防ぐ。
    - `resetDisplayedSessionData()` で `uiState.showUncorrectedRawPhase.store (false);` と `menuItemsChanged();`（および設定更新）を行う。
  - [ ] **M-2 (`src/MainComponent.h`, `src/MainComponent.cpp`)**:
    - `MainComponent` メンバに `eeq::mic::Status lastMicStatus { eeq::mic::Status::undetermined };` と `std::uint32_t lastMicPermissionCheckMs = 0;` を追加。
    - コンストラクタで `lastMicStatus = micStatus;` を初期化し、`mic::request` コールバック内でも `safeThis->lastMicStatus = granted ? eeq::mic::Status::granted : eeq::mic::Status::denied;` を更新する。
    - `timerCallback()` にて `lastMicStatus == eeq::mic::Status::denied` かつ `(nowMs - lastMicPermissionCheckMs) >= 2000u` のとき `eeq::mic::getStatus()` を確認し、`granted` に変化していたらログ出力し、`lastMicStatus = eeq::mic::Status::granted;` として `engine.reopenDevices(); applySplCalibrationForCurrentInputDevice();` を呼ぶ。
  - [ ] **軽微整理 (`src/MainComponent.cpp:1887-1889`)**:
    - `L` キー処理内の重複した `dynamic_cast<juce::TextEditor*> (focused) != nullptr` 判定を削除する。
  - [ ] **ドキュメント更新 (`ISSUE_ANALYSIS.md`, `.orchestra/status.md`)**:
    - `ISSUE_ANALYSIS.md`: `T020`〜`T025` で解消・実装した項目（`M-3/P0-4`, `C-2/P0-4`, `C-3/P0-1`, `H-1`, `H-2`, `H-4`, `M-1`, `M-2`, `M-4`, `H-3` 残点, `P1-3`, `P1-5`, `P1-6`）を「実装済み・解決済み項目」へ移し、未解決テーブル・サマリー表の数値・Phase アクションプランを最新化すること（件数整合に注意）。
    - `.orchestra/status.md`: Wave 4 タスク `T020`〜`T025` の完了状態を追記すること。
  - [ ] **ビルド＆テスト検証**:
    - `cmake --build build --target EasyEQTests` がエラーなく成功すること。
    - `./build/EasyEQTests --gtest_brief=1` で失敗 0 件（実機スキップ除く全テスト PASS）を確認すること。
    - `cmake --build build --target EasyEQAssistant`（ad-hoc `codesign` 含む）が終了コード 0 で成功すること。
  - [ ] `.orchestra/reports/T025-wave4-main-wiring-and-verify.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Main.cpp`
  - `src/MainComponent.h`
  - `src/MainComponent.cpp`
  - `CMakeLists.txt`
  - `ISSUE_ANALYSIS.md`
  - `.orchestra/status.md`
  - `.orchestra/reports/T025-wave4-main-wiring-and-verify.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Core/DelayService.h`, `src/Audio/AudioEngine.h`, `src/Automation/AutomationServer.h`, `src/UI/LimitTestTab.h`, `src/UI/UiContext.h`, `src/Core/MicPermission.h`
  - `.orchestra/reports/T020-wave4-safety-ceiling-audio.md` 〜 `.orchestra/reports/T024-wave4-design-doc-p1-6.md`
  - `.orchestra/templates/report.md`
- 制約:
  - `MainComponent` メンバの破棄順序および macOS メニューバー解放（`setMacMainMenu(nullptr)` を `~MainComponent()` の先頭に置く）を厳守すること。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T025-wave4-main-wiring-and-verify.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T025-wave4-main-wiring-and-verify.md` を作成して終了すること。
