# タスク指示書: T005-wave0-dsp-critical

- 担当ワーカー: `implementer`
- 作業ディレクトリ / ブランチ: 現ワークスペース（`main`）
- 期限目安: 15分以内

## 1. 目的と完了条件

### 目的
ゼロトラスト監査で特定された **DSP・測定計算の重大バグ 5 件（D-1, D-2, D-4, D-5, D-6）** を修正し、それぞれ回帰テストを追加して数値精度を保証する。

### 修正要件（すべて必須）

1. **[D-1] `src/DSP/RtaSplAnalyzer.cpp`（170–172 行付近）— A/C 重み付け IIR 設計の周波数グリッド誤り修正**
   - `WeightingFilter::design()` の `maxError` 評価ループで `exactBandCenter(n, 10)`（1/10 oct: 309 Hz〜2.45 kHz）になっているバグを **`exactBandCenter(n, 3)`（1/3 oct: 20 Hz〜20 kHz）** に修正する。
   - これにより 48 kHz A/C 特性の高域（10 kHz〜20 kHz）誤差が IEC 61672 公差内（±1 dB 以内、理論上 ±0.5 dB 程度）に収まること。
   - `tests/RtaSplTests.cpp` に 48 kHz / 44.1 kHz の A・C 重み付け 10 kHz / 12.5 kHz / 16 kHz 精度テストを追加すること。

2. **[D-2] `src/DSP/ImpulseResponseBuilder.cpp`（114–166 行付近）— IR の `refDelaySamples` 循環エリアシングと負遅延折り返し修正**
   - `buildImpulseResponse()` で `embedded = frame.refDelaySamples` の全体量を長さ `n` の循環 IFFT に折り込むと、`refDelaySamples >= n/2` で `mod n` エリアシングが起きる。
   - 修正方針:
     - `embedded` の整数部 `std::floor(embedded)` ではなく（あるいは `intDelay = std::round(embedded)` と小数部 `fracDelay = embedded - intDelay` に分け）、IFFT 内では `fracDelay` のみ位相回転させる（または `embedded` を IFFT に入れずに相対 IR を求め、ピーク時刻のみに加算する。ただし `out.samples` の波形表示位置との整合性も確認すること：`DelayIrTab.cpp` が `out.samples` を `0..n-1` で描画しており、`DelayIrTab::updateCompare()` と `MainComponent::handleAutomationCommand("align")` が `ir.peakTimeMs()` を使っている）。
     - **重要**: `out.samples` の描画位置を壊さないため、`out.samples` 自体は `embedded` を循環シフトした位置（または `peakIndex` 周辺）で描画される既存テスト `ImpulseResponseTests.cpp` の期待値を確認した上で、`out.peakTimeSamples` の算出が絶対に `mod n` エリアシングや負遅延の `n-1` 化けを起こさないようにすること！
     - 具体的には、まず `embedded` を入れない（相対時間の）IFFT（または `out.samples` とは独立に / `fracDelay` のみ入れて）相対ピーク `relPeak` を求め、`relPeak > n / 2` なら `relPeak -= n` として `[-n/2, n/2)` へ折り返し、最終的な `out.peakTimeSamples = relPeak + embedded` とする。`out.samples` には従来通り `embedded` が `[0, n)` の範囲に収まる場合（あるいは `mod n` シフト後）の波形を入れてよい（`ImpulseResponseTests.cpp` の既存テストを必ずすべて維持すること）。
   - `tests/ImpulseResponseTests.cpp` に、(a) FFT 8192 で `refDelaySamples = 8400`（`> N`）のとき `peakTimeSamples ≈ 8400` になるテスト、(b) 相対遅延 `-1.0` サンプルのとき `peakTimeSamples ≈ refDelaySamples - 1.0`（`+8191` に化けない）テストを追加すること。

3. **[D-4] `src/DSP/MultiTimeWindow.h`（49–52 行, 126–136 行付近）— 短窓の複素線形補間による偽ノッチ解消＆平均ゲート修正**
   - 短窓の `r.transfer` をメイン FFT の周波数 `f` へリサンプルする箇所（132–134 行）の `hi = a + (b - a) * t` は、隣接 bin 間に位相差があると振幅が `|cos(Δφ/2)|` に落ちる。
   - 振幅（`std::abs(a)` と `std::abs(b)` の線形または対数補間）と、最短角でアンラップした位相（`arg(a)` と `arg(b)` の最短差分補間）を別々に補間して `std::polar(mag, phase)` で再構成すること（`std::abs(a) == 0` 等のゼロガードも入れる）。
   - また 126 行の `r.averages < 1` を `r.averages < 2`（コヒーレンス有効化後、ただしメインが `averages == 1` の間はそのままフォールバック）に改善し、49–52 行の短窓 `maxAverages` 上限（256）を十分大きく（例: 4096）し、メインの平均モード（`cumulative` / `fifo` / `exponential`）に整合させること。
   - `tests/MultiTimeWindowTests.cpp` に、残留遅延 3 ms があるフラット応答（`|H| = 1`）を MTW に通しても 5 kHz〜15 kHz に 1 dB を超える偽ノッチが出ない回帰テストを追加すること。

4. **[D-5] `src/DSP/OctaveSmoother.h`（72–73 行, 113–145 行付近）— 位相アンラップの無操作バグ修正**
   - 帯域内の位相を `runningPhaseDeg` でアンラップした直後に `std::sin(unwrapped)` / `std::cos(unwrapped)` の円平均を取っているため、アンラップが無効化され、帯域内回転 360°〜720° で位相が 180° 反転する。
   - 修正: 各出力ピクセル `px` の帯域 `[kLo, kHi]` 内で、先頭 bin から局所的にアンラップした位相 `unwrapped` の算術平均（`sumPhase / count`）を取り、最後に `[-180, 180]` に折り返すこと（`px` を跨ぐ `runningPhaseDeg` は不要なので削除）。
   - `tests/MeasurementRegressionTests.cpp` に、2 kHz・1/3 oct スムージング・2.5 ms 未補正遅延（帯域内 415° 回転）で中心位相が真値と ±10° 以内（180° 反転しない）になる回帰テストを追加すること。

5. **[D-6] `src/DSP/EQProposer.cpp`（177–193 行, 241 行付近）— 狭帯域ディップ除外後の収束バグ修正**
   - `maxResidualInRange()` で `excluded[(size_t) i]` が `true` の点を除外するよう修正する。
   - また 241 行の `if (best < 0 || bestAbs < 0.25)` を `if (best < 0 || bestAbs <= input.residualToleranceDb)`（許容値以内なら収束扱いで終了し、`bestAbs <= input.residualToleranceDb` なら `result.converged = true`）とする。
   - `tests/EQProposerTests.cpp` に、250 Hz に −8 dB（幅 0.15 oct）の狭帯域ディップがあり他帯域が ±0.5 dB のフラット系（`allowValleyBoost = false`, `residualToleranceDb = 1.5`）で、不要なバンドが 0 本かつ `converged == true` になるテストを追加すること。

### 完了条件
- [ ] 要件 1〜5 がすべて実装され、各回帰テストが追加されていること
- [ ] `cmake --build build --target EasyEQTests` がエラーなく成功すること
- [ ] `./build/EasyEQTests --gtest_brief=1` で既存・新規テストがすべて PASS すること（実機スキップ 3 件除く）
- [ ] `.orchestra/reports/T005-wave0-dsp-critical.md` に完了報告が書かれていること

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/DSP/RtaSplAnalyzer.cpp`
  - `src/DSP/ImpulseResponseBuilder.cpp`
  - `src/DSP/MultiTimeWindow.h`
  - `src/DSP/OctaveSmoother.h`
  - `src/DSP/EQProposer.cpp`
  - `tests/RtaSplTests.cpp`
  - `tests/ImpulseResponseTests.cpp`
  - `tests/MultiTimeWindowTests.cpp`
  - `tests/MeasurementRegressionTests.cpp`
  - `tests/EQProposerTests.cpp`
  - `.orchestra/reports/T005-wave0-dsp-critical.md`
- **編集禁止**:
  - 上記以外のすべてのファイル（UI・AudioEngine・Core 等は別タスクで扱うため触らないこと）

## 3. 参考ファイル・制約
- 既存テスト（`VirtualRigTests`, `EndToEndTests`, `MeasurementRegressionTests` 等）を壊さないこと。
- オーディオスレッドでのヒープ確保・ロックを増やさないこと。
- 詰まった場合は推測で範囲外を触らず `blocked` として報告すること。
