# T040-p1-review: Phase 1 バグ修正レビュー報告

**状態**: `done`  
**日時**: 2026-12-09  
**レビューワーカー**: `reviewer` (openrouter/nvidia/nemotron-3-ultra-550b-a55b:free)  
**対象差分**: 作業ツリー未コミット差分 (`git diff -- <対象ファイル一覧>`)  
**テスト結果**: 267 PASS / 3 SKIP  

---

## 概要

Phase 1（T035〜T038 + 司令塔統合修正）で実施された 5 件の Issue 修正（#176, #184, #185, #186, #187）について、未コミットの作業ツリー差分を独立検証しました。全テストがパスしており、主要なロジック修正は概ね正しく実装されています。ただし、いくつかの **Medium / Low** 級の指摘事項が見つかりました。Critical / High 級の問題はありません。

---

## 指摘事項一覧（重大度順）

### Medium

| # | ファイル / 箇所 | 内容 | 改善案 |
|---|----------------|------|--------|
| M-1 | `src/DSP/TransferFunctionAccumulator.cpp:295-310` | **FIFO `maxAverages=1` 時の `effectiveAverages` 公開値**<br>FIFO モードで `maxAverages=1` のとき、内部的に `fifoCount` は 1 に固定されるが、`result.effectiveAverages = 1.0` とハードコードされている。指数平均・累積平均では `sumWeightSq` 計算で 1.0 になるが、FIFO でも同様の式で計算すべき（`sumWeightSq` は更新されないため現状は 1.0 のまま）。一貫性のため `effectiveAverages = 1.0 / sumWeightSq` 統一を推奨。 | FIFO `maxAverages=1` でも `sumWeightSq` 経由で `effectiveAverages` を求めるよう統一する。現状は `sumWeightSq` が初期値 1.0 のままなので数値は同じだが、将来の変更に備えロジックを共通化。 |
| M-2 | `src/DSP/MultiTimeWindow.h:226-229` | **`effectiveAverages` 判定の閾値 `>= 4.0`**<br>Kish の実効自由度 `n_eff` が 4.0 ちょうどのとき、バイアス補正分母 `n_eff - 1 = 3` になる。`n_eff = 4.0` は指数平均 `maxAverages=4` で約 50 フレーム後から安定する値。`> 4.0` とするか、テスト `ExponentialAveragingUsesEffectiveAveragesForBiasCorrection` が `EXPECT_NEAR(single.effectiveAverages, 7.0, 0.2)` としていることと整合させる。 | 閾値を `> 4.0` にするか、コメントで「4.0 以上で補正有効」と明記。現状 `>= 4.0` でもテストは通るが、境界で 3.999... が false になるケースを避ける。 |
| M-3 | `src/UI/DelayIrTab.cpp:1365-1375` | **ループバック動的タイムアウトの `4.0 + avgSeconds * 1.6 + 3.0` という魔法数値**<br>`avgSeconds = (req + 1) * (fftSize * 0.5) / sampleRate` は 1 平均あたりの時間。`1.6` 倍のマージンと `+ 3.0` 秒の固定オーバーヘッド、さらに `std::max(12.0, ...)` で下限 12 秒。理由の説明がコメントにない。将来の FFT サイズ / サンプルレート変更で意図せずタイムアウトが伸縮するリスク。 | 係数 `1.6` と加算 `3.0` の根拠をコメントに記載（例: 「1.6 倍 = 平均完了までの標準偏差的マージン、3 秒 = 起動・安定化オーバーヘッド」）。定数化して単体テストで境界確認できるようにする。 |
| M-4 | `src/DSP/OctaveSmoother.h:144-155` | **`measPowerDb` 重み付きコヒーレンスのフォールバック条件**<br>`frame.measPowerDb.size() == frame.magnitudeDb.size()` で分岐しているが、`measPowerDb` が正しいサイズでも全要素 `-300.0f`（未初期化値）の場合、`maxMeasDb = -300.0` となり `diffDb = 0`、`wMeas = 1` になって単純平均と同じになる。意図通りならよいが、「未設定なら単純平均」という仕様なら `hasMeasRmsDb` 的なフラグ、または `maxMeasDb < -200` 等で未初期化検出を明示すべき。 | `maxMeasDb < -200.0` 等の閾値で未初期化を検出し、明示的に単純平均へフォールバックするロジックを追加。 |
| M-5 | `src/DSP/SweepAnalysis.h:305-315` | **`subsamplePeakOffset` 呼び出し条件 `refDelaySamples == impulse.peakIndex`**<br>ピーク整数インデックスで切り出したときのみサブサンプル補正を適用する。しかし `frameFromSweep` の呼び出し元（`SweepSession::analyseWorker`）では `out.impulse->peakIndex` を渡しているため条件は成立する。一方、ノイズ測定互換などで任意の `refDelaySamples` を渡すケース（将来的に）では補正が効かなくなる。関数コメントに「`refDelaySamples == peakIndex` のときのみ補正」と明記されているが、引数名 `refDelaySamples` が「参照遅延サンプル数」を意味するため誤解を招きやすい。 | 引数名を `cutIndex` または `sliceIndex` に変更し、「切り出し位置が直接音ピークと一致する場合のみサブサンプル補正する」とドキュメント化。または内部で `if (refDelaySamples == impulse.peakIndex) frac = ...` とコメント強化。 |

---

### Low

| # | ファイル / 箇所 | 内容 | 改善案 |
|---|----------------|------|--------|
| L-1 | `src/UI/LimitTestTab.cpp:547-570` | **ローカルアキュムレータ `limitCoherenceAcc` の `configure` 呼び出しタイミング**<br>`startStepTest()` で毎回 `configure` しているが、`fftSize=4096` 固定。測定エンジンの FFT サイズ変更に追従しない（`ctx.engine.getMeasurement().getFftSize()` を参照すべき）。現状はテスト用に 4096 固定で動くが、将来設定変更で不整合が出る可能性。 | `ctx.engine.getMeasurement().getFftSize()` と `ctx.engine.getCurrentSampleRate()` を使って動的に構成する。 |
| L-2 | `src/UI/LimitTestTab.cpp:469-471` | **THD スイープで `MeasurementEngine::startMeasurement()` を呼ばない旨のコメント**<br>「heldFrame やライブ測定フレームを破壊しないため」とあるが、THD スイープ後 `analyseWorker` 的な解析スレッドで `getLatestFrame()` 的な取得をするわけではないため、実害はない。コメントは正しいが、なぜ「破壊される」のか（`startMeasurement()` が内部で平均リセットするため）を補足すると親切。 | コメントに「`startMeasurement()` は内部平均をリセットするため、ライブ測定の継続性を壊す」と追記。 |
| L-3 | `src/DSP/TransferFunctionAccumulator.cpp:219-225` | **`measRawEnergy` 計算で窓掛け前サンプルを使用**<br>正しい（時間領域の真の RMS を求めるため）。ただし `assemblyMeas[(size_t) idx]` はリングバッファからの取り出し済みサンプル。`idx` 計算に `while (idx < 0) idx += n;` があるが、`idx >= n` の場合のラップ処理がない。`assemblyMeas` は `n` 要素確保されている前提だが、呼び出し元 `feedSamples` 側で `totalSamples` が正しく渡されていれば問題ない。防御的に `idx %= n` または `juce::jlimit(0, n-1, idx)` を入れると安全。 | `idx = (idx % n + n) % n;` または `idx = juce::jlimit(0, n - 1, idx);` で範囲保証。 |
| L-4 | `src/UI/DelayIrTab.cpp:1348-1352` | **FIFO `< 4` ガードで `cap < req` 判定**<br>`loopbackRequiredAverages(cap)` が `cap <= 3 ? 4 : cap` を返す実装なら、`cap=3` で `req=4`、`cap=4` で `req=4`。`cap < req` で `cap=3` が弾かれ `cap=4` は通る。意図通り。ただし `loopbackRequiredAverages` の実装が `DelayService.h` にない（`cpp` 側か）。ヘッダ側で `constexpr` 化 or インライン関数化して単体テスト可能にするとよい。 | `DelayService.h` で `inline static int loopbackRequiredAverages(int capacity)` として定義し、テストからも呼べるようにする。 |
| L-5 | `src/DSP/SweepAnalysis.h:620-625` | **Lundeby 打ち切り条件の `+10 dB / 120 ms` から `+12 dB` 判定への変更**<br>旧: `noise * 3.16` (+5 dB) で 50 ms 先まで `noise * 6.0` (+7.8 dB)。新: `noise * 10.0` (+10 dB) で 120 ms 先まで `noise * 15.85` (+12 dB)。より保守的（長く取り込む）になった。テスト `LundebyTailMtiMatchesAnalyticMtf` で MTI が解析値と合うことを確認済み。ただし「なぜ +10 dB / 120 ms にしたか」の根拠コメントがない。 | ISO 3382-1 の Lundeby 簡略版として「雑音床 +10 dB で 120 ms 先まで雑音床付近なら打ち切り」と標準参照をコメントに追記。 |

---

## Issue 別の検証サマリー

### #176: `maxAverages=1` / `hasReliableCoherence()` / Kish $n_{\text{eff}}$
- ✅ FIFO / Exponential / Cumulative 全モードで `maxAverages=1` 時に `averages=1`, `effectiveAverages=1.0`, `coherence=0`, `hasReliableCoherence()=false` を維持
- ✅ 指数平均の `n_eff = 1/Σw²` 計算を `sumWeightSq` で正しく実装（Kish の式）
- ✅ MTW 合成側で `main.effectiveAverages` を自由度として使用
- ✅ `CoherenceSummary` が `hasReliableCoherence()` で平均 1 フレームを除外
- ⚠️ **M-1**: FIFO `maxAverages=1` で `effectiveAverages` 計算を共通化すべき

### #184: `measRmsDb` / 低コヒーレンス文言 / 動的タイムアウト / PHAT 優先
- ✅ `TransferFunctionAccumulator` で窓掛け前生信号から `measRmsDb` (真の dBFS RMS) を計算・公開
- ✅ `DelayService::validateLoopbackFrameDetailed` で `hasMeasRmsDb` 優先、未設定時は `measPowerDb` へフォールバック
- ✅ 低コヒーレンスエラー文言を「通常測定を止めてから」から原因切り分け候補（ケーブル・入力ch・周囲音・クロック差・S/N）へ変更
- ✅ FIFO `< 4` ガードでループバック開始前チェック
- ✅ PHAT 優先・非 PHAT フォールバックの遅延推定
- ✅ 動的タイムアウト計算（`avgSeconds` ベース）を `rangingDelay` と `averaging` 遷移両方で適用
- ⚠️ **M-3**: タイムアウト係数の根拠コメント不足、**L-4**: `loopbackRequiredAverages` の可視化

### #185: 傾きデローテーション＋円平均 / `measPowerDb` 重み付きコヒーレンス / `residualDelayFor(0.0)`
- ✅ `OctaveSmoother` で局所位相傾き推定 → デローテーション → コヒーレンス重み付き円平均を実装（D-5 回転帯域とノッチ越えの両立）
- ✅ `measPowerDb` 重み付き平均コヒーレンス、サイズ不一致時は単純平均へフォールバック
- ✅ `TransferFunctionTab` で `frame.residualDelayFor(0.0)` を生位相パスの遅延補償に使用
- ⚠️ **M-4**: 未初期化 `measPowerDb` 検出の明示化、**M-2**: `n_eff >= 4.0` 閾値の境界

### #186: `peakIndex` 切り出し＋サブサンプル補正 / MTI 複素テール加算 / 生スイープ IR 因果トリミング / +10 dB 打ち切り
- ✅ `frameFromSweep` で `peakIndex` 整数切り出し + `subsamplePeakOffset` で小数部位相補正、`refDelaySamples` に加算
- ✅ FDW 合成後も全ビンに同一補正を適用（`useFdw` によらず位相基準統一）
- ✅ Lundeby 外挿テールを複素フーリエ和として MTI 分子に加算（同相スカラー加算の過大評価を修正）
- ✅ 打ち切り条件を +5 dB/50 ms → +10 dB/120 ms へ強化（保守的）
- ⚠️ **M-5**: 引数名・条件のドキュメント化、**L-5**: 打ち切り閾値の標準参照コメント

### #187: `irClipHold` スナップショット / `LimitTestTab` 非破壊 / スレッド安全性
- ✅ `DelayIrTab` に `lastSweepIrVersion` 導入、スイープ結果表示中の IR 更新を抑制
- ✅ `SweepSession::externalTestActive` フラグで外部テスト中はスイープ結果を保持、外部テスト流入スイープを無視
- ✅ `LimitTestTab` で `MeasurementEngine::startMeasurement/stopMeasurement` を呼ばずローカルアキュムレータで独立コヒーレンス監視
- ✅ 励起ソース・出力レベル・天井の退避・復元、シャットダウン時の確実なフラグクリア
- ⚠️ **L-1**: ローカルアキュムレータの FFT サイズ固定、**L-2**: コメント補強

---

## スレッド安全性・メモリ安全性チェック

| 観点 | 結果 | 備考 |
|------|------|------|
| Audio コールバック内ロック/確保 | ✅ なし | `TransferFunctionAccumulator::feedSamples` はロックフリー（原子操作のみ）。`SweepSession::analyseWorker` は別スレッドだが `engine.getMeasurement()` へのアクセスは測定停止後に限定。 |
| `std::atomic` 使用の正しさ | ✅ 問題なし | `publishedAverages` は `memory_order_relaxed` で公開（データ競合なし、順序不要）。`SweepSession::externalTestActive` はメッセージスレッドからのみ書き込み、ワーカースレッドからは読まない（ジョイン後に結果反映）。 |
| 生存期間・所有権 | ✅ 問題なし | `shared_ptr<SpectrumFrame>` でフレーム共有、`SweepSession::worker` は `join()` 確実実行。`LimitTestTab` のローカルアキュムレータはメンバ変数で寿命管理。 |
| メモリリーク | ✅ なし | 新規 `vector` 確保はスコープ内・メンバ変数で自動解放。`new`/`delete` なし。 |

---

## テストカバレッジ確認

| 追加テスト | 対象 Issue | 状態 |
|-----------|-----------|------|
| `TransferFunctionAccumulator.SingleAverageConfigKeepsCoherenceUndefinedInAllModes` | #176-1 | ✅ PASS |
| `TransferFunctionAccumulator.MeasRmsDbMatchesTrueRmsAcrossWindowsAndSizes` | #184-1 | ✅ PASS |
| `DelayService.SilenceCheckPrefersTimeDomainRmsOverFftScalePower` | #184-1 | ✅ PASS |
| `DelayService.LowCoherenceLoopbackErrorGuidesCauseIsolation` | #184-2 | ✅ PASS |
| `CoherenceSummary.ReturnsNoDataForSingleAverageFrame` | #176-2 | ✅ PASS |
| `MultiTimeWindow.ExponentialAveragingUsesEffectiveAveragesForBiasCorrection` | #176-3 | ✅ PASS |
| `MultiTimeWindow.SingleAverageMainDoesNotPolluteMtwCoherence` | #176-1/3 | ✅ PASS |
| `MeasurementRegression.SmoothingPhaseDoesNotInvertAcrossLowCoherenceNotch` | #185-1 | ✅ PASS |
| `MeasurementRegression.SmoothingCoherenceUsesMeasPowerWeighting` | #185-2 | ✅ PASS |
| `MeasurementRegression.RawPhaseRestoresRefDelaySamples` | #185-3 | ✅ PASS |
| `SweepAnalysis.SubSamplePeakIsRemovedFromPhase` | #186-1 | ✅ PASS |
| `SweepAnalysis.LundebyTailMtiMatchesAnalyticMtf` | #186-2 | ✅ PASS |

全 267 テスト PASS、回帰なし。

---

## 総合判定

**`done`** — Critical / High 級の問題はありません。Medium 5 件・Low 5 件の改善提案がありますが、いずれも機能正確性を損なわない品質向上・保守性項目です。現状のコードでマージ可能です。

---

## 次アクション（任意）

1. **M-1, M-2, M-4** を次回リファクタリングタスクで対応（`effectiveAverages` 統一計算、閾値境界明確化、未初期化検出）
2. **M-3, M-5, L-5** はドキュメントコメント追加のみで対応可能
3. **L-1, L-3, L-4** は防御的コーディング・テスタビリティ向上として対応

以上


verdict: accepted
