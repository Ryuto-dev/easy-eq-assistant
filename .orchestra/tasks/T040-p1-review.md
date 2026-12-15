# タスク指示書: T040-p1-review

- 担当ワーカー: `reviewer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、`review` 採用率 100%・高精度・高速のため選定）
- ブランチ / worktree: `main`（読み取り専用レビュー）
- 関連 Issue: `#176`, `#184`, `#185`, `#186`, `#187`

## 1. 目的と完了条件
- 目的:
  Phase 1（`T035`〜`T038` + 司令塔統合修正）で実施したバグ修正の `git diff` を独立検証し、エッジケース漏れ・メモリ安全性・スレッド安全性・数式誤り・テストの抜けを検出する。
- 完了条件:
  - [ ] 下記「レビュー対象ファイル」について、**必ず未コミットの作業ツリー差分（`git diff -- <ファイル一覧>`）**と周辺コードを確認すること（※ `git diff HEAD~5..HEAD` 等の過去コミット差分は絶対に見ないこと）。
  - [ ] テスト結果（`./build/EasyEQTests --gtest_brief=1`: 267 PASS / 3 SKIP）を踏まえ、作業ツリー差分（T035〜T038）のロジックと回帰リスクを評価すること。
  - [ ] 報告書を **必ず** `cat << 'EOF' > .orchestra/reports/T040-p1-review.md` で出力し、状態（`done`）および指摘一覧（Severity: Critical / High / Medium / Low）を記録すること。

## 2. レビュー対象ファイル（これ以外のファイルや他リポジトリ表記差分は無視すること）
- `src/DSP/TransferFunctionAccumulator.h`
- `src/DSP/TransferFunctionAccumulator.cpp`
- `src/DSP/MultiTimeWindow.h`
- `src/DSP/CoherenceSummary.h`
- `src/Core/DelayService.h`
- `src/UI/RtaSplTab.cpp`
- `src/DSP/SweepAnalysis.h`
- `src/UI/SweepSession.h`
- `src/DSP/OctaveSmoother.h`
- `src/UI/TransferFunctionTab.cpp`
- `src/UI/DelayIrTab.h`
- `src/UI/DelayIrTab.cpp`
- `src/UI/LimitTestTab.h`
- `src/UI/LimitTestTab.cpp`
- `tests/TransferFunctionTests.cpp`
- `tests/CoherenceSummaryTests.cpp`
- `tests/MultiTimeWindowTests.cpp`
- `tests/DelayEstimatorTests.cpp`
- `tests/SweepAnalysisTests.cpp`
- `tests/MeasurementRegressionTests.cpp`

## 3. 制約・出力ルール
- `reviewer` エージェントはファイル編集ツール（`edit`/`write`）が使えないため、報告書の作成には必ずシェルで `cat << 'EOF' > .orchestra/reports/T040-p1-review.md` を使用すること。
- ソースコードやテストファイルは一切変更しないこと。
- レビュー観点:
  1. **#176**: `maxAverages=1`（FIFO/Exp/Cum 全モード）、`hasReliableCoherence()` 統一、Kish $n_{\text{eff}}$ バイアス補正の数式妥当性
  2. **#184**: `measRmsDb`（無音判定）の精度・互換性、低コヒーレンス文言、動的タイムアウト計算＋FIFO `< 4` ガード、PHAT 優先＋フォールバック
  3. **#185**: 傾きデローテーション＋円平均（D-5 回転帯域とノッチ越えの両立）、`measPowerDb` 重み付きコヒーレンス、H-2 `residualDelayFor(0.0)`
  4. **#186**: `peakIndex` 切り出し＋サブサンプル位相補正、MTI 複素テール加算、生スイープ IR 因果トリミング＋`paint()` 負荷、+10 dB 打ち切り整理
  5. **#187**: `irClipHold` スナップショット/非上書き/エクスポート、`LimitTestTab` による通常測定・スイープ非破壊、スレッド安全性・ライフタイム安全性
