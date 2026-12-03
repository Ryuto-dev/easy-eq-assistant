# タスク指示書: T029-wave5-sweep-fdw-ir-reverb

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` にて `impl` 採用率 58%・手戻り 0.2・崩壊 0 で最優先。429 時はフォールバック）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連タスク: `W5-3` (`A-8`, DSP/Session 分), `W6-2` (`A-3`, IR ビルダー分), `W7-3` (`A-15`)

## 1. 目的と完了条件
- 目的:
  1. **W5-3 / A-8**: スイープ伝達関数生成（`frameFromSweep()`）に FDW（周波数依存窓：MTW 相当の短窓クロスフェード）を導入して残響による高域位相崩壊を解消し、`SpectrumFrame::coherenceIsSnrProxy` を追加する。また `SweepSession` に完了時の直接音ピーク通知コールバックを追加し、ピンクノイズ停止フェードアウト中の誤開始判定も防ぐ。
  2. **W6-2 / A-3**: `ImpulseResponseBuilder.cpp` の循環シフトによる偽ピーク（`5.8 ms` 付近への後期残響折り返し）を線形シフトへ修正して除去する。
  3. **W7-3 / A-15**: 残響測定（`ReverbTab` + `SweepSession`）でテール長（`2 s / 4 s / 6 s`）を選べるようにし、`analyseBand()` の明瞭度（C50/C80/D50/Ts/MTI）に `tailEnergy` を反映して EDC と整合させる。
- 完了条件:
  - [ ] `src/DSP/TransferFunctionAccumulator.h`:
    - `SpectrumFrame` に `bool coherenceIsSnrProxy = false;` メンバを追加すること。
  - [ ] `src/DSP/SweepAnalysis.h`:
    - `frameFromSweep (const SweepImpulse& impulse, int fftSize, int refDelaySamples, SpectrumFrame& out, bool useFdw = true)`（既定引数 `useFdw = true` にして既存呼び出し元と後方互換）を拡張する。
    - `useFdw == true` の場合：`fftSize` のメイン窓に加えて、`MultiTimeWindow` と同じ短窓サイズ群（`48 kHz` 基準で `8192, 2048, 512` に `jmax(1, round(fs/48000))` を掛け、`fftSize / 2` 以下に制限。`fftSize <= 512` で短窓が取れない場合はメイン窓のみ）で `segmentSpectrum (impulse.ir, refDelaySamples, winSize)` を生成し、`crossover = 30.0 * fs / winSize` の境界で `1/6 oct` クロスフェード（振幅はパワー平均 $\sqrt{\sum |H_i|^2 s_i}$、位相は局所アンラップ補間）で合成する。`out.coherenceIsSnrProxy = true;` を設定する（S/N 擬似コヒーレンス、`refPowerDb`、`measPowerDb` は従来仕様を維持）。
    - `analyseBand()` 内の明瞭度・MTI 計算（L535-575 付近）で、`total` に `tailEnergy` を加算（例：`const auto totalWithTail = total + tailEnergy;` とし、`c50`, `c80`, `d50` および `mti` の分母に反映。`centreTimeMs` はブロック重心＋必要なら整合）し、Schroeder EDC のテール補正と矛盾しないようにする。
  - [ ] `src/DSP/ImpulseResponseBuilder.cpp`:
    - L173-182 の出力サンプル配置で、循環シフト `out.samples[(i + shift) % n] = buffer[i]` を使わず、**線形シフト（非循環）** に変更する：
      - `out.samples.assign ((size_t) n, 0.0f);`
      - `const auto intShift = std::llround (intDelay);`
      - 正の相対時間（`i = 0 .. n - preGuard - 1`、ここで `preGuard = n / 16`）は `dest = intShift + (long long) i` が `0 <= dest && dest < n` のときのみ `out.samples[(size_t) dest] = buffer[(size_t) i]`（`dest >= n` の末尾は先頭 `0..intShift-1` へ折り返さない）。
      - 負の相対時間（プリリンギング部 `i = n - preGuard .. n - 1`）は `dest = intShift - (long long) (n - i)` が `0 <= dest && dest < n` のときのみ `out.samples[(size_t) dest] = buffer[(size_t) i]`。
      - `out.peakTimeSamples = relPeak + intDelay;` と `out.peakValue = buffer[(size_t) peakIndex];` は維持する（`EmbeddedDelayBeyondFftSizeDoesNotAlias` / `NegativeRelativeDelayWrapsWithoutBecomingMinusOneAsNMinusOne` を壊さない）。
  - [ ] `src/UI/SweepSession.h`:
    - `std::function<void (double peakSamples)> onSweepDelayDetected;` を public メンバとして追加。
    - `timerTick()` で `T027` が `AudioEngine` へ追加する `engine.getAppliedExcitationSource() == Source::sweep` と `engine.getSweepStartGeneration()` を使用し、ピンクノイズ停止フェードアウト中に誤って `Phase::playing` へ遷移しないようにする（前回の `lastSweepGeneration` と比較するか、`appliedSource == Source::sweep && audible` で判定）。
    - `beginAnalysis()` では `measurement.getReferenceDelaySamples()` が `0` の場合でも、`deconvolveSweep()` で求めた `out.impulse->peakIndex` を `frameFromSweep` の切り出し位置として使い（すでに `refDelay > 0` が設定されている場合はそのまま使用）、さらに `collectResult()` にてサブサンプル補間した直接音ピーク位置（`impulse->peakIndex + subsample`、必要なら `DelayEstimator.h` の `subsamplePeakOffset` 利用）を `if (onSweepDelayDetected) onSweepDelayDetected (peakPos);` で通知する。
    - `tailSeconds` を設定する際の上限を `MeasurementEngine::captureCapacity` に収まる範囲（例：`1.0..10.0` 秒）に安全にクランプするメソッド `setTailSeconds(double sec)` を追加。
  - [ ] `src/UI/ReverbTab.h`, `src/UI/ReverbTab.cpp`:
    - 残響テール長コンボボックス（`2 s（標準）`, `4 s（中ホール）`, `6 s（大ホール）`）を追加し、`sweep.setTailSeconds(...)` へ反映する（レイアウト `resized()` が既存ボタンやステータスラベルと重ならないよう調整）。
  - [ ] テスト追加:
    - `tests/SweepAnalysisTests.cpp`:
      - `SweepAnalysis.FdwReducesHighFreqPhaseWrapInReverberantRoom`: `RT60 = 0.5 s` の残響室合成 IR で、`useFdw = true` が `useFdw = false`（矩形窓）と比べて 1 kHz〜10 kHz の直接音位相（0° 基準）からの位相分散／誤差を大幅に改善すること、および `frame.coherenceIsSnrProxy == true` を検証。
      - `SweepAnalysis.LongReverbTailAndClarityMatchesEdc`: `RT = 3.0 s` / `tail = 5.0 s` で T20 / T30 が ±10% 以内、かつ `tailEnergy` を考慮した `c50` / `d50` が整合することを検証。
    - `tests/ImpulseResponseTests.cpp`:
      - `ImpulseResponse.EmbeddedDelayDoesNotWrapLateReverbToEarlyTime`: `fftSize = 16384`, `refDelaySamples = 2673` で、`290 ms` 後（相対インデックス `290ms * 48kHz ≈ 13920`）に 0.2 の残響ピークがあるフレームから `buildImpulseResponse()` したとき、`0..34 ms` の区間（特に `5.8 ms` 付近）が 0.0 であり偽ピークが立たないことを検証。
  - [ ] `.orchestra/reports/T029-wave5-sweep-fdw-ir-reverb.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/DSP/TransferFunctionAccumulator.h`
  - `src/DSP/SweepAnalysis.h`
  - `src/DSP/ImpulseResponseBuilder.cpp`
  - `src/UI/SweepSession.h`
  - `src/UI/ReverbTab.h`
  - `src/UI/ReverbTab.cpp`
  - `tests/SweepAnalysisTests.cpp`
  - `tests/ImpulseResponseTests.cpp`
  - `.orchestra/reports/T029-wave5-sweep-fdw-ir-reverb.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/DSP/MultiTimeWindow.h`（FDW クロスフェードと位相補間の実装参考）
  - `src/DSP/DelayEstimator.h` (`subsamplePeakOffset`)
  - `docs/IMPLEMENTATION_PLAN_2026-12-03.md` (`W5-3`, `W6-2`, `W7-3`, `A-3`, `A-8`, `A-15`)
  - `.orchestra/templates/report.md`
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で同一 `build/` ディレクトリを使う衝突を防ぐため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - `SweepSession.h` は並列タスク `T027` が `AudioEngine.h` に追加する `getAppliedExcitationSource()` / `getSweepStartGeneration()` を呼ぶ想定のため、関数名・戻り値型（`ExcitationSource` / `std::uint64_t`）を `T027` 仕様と厳密に一致させること。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T029-wave5-sweep-fdw-ir-reverb.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T029-wave5-sweep-fdw-ir-reverb.md` を作成して終了すること。
