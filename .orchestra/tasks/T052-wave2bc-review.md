# タスク指示書: T052-wave2bc-review

- 担当ワーカー: `reviewer`（読み取り専用・独立レビュー）
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、`review` 作業の採用率 100%・監査精度と速度が最も高いため選定）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#188`, `#181` Part 3 (`#75`–`#79`), `#189`

## 1. 目的と完了条件
- 目的:
  Wave 2C（AES67 / AoIP トランスポート・Inferno ブリッジ・`AudioEngine` 統合・`AoipDialog`・`AoipTests`）および Wave 2B-2 UI 結線（`OutputRoutingDialog`, `MultiSplWebDialog`, `MultiMeasureMacroDialog`, `TopBar`, `RtaSplTab`, `MainComponent`, `MultiChannelSplMonitor` ロック変更）の差分・新規ファイルを独立レビューし、Critical / High の欠陥がないか監査する。
- 検査対象ファイル（未コミット差分および新規ファイル）:
  - 変更ファイル（`git diff -- <files>` で確認）:
    - `CMakeLists.txt`
    - `src/Audio/AudioEngine.h`, `src/Audio/AudioEngine.cpp`
    - `src/DSP/MultiChannelSplMonitor.h`
    - `src/UI/TopBar.h`, `src/UI/TopBar.cpp`
    - `src/UI/RtaSplTab.h`, `src/UI/RtaSplTab.cpp`
    - `src/MainComponent.h`, `src/MainComponent.cpp`
  - 新規ファイル（直接読んで確認）:
    - `src/Audio/AoipTransport.h`
    - `src/Audio/Aes67Transport.h`, `src/Audio/Aes67Transport.cpp`
    - `src/Audio/InfernoBridge.h`, `src/Audio/InfernoBridge.cpp`
    - `src/UI/AoipDialog.h`, `src/UI/AoipDialog.cpp`
    - `src/UI/OutputRoutingDialog.h`, `src/UI/OutputRoutingDialog.cpp`
    - `src/UI/MultiSplWebDialog.h`, `src/UI/MultiSplWebDialog.cpp`
    - `src/UI/MultiMeasureMacroDialog.h`, `src/UI/MultiMeasureMacroDialog.cpp`
    - `tests/AoipTests.cpp`
- レビュー観点:
  1. **オーディオスレッド安全 (RT Safety)**: `AudioEngine::audioDeviceIOCallbackWithContext`, `Aes67Transport::pushTxInterleaved`/`popRxInterleaved`, `MultiChannelSplMonitor::processBlock`, `MultiMeasurementManager::routeAudioBlock` でブロッキングロック・ヒープ確保・ログ・I/O が起きないか。
  2. **スレッド停止・破棄順序**: `~AudioEngine()`, `~Aes67Transport()`, `~MainComponent()` でデッドロック・ダングリングポインタ（例: `SplWebViewerServer` の `SnapshotProvider`、`SafePointer`、スレッド `join()` の 50 ms 以内終了）がないか。
  3. **セキュリティ・PA 安全**:
     - `SplWebViewerServer` は既定 OFF・GET 専用・認証トークン必須が維持されているか。
     - `TimerMacroRunner` は `globalAllowExcitation && step.allowExcitation` の二重オプトイン・起動時 `globalAllowExcitation = false` リセット・`Esc` 緊急停止が機能するか。
  4. **クロスプラットフォーム互換性**: Windows (`<winsock2.h>`/`<ws2tcpip.h>` の先頭 include・`WsaSession`・`ws2_32`) と POSIX (`poll.h`/マルチキャスト判定 `224..239`・ユニキャスト `127.0.0.1`) の整合性。
  5. **UI レイアウト**: `TopBar::preferredHeight == 232` 維持、`1100×700` で崩壊しないか、スタック上の一時 `juce::Label` 破棄・`ComboBox` ID 0・リークがないか。
- 完了条件:
  - [ ] 全対象ファイルの監査結果を Critical / High / Medium / Low に分類して報告すること。
  - [ ] 結論（`Approved` / `Changes Requested`）を明記し、`.orchestra/reports/T052-wave2bc-review.md` に出力して完了すること。

## 2. 制約（厳守）
- **`cmake` / `make` / `ninja` / テストバイナリ等のビルド・実行コマンドは一切実行しないこと**（`build/` 設定の破壊・ディスク枯渇防止のため厳禁）。
- **`reviewer` エージェントは `edit: deny` でファイル編集ツールが使えないため、報告書は必ずシェルコマンド `cat << 'EOF' > .orchestra/reports/T052-wave2bc-review.md` で書き出すこと。**
- ソースコードの改変は行わないこと（読み取り専用レビュー）。
