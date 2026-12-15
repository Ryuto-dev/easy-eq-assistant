# タスク指示書: T035-p1-coherence-and-loopback-dsp

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `sakura/preview/GLM-5.3-Flash`（`~/.orchestra-eval/model-notes.md` より、単独1枠での難所 DSP/Core 実装と原因調査精度が最高のため選定）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `#176`（全件）, `#184`（項目 1, 2）

## 1. 目的と完了条件
- 目的:
  1. **#176-1**: `TransferFunctionAccumulator` で `config.maxAverages <= 1` のとき（FIFO / Exponential / Cumulative の全3モード）、2フレーム目以降でコヒーレンスが全ビン `1.0f` になったり `hasReliableCoherence() == true` になったりするバグを修正する。
  2. **#176-2**: `summarizeLowBandCoherence()` と `RtaSplTab` のコヒーレンス判定ガードを `hasReliableCoherence()` へ統一し、`averages == 1` の未確定フレームによる偽低コヒーレンス警告を防ぐ。
  3. **#176-3**: `SpectrumFrame` に実効平均フレーム数 `effectiveAverages`（Kish の $n_{\text{eff}} = 1 / \sum w_i^2$）を持たせ、`MultiTimeWindow::compose()` の自由度バイアス補正が Exponential モードおよび Cumulative モード上限到達後（ならびに立ち上がり過渡期）で過大にならないようにする。
  4. **#184-1**: JUCE 未正規化 FFT による約 +38 dB（トーンは +75 dB）のスケール不整合を回避するため、`SpectrumFrame` に時間領域の実効入力レベル `measRmsDb`（と `hasMeasRmsDb`）を追加し、`DelayService::validateLoopbackFrameDetailed()` の無音判定（`< -60.0f`）が窓種別・FFT サイズに依らず真の dBFS で動作するようにする（既存の `refPowerDb` / `measPowerDb` の FFT スケールは変更しないこと）。
  5. **#184-2**: `DelayService::validateLoopbackFrameDetailed()` の低コヒーレンス時エラー文言から「通常測定を止めてから押してください」等の誤断定を改め、実際の原因切り分け候補（入力 ch 割り当て・ケーブル未接続・周囲音・入出力クロック差・S/N 不足等）を案内する。
- 完了条件:
  - [ ] `src/DSP/TransferFunctionAccumulator.h`:
    - `SpectrumFrame` に以下 3 メンバを追加（既定値を必ず付与し既存コード・テストと後方互換を保つ）：
      - `double effectiveAverages = 0.0;`
      - `float measRmsDb = -300.0f;`
      - `bool hasMeasRmsDb = false;`
    - `TransferFunctionAccumulator` に `double sumWeightSq = 1.0;` と `double avgMeasRawEnergy = 0.0;`、`FifoSlot` に `float measRawEnergy = 0.0f;`、`double fifoSumMeasEnergy = 0.0;` を追加する。
  - [ ] `src/DSP/TransferFunctionAccumulator.cpp`:
    - `processFrame()` の `0..n-1` ループ内で、窓掛け前の生信号 `assemblyMeas[(size_t) idx]` の二乗和 `measRawEnergy += (double) mSample * (double) mSample;` を積算する。
    - `resetAveragesInternal()` と `recomputeFifoSums()` で `sumWeightSq = 1.0`, `avgMeasRawEnergy = 0.0`, `fifoSumMeasEnergy = 0.0` を適切に初期化・再計算する。
    - **FIFO モード**: `updateResult()` を呼ぶ**前**に `fifoCount` と `avgMeasRawEnergy = std::max (0.0, fifoSumMeasEnergy) * inv;` を確定し、`updateResult()` 後に `result.averages = fifoCount;` で上書きする誤順序を解消する（`effectiveAverages = (double) fifoCount`、実効平均数が 1 または `config.maxAverages <= 1` なら `result.averages = 1`・`hasReliableCoherence() == false`・全ビン `coherence[k] = 0.0f`）。
    - **Exponential / Cumulative モード**:
      - `averages == 0` なら `sumWeightSq = 1.0; avgMeasRawEnergy = measRawEnergy;`
      - `averages > 0` なら `sumWeightSq = (1.0 - weight) * (1.0 - weight) * sumWeightSq + weight * weight; avgMeasRawEnergy += (measRawEnergy - avgMeasRawEnergy) * weight;`
      - **重要**: `config.maxAverages <= 1`（`weight >= 1.0 - 1.0e-12`）のときは毎回単一フレーム上書きとなるため、`result.averages = 1`, `result.effectiveAverages = 1.0`, `publishedAverages = 1`, `coherence` 全ビン `0.0f` とし、`hasReliableCoherence()` が `false` のままになるようにする（内部ループで `averages == 0` 分岐を壊さないよう、公開側 `result.averages` / `effectiveAverages` / `publishedAverages` で制御する）。
      - `config.maxAverages >= 2` では `result.averages = (int) std::min<long long> (averages, INT_MAX)`、`result.effectiveAverages = sumWeightSq > 0.0 ? (1.0 / sumWeightSq) : (double) result.averages`。
    - 両パスとも `result.measRmsDb = (float) (10.0 * std::log10 (std::max (avgMeasRawEnergy / (double) n, 1.0e-30)));` と `result.hasMeasRmsDb = true;` を設定する。
    - `refPowerDb` / `measPowerDb` の計算式は既存のまま維持する（`MultiTimeWindow` や旧 `.eea` 互換を壊さないため）。
  - [ ] `src/DSP/MultiTimeWindow.h`:
    - `compose()`（L225 付近）で `const auto nEff = main.effectiveAverages > 0.0 ? main.effectiveAverages : (double) main.averages;` を用い、`if (nEff >= 4.0 && main.hasReliableCoherence() && k < main.coherence.size())` でバイアス補正する。
  - [ ] `src/DSP/CoherenceSummary.h`:
    - L25 の `frame.averages <= 0` を `! frame.hasReliableCoherence()` へ変更する。
  - [ ] `src/UI/RtaSplTab.cpp`:
    - L847 の `frame.averages > 0` を `frame.hasReliableCoherence()` へ変更する。
  - [ ] `src/Core/DelayService.h`:
    - L141-153 の無音判定で、`frame.hasMeasRmsDb` が `true` の場合は `bestMeas = frame.measRmsDb;` を使う（`false` のときのみ既存どおり `frame.measPowerDb` の最大値へフォールバック）。
    - L213-217 の低コヒーレンス時エラー文言を、ケーブル接続・入力ch設定・周囲音・入出力機器のクロック差・S/N 不足等の切り分けを促す文言へ更新する（日本語・`u8` リテラル）。
  - [ ] テスト追加・更新:
    - `tests/TransferFunctionTests.cpp`: FIFO / Exponential / Cumulative 全3モードで `maxAverages = 1` 時にフレーム 1〜10 まで `hasReliableCoherence() == false`・`averages == 1`・`coherence == 0.0f` となるテスト、および Hann / BlackmanHarris / FlatTop かつ複数 FFT サイズで `measRmsDb` が真の RMS dBFS と ±0.5 dB 以内で一致するテストを追加。
    - `tests/CoherenceSummaryTests.cpp`: 既存 `ReturnsNoDataWhenThereAreNoBinsInRange` の `frame.averages = 1` を `4` へ更新し、`ReturnsNoDataForSingleAverageFrame`（`averages = 1` で `hasData == false`）を追加。
    - `tests/MultiTimeWindowTests.cpp`: Exponential モード（`maxAverages = 4`, 100 フレーム無相関ノイズ）で `effectiveAverages` が `7.0` 付近に収束し `mainCohUnbiased` が `0` 付近へ補正されるテスト、および `maxAverages = 1` で MTW コヒーレンスが `1.0` に汚染されないテストを追加。
    - `tests/DelayEstimatorTests.cpp`: `hasMeasRmsDb = true, measRmsDb = -80.0f`（`measPowerDb = -40.0f`）が無音として不合格になるテスト、および更新後の低コヒーレンスエラー文言を検証。
  - [ ] `.orchestra/reports/T035-p1-coherence-and-loopback-dsp.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/DSP/TransferFunctionAccumulator.h`
  - `src/DSP/TransferFunctionAccumulator.cpp`
  - `src/DSP/MultiTimeWindow.h`
  - `src/DSP/CoherenceSummary.h`
  - `src/Core/DelayService.h`
  - `src/UI/RtaSplTab.cpp`
  - `tests/TransferFunctionTests.cpp`
  - `tests/CoherenceSummaryTests.cpp`
  - `tests/MultiTimeWindowTests.cpp`
  - `tests/DelayEstimatorTests.cpp`
  - `.orchestra/reports/T035-p1-coherence-and-loopback-dsp.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で作業するため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - 余計な探索を省き、対象ファイルのみを確実に編集して完了すること。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使うこと（`src/UI/Strings.h` 方針）。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T035-p1-coherence-and-loopback-dsp.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T035-p1-coherence-and-loopback-dsp.md` を作成して終了すること。
