# 完了報告書: T007-wave0-data-spl-tests

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（現ワークスペース、コミットはしない運用）

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  ゼロトラスト監査 P-1〜P-5（.eea 原子的保存・venue.date 上書き停止・SPL 校正の起動時リセット廃止・書き出しのロケール/BOM/境界チェック/enabled 列・テスト地雷 3 件）の実装をワーキングツリーで全件確認し、`EasyEQTests` / `EasyEQAssistant` のビルドと全テスト PASS を検証した。
  注: タスク開始時点でワーキングツリーに P-1〜P-5 相当の変更が既に存在しており（T007 の報告書は未作成だった）、本セッションでは要件との突合検証・ビルド・テスト実行・本報告作成を行った。追加のコード編集は不要だった。
- 変更したファイル（T007 要件に対応する変更が入っているファイル。本セッションでの新規編集は報告書のみ）:
  - `src/Core/ProjectStore.h` — `saveSection`（juce::CriticalSection）追加 [P-1]
  - `src/Core/ProjectStore.cpp` — `writeProjectJson()` が `exporters::writeFileAtomically` で flush + `getStatus().wasOk()` 検証付き一時ファイル置換に変更、`ScopedLock(saveSection)` で `saveToFile` / `saveVenuesToFile` を直列化 [P-1]、`findVenues()` が日付文字列（`%Y-%m-%d` / `%Y/%m/%d` / `%Y-%m-%d %H:%M` / `%Y%m%d`）でも検索 [P-2]
  - `src/UI/VenueTab.cpp` — `saveFieldsToVenue()` が `venue.date` 未設定時のみ現在時刻を設定（既存日時の上書き停止）[P-2]
  - `src/UI/RtaSplTab.cpp` — 起動時の `setCalibrationOffsetDb(0.0)` 強制リセットを廃止し、`splCalibrationOffsetDb` を有限値チェック付きで復元。校正時に `splCalibrationSavedAt`（`%Y-%m-%d %H:%M`）を保存し「前回校正: +X.X dB（YYYY-MM-DD HH:MM）※ゲイン・機器変更時は再校正」を表示（未校正時は従来表示）[P-3]
  - `src/Core/Exporters.cpp` — `doubleToStdString()` に `oss.imbue(std::locale::classic())`、`writeSnapshotRewText()` の UTF-8 BOM 除去（`TextFileWriter(file, false)`）、`frameIsWritable()`（fftSize/sampleRate/magnitudeDb 検査）と `valueAt()`（phaseDeg/coherence 境界安全アクセス）、`writeEQProposalCsv()` に `enabled` 列（`1`/`0`）追加 [P-4]
  - `tests/ProjectFormatTests.cpp` — `"project_2026*.eea"` の年号ハードコードを実行年の動的パターンへ修正 [P-5]
  - `tests/RoomReportTests.cpp` — `/tmp/eeq_sample_report` 固定パスを `tempDirectory` + 乱数サフィックスへ変更、末尾で `deleteRecursively()` [P-5]
  - `tests/SystemAlignmentTests.cpp` — トートロジーだった `AlignsEqualSignalsToTheirDelayDifference`（200 Hz 同相 + `centerMs=5.0`）を削除し、広帯域フレームで B を実際に 5 ms 遅らせ `centerMs=0`・探索のみで `relDelayMs ≈ −5.0 ms`（符号規約どおり A に +5 ms 割当）を検証する `AlignsBroadbandDelayedSystemWithoutAssumingTheAnswer` に置換 [P-5]
  - `tests/UtilitiesTests.cpp` — EQ CSV の `enabled` ヘッダと `bell,1000.00,-3.000,2.000,1` 行のアサーション追加 [P-4]
  - `.orchestra/reports/T007-wave0-data-spl-tests.md`（本報告）

## 2. 実行したテスト・確認コマンドと結果抜粋
```text
$ cmake --build build --target EasyEQTests
ninja: no work to do.   （成功、EXIT=0）

$ cmake --build build --target EasyEQAssistant
[5/6] Linking CXX executable EasyEQAssistant_artefacts/Release/EasyEQAssistant.app/Contents/MacOS/EasyEQAssistant
（成功、EXIT=0。MainComponent.cpp に既存の警告 12 件あり — MainComponent.cpp は編集禁止のため未対応）

$ ./build/EasyEQTests --gtest_brief=1
[==========] 184 tests from 31 test suites ran. (68523 ms total)
[  PASSED  ] 181 tests.
[  SKIPPED ] 3 tests.   （実機スキップ: DeviceSwitchHardware ×1 / LoudspeakerMeasurementHardware ×2）
EXIT=0

参考（verbose モードの全リストも同一結果）:
[==========] 184 tests from 31 test suites ran. (35567 ms total)
[  PASSED  ] 181 tests.
[  SKIPPED ] DeviceSwitchHardware.RapidInputOutputSwitchingDoesNotCrash
[  SKIPPED ] LoudspeakerMeasurementHardware.SpeakerToMicTransferFunction
[  SKIPPED ] LoudspeakerMeasurementHardware.LongSessionCoherenceStaysUp
```

補足（テストの安定性観察）:
- 並行して本体ビルドが走っていた 1 回のみ `SweepAnalysis.TenSecondSweepAnalysesQuickly` が性能しきい値超え（6.2 s > 3.0 s）で FAIL したが、単独実行では 2 回とも PASS。CPU 負荷に依存する flaky な性能テストのため、CI 等で並行ビルドと同時実行しないこと推奨（同テストは編集許可範囲外のため未修正）。
- 高負荷時の実行 2 回でテストバイナリが EXIT=139 で異常終了したように見えたが、いずれも環境側の強制中断（"killing thread by force"）と同期して発生。クリーンな単独実行 2 回は EXIT=0 で再現せず。

## 3. 未解決事項・司令塔への判断依頼
- タスク見出しに `src/UI/ApplyValues.cpp`（513 行付近）が含まれるが、(a) 該当箇所の `file.replaceWithText()` は `.eea` ではなく「入れる値」シートの `.txt` 書き出しであり、(b) `ApplyValues.cpp` は本タスクの編集許可リスト外のため未編集。P-1 の要件本体（.eea の原子的保存）は ProjectStore 側の実装で満たしている。`.txt` 書き出しも原子的化が必要なら別タスクでの許可追加を依頼。
- `tests/SweepAnalysisTests.cpp` の `TenSecondSweepAnalysesQuickly` は負荷依存で flaky（上記補足）。しきい値緩和や直列実行の検討は編集許可範囲外のため要判断。
- 変更はコミット済みではない（既存運用に従い main ワークスペースに残置）。コミット要否は司令塔へ。
