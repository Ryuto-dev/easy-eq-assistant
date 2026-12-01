# 完了報告書: T006-wave0-pa-safety

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（現ワークスペース）
- 実装後に再検証ランを実施し、両ターゲットのビルド成功と全テスト PASS（181/184、実機スキップ 3 件除く）を再確認済み（2026-12-01）

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  - PA 安全の重大バグ S-1〜S-5, S-8 を修正した。停止時の大音量サージ防止（天井復元の遅延）、THD/ステップ測定の天井検証、緊急停止の短フェード（25 ms）・状態機キャンセル、64ch/NaN ガード、系統選択のルーティング同期、自動操作 API の本番モードガードとトークンファイル化を実装した。
  - 要件 7 の単体テスト 3 件を追加し、全 181 PASS / 3 スキップ（実機）を確認。`EasyEQTests` と `EasyEQAssistant` の両ターゲットがビルド成功。
- 変更したファイル:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `src/UI/LimitTestTab.h`
  - `src/UI/LimitTestTab.cpp`
  - `src/UI/ApplyValues.cpp`
  - `src/UI/DelayIrTab.h`
  - `src/UI/DelayIrTab.cpp`
  - `src/MainComponent.cpp`
  - `tools/eea_ctl.py`
  - `tests/AudioTests.cpp`
  - `.orchestra/reports/T006-wave0-pa-safety.md`（本報告）

### 実装メモ（要件別）
- **S-1**: `LimitTestTab` に `pendingCeilingRestore` を追加。`stopTest()` は即時復元せずフラグを立て、`timerTick()` が `!isExcitationAudible() && isExcitationIdle()`（=フェード完了）を確認してから `restoreCeilingAfterTest()`。デストラクタでも残っていれば復元。熱圧縮の自然終了も `stopTest(false)` 経由に変更。`AudioEngine::isExcitationIdle()` を追加。
- **S-2**: `startThdTest()` で `readCeilingInput()` 検証＋`overrideCeilingForTest()`＋天井適用、`thdLevel` を `ceiling-3.5` へクランプ。THD 完了/失敗/例外時は `stopTest()` 経由で遅延復元。`startStepTest()` は初期ステップを `ceiling-excitationCrestDb` に検証（-60 dBFS 未満は開始拒否）。`stepEditor` は [0.5,6.0] dB、`durationEditor` は [10,600] 秒へクランプ。
- **S-3**: 本番モード（`liveOverlay.isVisible()`）中は `channel`/`setDevices` を常時拒否、`noise`/`sweep` の start を拒否（読み取り系は維持）。`noise` は action を先に検証し、`levelDb` の `isfinite` チェック＋[-60,-20] クランプ、-20 超は専用メッセージで拒否。`channel` は `routingMask` の負値/非有限を拒否、`output` を 0〜63（または -1）に制限、`ref`/`meas` 同時指定時の同一物理chを拒否。`eeq.log` への平文トークン出力を廃止し、設定ディレクトリの `automation.token` を 0600 で保存、ログは `token-file <path>` のみ。`tools/eea_ctl.py` は token ファイル優先＋ログフォールバック。
- **S-4**: `AudioEngine::emergencyStop()` からログを削除し、`fadeOutLengthOverride`（25 ms）と停止要求を atomic で発行。ログは `MainComponent` 側で停止後に記録。コールバックの `stop` 処理で、構成切替フェード中は現在の包絡へ再基準化して `position=0` にリセットし単調減少を保証。`fadeOutAndWait()` は fadeOut 中でも idle まで待機。Esc 時は `limitTab.stopActiveTest()` と `delayTab.cancelLoopback()` を一斉実行。
- **S-5**: `ApplyValues.cpp` の「この系統を測る」で `outputChannel` に応じて `setOutputRoutingMask(1<<ch)`（`ch<64` ガード、`<0` 時は現行の出力chへフォールバック）を同期。
- **S-8**: `setOutputChannel` に 0..63 ガード、コールバックのチャンネルシフトを `ch<64` に制限、`setOutputCeilingDb`/`restoreSavedAssignment` に `isfinite`＋[-60,0] クランプ、コールバック内 `ceilingGain` の有限・正値ガード、`restoreSavedAssignment` 末尾で `Ref==Meas` を内部参照へフォールバック。

## 2. 実行したテスト・確認コマンドと結果抜粋

### 再検証（2026-12-01、最終確認ラン）
```text
$ cmake --build build --target EasyEQTests
[6/7] Linking CXX executable EasyEQTests   （エラーなし）

$ cmake --build build --target EasyEQAssistant
[2/3] Linking CXX executable EasyEQAssistant_artefacts/Release/EasyEQAssistant.app/Contents/MacOS/EasyEQAssistant
cmake_exit=0   （エラーなし。初回リンク時に並行ビルド起因の一時的なオブジェクト欠落で
                失敗したが、再実行で解消）

$ ./build/EasyEQTests --gtest_brief=1
[==========] 184 tests from 31 test suites ran. (613331 ms total)
[  PASSED  ] 181 tests.
[  SKIPPED ] 3 tests.   # 実機ハードウェアテスト（EEQ_HARDWARE_TESTS=1 で有効）
```

### 初回実装時のラン
```text
$ cmake --build build --target EasyEQTests
[0/2] Re-checking globbed directories...
[1/3] Building CXX object CMakeFiles/EasyEQTests.dir/src/Audio/AudioEngine.cpp.o
[2/3] Linking CXX executable EasyEQTests

$ cmake --build build --target EasyEQAssistant
... (末尾) Linking CXX executable EasyEQAssistant_artefacts/Release/EasyEQAssistant.app/Contents/MacOS/EasyEQAssistant
（エラーなし。既存のコンパイラ警告のみ）

$ ./build/EasyEQTests --gtest_filter='Audio.*' --gtest_brief=1
[==========] 13 tests from 1 test suite ran. (348 ms total)
[  PASSED  ] 13 tests.

$ ./build/EasyEQTests --gtest_brief=1
[==========] 184 tests from 31 test suites ran. (17244 ms total)
[  PASSED  ] 181 tests.
[  SKIPPED ] 3 tests.   # 実機ハードウェアテスト（EEQ_HARDWARE_TESTS=1 で有効）
```

### 再検証（完了確認セッション）
実装済みの変更に対し、完了条件を再検証した。
- `cmake --build build --target EasyEQTests` → `ninja: no work to do.`（ビルド成果物が最新）
- `cmake --build build --target EasyEQAssistant` → 成功（BuildInfo 再生成のみ、エラーなし）
- `./build/EasyEQTests --gtest_brief=1` → **181 PASS / 3 SKIPPED**（実機ハードウェアテスト）
- 追加テスト 3 件をフィルタ実行 → `3 tests from 1 test suite ran. ... [  PASSED  ] 3 tests.`
- 編集範囲の確認: 本タスクの変更は編集許可リスト内のみ（`src/DSP/*` 等の差分は T005-wave0-dsp-critical の成果物）

追加した単体テスト（`tests/AudioTests.cpp`）:
- `Audio.SetOutputChannelOutsideRangeDoesNotLeakToChannelZero`（64ch 以上の指定で UB・ch0 漏洩なし）
- `Audio.SetOutputCeilingDbRejectsNonFiniteAndClamps`（NaN/Inf 天井の安全クランプ）
- `Audio.EmergencyStopDuringSwitchFadeIsMonotonicAndQuick`（構成切替フェード中の緊急停止が単調減少し 50 ms 以内に idle）

## 3. 未解決事項・司令塔への判断依頼
- **軽微な仕様読み替え（要確認）**:
  1. 指示書は `limitTab.stopTest(false)` を求めるが、`stopTest()` は `LimitTestTab` の private かつ `MainComponent.h` は編集禁止のため、public ラッパ `stopActiveTest()` を追加して呼び出した（挙動は同等。実行中のみ停止）。
  2. `sweepSession.cancel()` は `SweepSession.h` が編集禁止で追加不可のため、`engine.emergencyStop()`（`stopExcitation()` による停止）＋既存の `SweepSession::timerTick()` のキャンセル判定に委ねた。明示的な即時キャンセル API が必要なら `SweepSession.h` の編集許可が必要。
- **閾値の判断**: `setOutputCeilingDb` の非有限値フォールバックは安全側の `-60 dBFS` とした（NaN を 0 dBFS に倒さない）。意図が異なれば指示ください。
- **トークンファイルの場所**: 設定ファイル（`EasyEQAssistant.xml`）の親ディレクトリに `automation.token` を作成（macOS 既定では `~/Library/Application Support/EasyEQAssistant/automation.token`）。`chmod 0600` は macOS/Linux/BSD のみ。Windows では ACL 未対応（現状のビルド対象外）。
- それ以外の未解決事項: なし。
