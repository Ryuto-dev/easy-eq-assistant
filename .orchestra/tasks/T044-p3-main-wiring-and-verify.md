# タスク指示書: T044-p3-main-wiring-and-verify

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、ビルド無し統合編集を高速・安定して完遂するため選定）
- ブランチ / worktree: `main`（直下作業ツリー）
- 関連 Issue: `#177`（P2-1, P2-3, P2-4, P3-1, P3-2, P3-4 結線）

## 1. 目的と完了条件
- 目的:
  Wave B（`T041`〜`T043`）で実装した各モジュールを `MainComponent`（および `VenueTab` のプロジェクト読込通知）へ結線し、Automation `report` / `snapshotSave` の統合・LiveMode SPL 履歴連携・ターゲット曲線同期・UI 動線を完成させる。
- 完了条件:
  - [ ] `src/UI/VenueTab.h` & `src/UI/VenueTab.cpp`:
    - `std::function<void()> onProjectLoaded;` を `VenueTab` の public に追加する。
    - `loadProjectConfirmed()`（L533-542）で `error.isEmpty()` のとき（`loadSelectedVenueFields()` 後）に `if (safeThis->onProjectLoaded) safeThis->onProjectLoaded();` を呼ぶ。
  - [ ] `src/MainComponent.h` & `src/MainComponent.cpp`:
    - `#include "Core/ReportExporter.h"` と `#include "Core/SnapshotService.h"` を `MainComponent.cpp` に追加する（`Core/RoomReport.h` の不要チェックも整理）。
    - **`statusStrip.onSystemSelected`**（L121-137）: `newSystemName == strings::systemsAll` のときは `uiState.currentSystemName = strings::systemsAll;` に設定し、現在の会場全系統の `outputChannel` を OR したマスク（系統が空または全範囲外なら既存マスク／`outputChannel`）で `engine.setOutputRoutingMask(mask)` を呼ぶ。それ以外は既存の単一系統切替ロジックを維持する。
    - **`applyPage.onGoToMeasure`**: `[this] { showPage (pageMeasure); };` を結線する。
    - **`setupPage.onStartLoopbackCalibration`**: `[this] { delayTab.measureLoopback(); };` を結線する。
    - **`buildLiveSplSummary()`**（L155-174）:
      - `const auto hist = liveOverlay.getSplHistorySnapshot();` を取得する。
      - `hist.historySpl[i]`（1 秒間隔）を `( (double) i / 60.0, (double) hist.historySpl[i] )`（経過分, dB — `ReportModel.h:98` と `ReportRenderer.cpp:976` に準拠）へ変換して `summary.historyPoints` へ詰める。
      - `summary.warningCount = hist.warningCount;`、`summary.limitExceedCount = hist.limitExceedCount;` を設定する。
      - `if (hist.maxSplDb > -199.0f) summary.maxSplDb = (double) hist.maxSplDb;`（そうでなければ従来通り `spl.peakDb`）、`if (! summary.historyPoints.empty()) summary.hasData = true;` とする。
    - **`eqTab.syncFromVenue()` 結線**:
      - 起動時の `project.loadFromFile (projectFile)` 後（L243 付近）に `eqTab.syncFromVenue();` と `lastSyncedVenueIndex = project.getCurrentVenueIndex();` を設定する。
      - `venueTab.onProjectLoaded = [this] { lastSyncedVenueIndex = project.getCurrentVenueIndex(); eqTab.syncFromVenue(); };` を結線する。
      - `MainComponent.h` に `int lastSyncedVenueIndex = 0;` を追加し、`timerCallback()` で `project.getCurrentVenueIndex() != lastSyncedVenueIndex` を検知したら `lastSyncedVenueIndex = project.getCurrentVenueIndex(); eqTab.syncFromVenue();` を呼ぶ。
    - **Automation `command == "report"`**（L440, L871-889）:
      - L440 の `help` 文字列を `report{format?,preset?}` に更新する。
      - L871-889 を `eeq::core::report_v2::exportReport` へ移行する：
        - `format` 引数（`"pdf"` | `"png"` | `"html"`、既定 `"pdf"`）→ `ReportFormat`
        - `preset` 引数（`"pa_sheet"` | `"alignment_detail"` | `"room_acoustics"` | `"live_spl"`、既定 `"pa_sheet"`）→ `ReportConfig::makePreset(presetStr)`
        - `MeasurementEnvInfo env;` を構築（`latestFrame` があれば `systemCorrectionActive = context.correction.matches (*latestFrame, context.currentReferenceMode())`、`micCalibrationLoaded = uiState.micCalibration != nullptr`、`micCalibrationName`、`splCalibrated = engine.getSplAnalyzer().getCalibrationOffsetDb() != 0.0`、`splCalibrationOffsetDb`、`appVersion = eeq::buildinfo::version`、`commitHash = eeq::buildinfo::commit`）。
        - 出力先ディレクトリを `const auto dir = eeq::core::report::reportDirectory (eeq::core::report::defaultReportBase(), venue.name, juce::Time::getCurrentTime());` で作成し、`const auto destFile = dir.getChildFile (eeq::core::report_v2::suggestedFileName (venue, config));` に対して `exportReport (venue, config, env, destFile, buildLiveSplSummary())` を呼ぶ。
        - `! res.ok` なら `makeError (res.errorMessage)`、成功時は `files` 配列（全出力ファイルパス）・`directory`・`format`・`preset`・`path`（先頭ファイルパス）を JSON で返す。
    - **Automation `command == "snapshotSave"`**（L1238-1300）:
      - 重複していた手書き保存処理を削除し、`eeq::core::SnapshotService::saveSnapshot (project, correction, req)` へ置換する（テーマの `snapshotPalette1..6`、`uiState.micCalibration.get()`、`uiState.loopbackEnabled.load()`、`context.currentReferenceMode()`、`&uiState.snapshotVersion` を渡す）。JSON 戻り値フォーマット（`name`, `systemName`, `micPoint`, `index`, `count`）は従来通り維持する。
  - [ ] `.orchestra/reports/T044-p3-main-wiring-and-verify.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/MainComponent.h`
  - `src/MainComponent.cpp`
  - `src/UI/VenueTab.h`
  - `src/UI/VenueTab.cpp`
  - `.orchestra/reports/T044-p3-main-wiring-and-verify.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Core/ReportExporter.h`, `src/Core/ReportModel.h`, `src/Core/SnapshotService.h`
  - `src/UI/ReportDialog.cpp`（`buildEnvInfo()` の参考）
- 制約:
  - **このタスク内では `cmake --build` や `ctest` を実行しないこと**（完了後に司令塔がビルドとテストを一括実行する）。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使うこと。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T044-p3-main-wiring-and-verify.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T044-p3-main-wiring-and-verify.md` を作成して終了すること。
