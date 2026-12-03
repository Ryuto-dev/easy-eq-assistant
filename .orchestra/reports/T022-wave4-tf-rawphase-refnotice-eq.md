# 完了報告書: T022-wave4-tf-rawphase-refnotice-eq

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（直下作業ツリー）

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  - H-2: `UiState::showUncorrectedRawPhase` と `mergeMagnitudeWithRawPhase()` を追加し、ライブ表示の位相だけを完全な生位相（遅延・ループバック・マイク補正を全バイパス）へ差し替えられるようにした。振幅は補正済みのまま。
  - M-4: `refSilentTicks` 継続カウンタを追加し、内部参照＋励起可聴時は 18 tick（約 0.6 秒）、それ以外は 3 tick 継続したときだけ Ref 無音警告を出すようにした。
  - H-3: `estimateBumpShape()` へ渡す `points[i].error` を `weight == 0` の帯域では 0 に統一した。
- 変更したファイル:
  - `src/UI/UiContext.h`
  - `src/UI/TransferFunctionTab.h`
  - `src/UI/TransferFunctionTab.cpp`
  - `src/DSP/EQProposer.cpp`
  - `tests/TransferFunctionTests.cpp`
  - `tests/EQProposerTests.cpp`
  - `.orchestra/reports/T022-wave4-tf-rawphase-refnotice-eq.md`

## 2. 実行したテスト・確認コマンドと結果抜粋
指示書の並列実行制約（`build/` 衝突回避）により `cmake --build build` / `ctest` は実行していません。
代わりに既存 `build.ninja` のコンパイルフラグを流用し、build ディレクトリへ書き込まない
`-fsyntax-only` による構文チェックと、変更ロジックを切り出した単独ハーネスで検証しました。

```text
# 構文チェック（build/ へは書き込まない）
c++ ... -fsyntax-only tests/TransferFunctionTests.cpp        -> OK（出力なし）
c++ ... -fsyntax-only tests/EQProposerTests.cpp              -> OK（出力なし）
c++ ... -fsyntax-only src/DSP/EQProposer.cpp                 -> OK（出力なし）
c++ ... -fsyntax-only src/UI/TransferFunctionTab.cpp         -> OK
  （既存の SweepGenerator.h / SweepSession.h / Buttons.h の警告 4 件のみ。今回の変更箇所に警告なし）

# tests/TransferFunctionTests.cpp 追加テスト
TEST (TransferFunction, MergeMagnitudeWithRawPhaseReplacesOnlyPhase)
  -> mergeMagnitudeWithRawPhase() が magnitudeDb / coherence / count / freq を保持し、
     phaseDeg と複素 H だけを生位相へ差し替えることを検証（コンパイル確認済み）。

# tests/EQProposerTests.cpp 追加テスト（単独ハーネスで実ロジックを実行）
TEST (EQProposer, WeightZeroNeighboursDoNotSpawnSpuriousBoostBand)
  measured = bell(1000 Hz, -12 dB, Q=12)、weight=0 を 850-950 / 1080-1200 Hz（measured=-12 dB）に設定
  修正後: bands=0, converged=1（狭い谷を正しくスキップ）
  修正前: bands=1, gain=+6.0, Q=5.7（不要なブーストバンドを生成）  ← テストが修正を判別できることを確認
```

## 3. 未解決事項・司令塔への判断依頼
- なし
- 補足: 並列実行制約のため `EasyEQTests` 全体のビルド・実行は未実施です。他タスク完了後に
  `cmake --build build --target EasyEQTests && ctest --test-dir build --output-on-failure`
  での統合確認を司令塔側でお願いします。

verdict: accepted
