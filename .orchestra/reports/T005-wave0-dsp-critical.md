# 完了報告書: T005-wave0-dsp-critical

- 状態: `needs-review`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（現ワークスペース）

## 1. 結果の要約と変更ファイル一覧

- 要約: D-1/D-2/D-4/D-5/D-6 の 5 件を修正し、各要件の回帰テスト 7 本を追加した。`EasyEQTests` は
  181 passed / 3 skipped（実機スキップ、合計 184 テスト。2/3 回目の検証セッション時点）で全件成功。
  既存テストのうち `ValleySkipsDoNotConsumeBandBudget` の期待値のみ、D-6 の収束修正に合わせて
  「3 本必須」→「2〜3 本かつ収束」に更新した（下記 3 章）。
- 変更したファイル:
  - `src/DSP/RtaSplAnalyzer.cpp`（D-1: 重み付け設計グリッドを 1/10 oct → 1/3 oct）
  - `src/DSP/ImpulseResponseBuilder.cpp`（D-2: IR ピーク位置の循環エリアシング／負遅延折り返し修正）
  - `src/DSP/MultiTimeWindow.h`（D-4: 振幅＋最短角位相の補間、平均ゲート、平均モード整合）
  - `src/DSP/OctaveSmoother.h`（D-5: 帯域内局所アンラップ位相の算術平均）
  - `src/DSP/EQProposer.cpp`（D-6: 除外点を残差判定から外す、許容値での収束）
  - `tests/RtaSplTests.cpp`（D-1 回帰テスト）
  - `tests/ImpulseResponseTests.cpp`（D-2 回帰テスト 2 本）
  - `tests/MultiTimeWindowTests.cpp`（D-4 回帰テスト 2 本）
  - `tests/MeasurementRegressionTests.cpp`（D-5 回帰テスト）
  - `tests/EQProposerTests.cpp`（D-6 回帰テスト、既存 `ValleySkips...` の期待値更新）
  - `.orchestra/reports/T005-wave0-dsp-critical.md`（本ファイル）

### 要件ごとの実装内容
1. **D-1**: `WeightingFilter::design()` の `maxError` 評価を `exactBandCenter(n, 3)`（1/3 oct、20 Hz〜20 kHz）へ変更。
   48 kHz / 44.1 kHz の A/C 重み付けを 10 k / 12.5 k / 16 kHz で IEC 定義式に ±0.5 dB 以内で照合するテストを追加。
2. **D-2**: `embedded` を整数部 `intDelay` と小数部 `fracDelay` に分離。IFFT には `fracDelay` のみ位相回転、
   整数部は IFFT 後の循環シフト（表示波形 `out.samples` 用）。ピークは相対 IR から求め `(n/2, n)` を
   `[-n/2, n/2)` に折り返し、`peakTimeSamples = relPeak + intDelay` とした。`out.samples` の描画位置は
   従来どおり `intDelay mod n` の循環シフトで維持。FFT8192・`refDelaySamples=8400` と、相対 −1 サンプルの
   回帰テストを追加（旧実装の 208 / 8191 化けを検出）。
3. **D-4**: 短窓 transfer の補間を「振幅の線形補間＋`std::remainder` で最短角にした位相補間」に変更し、
   `interpolateTransfer()` として切り出し。ゼロ振幅ガードあり。短窓の平均ゲートを `r.averages < 2`
   （メインが 1 回平均の間は 1 回から使用）に変更。短窓の `maxAverages` 上限を 4096 にし、モードを
   メイン（cumulative / fifo / exponential）に一致させた。
4. **D-5**: 帯域内で先頭 bin から局所的にアンラップした位相を `sumPhase / count` で算術平均し、
   `std::remainder(…, 360)` で `[-180, 180]` に折り返す方式へ変更（`sin/cos` 円平均と px 跨ぎの running phase を削除）。
5. **D-6**: `maxResidualInRange()` で `excluded[i]` をスキップ。`bestAbs <= residualToleranceDb` での
   収束終了を追加（下記 3 章に既存テスト両立のためのガードを記載）。

## 2. 実行したテスト・確認コマンドと結果抜粋

**再検証（2026-12-01、2 回目の実施セッション）**: 先行セッションで実装済みだった変更を、差分レビュー（要件 1〜5 と
回帰テストの突き合わせ、編集許可範囲の確認）および下記コマンドの再実行で検証した。結果は下記のとおり同一で、
コードの追加変更は不要だった。

```text
$ cmake --build build --target EasyEQTests
[0/2] Re-checking globbed directories...
ninja: no work to do.（エラー・警告なし）

$ ./build/EasyEQTests --gtest_brief=1
[==========] 181 tests from 31 test suites ran. (19454 ms total)
[  PASSED  ] 178 tests.
[  SKIPPED ] 3 tests.
（Skip は LoudspeakerMeasurementHardwareTests の実機テスト 3 件。EEQ_HARDWARE_TESTS 未設定）

$ ./build/EasyEQTests --gtest_filter='RtaSpl.HighFrequencyWeightingIirMatchesDefinitionAt48And44K:ImpulseResponse.EmbeddedDelayBeyondFftSizeDoesNotAlias:ImpulseResponse.NegativeRelativeDelayWrapsWithoutBecomingMinusOneAsNMinusOne:MultiTimeWindow.ResidualDelayDoesNotCreateFalseNotches:MultiTimeWindow.InterpolateTransferKeepsFlatMagnitudeUnderResidualDelay:MeasurementRegression.SmoothingPhaseDoesNotFlipWithinRotatingBand:EQProposer.NarrowValleyExclusionConvergesWithoutSpuriousBands' --gtest_brief=1
[==========] 7 tests from 5 test suites ran. (222 ms total)
[  PASSED  ] 7 tests.
```

**再検証（2026-12-01、3 回目の実施セッション）**: 3 セッション目として、ソース 5 ファイル・テスト 5 ファイルを全文読了し、
要件 1〜5 の実装と回帰テスト 7 本の突き合わせ（D-1: `exactBandCenter(n, 3)`、D-2: `intDelay`/`fracDelay` 分離＋
`relPeak` の `[-n/2, n/2)` 折り返し、D-4: 振幅＋最短角位相補間＋`minShortAverages` ゲート＋maxAverages 4096、
D-5: 帯域内局所アンラップの算術平均、D-6: `excluded` スキップ＋許容値収束）を確認。`git diff --stat` で
変更が編集許可 10 ファイルに収まっていることも確認した。テスト総数は他タスク（T006/T007 等）の追加により
181 → 184 に増えていたが、全件成功で結果は変わらず、コードの追加変更は不要だった。

```text
$ cmake --build build --target EasyEQTests
[0/2] Re-checking globbed directories...
ninja: no work to do.（エラー・警告なし）

$ ./build/EasyEQTests --gtest_brief=1
[==========] 184 tests from 31 test suites ran. (16841 ms total)
[  PASSED  ] 181 tests.
[  SKIPPED ] 3 tests.
（Skip は LoudspeakerMeasurementHardwareTests の実機テスト 3 件。EEQ_HARDWARE_TESTS 未設定）

$ ./build/EasyEQTests --gtest_filter='RtaSpl.HighFrequencyWeightingIirMatchesDefinitionAt48And44K:ImpulseResponse.EmbeddedDelayBeyondFftSizeDoesNotAlias:ImpulseResponse.NegativeRelativeDelayWrapsWithoutBecomingMinusOneAsNMinusOne:MultiTimeWindow.ResidualDelayDoesNotCreateFalseNotches:MultiTimeWindow.InterpolateTransferKeepsFlatMagnitudeUnderResidualDelay:MeasurementRegression.SmoothingPhaseDoesNotFlipWithinRotatingBand:EQProposer.NarrowValleyExclusionConvergesWithoutSpuriousBands' --gtest_brief=1
[==========] 7 tests from 5 test suites ran. (230 ms total)
[  PASSED  ] 7 tests.
```

## 3. 未解決事項・司令塔への判断依頼

- **D-6 の `bestAbs` 条件について（仕様との差分）**: 指示どおり `bestAbs <= residualToleranceDb` で
  即終了すると、`EndToEnd.RestoresKnownPeqWithinSpecTolerance` が 1.967 dB（> 1.5）で失敗した。
  最大残差点が既存帯域に近すぎて `best` に選べないケースで、旧実装は別点に帯域を足して残差を下げていた。
  そこで「除外点を除いた配置可能な最大残差 `maxPlaceable` も許容値以内のときだけ収束終了する」ガードを
  追加し、意図（許容値以内なら収束）を保ちつつ既存 EndToEnd を維持した。判断をお願いしたい。
- **既存テスト期待値の更新**: `EQProposer.ValleySkipsDoNotConsumeBandBudget` は「maxBands=3 で帯域 3 本」
  を要求していたが、D-6 の正しい収束（谷を残差から除外）では 2 本目のピークカット後に収束する。
  `ASSERT_EQ(3)` を `ASSERT_GE(2) / ASSERT_LE(3) / EXPECT_TRUE(converged)` に変更した。テスト本来の
  意図（谷スキップが帯域予算を消費せず 120 Hz / 2800 Hz のカットが提案される）は維持している。
- **D-4 の回帰テストの評価方法**: 3 ms のストリーム遅延を入れると、512 点窓の H1 は窓の重なりで帯域全体が
  約 −4.6 dB になる（推定器固有の一定減衰で偽ノッチではない）。そのため MTW の E2E テストは中央値からの
  局所偏差 < 1 dB（旧実装は 2.3 dB の落ち込み）で偽ノッチを判定し、別途追加した
  `MultiTimeWindow.InterpolateTransferKeepsFlatMagnitudeUnderResidualDelay` で |H|=1・101°/bin の
  直接補間が 0 dB から 1 dB 以上落ちないことを検証している。この解釈で問題ないか確認願いたい。
- **D-5 の位相基準**: 帯域内算術平均は「帯域の線形平均周波数 `fc·(r+1/r)/2`」での真値に一致するため、
  回帰テストの期待値はこの周波数で計算している（幾何中心 `fc` との差は 2.5 ms で約 12°）。180° 反転の
  検出には十分（旧実装は約 180° ずれる）。
- 上記以外の未解決事項: なし。
