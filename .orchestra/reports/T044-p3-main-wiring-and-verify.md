# 完了報告: T044-p3-main-wiring-and-verify

## 結果の要約
Wave B（T041〜T043）で実装した各モジュールを `MainComponent` および `VenueTab` へ結線し、Automation `report` / `snapshotSave` の統合・LiveMode SPL 履歴連携・ターゲット曲線同期・UI 動線を完成させました。

## 変更ファイル一覧
- `src/UI/VenueTab.h`: `onProjectLoaded` コールバック追加
- `src/UI/VenueTab.cpp`: `loadProjectConfirmed()` で `onProjectLoaded()` 呼び出し追加
- `src/MainComponent.h`: `lastSyncedVenueIndex` メンバー追加、`buildLiveSplSummary()` メンバー関数宣言追加
- `src/MainComponent.cpp`: 
  - `#include "Core/ReportExporter.h"` と `#include "Core/SnapshotService.h"` 追加
  - `statusStrip.onSystemSelected`: `strings::systemsAll` 対応（全系統マスク適用）
  - `applyPage.onGoToMeasure` 結線
  - `setupPage.onStartLoopbackCalibration` 結線
  - `buildLiveSplSummary()` 実装（LiveModeOverlay SPL履歴から historyPoints 変換）
  - 起動時プロジェクト読込後に `eqTab.syncFromVenue()` 呼び出し
  - `venueTab.onProjectLoaded` 結線（会場切替時の EQTab 同期）
  - `timerCallback()` に会場インデックス変更検知・同期ロジック追加
  - Automation `help` 文字列更新（`report{format?,preset?}`）
  - Automation `report` を `eeq::core::report_v2::exportReport` へ移行
  - Automation `snapshotSave` を `eeq::core::SnapshotService::saveSnapshot` へ移行

## 実行したテストコマンドと結果抜粋
（本タスクではビルド・テストは司令塔が一括実行するため未実施。完了条件のコード変更のみ実施済み）

## 未解決事項
- なし

## 状態
done


verdict: accepted
