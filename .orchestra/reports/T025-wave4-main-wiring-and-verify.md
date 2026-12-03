# 完了報告書: T025-wave4-main-wiring-and-verify

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー）

## 1. 結果の要約と変更ファイル一覧

- 要約（1〜3行）:
  - Wave 4 の各モジュールを `MainComponent` / `CMakeLists.txt` へ結線し、`M-3/P0-4`（終了時天井復元）、`P0-1/C-3`（トークン整理・自動化開始時検証）、`M-2`（マイク許可復帰）、`H-2`（macOS メニューバー）、`P1-3`（DelayService 経由化）を実装した。
  - `EasyEQTests` は 240 件中 237 PASS / 3 SKIP（実機スキップ）・失敗 0、`EasyEQAssistant`（ad-hoc codesign 含む）も終了コード 0 で成功した。
  - `ISSUE_ANALYSIS.md` と `.orchestra/status.md` を Wave 4 の完了内容に合わせて最新化した。

- 変更したファイル:
  - `src/MainComponent.h`
  - `src/MainComponent.cpp`
  - `CMakeLists.txt`
  - `ISSUE_ANALYSIS.md`
  - `.orchestra/status.md`
  - `.orchestra/reports/T025-wave4-main-wiring-and-verify.md`

### 実装内容の詳細

- **CMakeLists.txt**: `EasyEQAssistant` の `target_sources` に `src/Core/DelayService.h` を追加。
- **M-3 / P0-4**: `~MainComponent()` の `engine.fadeOutAndWait (400);` 直後・`engine.saveSettings();` の前に `limitTab.restoreForShutdown();` を追加。
- **P0-1 / C-3（トークン管理）**: 決定順を「`EEA_AUTOMATION_TOKEN` → `automation.token`（存在すれば trim して読込）→ 旧設定 `automationToken`（後方互換）→ `Uuid` 新規生成」に変更。`settings->removeValue ("automationToken"); settings->saveIfNeeded();` で XML への平文保存を廃止し、`automation.token` へ書き込んで `chmod 0600`。`EEA_AUTOMATION_RO_TOKEN` が非空なら `automationServer.setReadOnlyToken()` を呼ぶ。
- **P0-1 / C-3（開始時検証）**:
  - `noise` の `action == "start"` で、`levelDb` 省略時も含めて現在の `engine.getNoiseLevelDb()` が `outputLevelLimitDb` または `maxSafeNoiseLevelDbForCeiling (engine.getOutputCeilingDb())` を超えていれば `makeError` を返して開始しない。
  - `sweep` の `action == "start"` で、現在の出力レベルが `outputLevelLimitDb` または `engine.getOutputCeilingDb() - 3.5f` を超えていれば `makeError` を返して開始しない。
  - `state` の戻りに `"showUncorrectedRawPhase"` を追加。
- **P1-3**: `#include "Core/DelayService.h"` を追加。`delay` は `DelayService::applyDelaySamples()`（`appliedDelaySamples` と `measurement` を対象）、`delayDetect` の `apply == true` は `applyDelaySamples()` + `markPhaseMeasured()` を使用。`resetDisplayedSessionData()` の遅延クリアは `DelayService::clearDelay()` に置換。
- **H-2（macOS メニューバー）**: `MainComponent` に `private juce::MenuBarModel` を追加し、`getMenuBarNames()`（`u8"表示"`）、`getMenuForIndex()`（項目 ID 1・チェックマーク付き）、`menuItemSelected()`（`showUncorrectedRawPhase` 反転・設定保存・`menuItemsChanged()`）を実装。コンストラクタで設定 `"showUncorrectedRawPhase"`（既定 false）を復元し、`#if JUCE_MAC` で `setMacMainMenu (this)`。デストラクタ先頭で `setMacMainMenu (nullptr)`。セッションリセット時も false へ戻して設定保存 + `menuItemsChanged()`。
- **M-2**: `lastMicStatus` / `lastMicPermissionCheckMs` を追加。コンストラクタで初期化、`mic::request` コールバックでも更新。`timerCallback()` で拒否状態のまま 2 秒間隔に `eeq::mic::getStatus()` を確認し、`granted` へ変化したらログ出力・`engine.reopenDevices()`・`applySplCalibrationForCurrentInputDevice()` を実行。
- **軽微整理**: `L` キー処理内の重複した `dynamic_cast<juce::TextEditor*>` 判定を削除。
- **ドキュメント**: `ISSUE_ANALYSIS.md` に Wave 4 の解決済み 13 項目（`M-3/P0-4`, `C-2/P0-4`, `C-3/P0-1`, `H-1`, `H-2`, `H-4`, `M-1`, `M-2`, `M-4`, `H-3` 残点, `P1-3`, `P1-5`, `P1-6`）を追加し、未解決テーブル・件数サマリー（解決済み累計 32 = 8 + 11 + 13）・総合判定・Phase アクションプランを最新化。`.orchestra/status.md` に Wave 4（T020〜T025）の完了表を追記。

## 2. 実行したテスト・確認コマンドと結果抜粋

```text
$ cmake --build build --target EasyEQTests
BUILD_EXIT=0
（インクリメンタルビルド成功・エラーなし）

$ ./build/EasyEQTests --gtest_brief=1
[==========] 240 tests from 38 test suites ran. (22429 ms total)
[  PASSED  ] 237 tests.
[  SKIPPED ] 3 tests.
TEST_EXIT=0
（スキップは実機デバイス必須の Hardware テスト 3 件。失敗 0）

$ cmake --build build --target EasyEQAssistant
EXIT=0
[9/10] Linking CXX executable EasyEQAssistant_artefacts/Release/EasyEQAssistant.app/Contents/MacOS/EasyEQAssistant
（POST_BUILD の ad-hoc codesign も成功。codesign -dv で Identifier=com.ryuto.easyeqassistant / universal を確認）

$ codesign -dv build/EasyEQAssistant_artefacts/Release/EasyEQAssistant.app
Executable=.../EasyEQAssistant
Identifier=com.ryuto.easyeqassistant
Format=app bundle with Mach-O universal (x86_64 arm64)
```

補足: 初回の `EasyEQAssistant` ビルドで `eeq::core::DelayTargets` の名前空間誤り（正しくは `eeq::core::DelayService::DelayTargets`）を検出したため修正し、再ビルドで終了コード 0 を確認済み。

## 3. 未解決事項・司令塔への判断依頼

- なし。
- 補足: macOS メニューバーの表示・操作は自動テスト対象外のため、実機での目視確認は未実施（ビルド・リンクおよび API 結線は確認済み）。
- 補足: `tests/` と `src/UI` の Wave 4 変更は T020〜T024 側ですでにビルド済みでした。本タスクの変更は `MainComponent` / `CMakeLists.txt` / ドキュメントのみで、テストターゲットには影響しません。

verdict: accepted
