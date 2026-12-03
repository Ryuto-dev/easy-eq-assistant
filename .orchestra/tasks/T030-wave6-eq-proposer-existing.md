# タスク指示書: T030-wave6-eq-proposer-existing

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` にて `impl` 採用率 58%・手戻り 0.2・崩壊 0 で最優先。429 時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連タスク: `W7-4` (`#164`, `A-17`)

## 1. 目的と完了条件
- 目的:
  - **W7-4 / #164 / A-17**: 「すでにかかっている EQ（既存 PEQ バンド群）」を入力・読み込みできるようにし、(1) 既存を維持したまま追加・微調整バンドを提案する `appendDelta` モード、(2) 測定特性から既存 EQ の応答を差し引いて素のスピーカー特性（`rawEstimatedDb`）を復元し、全体を再最適化する `reoptimizeFromRaw` モードの両方を実装する。
- 完了条件:
  - [ ] `src/DSP/EQProposer.h`:
    - `enum class ExistingEqMode { ignore, appendDelta, reoptimizeFromRaw };` を追加する。
    - `EQProposalInput` に `std::vector<peq::Band> existingBands;` と `ExistingEqMode existingEqMode = ExistingEqMode::ignore;` を追加する（既存のデフォルト値は後方互換を維持）。
    - `EQProposalResult` に `std::vector<double> rawEstimatedDb;`（`reoptimizeFromRaw` 時に復元した素特性、`ignore`/`appendDelta` 時は空または入力と同等）を追加する。
  - [ ] `src/DSP/EQProposer.cpp`:
    - `ExistingEqMode::ignore` または `existingBands` が空のときは従来どおり動作する。
    - `ExistingEqMode::appendDelta` のとき：既存 EQ が掛かった状態の `measuredDb` に対して追加バンドを提案する（既存の `proposeEQ` のアルゴリズムを適用し、必要に応じ `predictedDb` へ反映）。
    - `ExistingEqMode::reoptimizeFromRaw` のとき：`peq::combinedMagnitudeDb`（または `PEQ.h` の既存応答計算関数。`PEQ.h` を確認して既存ヘルパーを再利用）で `existingBands`（有効バンドのみ）の振幅特性を `input.frequency` 上で計算し、`rawDb[i] = input.measuredDb[i] - existingMagDb[i]` として素特性 `rawEstimatedDb` を復元する。その `rawDb` を `measuredDb` に差し替えた入力で反復最適化を実行し、結果の `rawEstimatedDb` に保存して返す（`predictedDb` は素特性＋提案 `bands` の適用後カーブとなり、ターゲットへ収束する）。
  - [ ] `src/UI/EQTab.h`, `src/UI/EQTab.cpp`:
    - 「既存 EQ」コントロール群を追加する：
      - モード選択コンボ（`考慮しない` / `既存を維持して追加` / `既存を外して全体再計算`）
      - `現在の系統の記録済み EQ を読込` ボタン（`ctx.project.currentVenue().systems` から `ctx.state.currentSystemName` に一致する系統の `eqBands` を読み込む。無ければ状態メッセージ表示）
      - 既存 EQ の手動入力／クリア用の軽量 UI（例：簡易テキスト編集欄 `freq,gain,Q` 形式または編集ダイアログ＋クリアボタンと現在件数ラベル。既存レイアウトが `1100×700` で崩れないよう `bandViewport` や入力カード内にコンパクトに収める）
    - `runProposal()` で `input.existingBands` と `input.existingEqMode` を渡し、`updateEqGraph()` でも必要なら素特性や既存＋予測の表示が破綻しないようにする。
  - [ ] `tests/EQProposerTests.cpp`:
    - `EQProposer.ReoptimizeFromRawRecoversRawResponseAndConverges`: 素のスピーカー特性に既知の誤った既存 PEQ（例：+6 dB ピークなど）を掛けた合成測定データに対し、`reoptimizeFromRaw` が素特性を復元してより低い残差・少ないバンドで目標へ収束することを検証。
    - `EQProposer.AppendDeltaAddsCorrectionWhileKeepingMeasuredBaseline`: `appendDelta` で既存 EQ 込みの測定残差を埋める追加バンドが提案されることを検証。
  - [ ] `.orchestra/reports/T030-wave6-eq-proposer-existing.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/DSP/EQProposer.h`
  - `src/DSP/EQProposer.cpp`
  - `src/UI/EQTab.h`
  - `src/UI/EQTab.cpp`
  - `tests/EQProposerTests.cpp`
  - `.orchestra/reports/T030-wave6-eq-proposer-existing.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/DSP/PEQ.h`
  - `docs/IMPLEMENTATION_PLAN_2026-12-03.md` (`W7-4`, `A-17`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で同一 `build/` ディレクトリを使う衝突を防ぐため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**（必要ならビルド成果物を書き換えない `-fsyntax-only` のみ可）。
  - すべての UI 文字列リテラルには `u8"..."` プレフィックスを付けて `juce::String (u8"...")` にすること（C++20 `char8_t` 文字化け防止）。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T030-wave6-eq-proposer-existing.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T030-wave6-eq-proposer-existing.md` を作成して終了すること。
