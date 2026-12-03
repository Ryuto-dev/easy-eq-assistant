# 完了報告書: T023-wave4-automation-server-guards

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー）

## 1. 結果の要約と変更ファイル一覧
- 要約: `AutomationServer` にスライディングウィンドウ方式のレートリミット（既定 60 req/s、0 以下で無制限）と、読み取り専用トークンによるコマンドスコープ分離（`isReadOnlyCommand`）を実装した。認証→レートリミット→ハンドラ実行の順で判定し、既存のトークン無し運用との後方互換を維持している。`AutomationServerTests.cpp` に指定の 2 テストを追加した。
- 変更したファイル:
  - `src/Automation/AutomationServer.h`
  - `src/Automation/AutomationServer.cpp`
  - `tests/AutomationServerTests.cpp`
  - `.orchestra/reports/T023-wave4-automation-server-guards.md`

### 実装内容の詳細
- `void setRateLimitPerSecond(int) noexcept`: `std::atomic<int>` に保持（既定 60）。`dispatch()` で `limit > 0` のときだけ `std::deque<double>` + `std::mutex` のスライディングウィンドウ（直近 1000 ms、`juce::Time::getMillisecondCounterHiRes()`）で判定。超過時は `makeError(u8"レート制限を超えました")`。
- `void setReadOnlyToken(juce::String)`: `tokenMutex` 保護下で保持。`start()` のトークン設定も同 mutex で保護。
- `static bool isReadOnlyCommand(const juce::String&, const juce::var&)`: `ping/help/state/devices/frame/spl/log/snapshots/rta/align` を許可。`sweep` は `action` 空 or `status`、`mtw` は `enabled` 無し、`venue` は書き込み系プロパティ（`name, temperatureC, humidityPercent, subCrossoverHz, roomWidthM, roomDepthM, roomHeightM, systemName, micPointName, micPointDescription, x, y, z, systemX, systemY, systemZ`）が 1 つも無い場合のみ許可。それ以外・未知コマンドは `false`。
- `dispatch()` の認証: 両トークンが空ならトークン不要（後方互換）／`expectedToken` 一致で全許可／`readOnlyToken` 一致なら読み取り専用判定、書き込み系は `makeError(u8"読み取り専用トークンではこのコマンドを実行できません")`／不一致は `makeError(u8"token が違います")`。
- `start()` 時にレートリミット履歴をクリアし、再 start 後に古い履歴が残らないようにした。

### テストの設計メモ
- 既存テストは JUCE のメッセージループを回さないため、ハンドラを実際に実行すると `dispatch()` がタイムアウトまで待機する。新テストは認証・レートリミット判定のみを検証する目的で **ハンドラ未設定** でサーバを起動し、判定後すぐに「ハンドラが設定されていません」で返るようにして、決定的かつ高速にしている（読み取り許可は「認証エラーにならないこと」で確認）。

## 2. 実行したテスト・確認コマンドと結果抜粋
指示書 §3 の並列実行制約（他タスクと同一 `build/` を共有）により、**本タスクでは `cmake --build build` / `ctest` を実行していません**。ビルドとテスト実行は司令塔側での統合時に実施をお願いします。

実施した確認:
```text
- git diff による変更範囲の確認（編集許可 3 ファイル + 本報告書のみ）
- 既存 AutomationServerTests 5 件の互換性をコードレビューで確認
  * 両トークン空 → 従来通りトークン不要（RejectsInvalidJson / RejectsMissingCommand / StopReturnsQuickly に影響なし）
  * expectedToken のみ設定時の挙動は従来と等価（RejectsMismatchedToken）
- juce::JSON::parse(const String&) / juce::Time::getMillisecondCounterHiRes() の存在を同梱 JUCE で確認
```

## 3. 未解決事項・司令塔への判断依頼
- ビルド・テスト未実行（上記制約による）。統合時に以下で確認してください:
  `cmake --build build --target EasyEQTests && ctest --test-dir build --output-on-failure`
- 追加テスト `AutomationServer.RateLimitRejectsExcessiveRequests` / `AutomationServer.ReadOnlyTokenAllowsReadAndBlocksWrite` の合否確認。

verdict: accepted
