# タスク指示書: T033-wave567-review

- 担当ワーカー: `reviewer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` にて `review` 採用率 100%・手戻り 0.0・実装とは別系統モデルで独立監査に最適）
- ブランチ / worktree: `main`（直下作業ツリー・読み取り専用レビュー）
- 期限目安: 4〜6 分（`git diff` は現在の作業ツリー `git diff -- <監査対象ファイル>` だけを見ること。`HEAD~20` 等の過去履歴は見ないこと）
- 注意: `reviewer` エージェントは `edit: deny` のため `write` ツールは使えません。レポート `.orchestra/reports/T033-wave567-review.md` の作成は `cat << 'EOF' > .orchestra/reports/T033-wave567-review.md` 等のシェルリダイレクトで行うこと（ソースコードは絶対に変更しないこと）。

## 1. 目的と完了条件
- 目的:
  - Wave 5〜7（`T027`〜`T032b`）で実装された全変更（`W5-1`〜`W5-4`, `W6-1`〜`W6-5`, `W7-1`〜`W7-5`, Issue `#162`, `#163`, `#164`, `A-1`〜`A-17`）について、**独立の読み取り専用コードレビュー**を実施し、重大な不具合・データ競合・RT 安全違反・論理ミス・未結線が無いか検証する。
- 監査対象ファイル（これだけに絞ること）:
  - `src/Audio/AudioEngine.h`, `src/Audio/AudioEngine.cpp`, `src/UI/BottomBar.cpp`
  - `src/Core/SplCalibrationStore.h`, `src/DSP/RtaSplAnalyzer.h`, `src/DSP/RtaSplAnalyzer.cpp`, `src/UI/RtaSplTab.cpp`, `src/UI/LiveModeOverlay.h`, `src/UI/LiveModeOverlay.cpp`
  - `src/DSP/TransferFunctionAccumulator.h`, `src/DSP/SweepAnalysis.h`, `src/DSP/ImpulseResponseBuilder.cpp`, `src/UI/SweepSession.h`, `src/UI/ReverbTab.cpp`
  - `src/DSP/EQProposer.h`, `src/DSP/EQProposer.cpp`, `src/UI/EQTab.h`, `src/UI/EQTab.cpp`
  - `src/UI/UiContext.h`, `src/Core/DelayService.h`, `src/UI/DelayIrTab.h`, `src/UI/DelayIrTab.cpp`, `src/UI/FrequencyGraphView.h`, `src/UI/FrequencyGraphView.cpp`, `src/UI/TransferFunctionTab.h`, `src/UI/TransferFunctionTab.cpp`
  - `src/MainComponent.cpp`, `src/UI/LimitTestTab.cpp`
- 完了条件:
  - [ ] 以下の観点で全 `git diff` および変更対象ファイルを監査すること：
    1. **RT 安全性**: `AudioEngine::audioDeviceIOCallbackWithContext` 内でロック・ヒープ確保・ログ出力が追加されていないか。`appliedSourceAtomic` / `sweepStartGeneration` / `uiWatchdogSilenceBudgetSeconds` のメモリオーダリングが妥当か。
    2. **#163 ループバック校正 2 段階化 (`W5-1`, `A-1`, `T031`)**: `LoopbackPhase` 状態遷移、`UiState::loopbackTempRefDelaySamples` と `MainComponent::timerCallback()` の優先順、`SystemCorrection::setCorrection()` の遅延合算（二重計上や引き忘れがないか）、失敗・キャンセル・タイムアウト時のクリーンアップ漏れがないか。
    3. **SPL 校正値漏れ防止 (`W5-2`, `A-2`, `T028`)**: `SplCalibrationStore::load()` / `save()` / `clear()` で未登録デバイスへ旧デバイス値が漏れないか。
    4. **スイープ FDW・自動遅延適用・SNR 明示 (`W5-3`, `A-8`, `T029`, `T031`, `T032`)**: `frameFromSweep()` の FDW 合成・位相アンラップ・境界処理、`SweepSession` の `appliedExcitationSource` / `sweepStartGeneration` 判定、`onSweepDelayDetected` → `applySweepDetectedDelay` の競合有無、`coherenceIsSnrProxy` 表示。
    5. **IR グラフ (`W6-2`, `A-3`, `A-4`, `A-10`, `A-11`, `T029`, `T031`)**: `ImpulseResponseBuilder.cpp` の線形シフト（負の相対時間プリリンギング含む・D-2 回帰なし）、`repaint()` 漏れ有無、スナップ半幅 1.0ms＋修飾キーバイパス、`peakAligned` 時の軸ラベル。
    6. **本番モード時間軸・1 秒ログ・時定数 (`W6-1/#162`, `W6-5`, `W7-1`, `T028`)**: `LiveModeOverlay` の 5 分 vs 60 分・34 px 左余白・`advanceLogSchedule`・`beginLiveMode` の `resetSpl()`・8 種時定数のリセットと単位表示。
    7. **既存 EQ 考慮最適化 (`W7-4/#164`, `A-17`, `T030`)**: `reoptimizeFromRaw` / `appendDelta` の数式（減算順序・符号・境界チェック）と `EQTab` の UI 結線・`u8` 文字列。
    8. **残響・ピンクノイズ・ホットアンプラグ・ログ (`W6-3`, `W6-4`, `W7-2`, `W7-3`, `W7-5`)**: 仮想デバイス判定、残響テール長と `captureCapacity`、明瞭度 `tailEnergy`、発振ログ網羅。
  - [ ] 指摘を重要度別（Critical / High / Medium / Low）に分類し、具体的なファイルパス・行番号・根拠・修正案を `.orchestra/reports/T033-wave567-review.md` に記録して状態 `done` とすること（Critical / High が 0 件ならその旨を明記）。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `.orchestra/reports/T033-wave567-review.md` のみ（コードやテストファイルへの編集は禁止）
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `docs/IMPLEMENTATION_PLAN_2026-12-03.md`
  - `.orchestra/reports/T027-*.md` 〜 `.orchestra/reports/T032b-*.md`
  - `.orchestra/templates/report.md`
- 制約:
  - 読み取り専用レビューのため、`src/`・`tests/`・`CMakeLists.txt` 等を絶対に変更しないこと。
  - ソース中の実コードを必ず読んでから指摘すること（未確認の推測で指摘を書かないこと）。

## 4. 詰まったときの扱い
- 確認不能な箇所があれば推測せず、確認できた範囲と未確認理由を `.orchestra/reports/T033-wave567-review.md` に記録すること。
