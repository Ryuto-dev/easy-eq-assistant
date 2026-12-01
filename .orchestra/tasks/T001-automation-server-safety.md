# タスク指示書: T001-automation-server-safety

- 担当ワーカー: `implementer`
- 作業ディレクトリ / ブランチ: 現ワークスペース（`main`、フェーズ1初回検証タスク）
- 期限目安: 10分以内

## 1. 目的と完了条件

### 目的
`src/Automation/AutomationServer.{h,cpp}` の終了時安全性（Use-After-Free 防止・停止時の即時終了）と異常入力耐性を改善し、単体テストを追加する。

### 修正要件
1. **Use-After-Free の防止**:
   - `dispatch()` 内で `juce::MessageManager::callAsync` に生ポインタ `this` を渡している箇所を改善する。
   - `std::shared_ptr<std::atomic<bool>> alive`（または同等の寿命共有トークン）と、ハンドラの安全な保持（または `alive` チェック）を導入し、`stop()` / デストラクタ実行後に `callAsync` のラムダが発火しても破棄済みオブジェクトや `handler` に絶対にアクセスしないこと。
2. **停止時の即時終了**:
   - `dispatch()` の `job->done.wait(10000)` は 10 秒間ブロックするため、`stop()` 時に `stopThread(2000)` がタイムアウトし得る。
   - `running` / `threadShouldExit()` を短い間隔（例: 50〜100 ms 刻み、または停止通知イベント）で確認しながら合計タイムアウト（10 秒）を待つようにし、`stop()` が呼ばれたら 500 ms 以内に `dispatch()` およびサーバスレッドが抜けること。
   - `stop()` 完了時に `port.store(0, std::memory_order_relaxed)` にリセットすること（再 `start()` 時の整合性維持）。
3. **クライアント受信バッファの上限ガード**:
   - `handleClient()` で改行なしの巨大データが送られ続けた場合にメモリが無制限に増えないよう、バッファ長の上限（例: 1 MiB）を設け、超過時はエラーまたは切断して終了すること。
4. **単体テストの追加**:
   - `tests/AutomationServerTests.cpp` を新規作成し、`CMakeLists.txt` の `EasyEQTests` に `src/Automation/AutomationServer.cpp` と `tests/AutomationServerTests.cpp` を追加する。
   - 少なくとも以下のケースを検証すること:
     - `start(0, ...)` で空きポートが割り当てられ、`isRunning()` が true、`stop()` で `isRunning()` が false・`getPort() == 0` になること。
     - 認証トークン不一致、不正な JSON、`cmd` 欠落に対して `{"ok":false,"error":...}` が返ること（これらはメッセージスレッドを待たずに返るため、ヘッドレスの GoogleTest 環境でも確実に検証可能）。
     - **停止時即時終了の検証**: メッセージループが回っていない状態で有効なコマンド（例: `{"cmd":"ping"}\n`）を送信した直後に `server.stop()` を呼び出しても、1 秒以内にクリーンに停止しクラッシュ・ハングしないこと。

### 完了条件
- [ ] 上記修正要件 1〜4 がすべて実装されていること
- [ ] `cmake --build build --target EasyEQTests` が警告・エラーなく成功すること
- [ ] `./build/EasyEQTests --gtest_brief=1`（または `ctest --test-dir build --output-on-failure`）で新規テストを含め既存テストがすべて PASS すること（実機スキップ 3 件は除く）
- [ ] `.orchestra/reports/T001-automation-server-safety.md` に完了報告が書かれていること

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/Automation/AutomationServer.h`
  - `src/Automation/AutomationServer.cpp`
  - `tests/AutomationServerTests.cpp`（新規作成）
  - `CMakeLists.txt`（`EasyEQTests` へのソース追加のみ）
  - `.orchestra/reports/T001-automation-server-safety.md`（完了報告）
- **編集禁止**:
  - 上記以外のすべてのファイル（`MainComponent.cpp`、他の DSP/UI ファイル、`.orchestra/status.md` 等）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Automation/AutomationServer.h`
  - `src/Automation/AutomationServer.cpp`
  - `CMakeLists.txt`（240〜299 行目付近）
  - `tests/AudioTests.cpp`（`juce::ScopedJuceInitialiser_GUI` の使用例）
- 制約:
  - 既存の公開 API シグネチャ（`start`, `stop`, `isRunning`, `getPort`, `Handler`）は互換性を維持すること。
  - 非 ASCII 文字列リテラルには必ず `u8` プレフィックスを付けること。
  - `JuceHeader.h` は使わず `Core/JuceModules.h` を使うこと。
  - 外部ライブラリや新しい依存の追加は禁止。

## 4. 詰まったときの扱い
- 仕様やビルド環境に不明点があって進めない場合は、推測で範囲外を触らず、状態を `blocked` として `.orchestra/reports/T001-automation-server-safety.md` に報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/templates/report.md` 準拠で `.orchestra/reports/T001-automation-server-safety.md` を作成して終了すること。
