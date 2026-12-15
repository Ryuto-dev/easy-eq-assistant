# タスク指示書: T037-p1-octave-smoother-and-tf-tab

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、並列時の独立2-3ファイル DSP/UI 実装が安定・高速なため選定）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `#185`（項目 1, 2, 3）

## 1. 目的と完了条件
- 目的:
  1. **#185-1**: `OctaveSmoother::smoothToLogGrid()` の逐次ローカルアンラップ（`kLo` の低コヒーレンス bin 採用や中域ディップでの ±360° スリップによる位相反転）を解消する。ただし**単純な円平均では帯域内に 360°〜720° の線形回転がある場合に 180° 反転し既存テスト `MeasurementRegression.SmoothingPhaseDoesNotFlipWithinRotatingBand`（D-5）が落ちる**ため、「局所位相傾きデローテーション＋コヒーレンス重み付き円平均」を採用する。
  2. **#185-2**: `smoothToLogGrid()` のコヒーレンス平滑化を単純算術平均から `measPowerDb`（出力パワー $G_{yy}$）重み付き平均に変更し、狭いディップによるコヒーレンス過小評価を防ぐ（`measPowerDb` が未設定・サイズ不一致のテスト用フレームでは単純平均へフォールバックする）。
  3. **#185-3**: `TransferFunctionTab.cpp` の「完全な生位相（H-2）」パスで `smoothToLogGrid` に `0.0` を渡していた箇所を `request.frame->residualDelayFor (0.0)`（`= -request.frame->refDelaySamples`）に修正し、測定時に除去された `refDelaySamples` を生位相へ復元する。
- 完了条件:
  - [ ] `src/DSP/OctaveSmoother.h`:
    - `smoothToLogGrid()` の位相計算を以下に置き換える：
      1. 帯域 `[kLo, kHi]` 内の有効 bin（`refPowerDb[k] >= refPeakDb - floorDbBelowPeak`）について、遅延補償後の複素数 `h`・`phaseRad = std::arg(h)`・`coh`・重み `pw = useCohWeight ? std::max (1.0e-3, coh * coh) : 1.0` を収集する（ベクトルに一時保持、または 2 パス）。
      2. 有効 bin が 2 個以上ある場合、隣接有効 bin ペア `(prev, curr)` の位相差 `dphi = std::arg (curr.h * std::conj (prev.h))` から `slope = dphi / (double) (curr.k - prev.k)` を求め、`std::polar (wPair, slope)` の和 `slopeSum` の `std::arg` で局所傾き `slopeRadPerBin` を推定する（`useCohWeight` 時はまず両方 `coh >= 0.4` のペアを使い、1組も無ければ全有効ペアを使う）。有効 bin が 1 個以下なら `slopeRadPerBin = 0.0`。
      3. 重み付き平均 bin 位置 `kMean = sum(pw * k) / sum(pw)` を計算する（等重み時は帯域中央の線形平均 `meanFreq` と一致し、D-5 テストの期待値 `p.freq * linearCenter` と一致する）。
      4. 各有効 bin をデローテーション `psi = phaseRad - slopeRadPerBin * ((double) k - kMean)` し、コヒーレンス重み付き円平均 `meanRad = std::atan2 (sum(pw * std::sin(psi)), sum(pw * std::cos(psi)))` を求め、`std::remainder (meanRad * 180.0 / pi, 360.0)` を `point.phaseDeg` に格納する。
    - `point.coherence` 計算：
      - `frame.measPowerDb.size() == frame.magnitudeDb.size()` のとき、帯域内の有効 bin における最大 `measPowerDb`（`maxMeasDb`）を求め、各有効 bin の出力パワー重み `wMeas = std::pow (10.0, juce::jlimit (-120.0, 0.0, (double) frame.measPowerDb[(size_t) k] - maxMeasDb) / 10.0)` で `sum(wMeas * coh) / sum(wMeas)` を計算する（`std::isfinite(maxMeasDb) && sumWMeas > 1.0e-30` でない場合は従来の単純平均へフォールバック）。
  - [ ] `src/UI/TransferFunctionTab.cpp`:
    - L132 付近（`request.bypassPhaseCorrections` 内の `smoothToLogGrid` 呼び出し）で最後の引数 `0.0` を `request.frame->residualDelayFor (0.0)` に変更する。
  - [ ] `tests/MeasurementRegressionTests.cpp`:
    - 既存の `SmoothingPhaseDoesNotFlipWithinRotatingBand`（D-5）はそのまま維持すること。
    - 以下 3 件の新規テストを追加する：
      1. `SmoothingPhaseDoesNotInvertAcrossLowCoherenceNotch`: 帯域先頭 bin が低コヒーレンス（`coh=0.05`）かつ帯域中央に非最小位相ディップ（`coh=0.45`, 位相跳び）がある場合でも、高コヒーレンス bin 群の真位相（例: `0°` 付近）から ±180° 反転しないこと。
      2. `SmoothingCoherenceUsesMeasPowerWeighting`: 帯域内に狭いディップ（`-30 dB`, `coh=0.05`）が少数あっても主エネルギー帯（`0 dB`, `coh=0.95`）により平滑化コヒーレンスが `> 0.90` に保たれること、および `measPowerDb` が空のときは単純平均へフォールバックすること。
      3. `RawPhaseRestoresRefDelaySamples`: `refDelaySamples = 100.0` を持つフレームに対し `smoothToLogGrid(..., frame.residualDelayFor(0.0))` が元の遅延位相傾きを復元すること。
  - [ ] `.orchestra/reports/T037-p1-octave-smoother-and-tf-tab.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/DSP/OctaveSmoother.h`
  - `src/UI/TransferFunctionTab.cpp`
  - `tests/MeasurementRegressionTests.cpp`
  - `.orchestra/reports/T037-p1-octave-smoother-and-tf-tab.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で作業するため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - `TransferFunctionTab.cpp` の他箇所は変更せず、L132 の 1 箇所のみ最小限に修正すること。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T037-p1-octave-smoother-and-tf-tab.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T037-p1-octave-smoother-and-tf-tab.md` を作成して終了すること。
