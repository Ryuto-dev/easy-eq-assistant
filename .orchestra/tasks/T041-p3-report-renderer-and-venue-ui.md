# タスク指示書: T041-p3-report-renderer-and-venue-ui

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、並列実行時の独立 UI/Core 実装が安定・高速なため選定）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `#177`（項目 1b, 1c, 1d レポート不具合修正・VenueTab 整理・LiveMode SPL 履歴公開）

## 1. 目的と完了条件
- 目的:
  1. `ReportRenderer.cpp` と `ReportExporter.cpp` の描画・出力バグ 4 件（XO 80 Hz が 0.1 kHz 表記、ヘッダー右寄せの会場名とページ番号重複、系統色チップの空文字ガード＋`removeFromLeft`戻り値誤用＋出力 ch 0-based 表記、HTML 出力の `commitHash` 空文字ハードコード）を修正する。
  2. `VenueTab` の重複ボタン（`reportHtmlButton`）および未使用旧関数 `exportReportPng()` / `exportRoomReport()` を整理・削除する。
  3. `LiveModeOverlay` に `maxSplDb`・`warningCount`・`limitExceedCount` の追跡と `getSplHistorySnapshot()` を実装し、レポート用サマリーへ本番 SPL 履歴を受け渡せるようにする。
- 完了条件:
  - [ ] `src/UI/ReportRenderer.cpp`:
    - L187: `doc_.subCrossoverHz < 1000.0` のとき `juce::String (juce::roundToInt (doc_.subCrossoverHz)) + " Hz"`、`>= 1000.0` のとき `juce::String (doc_.subCrossoverHz / 1000.0, 1) + " kHz"` とする（例: 80 Hz → `"XO: 80 Hz"`）。
    - L189-199: `venueInfo` の描画領域に右側余白（例: `withTrimmedRight (68.0f)`）を確保し、`pageNumStr` と重ならないようにする。
    - L317-334: 出力 ch 列（L318）を `juce::String (sys.outputChannel + 1)`（1-based）に統一する。色チップ（L327-334）は空文字ガード `if (!cells[1].isEmpty())` を削除し、かつ `chipRect.removeFromLeft (sysColWidths[0]);`（戻り値でなく `chipRect` 自体から col 0 を削る）を修正して色チップが 2 列目に正しく描画されるようにする。
  - [ ] `src/Core/ReportExporter.cpp`:
    - `<BuildInfo.h>` をインクルードし、L167 の HTML エクスポート用 `commitHash` に空文字ではなく `eeq::buildinfo::commit` を渡す。
  - [ ] `src/UI/VenueTab.h`, `src/UI/VenueTab.cpp`:
    - 重複していた `reportHtmlButton`（宣言・構築・`resized()` 配置）を削除し、単一の `reportButton`（`u8"レポート作成 (PDF/PNG)…"`）のみにする。
    - 未使用の旧メソッド `exportReportPng()`・`exportRoomReport()`（宣言・実装）およびそれ専用の `#include "../Core/RoomReport.h"` / `<BuildInfo.h>` を削除する（`clearProjectButton` 等の他機能や `resized()` レイアウトは崩さないこと）。
  - [ ] `src/UI/LiveModeOverlay.h`, `src/UI/LiveModeOverlay.cpp`:
    - `LiveModeOverlay` に公開構造体・メソッドを追加（厳密にこのシグネチャに合わせること）：
      ```cpp
      struct LiveSplHistorySnapshot
      {
          std::vector<float> historySpl;
          float maxSplDb = -200.0f;
          int warningCount = 0;
          int limitExceedCount = 0;
      };
      [[nodiscard]] LiveSplHistorySnapshot getSplHistorySnapshot() const;
      ```
    - `beginLiveMode()` で `liveMaxSplDb = -200.0f; liveWarningCount = 0; liveLimitExceedCount = 0;` をリセットする。
    - 1 秒 tick（`advanceLogSchedule(...) > 0` かつ `spl.hasSignal` 時）で `liveMaxSplDb = std::max (liveMaxSplDb, (float) spl.currentDb);` を更新し、現在の `warnDb` / `dangerDb`（`thresholdCombo` や既存の警告・上限判定しきい値と同じ基準）を超えた秒数を `liveWarningCount` / `liveLimitExceedCount` に加算する。
    - `getSplHistorySnapshot()` は `historySpl` を `std::vector<float>` へコピーし、`maxSplDb`, `warningCount`, `limitExceedCount` と共に返す。
  - [ ] `tests/ReportModelTests.cpp` / `tests/ReportPdfTests.cpp`:
    - レポート描画（`subCrossoverHz = 80.0` で破綻せず PDF/画像生成できること・`LiveSplSummary` に履歴点が入っている場合の描画・HTML 出力の commit 情報等）を検証するテストを追加する。
  - [ ] `.orchestra/reports/T041-p3-report-renderer-and-venue-ui.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/ReportRenderer.cpp`
  - `src/Core/ReportExporter.cpp`
  - `src/UI/VenueTab.h`
  - `src/UI/VenueTab.cpp`
  - `src/UI/LiveModeOverlay.h`
  - `src/UI/LiveModeOverlay.cpp`
  - `tests/ReportModelTests.cpp`
  - `tests/ReportPdfTests.cpp`
  - `.orchestra/reports/T041-p3-report-renderer-and-venue-ui.md`
- 編集禁止:
  - 上記以外のすべてのファイル（特に `MainComponent.cpp` は統合タスクで触るため編集禁止）

## 3. 参考ファイル・制約
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で作業するため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使うこと。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T041-p3-report-renderer-and-venue-ui.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T041-p3-report-renderer-and-venue-ui.md` を作成して終了すること。
