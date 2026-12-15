# 完了報告書: T042-p3-project-target-curve-and-reverb-cap

- 状態: `done`（コード・テスト実装完了後に 600 秒タイムアウトしたため司令塔が差分確認の上で報告書を作成）
- 担当ワーカー: `implementer` (`sakura/preview/GLM-5.3-Flash`)
- ブランチ / worktree: `main`（直下作業ツリー）

## 1. 結果の要約と変更ファイル一覧
- 要約:
  - **#177-2（P2-4）**: `ProjectStore.h/.cpp` の `Venue` に `TargetCurveConfig`（`type`, `tiltDbPerOct`, `minFreqHz`, `maxFreqHz`, `csvPoints`）を追加し、`venueToVar()` / `venueFromVar()` で旧 `.eea` 後方互換を保ったまま永続化。`EQTab.h/.cpp` に `syncFromVenue()` と `saveTargetToVenue()`（再入防止ガード `syncTargetInProgress` 付き）を実装。
  - **#177-4（Reverb 8 s / 10 s）**: `SweepAnalysis.h:573` の `8.0` 秒ハードキャップを `10.5` 秒へ、`ProjectStore.cpp:98` の保存上限を `6.0` 秒から `10.0` 秒へ引き上げ。`ReverbTab.h/.cpp` の `tailCombo` に 8 s / 10 s を追加し、`updateTailOptionsForCapacity()` でサンプルレート・スイープ長と `MeasurementEngine::captureCapacity` に応じた項目無効化・クランプ・ツールチップ/ステータス通知を実装。
- 変更したファイル:
  - `src/Core/ProjectStore.h`
  - `src/Core/ProjectStore.cpp`
  - `src/UI/EQTab.h`
  - `src/UI/EQTab.cpp`
  - `src/DSP/SweepAnalysis.h`（L573 の `8.0` → `10.5` のみ）
  - `src/UI/ReverbTab.h`
  - `src/UI/ReverbTab.cpp`
  - `tests/ProjectFormatTests.cpp`
  - `tests/SweepAnalysisTests.cpp`

## 2. 未解決事項・引き継ぎ
- `MainComponent.cpp` でのプロジェクト読込時・会場切替時 `eqTab.syncFromVenue()` 結線は統合タスク `T044` で実施する。
- ビルド・テストは `T044` にて一括検証する。


verdict: accepted
