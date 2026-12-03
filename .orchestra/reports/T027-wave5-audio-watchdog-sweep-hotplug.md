# 完了報告書: T027-wave5-audio-watchdog-sweep-hotplug

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー）

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  - UI Watchdog の停止予算を 0.5 s → 3.0 s へ延長し、macOS の WAV 選択ダイアログによる誤発動を抑止した。
  - オーディオスレッドが実際に適用中のソースとスイープ開始世代を公開し、ピンク→スイープのフェードアウトを「スイープ開始」と誤認しない土台を追加した。
  - ホットアンプラグ時のフォールバックを名前ベースで解決し、集約デバイスによるインデックスずれと仮想無音デバイス優先を解消した。WAV 選択前の安全停止と停止系ログも補完した。
- 変更したファイル:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `src/UI/BottomBar.cpp`
  - `tests/AudioTests.cpp`
  - `.orchestra/reports/T027-wave5-audio-watchdog-sweep-hotplug.md`

### 主な変更点
- `AudioEngine.h`
  - `uiWatchdogSilenceBudgetSeconds` を `3.0` に変更。
  - `getAppliedExcitationSource()` / `appliedSourceAtomic`、`getSweepStartGeneration()` / `sweepStartGeneration` を追加。
  - `selectFallbackDeviceName(rawNames, defaultIndex, physicalNames)` と `isVirtualSilentDeviceName()` を追加。
- `AudioEngine.cpp`
  - `audioDeviceIOCallbackWithContext()`: `appliedSource` 確定時に `appliedSourceAtomic` を更新し、`sweep` が実際に `fadeIn` へ遷移したときだけ `sweepStartGeneration` を進める（`setSweep()` のフェードアウトでは増えない）。
  - `audioDeviceAboutToStart()`: `appliedSourceAtomic` を同期。
  - `rescanDevices()`: 除外前 `type->getDeviceNames()` と `type->getDefaultDeviceIndex()` を渡し、名前ベースの `selectFallbackDeviceName()` でフォールバック先を決定。仮想ケーブル系は物理デバイスがあれば後回し。
- `BottomBar.cpp`
  - WAV 選択（`case 3`）で `FileChooser` 起動前に発振中なら `stopExcitation()` し、`excitation: stopped before WAV file chooser` を記録。
  - キャンセル／読み込み失敗時はピンクノイズ（id 1）へ安全に戻し、`lastExcitationId` とログを整合。
  - 全停止ボタンに `excitation: stop-all clicked` ログを追加。
- `tests/AudioTests.cpp`
  - Watchdog 予算 3.0 s の定数・余裕計算テストへ更新。
  - `UiWatchdogAcceptsFreshHeartbeatBefore8192SampleCallbackAt44100Hz` を 3 s 予算に合わせて更新。
  - `UiWatchdogToleratesTwoAndHalfSecondStallButStopsAfterThreeSeconds` を追加。
  - `SetSweepDuringPinkFadeOutDoesNotAdvanceSweepStartGeneration` を追加。
  - `SelectFallbackDeviceNameAvoidsAggregateIndexShiftAndVirtualDevices` を追加。

## 2. 実行したテスト・確認コマンドと結果抜粋
指示書の並列実行制約（`cmake --build` / `ctest` は実行しない）に従い、ビルド成果物を書き換えない
`-fsyntax-only` の構文・型チェックのみ実施した（`ninja -t commands` で取得したコンパイルフラグから
`-MD/-MF/-MT/-o` を外して実行）。

```text
$ # build/ の ninja コマンドを -fsyntax-only で実行（ビルド成果物は書き換えない）
RUN CMakeFiles/EasyEQAssistant.dir/src/Audio/AudioEngine.cpp.o
exit 0
  （既存の -Wfloat-equal 警告のみ。今回の追加コードに警告なし）

RUN CMakeFiles/EasyEQAssistant.dir/src/UI/BottomBar.cpp.o
exit 0
  （既存の SweepGenerator/Buttons 由来の警告のみ）

RUN CMakeFiles/EasyEQTests.dir/tests/AudioTests.cpp.o
exit 0
```

`ctest` は並列タスクとの `build/` 衝突を避けるため未実行（指示書どおり後続タスクで一括実行）。

## 3. 未解決事項・司令塔への判断依頼
- なし。
- 補足: `SweepSession::timerTick()` が新しい `getAppliedExcitationSource()` / `getSweepStartGeneration()` を
  参照する側の変更は、指示書の編集禁止（`SweepSession.h` は別タスク）に従い未実施。W6-3 の誤検知解消は
  その別タスクで本 API を利用して完成する想定。


verdict: accepted
