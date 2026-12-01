# 完了報告書: T001-automation-server-safety

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（現ワークスペース）

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）: `AutomationServer` の `callAsync` から生 `this` を排除し、寿命トークン（`shared_ptr<atomic<bool>>`）とハンドラのコピーで Use-After-Free を防止した。`dispatch()` の待機を 50 ms 刻みに分割して `stop()` 時に 500 ms 以内に抜けるようにし、`stop()` で `port` を 0 にリセット。受信バッファに 1 MiB 上限を追加し、新規 GoogleTest を追加した。
- 変更したファイル:
  - `src/Automation/AutomationServer.h`
  - `src/Automation/AutomationServer.cpp`
  - `tests/AutomationServerTests.cpp`（新規）
  - `CMakeLists.txt`（`EasyEQTests` へ `src/Automation/AutomationServer.cpp` と `tests/AutomationServerTests.cpp` を追加）

### 実装内容の詳細
1. **Use-After-Free の防止**:
   - メンバ `std::shared_ptr<std::atomic<bool>> alive` を追加。`start()` のたびに新規トークンへ差し替え、`stop()` / デストラクタで `false` にする。
   - `dispatch()` の `callAsync` ラムダは `this` ではなく `aliveToken`（寿命トークン）と `handlerCopy`（`std::function` のコピー）を値で捕捉。トークンが `false` ならハンドラを呼ばずに `job->done.signal()` だけ行う。
2. **停止時の即時終了**:
   - `job->done.wait(10000)` を 50 ms スライスで待つループに変更。各スライス後に `running` / `threadShouldExit()` を確認し、`stop()` から 500 ms 以内に `dispatch()` とサーバスレッドが抜ける。
   - `stop()` 完了時に `port.store(0, std::memory_order_relaxed)` でリセット。
3. **クライアント受信バッファの上限ガード**:
   - `handleClient()` でバッファ長が 1 MiB を超えたら `{"ok":false,"error":"リクエストが大きすぎます"}` を返して切断。
4. **単体テストの追加**:
   - `tests/AutomationServerTests.cpp` に 5 ケース（start/stop とポートリセット、トークン不一致、不正 JSON、`cmd` 欠落、有効コマンド送信直後の即時 stop）を追加。

## 2. 実行したテスト・確認コマンドと結果抜粋
（本セッションで再検証した結果。対象 3 ファイルを touch して強制再コンパイルし、警告・エラーの出力なしを確認）
```text
$ cmake --build build --target EasyEQTests
[0/2] Re-checking globbed directories...
ninja: no work to do.
（touch 後の再コンパイルでも grep -Ei 'warning|error' で 0 件 = 警告・エラーなしを確認）

$ ./build/EasyEQTests --gtest_filter='AutomationServer.*' --gtest_brief=1
[==========] 5 tests from 1 test suite ran. (165 ms total)
[  PASSED  ] 5 tests.

$ ./build/EasyEQTests --gtest_brief=1
[==========] 172 tests from 31 test suites ran. (17188 ms total)
[  PASSED  ] 169 tests.
[  SKIPPED ] 3 tests.
（スキップ 3 件は実機ハードウェアテスト: DeviceSwitchHardwareTests 1 件 / LoudspeakerMeasurementHardwareTests 2 件）

$ ctest --test-dir build --output-on-failure
100% tests passed out of 172
Total Test time (real) =  24.66 sec
The following tests did not run:
	102 - DeviceSwitchHardware.RapidInputOutputSwitchingDoesNotCrash (Skipped)
	141 - LoudspeakerMeasurementHardware.SpeakerToMicTransferFunction (Skipped)
	142 - LoudspeakerMeasurementHardware.LongSessionCoherenceStaysUp (Skipped)
```

## 3. 未解決事項・司令塔への判断依頼
- なし。
- 補足 1: 本タスクの実装（修正要件 1〜4・CMake 追加）は本セッション開始時にワークツリーへ反映済みだったため、今回実施したのはコード要件との突き合わせ検証、強制再コンパイルによる警告確認、全テスト実行、報告書更新である。差分は `src/Automation/AutomationServer.{h,cpp}`、`tests/AutomationServerTests.cpp`（新規）、`CMakeLists.txt` の当該 2 行のみで、編集許可範囲に一致する。
- 補足 2: `start()` 実行中（`running == false` 直後）に別スレッドから `stop()`/`start()` が競合するケースは指示書の範囲外として追加の排他制御は入れていません（通常のアプリ利用フローでは発生しません）。必要なら別タスクで `CriticalSection` 等の追加を検討してください。
