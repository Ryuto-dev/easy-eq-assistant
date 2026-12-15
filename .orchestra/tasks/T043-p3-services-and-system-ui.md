# タスク指示書: T043-p3-services-and-system-ui

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` より、複数 UI/Core ファイル分割実装・範囲遵守が良好なため選定。429/タイムアウト時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `#177`（項目 3: P3-1, P3-2, P3-3, P3-4）

## 1. 目的と完了条件
- 目的:
  1. **P3-4 (`StatusStrip`)**: `StatusStrip` 右側の `contextArea` クリックで系統選択ドロップダウン（`PopupMenu`: `"全系統"` + 現在の会場の全系統 + `"会場・系統管理を開く…"`）を出し、選択時に既存の `onSystemSelected(name)` コールバックを発火できるようにする。
  2. **P3-4 (`ApplySheetPage` & `DelayIrTab`)**: `ApplySheetPage` の「この系統を測る」押下で `onGoToMeasure` コールバックを呼ぶ。また `DelayIrTab` に残る重複した系統 CRUD UI（系統の追加/削除/名前編集/ch編集/ターゲット選択リスト）を整理削除し（右カラムのループバック校正カードと系統比較カードは完全維持）、現在の対象系統を表示専用ラベルとして簡潔に示すか系統比較へ注力する。
  3. **P3-1 (`SetupPage`)**: `SetupPage` の「ループバック校正」アクション用に `std::function<void()> onStartLoopbackCalibration;` を追加し、設定されていればそれを優先呼び出し（未設定なら既存 `onNavigate(Destination::loopback)` へフォールバック）する。
  4. **P3-2 (`SnapshotService`)**: `TransferFunctionTab::showSaveSnapshotDialog()` と `MainComponent` Automation `snapshotSave` の重複ロジックを単一のヘッダオンリーサービス `src/Core/SnapshotService.h` へ抽出し、`TransferFunctionTab` から呼び出す。
  5. **P3-3 (`ApplyValues`)**: `applyvalues::recordEq(...)` に任意の `const juce::String& sourceNote = {}`（既定空文字で既存呼び出し元と後方互換）を追加し、由来メモを残せるようにする。
- 完了条件:
  - [ ] `src/Core/SnapshotService.h`（新規作成・ヘッダオンリー）:
    - `namespace eeq::core::SnapshotService`（または `struct SnapshotService`）に `saveSnapshot(...)` を定義する。少なくとも以下を受け取るか `SnapshotSaveRequest` 構造体で受け取り、保存結果（`bool ok`, `juce::String error`, `int index`, `int count`, `const eeq::core::Snapshot* saved` 相当）を返す：
      - `ProjectStore& project`, `SystemCorrection& correction`, `UiState& state`（`UiContext` 依存を直接持たず Core/UI どちらからも使える、または `SnapshotSaveRequest` に `frame`, `name`, `note`, `micPoint`, `systemName`, `temperatureC`, `delaySamples`, `correctionApplied`, `micCalibration` を渡す設計）
      - パレット色割り当て（`snapshotPalette1..6`）、ループバック補正適用、マイク補正適用、`notePhaseFrame`、`snapshots.push_back`、`snapshotVersion.fetch_add(1)` を 1 箇所に集約する。
      - 注: `Theme.h` のパレット色を参照する場合、Core から UI へ依存しないよう色配列または `snapshot.colour` を引数で渡すか `juce::Colour` デフォルトパレットを `SnapshotService.h` に定義すること（既存 6 色と同じ、または呼び出し側で `theme::get(...)` を渡す）。
  - [ ] `src/UI/TransferFunctionTab.cpp`:
    - `showSaveSnapshotDialog()`（L1370-1422）から重複ロジックを削除し、`eeq::core::SnapshotService::saveSnapshot(...)` を呼び出してリスト更新を行う。
  - [ ] `src/UI/StatusStrip.cpp`:
    - `mouseUp()`（L530-535）で `contextArea` クリック時に `juce::PopupMenu` を構築・表示（`showMenuAsync`）する：
      - 項目 1: `strings::systemsAll`（`onSystemSelected` に `strings::systemsAll` または空文字列ではなく `strings::systemsAll` を渡す。注意: `MainComponent.cpp:123` は `newSystemName.isNotEmpty()` をチェックするため、`strings::systemsAll` を渡すこと）。
      - 続いて `ctx.project.currentVenue().systems` の各系統名（現在系統 `ctx.state.currentSystemName` と一致するものにチェックマーク）。選択時 `if (onSystemSelected) onSystemSelected (sysName);`。
      - セパレーターの後に `"会場・系統管理を開く…"` → 選択時 `if (onSystemSwitchRequested) onSystemSwitchRequested();`。
  - [ ] `src/UI/ApplyValues.h`, `src/UI/ApplyValues.cpp`:
    - `ApplySheetPage` に `std::function<void()> onGoToMeasure;` を追加し、`SystemCard::selectButton.onClick`（L303-318）の末尾で `if (onGoToMeasure) onGoToMeasure();` を呼ぶ（注: `SystemCard` コンストラクタへコールバックを渡すか、`findParentComponentOfClass<ApplySheetPage>()` 経由で呼ぶ）。
    - `applyvalues::recordEq (UiContext& ctx, const juce::String& systemName, const std::vector<eeq::dsp::peq::Band>& bands, const juce::String& sourceNote = {})` とし、`sourceNote.isNotEmpty()` のとき `system.tuningNote` に記録する（`EQTab.cpp` 側の既存 3 引数呼び出しを壊さないこと）。
  - [ ] `src/UI/DelayIrTab.h`, `src/UI/DelayIrTab.cpp`:
    - 重複している系統 CRUD コントロール（`SystemListModel`, `systemsAddButton`, `systemsRemoveButton`, `systemsAllButton`, `systemsTargetButton`, `systemList`, `systemNameEditor`, `systemChannelCombo`, `systemsTitle`, `systemsHint`, `exciteTarget`, `setExciteTarget`, `rebuildSystemList`, `refreshSystemEditors`, `refreshChannelComboChoices`, `saveSystemsToVenue` の CRUD 用途）を整理削除し、`resized()` の右カラムから「系統カード（220 px）」を削除する（**重要**: 比較カード内の `compareCrossoverEditor.onTextChange` L609 にある `ctx.state.snapshotVersion.fetch_add (1)` は維持すること。また `loopback` カードと `系統比較` カード（`updateCompare()` 全機能）には一切影響を与えないこと）。
    - `grep` 結果より外部からの `setExciteTarget` / `rebuildSystemList` 等の呼び出しはゼロであることを確認済み。
  - [ ] `src/UI/SetupPage.h`, `src/UI/SetupPage.cpp`:
    - `std::function<void()> onStartLoopbackCalibration;` を `SetupPage` の public に追加する。
    - `actionButtons` のクリックハンドラ（`SetupPage.cpp:315-321`）で、`destination == Destination::loopback && onStartLoopbackCalibration` のときは `onStartLoopbackCalibration()` を呼び、それ以外は既存どおり `onNavigate(destination)` を呼ぶ。
  - [ ] `.orchestra/reports/T043-p3-services-and-system-ui.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Core/SnapshotService.h`（新規）
  - `src/UI/StatusStrip.cpp`
  - `src/UI/ApplyValues.h`
  - `src/UI/ApplyValues.cpp`
  - `src/UI/TransferFunctionTab.cpp`
  - `src/UI/DelayIrTab.h`
  - `src/UI/DelayIrTab.cpp`
  - `src/UI/SetupPage.h`
  - `src/UI/SetupPage.cpp`
  - `.orchestra/reports/T043-p3-services-and-system-ui.md`
- 編集禁止:
  - 上記以外のすべてのファイル（特に `MainComponent.cpp`・`EQTab.cpp` は他タスク担当のため編集禁止）

## 3. 参考ファイル・制約
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で作業するため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - **重要**: `DelayIrTab.cpp` には Phase 1 で修正した `irClipHold` / 生スイープ IR 表示 / 動的ループバックタイムアウト / PHAT 優先が含まれているため、それらを絶対に巻き戻さないこと。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使うこと。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T043-p3-services-and-system-ui.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T043-p3-services-and-system-ui.md` を作成して終了すること。
