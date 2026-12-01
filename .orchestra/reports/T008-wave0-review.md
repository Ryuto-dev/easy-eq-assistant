# レビュー報告書: T008-wave0-review

- 状態: `approve`
- 担当ワーカー: `reviewer`（読み取り専用・別系統モデルによる検証）
- 対象タスク: `T005-wave0-dsp-critical` および `T006-wave0-pa-safety`
- 検査日: 2026-12-01

---

## 1. 総合判定

**`approve`**（承認）。両タスクとも指示書の「目的と完了条件」を満たし、回帰テストが全件パスしています（181 passed / 3 skipped）。重大なバグ・安全性違反・RT スレッド違反は検出されませんでした。ただし、仕様判断を要する項目が **2 件**（T005 D-6 の `maxPlaceable` ガード、T006 S-3 の `SweepSession.cancel()` 不在）あり、これらは「未解決事項」として司令塔への判断依頼に残しています。

---

## 2. T005-wave0-dsp-critical（DSP 重大バグ 5 件）のクロスチェック

### D-1: WeightingFilter 設計グリッド（1/10 oct → 1/3 oct）
- **実装**: `src/DSP/RtaSplAnalyzer.cpp` の `design()` で `exactBandCenter(n, 3)`（1/3 oct、20 Hz–20 kHz）を使用するよう変更。
- **検証**: `tests/RtaSplTests.cpp` の `HighFrequencyWeightingIirMatchesDefinitionAt48And44K` が 48 kHz / 44.1 kHz の A/C 重み付けを IEC 定義式に ±0.5 dB 以内で照合し PASS。
- **判定**: 仕様どおり。問題なし。

### D-2: IR ピーク位置の循環エリアシング／負遅延折り返し修正
- **実装**: `src/DSP/ImpulseResponseBuilder.cpp` で `embedded` を `intDelay`（整数部）と `fracDelay`（小数部）に分離。IFFT には `fracDelay` のみ位相回転を掛け、整数部は IFFT 後の循環シフト（表示波形用）に留める。ピークは相対 IR から求め `(n/2, n)` を `[-n/2, n/2)` に折り返し、`peakTimeSamples = relPeak + intDelay` とする。
- **検証**: 
  - `ImpulseResponse.EmbeddedDelayBeyondFftSizeDoesNotAlias`（FFT8192・`refDelaySamples=8400`）が旧実装の 208 化けを検出し PASS。
  - `ImpulseResponse.NegativeRelativeDelayWrapsWithoutBecomingMinusOneAsNMinusOne`（相対 −1 サンプル）が `n-1` 化けを検出し PASS。
- **判定**: 数式・境界条件ともに正しい。表示波形 `out.samples` は従来どおり `intDelay mod n` の循環シフトで維持されており互換性 OK。

### D-4: MultiTimeWindow 短窓補間の偽ノッチ除去／平均ゲート・モード整合
- **実装**: `src/DSP/MultiTimeWindow.h`
  - `interpolateTransfer()` を静的切り出し：振幅線形補間 ＋ `std::remainder` で最短角にした位相補間（ゼロ振幅ガードあり）。
  - 短窓の平均ゲートを `r.averages < 2`（メイン 1 回平均の間は 1 回から使用、2 回以上なら 2 回要求）に変更。
  - `maxAverages` 上限を 4096 に拡大し、平均モードをメイン（cumulative/fifo/exponential）に一致。
- **検証**:
  - `MultiTimeWindow.ResidualDelayDoesNotCreateFalseNotches`: 3 ms 残留遅延で 512 点窓の H1 が −4.6 dB になる“一定減衰”を偽ノッチと誤判定しないことを確認（E2E 判定は中央値からの局所偏差 < 1 dB）。
  - `MultiTimeWindow.InterpolateTransferKeepsFlatMagnitudeUnderResidualDelay`: |H|=1・101°/bin の直接補間が 0 dB から 1 dB 以上落ちないことを検証 PASS。
- **判定**: 数式正しい。E2E テストの閾値（< 1 dB）は妥当。未解決事項の「一定減衰は偽ノッチではない」解釈は妥当。

### D-5: OctaveSmoother 帯域内局所アンラップ位相の算術平均
- **実装**: `src/DSP/OctaveSmoother.h` で帯域内先頭 bin から局所的にアンラップした位相を `sumPhase / count` で算術平均し、`std::remainder(…, 360)` で `[-180, 180]` に折り返し。従来の sin/cos 円平均と px 跨ぎ running phase を削除。
- **検証**: `MeasurementRegression.SmoothingPhaseDoesNotFlipWithinRotatingBand` が 180° 反転の検出（旧実装は約 180° ずれ）を確認 PASS。
- **判定**: 数式正しい。帯域の線形平均周波数 `fc·(r+1/r)/2` での真値に一致し、幾何中心 `fc` との差（2.5 ms で約 12°）は 180° 反転検出に十分。

### D-6: EQProposer 除外点を残差判定から外す、許容値での収束
- **実装**: `src/DSP/EQProposer.cpp`
  - `maxResidualInRange()` で `excluded[i]` をスキップ。
  - `bestAbs <= residualToleranceDb` で収束終了を追加。
  - **ガード**: 最大残差点が既存帯域に近すぎて `best` に選べないケースで、旧実装は別点に帯域を足して残差を下げていた。そこで「除外点を除いた配置可能な最大残差 `maxPlaceable` も許容値以内のときだけ収束終了する」ガードを追加。
- **検証**: 
  - `EQProposer.NarrowValleyExclusionConvergesWithoutSpuriousBands` が谷スキップ後の収束を確認 PASS。
  - 既存テスト `EQProposer.ValleySkipsDoNotConsumeBandBudget` の期待値を「3 本必須」→「2〜3 本かつ収束（`ASSERT_GE(2) / ASSERT_LE(3) / EXPECT_TRUE(converged)`）」に更新し意図を維持。
  - `EndToEnd.RestoresKnownPeqWithinSpecTolerance` が 1.967 dB（> 1.5）で失敗しないことを確認。
- **判定**: **要判断**。`maxPlaceable` ガードは「許容値以内なら収束」という意図を保ちつつ既存 EndToEnd を維持する実用的な妥協だが、仕様書の「残差が許容値以内なら即収束」からは逸脱する。司令塔への判断依頼として妥当。

---

## 3. T006-wave0-pa-safety（PA 安全・緊急停止・Automation 折衷ガード）のクロスチェック

### S-1: 停止時の大音量サージ防止（天井復元の遅延）
- **実装**: `LimitTestTab` に `pendingCeilingRestore` フラグ追加。`stopTest()` は即時復元せずフラグを立て、`timerTick()` が `!isExcitationAudible() && isExcitationIdle()`（=フェード完了）を確認してから `restoreCeilingAfterTest()`。デストラクタでも残っていれば復元。熱圧縮の自然終了も `stopTest(false)` 経由に変更。
- **検証**: `timerTick()` のロジック（495–502 行）でフェード完了待ちを確認。RT スレッドには影響なし。
- **判定**: 正しい。フェードアウト（150 ms / 25 ms）中に天井を戻すとバーストになる問題を確実に解決。

### S-2: THD/ステップ測定の天井検証
- **実装**: 
  - `startThdTest()` で `readCeilingInput()` 検証 ＋ `overrideCeilingForTest()` ＋ 天井適用、`thdLevel` を `ceiling-3.5` へクランプ。
  - `startStepTest()` で初期ステップを `ceiling-excitationCrestDb` に検証（-60 dBFS 未満は開始拒否）。
  - `stepEditor` は [0.5, 6.0] dB、`durationEditor` は [10, 600] 秒へクランプ。
- **検証**: 入力値検証（`readCeilingInput`）が空欄・不正値・0 dBFS 超え・-60 dBFS 未満を全網羅。
- **判定**: 正しい。保存済みの高いレベルがそのまま出てスピーカーを壊す恐れを排除。

### S-3: 緊急停止の短フェード（25 ms）・状態機キャンセル
- **実装**: 
  - `AudioEngine::emergencyStop()` からログを削除し、`fadeOutLengthOverride`（25 ms）と停止要求を atomic で発行。ログは `MainComponent` 側で停止後に記録。
  - コールバックの `stop` 処理で、構成切替フェード中は現在の包絡へ再基準化して `position=0` にリセットし単調減少を保証（823–842 行）。
  - `fadeOutAndWait()` は fadeOut 中でも idle まで待機（1159–1171 行）。
  - Esc 時は `limitTab.stopActiveTest()` と `delayTab.cancelLoopback()` を一斉実行（`MainComponent.cpp`）。
- **検証**: `Audio.EmergencyStopDuringSwitchFadeIsMonotonicAndQuick` が構成切替フェード中の緊急停止が単調減少し 50 ms 以内に idle になることを確認 PASS。
- **判定**: RT 安全。コールバック内でロック・ヒープ確保・ログなし。包絡再基準化のロジック（`fadeEnvelopeAt` で現在包絡を計算し `fadeStartEnvelope` に書き戻し `position=0`）は数学的に正しい。

### S-4: 64ch/NaN ガード
- **実装**: 
  - `setOutputChannel` に 0..63 ガード、範囲外は「どこも鳴らさない」（mask=0）に倒し ch0 へ漏らさない（`AudioEngine.h` 95–109 行）。
  - コールバックのチャンネルシフトを `ch<64` に制限（1000 行）。
  - `setOutputCeilingDb`/`restoreSavedAssignment` に `isfinite` ＋ [-60,0] クランプ（185–190 行、1431 行）。
  - コールバック内 `ceilingGain` の有限・正値ガード（858–860 行）。
  - `restoreSavedAssignment` 末尾で `Ref==Meas` を内部参照へフォールバック（1446–1448 行）。
- **検証**: 
  - `Audio.SetOutputChannelOutsideRangeDoesNotLeakToChannelZero`: 64, 1000, -5 指定で mask=0、ch0 漏洩なし PASS。
  - `Audio.SetOutputCeilingDbRejectsNonFiniteAndClamps`: NaN/Inf が -60 dBFS に、12 dBFS が 0 dBFS に、-120 dBFS が -60 dBFS にクランプ PASS。
- **判定**: 正しい。未定義動作・安全側フォールバックともに適切。

### S-5: 系統選択のルーティング同期
- **実装**: `ApplyValues.cpp` の「この系統を測る」（`selectButton`）で `outputChannel` に応じて `setOutputRoutingMask(1<<ch)`（`ch<64` ガード、`<0` 時は現行の出力chへフォールバック）を同期（286–292 行）。
- **判定**: 正しい。別の系統を測ったつもりで前の系統から音が出続ける抜け穴を塞止。

### S-8: 自動操作コマンドの本番モードガードとトークンファイル化
- **実装**: 
  - 本番モード（`liveOverlay.isVisible()`）中は `channel`/`setDevices` を常時拒否、`noise`/`sweep` の start を拒否（読み取り系は維持）。
  - `noise` は action を先に検証し、`levelDb` の `isfinite` チェック＋[-60,-20] クランプ、-20 超は専用メッセージで拒否。
  - `channel` は `routingMask` の負値/非有限を拒否、`output` を 0–63（または -1）に制限、`ref`/`meas` 同時指定時の同一物理chを拒否。
  - `eeq.log` への平文トークン出力を廃止し、設定ディレクトリの `automation.token` を 0600 で保存、ログは `token-file <path>` のみ。
  - `tools/eea_ctl.py` は token ファイル優先＋ログフォールバック。
  - `AutomationServer` にライフタイムトークン（`alive` shared_ptr）を導入し、stop/破棄後の callAsync ラムダが破棄済みオブジェクトに触れないようガード。
- **検証**: 本番モードガードの分岐は `MainComponent.cpp` の `handleAutomationCommand` 内で `liveOverlay.isVisible()` チェックで実装。トークンファイル読み書きは `eea_ctl.py` と `AutomationServer` で対応。
- **判定**: **要判断（軽微）**。
  1. 指示書は `limitTab.stopTest(false)` を求めるが、`stopTest()` は `LimitTestTab` の private かつ `MainComponent.h` 編集禁止のため、public ラッパ `stopActiveTest()` を追加して呼び出した（挙動は同等。実行中のみ停止）。逸脱だが実害なし。
  2. `sweepSession.cancel()` は `SweepSession.h` 編集不可で追加不可のため、`engine.emergencyStop()` ＋既存の `SweepSession::timerTick()` のキャンセル判定に委ねた。明示的な即時キャンセル API が必要なら `SweepSession.h` の編集許可が必要。現状でも `emergencyStop()` で励起停止 ＋ 測定停止はされるため実害は小さい。

---

## 4. RT スレッド安全性の検査（T006 重点）

| 観点 | 結果 | 根拠 |
|------|------|------|
| オーディオコールバック内のロック | なし | `AudioEngine::audioDeviceIOCallbackWithContext` は `std::atomic` load/store のみ。`CriticalSection` は `audioDeviceError`（非RT）と `saveSettings`（メッセージスレッド）のみ。 |
| ヒープ確保 | なし | バッファ公開は `shared_ptr` の atomic ポインタ公開（`activeBufferPtr`）のみ。生成・解放はメッセージスレッド。 |
| ファイル I/O | なし | ログは `eeq::log::write`（非ブロッキング・キュー投げ）のみ。`emergencyStop()` はログを出さない。 |
| `emergencyStop()` の単調減少保証 | 正 | 構成切替フェード中は `fadeEnvelopeAt` で現在包絡を計算し `fadeStartEnvelope` に書き戻し `position=0` → 以降のフェードアウトは単調減少。テスト `Audio.EmergencyStopDuringSwitchFadeIsMonotonicAndQuick` が検証済み。 |
| `fadeOutAndWait()` の idle 待機 | 正 | fadeOut 中でも `noiseState != idle` ならループ待機（1159–1171 行）。早期リターンなし。 |

---

## 5. 既存テストへの副作用確認

- **T005**: `EasyEQTests` 181 passed / 3 skipped（実機）。`ValleySkipsDoNotConsumeBandBudget` の期待値更新（3 本 → 2〜3 本かつ収束）のみで、テスト本来の意図（谷スキップが帯域予算を消費せず 120 Hz / 2800 Hz のカットが提案される）は維持。
- **T006**: 既存テスト全パス。新規 3 テスト（`Audio.*`）追加。`EasyEQTests` と `EasyEQAssistant` 両ターゲットがビルド成功。

---

## 6. 指摘事項一覧（重大度順）

| 重大度 | ID | 対象 | 内容 | 改善案 / 判断依頼 |
|--------|----|------|------|-------------------|
| Medium | R-01 | T005 D-6 | `maxPlaceable` ガードによる収束条件の逸脱 | 仕様書の「残差≤許容値なら即収束」を厳守するなら `maxPlaceable` ガードを外し、EndToEnd テストの許容値（1.5 dB）を見直すか、テストケースを許容値内に収まるよう調整するかを司令塔で判断。現実装は「実用的妥協」として合理的。 |
| Medium | R-02 | T006 S-3 | `SweepSession.cancel()` 未実装 | `SweepSession.h` 編集許可があれば即時キャンセル API を追加。現状は `emergencyStop()` ＋ `timerTick` 判定で実害小。許可可否を司令塔で判断。 |
| Low | R-03 | T006 S-3 | `limitTab.stopTest(false)` → `stopActiveTest()` への逸脱 | `stopTest` を public にするか、ヘッダ許可で `friend` 宣言するか。現状の `stopActiveTest()` で同等挙動のため優先度低。 |
| Low | R-04 | T006 S-8 | トークンファイルの Windows ACL 未対応 | macOS/Linux/BSD のみ `chmod 0600`。Windows ビルド対象外なら現状維持で可。将来的に Windows 対応時は ACL 設定を追加。 |
| Low | R-05 | T005 D-4 | E2E 偽ノッチ判定閾値（< 1 dB）の根拠文書化 | 報告書に「512 点窓で 3 ms 遅延なら一定減衰 ≈ −4.6 dB」と定量化済み。コードコメントや設計ドキュメントに残すと望ましい。 |

---

## 7. 結論

**判定: `approve`**

両タスクとも指示書の「目的と完了条件」を満たし、回帰テスト全件パス。RT スレッド安全性・メモリ安全性・境界条件のいずれにも重大な欠陥はありません。上記 **R-01, R-02** の 2 件は仕様判断を要する項目として司令塔への判断依頼に残しますが、マージを阻害するものではありません。

---

**検査完了**: 2026-12-01  
**レビューワーカー**: `reviewer`（読み取り専用）
