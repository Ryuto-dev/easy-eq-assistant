# タスク指示書: T045-p3-review

- 担当ワーカー: `reviewer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、`review` 採用率 100%・高精度・高速のため選定）
- ブランチ / worktree: `main`（読み取り専用レビュー）
- 関連 Issue: `#177`（Phase 3: Wave B `T041`〜`T043` + `T044` 結線）

## 1. 目的と完了条件
- 目的:
  Phase 3（`T041`〜`T044` + ビルド修正）で実施した `#177` 実装の**作業ツリー未コミット差分**を独立検証し、バグ・後方互換破壊・UI レイアウト崩れ・メモリ/スレッド安全性・Phase 1 修正のデグレがないか検査する。
- 完了条件:
  - [ ] 下記「レビュー対象ファイル」について、**必ず未コミットの作業ツリー差分（`git diff -- <ファイル一覧>`）および新規ファイル `src/Core/SnapshotService.h` の内容**を確認すること（※ `git diff HEAD~5..HEAD` 等の過去コミット差分は絶対に見ないこと）。
  - [ ] テスト結果（`./build/EasyEQTests --gtest_brief=1`: 279 PASS / 3 SKIP、`EasyEQAssistant` ビルド成功）を踏まえ、ロジックと回帰リスクを評価すること。
  - [ ] 報告書を **必ず** `cat << 'EOF' > .orchestra/reports/T045-p3-review.md` で出力し、状態（`done`）および指摘一覧（Severity: Critical / High / Medium / Low）を記録すること。

## 2. レビュー対象ファイル（表記統一差分や Phase 1 部分はスコープ外、Phase 3 変更点を中心に検査）
- `src/Core/SnapshotService.h`（新規）
- `src/Core/ProjectStore.h`
- `src/Core/ProjectStore.cpp`
- `src/Core/ReportExporter.cpp`
- `src/UI/ReportRenderer.cpp`
- `src/UI/VenueTab.h`
- `src/UI/VenueTab.cpp`
- `src/UI/LiveModeOverlay.h`
- `src/UI/LiveModeOverlay.cpp`
- `src/UI/EQTab.h`
- `src/UI/EQTab.cpp`
- `src/UI/ReverbTab.h`
- `src/UI/ReverbTab.cpp`
- `src/UI/StatusStrip.cpp`
- `src/UI/ApplyValues.h`
- `src/UI/ApplyValues.cpp`
- `src/UI/TransferFunctionTab.cpp`
- `src/UI/DelayIrTab.h`
- `src/UI/DelayIrTab.cpp`
- `src/UI/SetupPage.h`
- `src/UI/SetupPage.cpp`
- `src/MainComponent.h`
- `src/MainComponent.cpp`
- `CMakeLists.txt`
- `tests/ReportModelTests.cpp`
- `tests/ReportPdfTests.cpp`
- `tests/ProjectFormatTests.cpp`
- `tests/SweepAnalysisTests.cpp`

## 3. 制約・出力ルール
- `reviewer` エージェントはファイル編集ツール（`edit`/`write`）が使えないため、報告書の作成には必ずシェルで `cat << 'EOF' > .orchestra/reports/T045-p3-review.md` を使用すること。
- ソースコードやテストファイルは一切変更しないこと。
- レビュー観点:
  1. `ReportRenderer.cpp`（XO Hz/kHz 表記、header 右寄せ余白、系統色チップ `chipRect`、1-based ch）、`ReportExporter.cpp`（`env.commitHash` / `BuildInfo.h` フォールバック）、`VenueTab` 重複ボタン・旧関数削除
  2. `LiveModeOverlay` SPL 履歴スナップショットと `MainComponent::buildLiveSplSummary()`（単位が分 `(double) i / 60.0` か、`maxSplDb` フォールバックが妥当か）
  3. `ProjectStore` `targetCurve` 永続化・旧 `.eea` 互換・`unknownProperties` 非漏洩、`EQTab::syncFromVenue()` の再入防止・起動/会場切替/プロジェクト読込同期
  4. `ReverbTab` 8s/10s + `captureCapacity` 無効化・クランプ、`SweepAnalysis.h:573` 10.5s、`ProjectStore.cpp:98` 10s
  5. `SnapshotService.h` 抽出（`TransferFunctionTab` + `MainComponent` `snapshotSave`）、`StatusStrip` ドロップダウン（`"全系統"` ルーティング復元含む）、`DelayIrTab` CRUD 整理（比較機能・Phase 1 修正の非破壊）、`SetupPage` ループバック直結、`ApplySheetPage::onGoToMeasure`、`MainComponent` Automation `report` v2 移行
