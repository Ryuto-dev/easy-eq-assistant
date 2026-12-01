# タスク指示書: T006-wave0-pa-safety

- 担当ワーカー: `implementer`
- 作業ディレクトリ / ブランチ: 現ワークスペース（`main`）
- 期限目安: 15分以内

## 1. 目的と完了条件

### 目的
ライブ PA 現場でのスピーカー破損・誤出力を防ぐため、ゼロトラスト監査で判明した **PA 安全の重大バグ（S-1〜S-5, S-8, および関連する安全ガード）** を修正し、単体テストを追加する。

### 修正要件（すべて必須）

1. **[S-1] `src/UI/LimitTestTab.cpp`（274–285, 358–375, 648–666 行付近）— 停止時の大音量サージ防止＆サーマル終了時復元漏れ修正**
   - `LimitTestTab::stopTest()` は `ctx.engine.stopExcitation()` 直後に `restoreCeilingAfterTest()` を呼んでおり、150ms フェードアウト中に天井解除＋テスト前レベル（例: `-15 dBFS`）へ即時戻って大音量バーストを起こす。
   - 修正:
     - `pendingCeilingRestore` フラグを `LimitTestTab` に持たせ、`stopTest()` 時には即時に `restoreCeilingAfterTest()` を呼ばず、`pendingCeilingRestore = true;` とする。
     - `LimitTestTab::timerTick()` 内で、`pendingCeilingRestore` が true かつ `! ctx.engine.isExcitationAudible()` かつ `ctx.engine.isExcitationIdle()`（フェードアウト完全終了後。`AudioEngine` に `isExcitationIdle()` メソッドを追加して `noiseState == NoiseState::idle` を返すこと）になったタイミングで初めて `restoreCeilingAfterTest()` を実行する。
     - もし `~LimitTestTab()` デストラクタで `pendingCeilingRestore` が残っていれば、念のため復元する。
     - サーマルテストの自然終了時（658–665 行付近）にも `stopTest(false)` を通すか、`pendingCeilingRestore = true;` と確実な復元を行うこと（現状の復元呼び忘れを解消）。

2. **[S-2] `src/UI/LimitTestTab.cpp`（265, 318–405, 458–522 行付近）— THD 測定の天井適用＆ステップ初回天井検証・入力上限**
   - `startThdTest()` でも必ず `readCeilingInput()` を検証し、`overrideCeilingForTest(*ceiling)` を呼ぶこと。さらに現在の `thdLevel` が `*ceiling - 3.5`（サイン波クレスト 3.01 dB 分の余裕）を超える場合は安全に `*ceiling - 3.5` へクランプ（または開始拒否してメッセージ表示）すること。THD 測定終了・自動停止時も `stopTest()` 経由で安全に遅延復元する。
   - `startStepTest()` でも、最初のステップを開始する前に `stepLevel <= *ceiling - excitationCrestDb` を確認し、超過していれば初期 `stepLevel` を `*ceiling - excitationCrestDb` へ下げる（下限 `-60 dBFS` を割るなら開始拒否）こと。
   - `stepEditor` は `[0.5, 6.0]` dB、`durationEditor` は `[10.0, 600.0]` 秒へクランプして検証すること。

3. **[S-3] `src/MainComponent.cpp` & `tools/eea_ctl.py` — 自動操作サーバの折衷安全化（読み取り既定 ON / 出力系ガード＆トークン保護、GitHub Issue #155 関連）**
   - 方針: AI からの状態確認（読み取り系）は引き続き既定 ON で利用可能にしつつ、出力・デバイス変更による事故を防ぐ。
   - `MainComponent.cpp` の `handleAutomationCommand`:
     - **本番モード中（`liveOverlay.isVisible()`）** は、`noise`（`start`）、`sweep`（`start`）、`channel`、`setDevices` を拒否しエラーを返すこと。
     - `noise` コマンド（583–612 行）: `action` を先に検証し、`levelDb` に `std::isfinite` チェックと安全な範囲クランプ（既定 `[-60.0f, -20.0f]`。`-20.0f` を超える値を指定された場合は拒否し「−20 dBFS 超は安全のためアプリ UI からの確認が必要です」とエラーを返すこと）。
     - `channel` コマンド: `routingMask` の負値や不正値を検証し、`ref` / `meas` に同じ物理チャンネルを指定された場合は拒否すること。
     - **トークン保護**: `eeq.log` へ `token=...` を平文出力する行（`MainComponent.cpp:282` 付近）を削除し、代わりに `~/Library/Application Support/EasyEQAssistant/automation.token`（またはアプリ設定ディレクトリ内の `automation.token`、POSIX では `chmod 0600`）へトークンのみを保存し、`eeq.log` にはポート番号とトークンファイルのパスのみ記録する。`tools/eea_ctl.py` もまず `automation.token` を読みに行くよう更新すること（後方互換として従来のログフォールバックも残してよいが新規ログには平文を出さない）。

4. **[S-4] `src/Audio/AudioEngine.{h,cpp}` & `src/MainComponent.cpp` — `emergencyStop()` のロックフリー即時実行・短フェード・状態機キャンセル**
   - `AudioEngine::emergencyStop() noexcept`（`AudioEngine.cpp:363-368`）から `eeq::log::write(...)` を削除し、最優先でロックフリーの停止要求（`stopExcitation()` + `measurement.stopMeasurement()`）と **緊急停止専用短フェード（例: 25 ms、`fadeOutSeconds` は通常停止 150ms、緊急停止は 25ms）** を実行する。ログ記録は呼び出し側（`MainComponent` 等）で停止実行**後**に行う。
   - `AudioEngine.cpp:792-853`: 構成切替フェード中（`switchPending == true`）に `stop` が来たとき、現在の包絡 `lastEnvelope` を `fadeStartEnvelope` へ再基準化して `position = 0` にリセットし、音量が上向きに不連続ジャンプしない（単調減少する）ことを保証する。
   - `AudioEngine::fadeOutAndWait()`（1105 行付近）: 既に `NoiseState::fadeOut` 中でも早期リターンせず `NoiseState::idle` まで待機するよう修正する。
   - `MainComponent` で `engine.emergencyStop()` を呼ぶ箇所では、`limitTab.stopTest(false)`（実行中なら）と `sweepSession.cancel()` 相当および `delayTab` のループバック測定停止も一斉にキャンセルすること（`DelayIrTab` に `cancelLoopback()` を追加してよい）。

5. **[S-5] `src/UI/ApplyValues.cpp`（279–283 行付近）— 「この系統を測る」ボタンの出力ルーティング同期**
   - `ApplySheetPage` の `selectButton.onClick` で `ctx.state.currentSystemName = sys().name;` だけでなく、対象系統の `outputChannel`（`0..63`）に基づき `ctx.engine.setOutputRoutingMask(1ull << ch)`（`ch < 64` ガード付き、ただし「全体(合成)」等で `outputChannel < 0` の場合は全出力または現行仕様に従う）を必ず同期すること。

6. **[S-8] `src/Audio/AudioEngine.{h,cpp}` — 64ch 超ガード・NaN 天井防止・起動時 `Ref == Meas` 防止**
   - `setOutputChannel`・コールバック内シフト（955 行付近）すべてに `ch >= 0 && ch < 64` ガードを入れる。
   - `setOutputCeilingDb` と `restoreSavedAssignment` で `std::isfinite` チェックと `[-60.0f, 0.0f]` クランプを行い、コールバック内でも `ceilingGain` の有限値・正値ガードを入れる。
   - `restoreSavedAssignment()` の末尾で、`Ref` が内部参照でなくかつ `Ref == Meas` になっていたら `Ref` を内部参照へフォールバックさせること。

7. **単体テスト追加（`tests/AudioTests.cpp`）**
   - `emergencyStop()` が構成切替フェード中でも単調減少して 50 ms 以内に `idle` になること。
   - `setOutputCeilingDb(NaN)` が無効化されず安全にクランプされること。
   - `setOutputChannel(64)` 等の 64ch 以上指定で UB や ch0 漏洩が起きないこと。

### 完了条件
- [ ] 要件 1〜7 がすべて実装されていること
- [ ] `cmake --build build --target EasyEQTests` と `cmake --build build --target EasyEQAssistant` がエラーなく成功すること
- [ ] `./build/EasyEQTests --gtest_brief=1` がすべて PASS すること（実機スキップ 3 件除く）
- [ ] `.orchestra/reports/T006-wave0-pa-safety.md` に完了報告が書かれていること

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `src/UI/LimitTestTab.h`
  - `src/UI/LimitTestTab.cpp`
  - `src/UI/ApplyValues.cpp`
  - `src/UI/DelayIrTab.h`（`cancelLoopback()` 宣言のみ）
  - `src/UI/DelayIrTab.cpp`（`cancelLoopback()` 実装と 64ch ガードのみ）
  - `src/MainComponent.cpp`（自動操作ガード・トークンファイル化・緊急停止連動のみ）
  - `tools/eea_ctl.py`（トークンファイル読取対応）
  - `tests/AudioTests.cpp`
  - `.orchestra/reports/T006-wave0-pa-safety.md`
- **編集禁止**:
  - 上記以外のすべてのファイル（`src/DSP/*` 等は触らないこと）

## 3. 制約
- 非 ASCII 文字列には必ず `u8` プレフィックスを付けること。
- オーディオスレッド内にロック・確保・I/O を入れないこと。
