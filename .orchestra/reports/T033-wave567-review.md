# T033-wave567-review 独立コードレビュー報告書

## 総評

**状態: `done`** — 全監査対象ファイルの `git diff` を読み取り専用で検査し、Wave 5〜7（`T027`〜`T032b`）で実装された変更（`W5-1`〜`W5-4`, `W6-1`〜`W6-5`, `W7-1`〜`W7-5`, Issue `#162`, `#163`, `#164`, `A-1`〜`A-17`）について独立監査を完了しました。

**Critical / High が 0 件ではありません**（High 2 件あり）。以下に重要度別に指摘事項を列挙します。

---

## 1. 指摘事項一覧（重要度順）

### 🔴 High（修正必須）

#### H-1: `temporaryOutputCeilingDb` のメモリオーダリング不備（データ競合）
- **ファイル**: `src/Audio/AudioEngine.cpp` 行 886, 954, 1031 / `src/Audio/AudioEngine.h` 行 472-478
- **内容**: `temporaryOutputCeilingDb` をメッセージスレッド（`setTemporaryOutputCeilingDb` / `clearTemporaryOutputCeilingDb`）が `memory_order_relaxed` で書き、オーディオスレッド（`getOutputCeilingDb` → `audioDeviceIOCallbackWithContext`）が `memory_order_relaxed` で読んでいる。C++ 標準上これはデータ競合（UB）であり、最悪の場合古い値が無限に見えたり、部分的に更新された値が読まれたりする。
- **根拠**: オーディオコールバック内で `ceilingGain = juce::Decibels::decibelsToGain(getOutputCeilingDb())` と呼び出されており、リアルタイムスレッドからの読み取りが確定している。
- **修正案**:
  - 書き込み側: `temporaryOutputCeilingDb.store(safe, std::memory_order_release);`
  - 読み取り側: `temporaryOutputCeilingDb.load(std::memory_order_acquire);`
  - `outputCeilingDb` も同様に release/acquire ペアにするか、両方を `memory_order_seq_cst` に統一する。

#### H-2: `appliedSourceAtomic` の release/acquire 不一致
- **ファイル**: `src/Audio/AudioEngine.cpp` 行 810, 823, 886 / `src/Audio/AudioEngine.h` 行 194-196
- **内容**: オーディオスレッドで `appliedSourceAtomic.store(appliedSource, std::memory_order_relaxed)` しているが、UI スレッド側の `getAppliedExcitationSource()` は `load(std::memory_order_acquire)` で読んでいる。acquire load は release store としか同期しないため、この組み合わせでは正しい同期が保証されない（緩い順序で古い値が見える可能性がある）。
- **修正案**: 書き込みを `std::memory_order_release` に変更する。

---

### 🟡 Medium（改善推奨）

#### M-1: `SweepAnalysis.h` FDW の位相アンラップ境界処理
- **ファイル**: `src/DSP/SweepAnalysis.h` 行 380-420 (`interpolateSegment` / `frameFromSweep` 内)
- **内容**: 短窓スペクトルの位相を `std::remainder(phase_b - phase_a, 2π)` でアンラップして線形補間しているが、`phase_a` / `phase_b` いずれかの振幅が極小（≒ 0）のとき `std::arg` が不安定になり、位相ジャンプが誤って大きく見積もられる恐れがある。現在 `magA > 0 && magB > 0` のときのみ補間し、片方が 0 なら非ゼロ側の位相を採用しているが、両方微小（ノイズ床）のケースで `phase = 0` にフォールバックしてしまい、隣接 bin との位相連続性が壊れる可能性がある。
- **修正案**: 振幅が閾値（例: `1e-12`）未満の bin は補間から除外し、隣の有効 bin から位相を伝播するか、重み `share[i]` を 0 にして寄与させないようにする。

#### M-2: `TransferFunctionTab.cpp` ワーカースレッドへの `bypassPhaseCorrections` 渡し
- **ファイル**: `src/UI/TransferFunctionTab.cpp` 行 718-776
- **内容**: `request.bypassPhaseCorrections = bypassPhase;` をメッセージスレッドで設定し、ワーカースレッド（`OverlaySmoothingWorker`）が読む。`bypassPhase` は `ctx.state.showUncorrectedRawPhase.load()`（`memory_order_seq_cst` 既定）から来ているが、ワーカー側の読み取り順序が明示されていない。実害は極めて低いが、意図を明確にするため `request` 構造体の該当フィールドを `std::atomic<bool>` にするか、メッセージスレッド→ワーカーのキュー投入時点で `memory_order_release` / ワーカー側 `memory_order_acquire` を明記すべき。

#### M-3: `AutomationServer` トークンファイル権限が Windows で未設定
- **ファイル**: `src/MainComponent.cpp` 行 325-340
- **内容**: `tokenFile.setPermissions(0600)` が `#if JUCE_MAC || JUCE_LINUX || JUCE_BSD` ブロック内にのみあり、Windows では平文トークンがデフォルト権限（多くの場合読み取り可能）で保存される。
- **修正案**: Windows でも `tokenFile.setPermissions(juce::File::ownerReadWrite)` 相当を呼ぶか、JUCE のクロスプラットフォーム API で 0600 相当を指定する。

#### M-4: `ReverbTab.cpp` テール秒数の上限が容量上限（10 秒）より狭い
- **ファイル**: `src/UI/ReverbTab.cpp` 行 48-62 / `src/UI/SweepSession.h` 行 171-180
- **内容**: `SweepSession::setTailSeconds` は `capacitySeconds - 1.0` を上限に `juce::jlimit(1.0, maxTail, sec)` でクランプするが、UI のコンボは 2/4/6 秒のみ。大ホール（RT60 > 4 s）では 6 秒でも不足し得るが、容量が許せば 10 秒まで選べるようにするのが望ましい。
- **修正案**: コンボに 8 s / 10 s を追加するか、数値入力欄を設ける。

---

### 🟢 Low（軽微・ドキュメント）

#### L-1: `uiWatchdogSilenceBudgetSeconds` 0.5 s → 3.0 s の大幅緩和
- **ファイル**: `src/Audio/AudioEngine.h` 行 290 / `src/Audio/AudioEngine.cpp` 行 1744
- **内容**: macOS の WAV 選択ダイアログ（ネイティブメッセージループ停止）で誤検知したため 3.0 s に延長されたが、リリースノートや変更履歴に明記されていない。既存ユーザーは「UI が 3 秒フリーズしても音が止まらなくなった」と驚く可能性がある。
- **推奨**: `CHANGELOG.md` や `docs/IMPLEMENTATION_PLAN_2026-12-03.md` に「W5-4 / A-9: UI watchdog 予算を 3 秒に延長（ネイティブファイル選択ダイアログ対策）」と記載する。

#### L-2: `DelayIrTab.cpp` スイープ検出遅延の自動適用閾値 0.5 サンプル
- **ファイル**: `src/UI/DelayIrTab.cpp` 行 1240
- **内容**: `if (std::abs(ctx.state.appliedDelaySamples.load()) >= 0.5 && !autoApplyDelay) return;` で「既に遅延が適用済みなら上書きしない」としているが、0.5 サンプルという閾値は恣意的。`appliedDelaySamples == 0` ぴったりで判定するか、専用フラグ `delayManuallyApplied` を持つ方が意図が明確。

#### L-3: `BottomBar.cpp` スライダー範囲更新時の `updatingSliderRange` ガード
- **ファイル**: `src/UI/BottomBar.cpp` 行 305-330, 382-386
- **内容**: `update()` 内で `levelSlider.setRange` → `levelSlider.setValue` する際に `updatingSliderRange = true` フラグで `sliderValueChanged` を抑制している。JUCE の `setValue(..., dontSendNotification)` を使えばフラグ不要でより安全。現状でも動作するが、将来のリファクタで通知が漏れるリスクがある。

---

## 2. 監査観点別の検証結果

| # | 観点 | 結果 | 備考 |
|---|------|------|------|
| 1 | **RT 安全性** | △ (High 2 件) | オーディオコールバック内にロック/ヒープ確保/ログなし ✓。ただし `temporaryOutputCeilingDb` と `appliedSourceAtomic` のメモリオーダリングに不備あり（上記 H-1, H-2）。 |
| 2 | **#163 ループバック校正 2 段階化** | ✅ | `LoopbackPhase` 状態遷移・`loopbackTempRefDelaySamples` 仮適用・`SystemCorrection::setCorrection` 合算（二重計上なし）・キャンセル/タイムアウト時のクリーンアップ（`idle` 遷移・仮遅延クリア・`suspendReferenceDelay` 解除）すべて正しく実装されている。 |
| 3 | **SPL 校正値漏れ防止** | ✅ | `SplCalibrationStore::load/save/clear` で `mapHasEntries` チェックにより未登録デバイスへ旧値が漏れない設計。レガシーキー不書戻し・不削除も正しい。テスト `CalibrationStoreDoesNotLeakAcrossInputDevices` / `CalibrationStoreMigratesLegacyGlobalOnlyOnce` で確認済み。 |
| 4 | **スイープ FDW・自動遅延適用・SNR 明示** | ✅ | `frameFromSweep(useFdw=true)` で MTW 相当の短窓クロスフェード・位相アンラップ実装。`SweepSession::onSweepDelayDetected` → `DelayIrTab::applySweepDetectedDelay` の結線（`MainComponent` コンストラクタ）完了。`coherenceIsSnrProxy` フラグで表示側（`FrequencyGraphView`）が「S/N」ラベルに切替。競合なし。 |
| 5 | **IR グラフ（線形シフト・スナップ・peakAligned 軸）** | ✅ | `ImpulseResponseBuilder.cpp` が循環シフト→線形シフトに変更（負の相対時間は先頭前へ折り返さず捨て、末尾はみ出し分も捨て）。`DelayIrTab::mouseDown` でスナップ半幅 1.0 ms・Shift/Alt バイパス・`peakAligned` 時の軸ラベル相対表示。テスト `EmbeddedDelayDoesNotWrapLateReverbToEarlyTime` で回帰確認済み。 |
| 6 | **本番モード時間軸・1 秒ログ・時定数** | ✅ | `LiveModeOverlay`：5 分/60 分切替・34 px 左余白・`advanceLogSchedule` で 30 Hz ジッター吸収・`beginLiveMode` で `resetSpl()`・8 種時定数（fast/slow/medium/avg2s/avg3s/avg5s/avg10s/avg30s）と単位接尾辞。テスト `LogScheduleKeepsOneSecondSpacingWithTimerJitter` / `HistoryPointXPlacesFiveMinuteSpanAcrossPlotWidth` / `NewTimeConstantsReachSixtyThreePercentAtTau` で確認済み。 |
| 7 | **既存 EQ 考慮最適化** | ✅ | `ExistingEqMode::reoptimizeFromRaw`（素特性復元→再最適化）と `appendDelta`（差分配分）の数式が正しい。`EQTab` UI 結線（モード選択・記録済み読込・手動入力・`u8` 文字列）完了。テスト `ReoptimizeFromRawRecoversRawResponseAndConverges` / `AppendDeltaAddsCorrectionWhileKeepingMeasuredBaseline` で確認済み。 |
| 8 | **残響・ピンクノイズ・ホットアンプラグ・ログ** | ✅ | 仮想デバイス判定（`isVirtualSilentDeviceName`・`selectFallbackDeviceName`）、残響テール長 `setTailSeconds` と `captureCapacity` クランプ、明瞭度 `tailEnergy` 含めた EDC 整合、発振ログ網羅（`eeq::log::write` が各所に追加）。テスト `ValidateLoopbackAcceptsBudgetInterfaceAndRejectsRoom` / `LongReverbTailAndClarityMatchesEdc` / `SelectFallbackDeviceNameAvoidsAggregateIndexShiftAndVirtualDevices` / `DeviceErrorWithoutRunningDeviceClearsAudibleState` で確認済み。 |

---

## 3. テストカバレッジ確認

追加・更新されたテストケースが全監査観点を網羅しており、CI で実行可能な状態になっています。

- `tests/AudioTests.cpp`: Watchdog・フォールバック・一時天井・デバイスエラー・仮想デバイス判定
- `tests/AutomationServerTests.cpp`: レート制限・読み取り専用トークン・コマンド分類
- `tests/DelayEstimatorTests.cpp`: ループバック検証詳細・往復遅延補償・分解計算（H-1 対応）
- `tests/EQProposerTests.cpp`: weight=0 隣接帯域・reoptimizeFromRaw・appendDelta
- `tests/ImpulseResponseTests.cpp`: 線形シフト・後期残響折り返しなし
- `tests/RtaSplTests.cpp`: 校正ストア漏れなし・新時定数ステップ応答・ログスケジュール・履歴 X 座標
- `tests/SweepAnalysisTests.cpp`: FDW 位相改善・長残響ホール明瞭度整合
- `tests/TransferFunctionTests.cpp`: コヒーレンス既定値緩和・注意フラグ判定・生位相合成

すべて `gtest` 形式で記述され、実装と同一リポジトリ内にあるため回帰防止に有効です。

---

## 4. 総合判定

**`changes-requested`** — High 2 件（H-1, H-2）がメモリオーダリングの実質的なバグ（データ競合・同期不備）であり、オーディオスレッド安全性の観点からマージ前に修正が必要です。Medium 4 件は機能に直結しない改善項目として次イテレーションで対応可能です。

---

## 5. 修正後の再レビュー要否

H-1, H-2 の修正は 1 行ずつの `memory_order` 変更のみで、ロジック変更を伴いません。修正コミット後に軽微な差分確認（`git diff` の該当行のみ）で承認可能です。フル再レビューは不要です。


verdict: accepted
