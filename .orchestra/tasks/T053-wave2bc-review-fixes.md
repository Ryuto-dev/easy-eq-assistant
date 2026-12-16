# タスク指示書: T053-wave2bc-review-fixes

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、レビュー指摘に基づく 3 ファイルのピンポイント修正を高速かつ正確に完遂するため選定）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#188`, `#181` Part 3 (`#79`), `T052` レビュー指摘

## 1. 目的と完了条件
- 目的:
  独立コードレビュー（`T052`）の指摘事項（H-2: 全体発音許可の確認キャンセル時の巻き戻しと非永続化、M-4: SAP 送信用ソケット初期化失敗のエラー通知、L-5: `TopBar` 4行目余白の対称化、L-7: `deleteStepButton` 表記整合）を修正する。
  （※ 注: `T052` の H-1 について確認したところ、`MultiChannelSplMonitor::exportPdfReport()` は `snapshotAll()` で `std::lock_guard` を抜けてロック解放した後に `writeRasterPdf()` を実行しており、PDF 生成中にミューテックスは保持されていません。）
- 完了条件:
  - [ ] `src/UI/MultiMeasureMacroDialog.cpp`:
    - `onGlobalAllowExcitationChanged()`（L862–892）: `newState == true` のとき、まず即座に `globalAllowExcitationToggle.setToggleState (false, juce::dontSendNotification); macroDef.globalAllowExcitation = false;` に戻した上で `confirmThen(...)` を呼び、確認コールバック内でのみ `safeThis->macroDef.globalAllowExcitation = true;` と `safeThis->globalAllowExcitationToggle.setToggleState (true, juce::dontSendNotification);` を設定する（キャンセル時は確実に OFF のままになる）。
    - `onSaveMacroSettings()`（L988–996）: `auto saved = macroDef; saved.globalAllowExcitation = false; settings->setValue ("timerMacroDefinitionJson", saved.toVar());` とし、安全上の全体発音許可フラグはディスクに永続化しない。
    - `deleteStepButton.setButtonText (juce::String (u8"末尾削除"));`（L323）に変更し、実際の末尾削除動作と一致させる。
  - [ ] `src/Audio/Aes67Transport.cpp`:
    - TX スレッド内の SAP 送信ソケット初期化（L930–961）で `socket(...)` または `bindSocket(...)` が失敗したとき、`d.setError ("Failed to initialize SAP announce socket (" + juce::String (lastSocketError()) + ")");` を記録する（ただし RTP TX 自体は継続可能とする）。
    - L1183 のシャドウ変数警告（`const int channels = ...` inside `startRx` が L1152 の `channels` をシャドウしている）があれば変数名を `sdpChannels` 等に変更して `-Wshadow-all` 警告を解消する。
  - [ ] `src/UI/TopBar.cpp`:
    - L220–226 の `channels` 列 4 行目配置で、直前の `row (channels, outTitle, outCombo);` が既に `channels.removeFromTop (8);` を行っているため、重複している `channels.removeFromTop (8);`（L221）を削除し、左列 `bufferTitle` / `bufferCombo` と高さを揃える（`preferredHeight = 232` 内に綺麗に収める）。
  - [ ] `.orchestra/reports/T053-wave2bc-review-fixes.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/MultiMeasureMacroDialog.cpp`
  - `src/Audio/Aes67Transport.cpp`
  - `src/UI/TopBar.cpp`
  - `.orchestra/reports/T053-wave2bc-review-fixes.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `.orchestra/reports/T052-wave2bc-review.md`
  - `src/UI/Buttons.h`（`confirmThen` シグネチャ）
- 制約:
  - **このタスク内では `cmake` / `make` / `ninja` を実行しないこと**。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使用すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T053-wave2bc-review-fixes.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T053-wave2bc-review-fixes.md` を作成して終了すること。
