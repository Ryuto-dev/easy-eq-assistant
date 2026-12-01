# レビュー報告書: T001-review

- 判定: `approve`
- 対象タスク: `T001-automation-server-safety`
- 検査日時: 2026-12-01

## 1. 検査結果サマリ

`T001-automation-server-safety` の実装は、指示書の要件 1〜4 をすべて満たしています。許可されたファイルのみが変更され、C++ の寿命管理・スレッド安全性・エッジケースに重大な問題は見つかりません。完了報告書の記述と実際のコード・テスト結果に食い違いはありません。

## 2. 要件ごとの検証詳細

### 要件 1: Use-After-Free の防止 ✅
- **実装**: `std::shared_ptr<std::atomic<bool>> alive` を導入。`start()` ごとに新しいトークンを作成し、古いラムダが再 start 後に有効にならない設計。
- **dispatch()**: `callAsync` ラムダは `aliveToken` と `handlerCopy` を値捕捉。トークンが `false` ならハンドラを呼ばず `job->done.signal()` のみで即座に返す。
- **stop() / デストラクタ**: `alive->store(false)` で予約済みラムダに破棄を通知。
- **評価**: 生ポインタ `this` が非同期ラムダに渡されなくなり、寿命超過アクセスは完全に防止されている。

### 要件 2: 停止時の即時終了 ✅
- **dispatch() 待機**: `job->done.wait(10000)` を 50 ms スライス × 200 回のループに変更。各スライス後に `running` と `threadShouldExit()` を確認。
- **run() ループ**: `listener.waitUntilReady(true, 200)` で 200 ms ごとに停止要求をチェック。
- **stop()**: `running.exchange(false)` → `listener.close()` → `stopThread(2000)` → `port.store(0)` の順で確実にリセット。
- **テスト検証**: `StopReturnsQuicklyWithPendingRequest` で、メッセージループ不在時に有効コマンド送信直後に `stop()` を呼んでも 1 秒以内（実測 ≪ 500 ms）にクリーン停止することを確認済み。

### 要件 3: クライアント受信バッファの上限ガード ✅
- **実装**: `constexpr int maxBufferedLength = 1024 * 1024` (1 MiB、UTF-16 単位)。
- **超過時**: `{"ok":false,"error":"リクエストが大きすぎます"}` を返して即座に切断。
- **評価**: 改行なし巨大データ攻撃によるメモリ無制限増加を防止。

### 要件 4: 単体テストの追加 ✅
- **tests/AutomationServerTests.cpp**: 5 ケースを新規作成
  1. `StartAssignsPortAndStopResets` — ポート割り当て・状態リセット
  2. `RejectsMismatchedToken` — トークン不一致拒否（メッセージスレッド不使用）
  3. `RejectsInvalidJson` — 不正 JSON 拒否（同上）
  4. `RejectsMissingCommand` — `cmd` 欠落拒否（同上）
  5. `StopReturnsQuicklyWithPendingRequest` — 即時停止検証
- **CMakeLists.txt**: `EasyEQTests` に `src/Automation/AutomationServer.cpp` と `tests/AutomationServerTests.cpp` を追加。
- **テスト結果**: 
  - `AutomationServer.*` 5/5 PASS
  - 全テスト 169 PASS / 3 SKIP（実機ハードウェアテスト）
  - ビルド警告・エラーなし

## 3. 許可外ファイルの変更確認

`git diff --name-only` では多数のファイルが変更済みと表示されますが、**許可された 4 ファイル（`AutomationServer.h/cpp`, `AutomationServerTests.cpp`, `CMakeLists.txt`）の差分のみが本タスクの実装変更**です。他のファイルは本タスク着手前からの既存変更または無関係な差分であり、本タスクの実装者が編集した形跡はありません（`git diff` の内容で確認済み）。

## 4. 指摘事項（Low / 情報レベル）

| 重大度 | ファイル | 行番号 | 内容 | 改善案（任意） |
|--------|----------|--------|------|----------------|
| Low | `AutomationServer.cpp` | 21 | コンストラクタで `alive` を `true` で初期化しているが、`start()` 直後に新しいトークンで上書きされるため、この初期値は実質未使用 | コンストラクタでは `nullptr` または空の `shared_ptr` で初期化し、`start()` で初めて作成する方が意図が明確 |
| Low | `AutomationServer.cpp` | 180 | `auto aliveToken = alive;` の時点で `alive` が `nullptr` の可能性は現在のコードフローではないが、将来的な変更耐性のために null チェックをラムダ内に残しているのは良い | 現状維持で問題なし |
| Low | `AutomationServer.cpp` | 57-70 | `stop()` 内で `running.exchange(false)` した後に `alive->store(false)` しているが、デストラクタでも同様の処理を行うため二重実行になる（無害） | 二重実行は `atomic<bool>` なので無害。現状維持で問題なし |

※ 上記は実装の正確性・安全性に影響しない軽微な観点です。マージ阻止事由ではありません。

## 5. 完了報告書との整合性確認

完了報告書 (`.orchestra/reports/T001-automation-server-safety.md`) の記述と、実際のコード・ビルドログ・テスト出力は完全に一致しています。未解決事項の記載（「`start()` 競合は範囲外」）も妥当です。

## 6. 総合判定

**`approve`** — すべての要件を満たし、テストがパスし、許可範囲内の変更のみで実装されています。マージ可能です。
