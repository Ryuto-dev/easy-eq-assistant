# タスク指示書: T023-wave4-automation-server-guards

- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `P0-1` (`C-3` 自動化サーバのレートリミット・スコープ制限)

## 1. 目的と完了条件
- 目的:
  - `AutomationServer` に 1 秒あたりのレートリミットと、読み取り専用トークン／書き込みコマンドのスコープ分離機能を追加し、単体テストで検証する。
- 完了条件:
  - [ ] `src/Automation/AutomationServer.h` / `src/Automation/AutomationServer.cpp` に以下を実装すること:
    1. **レートリミット**:
       - `void setRateLimitPerSecond(int maxRequestsPerSec) noexcept;`（既定値 `60`、`0` 以下なら無制限）。
       - `dispatch()` 内で JSON パースおよび認証確認後（`MessageManager::callAsync` 発行前）にスライディングウィンドウ（直近 1000 ms、例: `juce::Time::getMillisecondCounterHiRes()` または `std::chrono::steady_clock` と `std::deque`、mutex で保護）で判定し、上限超過時は `makeError(u8"レート制限を超えました")` を返す。
    2. **読み取り専用トークンとスコープ判定**:
       - `void setReadOnlyToken(juce::String token);`
       - `static bool isReadOnlyCommand(const juce::String& command, const juce::var& request);`
         - 読み取り専用として許可（`true`）: `ping`, `help`, `state`, `devices`, `frame`, `spl`, `log`, `snapshots`, `rta`, `align`、`sweep`（`action` が空または `"status"` の場合）、`mtw`（`"enabled"` プロパティが無い場合）、`venue`（書込系プロパティ `name`, `temperatureC`, `humidityPercent`, `subCrossoverHz`, `roomWidthM`, `roomDepthM`, `roomHeightM`, `systemName`, `micPointName`, `micPointDescription`, `x`, `y`, `z`, `systemX`, `systemY`, `systemZ` が 1 つも無い場合）。
         - 上記以外のコマンド（`noise`, `channel`, `setDevices`, `measurement`, `delay`, `delayDetect`, `temperature`, `report`, `ui`, `snapshotSave`, `snapshotDelete`, `systemAdd`, 書込系 `venue`/`sweep`/`mtw`）および未知コマンドは `false`。
       - `dispatch()` 認証ロジック:
         - `expectedToken` と `readOnlyToken` が両方空なら従来通りトークン不要（後方互換）。
         - リクエストの `token` が `expectedToken`（非空時）と一致すれば全コマンド許可。
         - そうでなく、`readOnlyToken`（非空時）と一致する場合: `isReadOnlyCommand(command, parsed)` が `true` なら許可、`false` なら `makeError(u8"読み取り専用トークンではこのコマンドを実行できません")` を返す。
         - どちらにも一致しなければ `makeError(u8"token が違います")` を返す。
  - [ ] `tests/AutomationServerTests.cpp` に以下のテスト 2 件を追加すること:
    - `AutomationServer.RateLimitRejectsExcessiveRequests`
    - `AutomationServer.ReadOnlyTokenAllowsReadAndBlocksWrite`
  - [ ] `.orchestra/reports/T023-wave4-automation-server-guards.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Automation/AutomationServer.h`
  - `src/Automation/AutomationServer.cpp`
  - `tests/AutomationServerTests.cpp`
  - `.orchestra/reports/T023-wave4-automation-server-guards.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`MainComponent.cpp` 側の残余ガード・トークンファイル移行は T025 で実施）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/MainComponent.cpp:369-1361`（`handleAutomationCommand` の各コマンド仕様確認用・読み取りのみ）
  - `ISSUE_ANALYSIS.md` (`P0-1`, `C-3`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクと同一 `build/` の衝突を避けるため、**このタスク内では `cmake --build build` や `ctest` を実行しないこと**。
  - 既存の `AutomationServerTests.cpp` の全テストが引き続きパスする互換性を保つこと。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T023-wave4-automation-server-guards.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T023-wave4-automation-server-guards.md` を作成して終了すること。
