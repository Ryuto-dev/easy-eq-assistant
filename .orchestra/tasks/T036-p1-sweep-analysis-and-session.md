# タスク指示書: T036-p1-sweep-analysis-and-session

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` より、範囲遵守・実装品質・手戻り 0.2 が良好で並列時の最優先モデル）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `#186`（項目 1, 2, 4）, `#187`（項目 2 の SweepSession 側ガード）

## 1. 目的と完了条件
- 目的:
  1. **#186-1**: スイープ解析（`SweepSession::beginAnalysis()` および `frameFromSweep()`）で古い `refDelay` を使って FDW 窓を切り出す不具合を修正し、常に実測直接音ピーク `out.impulse->peakIndex` を中心に FDW 窓を切り出し、さらにサブサンプルピーク補正を `out.transfer` / `out.phaseDeg` / `out.refDelaySamples` に反映する。
  2. **#186-2**: `SweepAnalysis.h` `analyseBand()` 内の MTI 計算（L706）で、外挿残響テール `tailEnergy` を全変調周波数へ同相スカラー加算していた数式誤りを修正し、離散指数減衰モデルに一致する複素フーリエ寄与として `sum` へ複素加算する。また `tailCentreSeconds`（L636）の `+ 0.5` ブロック中心オフセットも整合させる。
  3. **#186-4**: `SweepAnalysis.h` L579-586 の +5 dB 打ち切りループ（直後の +10 dB ループにより数学的にデッドコード）を削除し、関連コメント（L442, L567）を現行の +10 dB / 120 ms 仕様へ更新する。
  4. **#187-2 ガード**: `SweepSession` に外部テスト（上限測定のステップ/THD/熱圧縮）中を示す `setExternalTestActive(bool)` を追加し、上限測定中に `heldFrame` が解除されたり THD スイープが `SweepSession` に横取りされたりしないようにする。
- 完了条件:
  - [ ] `src/UI/SweepSession.h`:
    - `beginAnalysis()`（L208, L229-232）で `refDelay` を FDW 切り出し位置に使わず、常に `out.impulse->peakIndex` を `frameFromSweep (*out.impulse, fftSize, out.impulse->peakIndex, *out.frame);` へ渡す。
    - public メソッド `void setExternalTestActive (bool active) noexcept { externalTestActive = active; }`（および private メンバ `bool externalTestActive = false;`）を追加する。
    - `timerTick()` で `externalTestActive == true` の間は、`! isSweep && heldPublished` による `setHeldResult (nullptr)` を実行せず、`sweepGeneration != lastSweepGeneration` を検知しても `Phase::playing` へ遷移せず `lastSweepGeneration = sweepGeneration;` のみ進めて外部スイープを無視する。
  - [ ] `src/DSP/SweepAnalysis.h`:
    - `frameFromSweep (const SweepImpulse& impulse, int fftSize, int refDelaySamples, SpectrumFrame& out, bool useFdw = true)`:
      - `refDelaySamples == impulse.peakIndex` かつ `n >= 3` のとき、3 点放物線補間（`0.5 * (|y[p-1]| - |y[p+1]|) / (|y[p-1]| - 2|y[p]| + |y[p+1]|)` を `[-0.5, 0.5]` へクランプ。必要なら `sweepdetail` 内ヘルパーまたは `DelayEstimator.h` の `subsamplePeakOffset` を使用）でサブサンプルオフセット `frac` を求める。
      - `useFdw` の有無にかかわらず（FDW 合成後に）、全ビン `k = 1 .. bins-1` の `out.transfer[k]` へ `std::polar (1.0, 2.0 * pi * (double) k * frac / (double) fftSize)` を掛けてサブサンプル遅延の位相傾きを取り除き、`out.phaseDeg[k]` を更新する（`out.magnitudeDb[k]` は不変）。`out.refDelaySamples = (double) refDelaySamples + frac;` を記録する（`refDelaySamples != impulse.peakIndex` のカスタム呼び出しでは `frac = 0.0` とし従来通り）。
    - `analyseBand()`:
      - L579-586 の +5 dB デッドループを削除し、L591-602 の +10 dB / 120 ms ループを `cross = i; break;` とする。L442, L567 の古い `+5 dB` コメントを実態に合わせて更新。
      - `if (cross >= 12)` の外側に `double tailRatio = 0.0;` を宣言し、`tailEnergy` 算出時に `tailRatio = ratio;` を保存する。
      - L636 を `tailCentreSeconds = ((double) cross + 0.5 + ratio / (1.0 - ratio)) * (double) step / sampleRate;` に修正する。
      - L706 の MTI 計算で、`if (tailEnergy > 0.0 && tailRatio > 0.0 && tailRatio < 0.9999)` のとき離散指数減衰テールの複素寄与
        `omega = -2.0 * pi * F * stepSeconds`、
        `tailStartPhase = std::polar (1.0, omega * ((double) cross + 0.5))`、
        `tailDenom = std::complex<double> (1.0, 0.0) - tailRatio * std::polar (1.0, omega)`、
        `sum += tailEnergy * (1.0 - tailRatio) * tailStartPhase / tailDenom;`
        を `sum` に加算し、`m = juce::jlimit (1.0e-6, 1.0 - 1.0e-6, std::abs (sum) / totalWithTail);` を計算する。
  - [ ] `tests/SweepAnalysisTests.cpp`:
    - 既知の指数減衰（例: $T_{60} \approx 2.0\text{ s}$）＋中程度 S/N（外挿テール `tailEnergy` が効く条件）の IR で MTI / STI が過大評価されず解析的 $\text{MTF}(F)$ と整合する回帰テストを追加する。
    - サブサンプル遅延（例: `480.4` サンプル）を持つ合成 IR に対し、`frameFromSweep(impulse, 16384, impulse.peakIndex, frame)` がサブサンプル位相傾きを除去し、`frame.refDelaySamples` が `480.4` 付近の小数になるテストを追加する。
    - 既存 `SweepAnalysisTests` の全アサーションが引き続き成立すること。
  - [ ] `.orchestra/reports/T036-p1-sweep-analysis-and-session.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/DSP/SweepAnalysis.h`
  - `src/UI/SweepSession.h`
  - `tests/SweepAnalysisTests.cpp`
  - `.orchestra/reports/T036-p1-sweep-analysis-and-session.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/DSP/DelayEstimator.h` (`subsamplePeakOffset`)
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で作業するため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - `SweepAnalysis.h` L551 の `sampleRate * 8.0` 行は別フェーズで扱うため変更しないこと。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T036-p1-sweep-analysis-and-session.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T036-p1-sweep-analysis-and-session.md` を作成して終了すること。
