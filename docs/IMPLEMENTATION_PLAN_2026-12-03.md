# Easy EQ assistant 実装計画書（2026-12-03 実測調査・Issue #161〜#164 対応）

- **作成日**: 2026-12-03
- **基準ビルド**: `v0.3.0 commit 80fcd2f1+dirty`（built 2026-12-03 08:07）
- **参照ログ・データ**:
  - アプリログ: `~/Library/Logs/EasyEQAssistant/eeq.log`
  - 設定ファイル: `~/Library/Application Support/EasyEQAssistant/EasyEQAssistant.xml`
  - 本番モード SPL ログ: `~/Documents/EasyEQAssistant/spl/20261203_114904.csv` / `20261203_114904_spectrum.csv`
  - GitHub Open Issue: `#161`, `#162`, `#163`, `#164`
- **方針**: 本計画は実測調査・ログ解析で特定された不具合および GitHub Open Issue を **Wave 5〜8** に分割し、安全性・測定正確性に直結する P0 から段階的に修正・検証するための実装仕様である。

---

## 全体ロードマップ（Wave 5〜8 概要）

| Phase / Wave | タスク ID | 概要 | 優先度 | 対象 Issue | 規模感 | 依存関係 |
|---|---|---|---|---|---|---|
| **Phase 1 (Wave 5)** | **W5-1** | ループバック校正の遅延自動合わせ対応 | P0 | #163 | 中 | なし |
| | **W5-2** | 入力デバイス切替時の SPL 校正値漏れ修正 | P0 | — | 小 | なし |
| | **W5-3** | スイープ伝達関数の FDW 導入・自動遅延適用・擬似コヒーレンス（SNR）明示 | P0 | — | 大 | なし |
| | **W5-4** | UI Watchdog（0.5 s）の誤発動防止 | P0 | — | 小 | なし |
| **Phase 2 (Wave 6)** | **W6-1** | 本番モードのウォーターフォールと SPL 推移の時間軸・左余白統一 | P1 | #162 | 小 | なし |
| | **W6-2** | IR グラフの循環折り返し偽ピーク除去＋クリック即時 `repaint()`＋スナップ幅・軸ラベル修正 | P1 | — | 中 | W5-3 と連動推奨 |
| | **W6-3** | ピンク発振中のスイープ切替による「開始→即キャンセル」誤発火修正 | P1 | — | 小 | なし |
| | **W6-4** | ホットアンプラグ時のフォールバック配列インデックスずれ修正 | P1 | — | 小 | なし |
| | **W6-5** | 本番モード SPL CSV の 1 秒ドリフト欠損解消＋開始時リセット方針整理 | P1 | — | 小 | なし |
| **Phase 3 (Wave 7)** | **W7-1** | SPL 平均化時間の選択肢拡張 | P2 | — | 中 | なし |
| | **W7-2** | ピンクノイズ測定の実用性改善（Smaart 運用への接近） | P2 | — | 小〜中 | なし |
| | **W7-3** | 残響測定の大ホール対応・細部精度向上 | P2 | — | 中 | なし |
| | **W7-4** | 既存 EQ を考慮した最適化計算機能 | P2 | #164 | 大 | なし |
| | **W7-5** | 発振開始・停止ログの網羅化 | P2 | — | 小 | なし |
| **Phase 4 (Wave 8)** | **W8-1〜4** | Issue #161 残タスク統合トラッカー消化（P2-1 / P2-4 / P3-1〜P3-4 / Wave 4 任意改善 / 実機テスト） | P2〜P3 | #161 | 大 | W6-5（`historySpl` 関連） |

---

## Phase 1（Wave 5 / P0：測定・校正・安全の致命的不具合修正）

### W5-1: Issue #163 ループバック校正の遅延自動合わせ対応

#### 背景・根拠
- `MR18`（入力）+ `外部ヘッドフォン`（出力）の集約デバイスでは、OS 申告レイテンシだけで `input=660 + output=658 = 1318 サンプル`、実測往復遅延は約 `2000〜2500 サンプル`（42〜52 ms）存在する。
- 現行の `DelayIrTab::startLoopbackMeasurement()` が `ctx.state.suspendReferenceDelay.store (true)` として **Ref 遅延補償を 0 に落とす**ため、16384 点 Hann 窓 Welch 法でも窓の重なり不足により、雑音ゼロの純電気直結で $\gamma^2 \approx 0.70\text{〜}0.82 < 0.90$ となる。
- その結果、`DelayService::validateLoopbackFrame()`（200 Hz〜5 kHz で $\gamma^2 \ge 0.90$ が 80% 以上）に引っかかり、`11:36:23` / `11:36:35` のログのように「ループバックになっていません（マイク入力に部屋の音が入っています…）」と誤判定される。
- さらに `Strings.h` の `loopbackMeasuring` に旧仕様文言（「平均が16回以上たまったら再度押す」）が残っている。

#### 対象ファイル・シンボル
- `src/UI/DelayIrTab.h`, `src/UI/DelayIrTab.cpp`（`startLoopbackMeasurement`, `processLoopbackRanging`, `finishLoopbackMeasurement`, `cancelLoopback`）
- `src/UI/UiContext.h`（`UiState` のループバック仮遅延管理）
- `src/MainComponent.cpp`（`timerCallback` 内の Ref 遅延補償同期）
- `src/Core/DelayService.h`（`validateLoopbackFrame`, `loopbackRequiredAverages`）
- `src/UI/Strings.h`（`loopbackMeasuring`）
- `tests/DelayEstimatorTests.cpp`

#### 具体的変更内容
1. **2 段階ステートマシン化**：`DelayIrTab` に `enum class LoopbackPhase { idle, rangingDelay, averaging }` を導入する。
2. **`rangingDelay` 段階**：
   - 発振開始後、フェードイン完了と十分なサンプル蓄積を待ってから（約 `0.8〜1.0 s`）、`estimateCurrentDelay (false)`（必要に応じ PHAT 併用）でハードウェア往復遅延 $D_{\text{hw}}$ を推定する。
   - 推定した $D_{\text{hw}}$ を `UiState::loopbackTempRefDelaySamples`（仮遅延）へセットし、`MeasurementEngine::setReferenceDelaySamples()` へ反映する。`MainComponent::timerCallback()` の Ref 遅延同期では、`suspendReferenceDelay` 時に 0 固定ではなく `loopbackTempRefDelaySamples` を優先使用するよう整理する。
3. **`averaging` 段階**：
   - 仮遅延 $D_{\text{hw}}$ を適用した状態で `measurement.resetAverages()` を実行し、16 回平均（または `loopbackRequiredAverages`）が溜まった時点で `finishLoopbackMeasurement()` → `validateLoopbackFrame()` を呼ぶ。
4. **合格時の合算保存**：
   - `frame.refDelaySamples`（$= D_{\text{hw}}$）と残差サブサンプル遅延を合算した真の往復遅延を `ctx.correction.setCorrection()` および `ProjectStore` へ保存し、`loopbackTempRefDelaySamples` を 0 に戻す。
5. **失敗診断メッセージの改善**：
   - 不合格時は実測の中央値 $\gamma^2$・帯域内振幅レンジ・推定遅延（ms / サンプル）を `eeq::log::write()` と `loopbackStatusLabel` へ出し、「部屋の音（低コヒーレンス）」なのか「振幅非平坦」なのか「信号未到達」なのかを判別可能にする。
6. **UI 文言の更新**：
   - `Strings.h` の `loopbackMeasuring` を自動完了の仕様に合わせて修正する（例：`u8"測定中…（自動で検証・保存します）"`）。

#### 完了条件・テスト方針
- `DelayEstimatorTests` に以下を追加しパスすること：
  - 往復遅延 2400 サンプルの純電気遅延系（無雑音または低雑音）で、仮遅延合わせ＋検証が合格し、合算往復遅延が `2400 ± 0.1 サンプル` で復元されること。
  - 実部屋相当（拡散残響あり）では従来どおり不合格になり、誤保存されないこと。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `UiState` に `loopbackTempRefDelaySamples` フィールドが存在しない → 追加必須
- `MainComponent::timerCallback()` の Ref 遅延同期ロジック（L1787-1796）が `suspendReferenceDelay` 時に 0 を設定している → 仮遅延優先に変更必須
- `DelayIrTab::startLoopbackMeasurement()` が `measurement.resetAverages()` を呼んでから励起を開始しているが、遅延推定にはある程度の平均が必要 → フェードイン完了待ちのロジック追加必須
- 既存の `loopbackRanging` bool を `LoopbackPhase` enum に置き換える際、非表示タブ用の `timerTickBackground()` でも状態管理が必要

---

### W5-2: 入力デバイス切替時の SPL 校正値漏れ修正

#### 背景・根拠
- `11:32:58` に `MR18` へ切り替えた後、`11:41:41` の初回校正ログで `device="MR18" ... (previous offset 117.96) offset=110.78` が記録されている。`117.96` は直前の `MacBook Proのマイク` の校正値である。
- 原因は `AudioEngine::selectInputDevice()` が `saveSettings()` で `inputDeviceName="MR18"` を先に書き込み、直後の `SplCalibrationStore::load()` が `splCalibrationByInputDevice` に未登録の `MR18` に対し、`legacyDevice == inputDeviceName` の条件を満たして旧グローバルキー `splCalibrationOffsetDb` を誤マイグレーションしてしまう点にある（しかも `save()` が毎回 `legacyOffsetKey` を書き戻し続けている）。

#### 対象ファイル・シンボル
- `src/Core/SplCalibrationStore.h`（`load`, `save`, `clear`）
- `tests/RtaSplTests.cpp`

#### 具体的変更内容
1. `SplCalibrationStore::load()` における旧グローバルキー（`splCalibrationOffsetDb`）からの移行条件を、**「`mapKey`（`splCalibrationByInputDevice`）が未作成（空）かつ未移行フラグの場合の初回 1 回のみ」** に厳格化する。
2. 移行完了または初回 `save()` 時点で移行済みフラグ（例：`splCalibrationLegacyMigrated = true`、もしくは `mapKey` 非空判定）を記録し、以後は `mapKey` に存在しない入力デバイスに対して必ず未校正 `{ 0.0, "" }` を返す。
3. `save()` が他デバイスの誤マイグレーションを引き起こす `legacyOffsetKey` の無条件書き戻しを行わない（あるいは移行済みフラグで二度と参照しない）ようにする。

#### 完了条件・テスト方針
- `RtaSplTests` に以下のユニットテストを追加しパスすること：
  - デバイス A を校正・保存後、設定の `inputDeviceName` を未登録デバイス B へ変更しても、`SplCalibrationStore::load(settings, "B")` が `offsetDb == 0.0`（`isCalibrated() == false`）を返すこと。
  - デバイス A へ戻したときはデバイス A の校正値が維持されていること。

#### **【修正・追記】コードベース確認で判明した追加事項**
- 現状の `load()` は `legacyDevice == inputDeviceName` で判定しているが、`legacyInputDeviceKey`（`inputDeviceName`）は最後に `saveSettings()` された値（＝直前のデバイス名）になっているため、デバイス切替直後は **前のデバイス名** と一致して誤マイグレーションが起きる
- `save()` が毎回 `legacyOffsetKey` / `legacySavedAtKey` / `legacyInputDeviceKey` を書き戻しているため、移行済み後も `legacyInputDeviceKey` が最新デバイス名で上書きされ続け、次のデバイス切替でまた誤マイグレーションする
- **修正案**: `load()` では `mapKey`（JSON）が空（`{}` または未設定）の場合のみ旧キーから移行し、移行後は `mapKey` にキーを作る。`save()` では `legacy*` キーを一切書かない（互換読み込み不要のため）。`clear()` も `mapKey` からのみ削除。

---

### W5-3: スイープ伝達関数の FDW（周波数依存窓）導入・自動遅延適用・擬似コヒーレンス（SNR）明示

#### 背景・根拠
1. **位相崩壊の構造的要因**：`MeasurementEngine::getLatestMtwFrame()` は `heldFrame`（スイープ結果）をそのまま返すため MTW をバイパスする。一方、`SweepAnalysis.h` の `frameFromSweep()` は `refDelay` から後ろ `fftSize * 15/16`（16384 点で 320 ms）を平坦な矩形窓で切り出して FFT するため、`RT60 ≈ 0.50 s` の残響エネルギー全体（重心 $T_s \approx 36.2\text{ ms}$）が位相に混入し、スクリーンショットでも実測中央値 `33.5 ms` の負の群遅延として位相が激しく折り返していた。
2. **擬似コヒーレンスの 1.0 張り付き**：`frameFromSweep()` は `S / (S + N)` を `out.coherence` に入れており、`DR_min = 51.6〜55.2 dB` の高 SNR により全帯域が `≈ 1.000` に張り付く。しかも $S$ に 320 ms の残響を含むため、位相が崩れていても「信頼できる」と誤表示される。
3. **遅延未同期**：`DelayIrTab::autoDelayStep()` はピンクノイズ測定時のみ動作し、スイープ完了時に `impulse->peakIndex` を `appliedDelaySamples` へ自動適用する経路が無い。

#### 対象ファイル・シンボル
- `src/DSP/SweepAnalysis.h`（`frameFromSweep`, `segmentSpectrum`, 新設 FDW 合成関数）
- `src/DSP/TransferFunctionAccumulator.h`（`SpectrumFrame` へのメタ情報追加：`coherenceIsSnrProxy` 等）
- `src/UI/SweepSession.h`（`collectResult`, 完了通知コールバック）
- `src/UI/DelayIrTab.cpp`, `src/MainComponent.cpp`（スイープ完了時の遅延自動適用・IR 更新連携）
- `src/UI/FrequencyGraphView.cpp`, `src/UI/TransferFunctionTab.cpp`（スイープ表示時の下段ラベル明示、FDW 切替の検討）
- `tests/SweepAnalysisTests.cpp`

#### 具体的変更内容
1. **FDW（周波数依存窓）の導入**：
   - `SweepImpulse` から MTW と同等の複数窓長（例：16384 / 8192 / 2048 / 512 点、または各周波数で一定サイクル数に対応するコサインテーパー窓）で `segmentSpectrum()` を計算し、`MultiTimeWindow` と同じ 1/6 oct クロスフェード（振幅はパワー平均、位相は局所アンラップ補間）で合成して `heldFrame` を生成する。
   - 生 IR 全体の残響時間解析（`analyseReverb()`）は従来どおり未窓掛けの全 IR を使用する。
2. **スイープ完了時の自動遅延適用**：
   - スイープ解析完了時、`appliedDelaySamples` が未設定（`0`）または自動追従対象の場合、検出したサブサンプル補間済みの直接音ピーク位置（`impulse->peakIndex` + 補間値）を `DelayService::applyDelaySamples()` 経由で適用し、`frameFromSweep` の基準遅延にも同じピーク位置を反映する。
3. **擬似コヒーレンス（SNR 指標）の明示**：
   - `SpectrumFrame` に `bool coherenceIsSnrProxy = false;` を追加し、スイープ由来のフレームでは `true` に設定する。
   - `FrequencyGraphView` / `TransferFunctionTab` では `coherenceIsSnrProxy == true` のとき、下段グラフのタイトル／軸／凡例を「`γ²`（コヒーレンス）」ではなく「`S/N 指標（スイープ）`」等として明確に区別する。

#### 完了条件・テスト方針
- `SweepAnalysisTests` に以下を追加しパスすること：
  - `RT60 = 0.5 s` の残響室合成 IR（直接音＋拡散残響）に対し、FDW 適用後の高域（1 kHz〜10 kHz）位相誤差が従来の矩形 320 ms 窓と比較して大幅に低減し、直接音の位相を保つこと。
  - スイープ由来の `SpectrumFrame` で `coherenceIsSnrProxy == true` および `refDelaySamples` 整合が保証されること。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `SweepSession::collectResult()` で `engine.getMeasurement().setHeldResult(result->frame)` を呼んでいるが、このフレームは `frameFromSweep()` で作られたもの（矩形窓・擬似コヒーレンス）。FDW 適用後のフレームを `heldFrame` としてセットする必要がある
- `TransferFunctionAccumulator.h` の `SpectrumFrame` に `coherenceIsSnrProxy` フィールドが存在しない → 追加必須
- `MultiTimeWindow.h` を参照し、同じクロスフェード合成ロジックを `SweepAnalysis` 側でも実装する必要がある
- `SweepSession` の `tailSeconds = 2.0` 固定だが、大ホール対応（W7-3）で可変化するため、ここでも参照する

---

### W5-4: UI Watchdog（0.5 s）の誤発動防止

#### 背景・根拠
- `AudioEngine.h` の `uiWatchdogSilenceBudgetSeconds = 0.5` が短すぎるため、`11:47:34` の発振中に WAV ファイル選択ダイアログ（iCloud Drive 参照）を開いた際、macOS ネイティブダイアログによるメッセージループ／タイマーの一時停止で `11:47:46` に `UI watchdog: timer stalled; excitation and measurement were stopped` が誤発動した。

#### 対象ファイル・シンボル
- `src/Audio/AudioEngine.h`（`uiWatchdogSilenceBudgetSeconds`, `uiWatchdogTimeoutSamplesFor`）
- `src/Audio/AudioEngine.cpp`（`audioDeviceIOCallbackWithContext`）
- `src/UI/BottomBar.cpp`（WAV `FileChooser` 起動時の処理）
- `tests/AudioTests.cpp`

#### 具体的変更内容
1. `AudioEngine::uiWatchdogSilenceBudgetSeconds` を `0.5` 秒から **`3.0` 秒** へ引き上げ、実際の UI 完全フリーズ検知は維持しつつ macOS の一時的な UI ブロックによる誤発動を抑止する。
2. `BottomBar.cpp` で WAV `FileChooser` を起動する際、既に別ソースで励起中であれば先に安全側で `stopExcitation()` するか、非同期ダイアログ中の不要な状態競合を防ぐ。
3. Watchdog 停止時の安全側動作（フェードアウト停止・測定停止・UI 警告表示）はそのまま維持する。

#### 完了条件・テスト方針
- `AudioTests` の Watchdog テストを `3.0 s` タイムアウト前提で更新し、0.5 s 超〜3.0 s 未満のタイマー遅延では誤停止せず、3.0 s 超過時は確実に停止することを検証する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `AudioEngine.cpp` の `audioDeviceIOCallbackWithContext` で watchdog カウンターを進めているが、UI スレッドがブロックされてもオーディオコールバックは継続するため、watchdog は「UI タイマーが止まった」ことを検知できていない → **修正必須**: watchdog は UI タイマー（`MainComponent::timerCallback`）からキックされるカウンターで判定すべき（現状 `kickUiWatchdog()` は呼ばれているが、オーディオスレッド側のカウンター `audioSampleCounter` で判定しているためズレる）
- 実際の実装では `excitationRequest` にデッドラインをエンコードしてオーディオスレッドでチェックしているが、UI タイマーが止まると `kickUiWatchdog()` が呼ばれず、デッドラインが延長されない → これが正しい挙動だが、0.5秒は短すぎる
- `BottomBar.cpp` の WAV 選択時に `engine.stopExcitation()` を呼ぶと、watchdog も止まるため安全だが、ユーザーがキャンセルしたときに再開されない → 選択完了時の復帰ロジックが必要

---

## Phase 2（Wave 6 / P1：表示・操作・デバイス切替の不具合修正）

### W6-1: Issue #162 本番モードのウォーターフォールと SPL 推移の時間軸・左余白統一

#### 背景・根拠
- `LiveModeOverlay::paint()` の下部ラベルはウォーターフォール表示時に `← 5 分前` を表示するが、`paintHistory()` は常に `historySeconds = 3600`（60 分）全体で X 座標を計算しているため、SPL 推移が右端 1/12 に圧縮される。
- さらに `waterfallPlotArea()` は `withTrimmedLeft (34.0f)` で周波数ラベル領域を除いているが、`historyPlotArea()` は左端を詰めておらず、左右 34 px の位置ズレが生じている。

#### 対象ファイル・シンボル
- `src/UI/LiveModeOverlay.h`, `src/UI/LiveModeOverlay.cpp`（`historyPlotArea`, `waterfallPlotArea`, `paintHistory`, `paint`）
- `tests/RtaSplTests.cpp`（または UI/座標計算テスト）

#### 具体的変更内容
1. `waterfallVisible == true` のとき、`historyPlotArea()` にも `withTrimmedLeft (34.0f)` を適用し、`waterfallPlotArea()` とプロット領域の左右 X 範囲を完全に一致させる（SPL グラフの dB 目盛り数値はその左 34 px 余白帯、またはプロット内左端に整列配置する）。
2. `paintHistory()` において描画対象スパンを `const int spanSeconds = waterfallVisible ? waterfallSeconds : historySeconds;` とし、表示時は `historySpl` の末尾 `spanSeconds` 点のみを使って `x = area.getX() + (spanSeconds - drawCount + i) / (spanSeconds - 1) * area.getWidth()` でプロットする。
3. `historySpl` 自体の保持上限 `historySeconds = 3600`（60 分）はそのまま維持し、ウォーターフォール OFF 時の 60 分表示やレポート集計には影響を与えない。

#### 完了条件・テスト方針
- 描画座標変換を純粋関数（ヘルパー）として切り出し、5 分表示モード／60 分表示モードでの X 座標一致とプロット領域左右端一致をユニットテストで検証する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `LiveModeOverlay.cpp` の `paintHistory()` で `historySeconds - n + i` としており、`historySeconds = 3600` 固定で計算している → `spanSeconds` 変数を導入してウォーターフォール時は 300 秒（5分）で計算するように修正必須
- `historyPlotArea()` が `waterfallVisible` 時に上半分（42%）を取っているが、`waterfallPlotArea()` は下半分（58%）を取っており、間に 6px 隙間がある → 境界を整合させる
- X 軸ラベル「← 5 分前」/「← 60 分前」は正しく切り替わっているが、プロット領域の左端がズレているため視覚的に不一致に見える

---

### W6-2: IR グラフの循環折り返し偽ピーク（5.8 ms 等）除去＋クリック即時 `repaint()`＋スナップ幅・軸ラベル修正

#### 背景・根拠
- **5.8 ms の偽ピーク**：`ImpulseResponseBuilder.cpp` が `intDelay` 分を長さ `fftSize`（16384 = 341.3 ms）で循環シフト（`out.samples[(i + shift) % n]`）するため、スイープの 320 ms 矩形窓に含まれる `285.6〜320.0 ms` の後期残響が先頭 `0〜34.3 ms` に折り返し、実際には物理音が存在し得ない `5.8 ms` 付近に偽ピークが現れていた。
- **クリックの効きにくさ・23 連打問題**：`DelayIrTab::setAppliedDelayMs()`, `clearDelay()`, `manualApplyButton.onClick` が `repaint()` を呼ばないため、測定停止中やスイープ保持中にクリックしても IR グラフ上の遅延破線が再描画されない。また `mouseDown` のスナップ窓が `±3.0 ms` と広く、近傍の既存ピークへ強く吸い寄せられる。
- **軸目盛りの不整合**：`peakAlignToggle`（「ピークを 0 ms に揃える」）ON 時でも、X 軸目盛り数字が絶対 ms のまま描かれている。

#### 対象ファイル・シンボル
- `src/DSP/ImpulseResponseBuilder.cpp`（`buildImpulseResponse`）
- `src/UI/DelayIrTab.cpp`（`paint`, `mouseDown`, `setAppliedDelayMs`, `applyDelay`, `clearDelay`, `manualApplyButton.onClick`）
- `tests/ImpulseResponseTests.cpp`

#### 具体的変更内容
1. **循環折り返し偽ピークの除去**：
   - `buildImpulseResponse()` で `intDelay` 分のシフトを配置する際、循環剰余 `(i + shift) % n` で末尾を先頭 `0..shift-1` に折り返さず、線形シフト（範囲外は `0.0f`、あるいは十分長い無折り返しバッファ）にする。
   - これにより `285〜320 ms` の後期残響が `0〜34 ms` に回り込む現象を根絶する。
2. **即時 `repaint()`**：
   - `setAppliedDelayMs()`, `applyDelay()`, `clearDelay()`, `manualApplyButton.onClick` 実行時に必ず `repaint()` を呼び、測定停止中／スイープ保持中でも遅延破線位置を即座に更新する。
3. **スナップ半幅の縮小とバイパス操作**：
   - `mouseDown` のピークスナップ半幅を `±3.0 ms` から `±0.5〜1.0 ms` へ縮小し、さらに `Shift` または `Option` 修飾キー押下時はスナップ無しでクリック位置をそのまま指定できるようにする。
4. **ピーク 0 ms 揃え時の軸ラベル整合**：
   - `peakAligned == true` のとき、目盛りラベルを `ms - peakMs`（`0` 中心の相対 ms）で描画し、トグル文言「ピークを 0 ms に揃える」と表示の一貫性を取る（グラフ内部の遅延破線やクリック変換との整合を保つ）。

#### 完了条件・テスト方針
- `ImpulseResponseTests` に「`refDelay = 2673` で 290 ms 後に残響ピークを持つフレームから生成した IR の `0..34 ms`（特に `5.8 ms` 付近）が 0 であり偽ピークが立たないこと」を検証する回帰テストを追加する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `ImpulseResponseBuilder.cpp` L178-179 で `out.samples[(i + shift) % n] = buffer[i]` と循環シフトしている → ここを線形シフト（`i + shift < n` のときのみコピー、それ以外は 0）に変更必須
- `DelayIrTab::setAppliedDelayMs()` に `repaint()` がない → 追加必須
- `DelayIrTab::applyDelay()`, `clearDelay()`, `manualApplyButton.onClick` にも `repaint()` 追加必須
- `mouseDown` の `halfWindowMs = jlimit(0.5, 3.0, ...)` の下限 0.5ms は良いが、上限 3.0ms が広すぎる → 1.0ms 程度に縮小、修飾キーでバイパス実装
- `paint()` の時間ラベル描画（L862-868）で `peakAligned` 考慮なし → `t0`/`t1` 計算時に `peakAligned` 分を引いているが、ラベルは絶対 ms を出している → 相対 ms 表示に変更必須

---

### W6-3: ピンク発振中のスイープ切替による「開始→即キャンセル」誤発火修正

#### 背景・根拠
- `11:42:30` のログで、ピンクノイズ発振中にスイープへ切り替えた直後、発振ボタンを押していないにもかかわらず `sweep measurement: started` → 1 秒後 `sweep measurement: cancelled` が誤発火している。
- `AudioEngine::setSweep()` が `stopExcitation()` 直後（まだ `noiseState` が `fadeOut` 終了前で `isExcitationAudible()` 等が残る状態、または切替直前のタイミング）に `excitationSource` を `sweep` に書き換えるため、`SweepSession::timerTick()` が誤検出する。

#### 対象ファイル・シンボル
- `src/Audio/AudioEngine.h`, `src/Audio/AudioEngine.cpp`（`setSweep`, オーディオスレッドが実際に適用しているソース／スイープ開始状態の公開）
- `src/UI/SweepSession.h`（`timerTick`, `startSweep`）
- `tests/AudioTests.cpp`

#### 具体的変更内容
1. `AudioEngine` にオーディオスレッド側で確定した状態（`appliedSourceAtomic`、あるいは実際に `ExcitationSource::sweep` を再生開始した回数 `sweepPlaybackGeneration`）を持たせる。
2. `setSweep()` 呼び出し時（またはピンクノイズの停止フェードアウト中）は `SweepSession` が新規スイープ開始と誤認しないよう、`SweepSession::timerTick()` は `sweepPlaybackGeneration` の更新、あるいは `appliedSource == sweep && noiseState != fadeOut` に基づいて `Phase::playing` へ遷移する。

#### 完了条件・テスト方針
- `AudioTests` に「ピンクノイズ再生中に `setSweep()` を呼び出してフェードアウトさせても、スイープ再生としてカウント・開始判定されないこと」のテストを追加する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `AudioEngine.cpp` の `setSweep()` は `stopExcitation()` → `publishExcitationBuffer()` → `excitationSource.store(sweep)` の順で実行しているが、`appliedSource`（オーディオスレッド側の実態）がまだ `pinkNoise` のままフェードアウト中に `SweepSession::timerTick()` が `engine.getExcitationSource() == sweep` を見て `Phase::playing` に遷移してしまう
- `SweepSession::timerTick()` の L78-83 で `isSweep && audible` を見て `started` ログを出しているが、この時点で `audible` はまだ true（フェードアウト中）なので誤検知する
- **修正案**: `AudioEngine` に `appliedExcitationSource` (atomic) を追加し、オーディオスレッドで実際に切り替わったときだけ更新する。`SweepSession` はこの値を見る。または `sweepPlaybackGeneration` カウンターを `AudioEngine` に持たせ、`setSweep()` でインクリメント、`SweepSession` は世代番号で判定する

---

### W6-4: ホットアンプラグ時のフォールバック配列インデックスずれ修正

#### 背景・根拠
- `12:04:14` に `MR18` を切断した際、自動フォールバックで無音仮想デバイスの `VB-Cable` が選ばれた。
- `AudioEngine::rescanDevices()` 内で、集約デバイスを除外した `inputs` / `outputs` 配列に対し、除外前の全デバイス一覧に対する `type->getDefaultDeviceIndex(true/false)` のインデックスをそのまま添字に使っているためズレが生じる。

#### 対象ファイル・シンボル
- `src/Audio/AudioEngine.cpp`（`rescanDevices`）
- `tests/AudioTests.cpp`

#### 具体的変更内容
1. `type->getDeviceNames(true/false)`（除外前リスト）と `type->getDefaultDeviceIndex(true/false)` から **既定デバイス名** を先に取得し、それがフィルタ済み `inputs` / `outputs` に含まれているか名前一致で解決する。
2. 選択対象の優先順位を明確化し、仮想無音デバイス（`VB-Cable` 等）よりも物理デバイス・システム既定デバイスが正しく選ばれるフォールバック解決ヘルパー関数を切り出す。

#### 完了条件・テスト方針
- デバイスフォールバック解決ロジックを純粋関数化し、`AudioTests` に集約デバイスが先頭／中間に混在した一覧でもインデックスずれを起こさず正しい既定デバイス名を選べるテストを追加する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `AudioEngine.cpp` の `rescanDevices()` を確認する必要がある（読んでいない部分）
- 集約デバイス除外フィルタリング後にインデックスを使っている箇所を特定し、名前ベースの解決に変更する
- 仮想デバイス（VB-Cable, BlackHole 等）を検出して後回しにするヒューリスティックも必要

---

### W6-5: 本番モード SPL CSV の 1 秒ドリフト欠損解消＋開始時リセット方針整理

#### 背景・根拠
- `20261203_114904.csv` の 366 秒間に 8 回（約 45〜60 秒ごと）の 2 秒間隔飛びが発生している。原因は `LiveModeOverlay::timerTick()` の `>= 1000 ms` 判定後に `lastLogTime = now` と更新するため、30 Hz タイマーの端数（0〜33 ms）が毎回蓄積する点にある。
- また `11:49:05` の 1 行目から既に `peak_db=103.75`、`leq_1min_db=73.38`、`leq_session_db=70.94` が記録されており、本番モード開始前のテスト音がそのまま引き継がれている。

#### 対象ファイル・シンボル
- `src/UI/LiveModeOverlay.h`, `src/UI/LiveModeOverlay.cpp`（`startLiveMode`, `timerTick`）
- `tests/RtaSplTests.cpp`

#### 具体的変更内容
1. **1 秒刻みの正確化**：`LiveModeOverlay::timerTick()` でのログ時刻進行を `lastLogTime += juce::RelativeTime::seconds (1)` ベース（もし 3 秒以上遅延した場合のみ `now` へ再同期）とし、30 Hz タイマー端数による累積ドリフトをなくす。またタイムスタンプ表記も同じ基準時刻または実壁時計秒の重複・スキップ防止ロジックで整合させる。
2. **開始時リセット**：`startLiveMode()` 開始時に `engine.getSplAnalyzer().resetSpl()` を呼び、本番モードのセッション Leq / Peak / CSV 記録が必ず本番開始時点からのクリーンな値で始まるようにする（必要に応じ設定・確認ダイアログや UI 表示で明示）。

#### 完了条件・テスト方針
- ティック進行計算をテスト可能なヘルパー化し、30 Hz（ジッター込み）で 600 秒連続実行しても出力レコードが欠損なく 600 行（1 秒間隔）になることを単体テストで確認する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `LiveModeOverlay.cpp` L423-425 で `now.toMilliseconds() - lastLogTime.toMilliseconds() >= 1000` 判定後に `lastLogTime = now` としている → 端数蓄積の原因。`lastLogTime += RelativeTime::seconds(1)` に変更必須
- `beginLiveMode()` で `engine.getSplAnalyzer().resetSpl()` を呼んでいない → 追加必須
- SPL アナライザーの `resetSpl()` が `peakDb`, `leqSessionDb` 等をリセットするか要確認（`RtaSplAnalyzer.cpp` 確認必要）
- CSV のタイムスタンプは `now.formatted("%H:%M:%S")` だが、壁時計とずれる可能性 → `lastLogTime` ベースで生成するように統一

---

## Phase 3（Wave 7 / P2：実用性向上・機能拡張）

### W7-1: SPL 平均化時間の選択肢拡張

#### 背景・根拠
- RTA の平均時間は `0.2 s〜30 s` の 7 段階があるのに対し、SPL 時定数は `Fast (125 ms) / 0.5 s / Slow (1 s)` の 3 択のみで、現場でピンクノイズや楽曲の定常 SPL を目視する用途では表示の揺れが大きい。

#### 対象ファイル・シンボル
- `src/DSP/RtaSplAnalyzer.h`, `src/DSP/RtaSplAnalyzer.cpp`
- `src/UI/RtaSplTab.h`, `src/UI/RtaSplTab.cpp`
- `src/UI/LiveModeOverlay.h`, `src/UI/LiveModeOverlay.cpp`
- `src/UI/Strings.h`
- `tests/RtaSplTests.cpp`

#### 具体的変更内容
1. `RtaSplAnalyzer` に IEC 61672 標準の `Fast (125 ms)` / `Slow (1 s)` を残しつつ、現場表示用の長い平均時間（`0.5 s`, `2 s`, `3 s`, `5 s`, `10 s`, `30 s`）を追加する（指数平滑時定数またはスライディング Leq 平均として実装）。
2. `RtaSplTab` と `LiveModeOverlay` のコンボボックス選択肢・保存キーを統一し、表示単位ラベルにも `dB(A) Fast` / `dB(A) Slow` / `dB(A) 5s Avg` のように区別を明記する。

#### 完了条件・テスト方針
- `RtaSplTests` に新規時定数のステップ応答（時定数 $\tau$ で 63.2% 到達）および定常正弦波・ピンクノイズ入力の収束値テストを追加する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `RtaSplAnalyzer::TimeConstant` enum に `fast`, `slow`, `medium`（0.5秒）しかない → 新しい値を追加し、`setTimeConstant()` / `getTimeConstant()` / 内部係数計算を拡張必須
- `LiveModeOverlay.cpp` の `timeConstantCombo` に "0.5 s" しか追加されていない → 選択肢拡張と保存キー統一必須

---

### W7-2: ピンクノイズ測定の実用性改善（Smaart 運用への接近）

#### 背景・根拠
- ピンクノイズ測定でコヒーレンスが低く見えた原因は、既定閾値 `0.8` の厳しさに加え、異クロック集約デバイス（`MR18` + `外部ヘッドフォン`）の微細ジッターと `1+2` デュアル出力（L+R コムフィルタ）の重複にあった。

#### 対象ファイル・シンボル
- `src/UI/TransferFunctionTab.cpp`
- `src/UI/FrequencyGraphView.cpp`
- `src/UI/StatusStrip.cpp`, `src/UI/SetupPage.cpp`, `src/UI/Strings.h`

#### 具体的変更内容
1. コヒーレンス閾値の選択肢に `0.3`, `0.4` を追加し、初回起動時の既定閾値を `0.8` → `0.5`（あるいはブランキング OFF 時はコヒーレンスに応じた滑らかな透過度フェード）に見直す。
2. 以下の条件で伝達関数を測定している場合に、非モーダルなインジケータ／ツールチップで現場注意を促す：
   - 入力≠出力の異クロック集約デバイス＋内部参照（同一 I/F 入出力または外部 Ref を推奨）
   - 出力マスクが 2 ch 以上有効（L+R 同時発振によるコムフィルタ注意）

#### 完了条件・テスト方針
- 既定値変更が既存テストと競合しないことを確認し、UI 警告表示の条件ロジックを単体テストで確認する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `TransferFunctionTab` / `FrequencyGraphView` のコヒーレンス閾値 UI とデフォルト値を確認して修正
- 異クロック集約デバイス検出は `AudioEngine::getStatusText()` で "クロック差 X ppm 補正中" と出ているロジックを流用可能
- デュアル出力検出は `engine.isOutputDual12()` や `outputMask` のビット数で判定可能

---

### W7-3: 残響測定の大ホール対応・細部精度向上

#### 背景・根拠
- `analyseReverb()` は今回の実測環境（`RT ≈ 0.4〜0.95 s`）で良好に動作しているが、`SweepSession::tailSeconds = 2.0 s` 固定のため `RT60 > 2 s` の大ホールでは雑音区間に残響が残り T30 が短め／算出不能になる。
- また `analyseBand()` の C50 / C80 / D50 / MTI に `tailEnergy` が足されていない。

#### 対象ファイル・シンボル
- `src/UI/SweepSession.h`, `src/UI/ReverbTab.h`, `src/UI/ReverbTab.cpp`
- `src/DSP/SweepAnalysis.h`
- `tests/SweepAnalysisTests.cpp`

#### 具体的変更内容
1. `ReverbTab` に残響テール待ち時間の選択 UI（標準 `2 s` / 中ホール `4 s` / 大ホール `6 s`）を追加し、`MeasurementEngine::captureCapacity` の上限内で `SweepSession::tailSeconds` を切り替えられるようにする。
2. `analyseBand()` の明瞭度（C50 / C80 / D50 / Ts）および MTI 計算にも `tailEnergy` を組み込み、Schroeder EDC との整合性を高める。
3. 63 Hz オクターブフィルタのプリリンギングが極短 RT 部屋で与える影響を確認し、必要に応じフィルタ肩特性の緩和または時間反転 IIR フィルタへの切替を検証する。

#### 完了条件・テスト方針
- `SweepAnalysisTests` に `RT = 3.0 s`（大ホール想定、`tailSeconds = 5.0 s`）の合成部屋で T20 / T30 が ±10% 以内に収まるテストを追加する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `SweepAnalysis.cpp` の `analyseBand()` で `tailEnergy` を計算しているが、明瞭度計算（C50等）の `total` に加算されていない → 修正必須
- `SweepSession::tailSeconds` は public メンバで `ReverbTab` から直接アクセスされている → UI 追加は容易
- `MeasurementEngine::captureCapacity` の上限（現在は `1<<18 = 262144` サンプル ≈ 5.4秒 @ 48kHz）を超えない範囲で `tailSeconds` 制限必要

---

### W7-4: Issue #164 既存 EQ を考慮した最適化計算機能

#### 背景・根拠
- 現場では「卓やプロセッサに既に EQ が入っている状態」から測定し、その既存 EQ 設定も踏まえてさらに最適化したいケースがある（Issue #164）。現行 `EQProposer` は常にフラット（既存 EQ なし）前提でしか提案できない。

#### 対象ファイル・シンボル
- `src/DSP/EQProposer.h`, `src/DSP/EQProposer.cpp`
- `src/UI/EQTab.h`, `src/UI/EQTab.cpp`
- `tests/EQProposerTests.cpp`

#### 具体的変更内容
1. `EQProposalInput` に `std::vector<peq::Band> existingBands;` と最適化モード（`Mode::appendDelta`：既存を維持し追加・微調整バンドを提案／`Mode::reoptimizeFromRaw`：測定特性から `existingBands` の周波数応答を逆算除去して素のスピーカー特性を復元し、全バンドを新たに最適化）を追加する。
2. `EQTab` に「既存 EQ の入力」セクション（手動編集、およびプロジェクトの適用記録済みバンドからのワンクリック読込）を設け、「既存 EQ のみ」「追加/再最適化後」の予測カーブ比較を表示する。

#### 完了条件・テスト方針
- `EQProposerTests` に既知の PEQ が適用された合成測定データを用意し、`reoptimizeFromRaw` モードで素特性を正しく復元してより少ないバンド数／低い残差へ収束することを検証する。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `EQProposer.h` の `EQProposalInput` 構造体に `existingBands` と `mode` フィールド追加必須
- 逆算除去ロジック：既存 EQ の伝達関数を計算し、測定特性から除算（または位相は減算、振幅は減算）して「素の特性」を推定 → それに対してフラット最適化 → 結果を既存 EQ と合成して提案
- UI で既存 EQ を編集・保存する仕組み（プロジェクトの系統ごとの `appliedBands` 等から読込）が必要

---

### W7-5: 発振開始・停止ログの網羅化

#### 背景・根拠
- `11:41:03`, `11:46:43`, `11:51:23` に開始ログなしで `excitation: reached idle` のみが記録されている。Space キー、本番モード出力バッジ停止、校正ボタン、LimitTest 経由での発振操作にログ出力が漏れている。

#### 対象ファイル・シンボル
- `src/MainComponent.cpp`, `src/UI/LiveModeOverlay.cpp`, `src/UI/RtaSplTab.cpp`, `src/UI/LimitTestTab.cpp`

#### 具体的変更内容
- すべての UI 発振開始・停止経路（ショートカット、本番バッジ、校正ボタン、上限テスト）に起点名付きの `eeq::log::write(...)` を統一追加する。

#### 完了条件・テスト方針
- 各経路の操作時に開始・停止ペアのログが `eeq.log` へ欠落なく出力されること。

#### **【修正・追記】コードベース確認で判明した追加事項**
- `MainComponent.cpp` のキーボードショートカット（Space, N, D 等）でログ出力なし
- `LiveModeOverlay.cpp` の `outputBadge.onClick` で `engine.stopExcitation()` 呼び出し時にログなし
- `BottomBar.cpp` の校正ボタン・発振ボタンでログなし
- `LimitTestTab.cpp` の開始・停止でログなし
- 共通ヘルパー関数 `logExcitationStart(source, trigger)` / `logExcitationStop(source, trigger)` を作って統一すると良い

---

## Phase 4（Wave 8：Issue #161 残タスク統合トラッカー消化）

Issue #161 に集約されている残タスクを、Wave 5〜7 の基盤安定化後に計画どおり順次消化する。

1. **P2-1 レポート統合・整理**：
   - `src/MainComponent.cpp` の Automation `report` コマンドを旧 HTML `RoomReport` から `report_v2::exportReport` へ移行。
   - `src/UI/VenueTab.cpp` の重複レポートボタン 2 個および未使用の旧 `exportReportPng()` / `exportRoomReport()` を整理。
   - `buildLiveSplSummary()` へ `LiveModeOverlay::historySpl`（W6-5 適用済み）を連携。
2. **P2-4 ターゲット曲線永続化**：
   - ターゲット曲線（種別・傾斜・CSV 点・周波数範囲）を `ProjectStore`（`.eea`）へ保存・復元（仕様 6.4 準拠）。
3. **P3-1〜P3-4 仕様準拠・アーキテクチャ統一**：
   - `StatusStrip` 系統セレクタのドロップダウン実装（クリックで `onSystemSelected` 発火）。
   - `DelayIrTab` に残る重複系統 CRUD UI の整理。
   - `ApplySheetPage`「この系統を測る」押下時の測定画面遷移対応。
   - `SetupPage` からのループバック校正モーダル直接統合。
   - スナップショット保存経路（`TransferFunctionTab` と Automation `snapshotSave`）および EQ 案記録経路（`EQTab` / `ApplyValues`）のサービス統一。
4. **Wave 4 レビュー（`T026`）任意改善 & 実機テスト**：
   - `DelayIrTab::updateDelayReadout()` の文言分岐（L-2）、`AutomationServerTests` の読み取り専用フォールバック検証（M-3）、防御的初期化・コメント追記（M-1, M-2, L-1, L-3, L-5）。
   - 実機オーディオデバイス接続下でのハードウェアテスト 3 件（`EEQ_HARDWARE_TESTS=1`）と macOS メニューバー「完全な生位相」の目視確認。

---

## 共通検証方針・ビルド／テストコマンド・実機チェックリスト

### 1. ビルド & 自動テストコマンド
```bash
# 通常ビルド＆全単体テスト実行
cmake --build build && ctest --test-dir build --output-on-failure

# ASan / UBSan ビルドでの検証（別途サニタイザビルドディレクトリがある場合）
cmake -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DEASY_EQ_ENABLE_SANITIZERS=ON
cmake --build build-asan && ctest --test-dir build-asan --output-on-failure

# 実機オーディオデバイス接続下でのハードウェアテスト（3件）
EEQ_HARDWARE_TESTS=1 ctest --test-dir build -R Hardware --output-on-failure
```

### 2. 実機検証チェックリスト（次回の現場・机上実測で確認する項目）
- [ ] **#163 ループバック校正**：`MR18` 出力 → `MR18` 入力（および `外部ヘッドフォン` → `MR18` の集約デバイス）をケーブル直結してループバック測定を実行し、一発で合格・保存されること。
- [ ] **SPL デバイス別校正分離**：`MacBook Proのマイク` 校正後、`MR18` へ切り替えた瞬間に未校正 `0.0 dB` へリセットされ、旧オフセット値が流入しないこと。
- [ ] **スイープ FDW 位相・遅延・SNR 表示**：10 秒スイープ完了後に直接音ピークへ遅延が自動適用され、高域の位相が激しく折り返さず滑らかに読めること。また下段グラフが「S/N 指標」として区別表示されること。
- [ ] **IR グラフ表示・クリック操作**：`5.8 ms` 等の循環折り返し偽ピークが消えていること。IR 上の任意のピークをクリックした瞬間に遅延の破線が即座に移動し、`ピークを 0 ms に揃える` ON 時の X 軸目盛りが `0` 基準になること。
- [ ] **WAV 選択 & Watchdog**：iCloud Drive 上の WAV ファイルを選択している間（2 秒程度の待機）に UI Watchdog が誤発動しないこと。
- [ ] **スイープ切替誤ログ無し**：ピンクノイズ発振中に励起ソースをスイープへ切り替えても、不要な「開始→キャンセル」ログが出ないこと。
- [ ] **#162 本番モード時間軸 & SPL ログ**：ウォーターフォール表示時に上段 SPL 推移と下段ウォーターフォールの時間軸（5 分幅・左端 34 px）が一致し、本番モード開始時に直前テスト音の Peak/Leq が持ち越されず、CSV に 1 秒欠損が出ないこと。
- [ ] **ピンクノイズコヒーレンス（Smaart 比較）**：同一 I/F（`MR18` 入出力）かつ単一 ch 出力でピンクノイズ測定した際、既定閾値 `0.5` で全帯域が安定して表示・EQ 提案できること。

---

## 【追加】コードベース検証で発見された追加不具合・改善点

以下は実装計画書の策定時には含まれていなかったが、コードベース詳細検証で判明した項目である。優先度は独自判断（P0〜P2）。

### A-1: `MainComponent::timerCallback()` の Ref 遅延同期で `suspendReferenceDelay` 時に 0 を設定している（W5-1 関連）
- **場所**: `MainComponent.cpp` L1787-1796
- **問題**: `uiState.suspendReferenceDelay.load() ? 0.0 : uiState.appliedDelaySamples.load()` としており、ループバック校正中の仮遅延（`loopbackTempRefDelaySamples`）を考慮していない
- **対応**: `UiState` に `loopbackTempRefDelaySamples` を追加し、優先順位を `suspendReferenceDelay && loopbackTempRefDelaySamples > 0 ? loopbackTempRefDelaySamples : (suspendReferenceDelay ? 0 : appliedDelaySamples)` にする

### A-2: `SplCalibrationStore::save()` が毎回 legacy キーを書き戻している（W5-2 関連）
- **場所**: `SplCalibrationStore.h` L94-98
- **問題**: `settings.setValue(legacyOffsetKey, safeOffset)` 等を無条件で実行し、移行済み後も `legacyInputDeviceKey` が最新デバイス名で上書きされ続ける
- **対応**: `save()` では legacy キーを一切書かない。`load()` で `mapKey` が空の場合のみ旧キーから移行し、移行時に `mapKey` にキーを作る。`clear()` も `mapKey` からのみ削除。

### A-3: `ImpulseResponseBuilder.cpp` の循環シフトが偽ピークを生む（W6-2 関連）
- **場所**: `ImpulseResponseBuilder.cpp` L178-179
- **問題**: `out.samples[(i + shift) % n] = buffer[i]` で末尾が先頭に折り返る
- **対応**: 線形シフトに変更（`i + shift < n` のときのみコピー、範囲外は 0 のまま）。表示用 IR は `peakTimeSamples` で正しい位置を知っているので描画位置はズレない。

### A-4: `DelayIrTab` の遅延操作系メソッドに `repaint()` 不在（W6-2 関連）
- **場所**: `DelayIrTab.cpp` `setAppliedDelayMs()`, `applyDelay()`, `clearDelay()`, `manualApplyButton.onClick`
- **問題**: 遅延破線の位置が即座に更新されない
- **対応**: 各メソッド末尾に `repaint()` 追加

### A-5: `SweepSession::timerTick()` がフェードアウト中のソース切替をスイープ開始と誤認（W6-3 関連）
- **場所**: `SweepSession.cpp` L78-83
- **問題**: `engine.getExcitationSource() == sweep && audible` で判定しているが、`setSweep()` 直後はまだ `appliedSource` が pinkNoise のままフェードアウト中で `audible == true`
- **対応**: `AudioEngine` に `appliedExcitationSource` (atomic) を追加し、オーディオスレッドで実際に切り替わったとき更新。`SweepSession` はこちらを見る。または `sweepPlaybackGeneration` カウンター方式。

### A-6: `LiveModeOverlay::timerTick()` の 1秒判定で端数蓄積（W6-5 関連）
- **場所**: `LiveModeOverlay.cpp` L423-425
- **問題**: `now - lastLogTime >= 1000ms` 後に `lastLogTime = now` とするため、30Hz タイマーの 0-33ms 端数が毎回蓄積
- **対応**: `lastLogTime += RelativeTime::seconds(1)` ベースに変更。3秒以上遅延した場合のみ `now` へ再同期。

### A-7: `LiveModeOverlay::beginLiveMode()` で SPL アナライザー未リセット（W6-5 関連）
- **場所**: `LiveModeOverlay.cpp` L308-343
- **問題**: `engine.getSplAnalyzer().resetSpl()` を呼んでおらず、本番モード開始前のテスト音の Peak/Leq が引き継がれる
- **対応**: `beginLiveMode()` 先頭で `engine.getSplAnalyzer().resetSpl()` 呼び出し追加

### A-8: `SpectrumFrame` に `coherenceIsSnrProxy` フィールド不在（W5-3 関連）
- **場所**: `TransferFunctionAccumulator.h` L36-63
- **問題**: スイープ由来フレームの擬似コヒーレンスを区別できない
- **対応**: `bool coherenceIsSnrProxy = false;` 追加。`frameFromSweep()` で `true` に設定。表示側でラベル切替。

### A-9: `AudioEngine` の UI Watchdog がオーディオスレッドカウンターで判定している（W5-4 関連）
- **場所**: `AudioEngine.h` L325-337, `AudioEngine.cpp` の `audioDeviceIOCallbackWithContext`
- **問題**: `audioSampleCounter` でデッドラインチェックしているが、UI タイマーが止まってもオーディオコールバックは継続するため、`kickUiWatchdog()` が呼ばれないことを検知できない（正しくは検知できるが、0.5秒は短すぎる）
- **現状の仕組み**: `excitationRequest` にデッドラインをエンコードし、オーディオスレッドで `audioSampleCounter >= deadline` なら停止。UI タイマーが止まると `kickUiWatchdog()` 呼ばれずデッドライン延長されない → 正しく動くが閾値が短い
- **対応**: 3.0秒へ延長で概ね解決。根本的には UI タイマー停止検知を別途実装するなら `MainComponent` 側でフラグ管理。

### A-10: `DelayIrTab::mouseDown()` のスナップ窓が広く、修飾キーバイパスなし（W6-2 関連）
- **場所**: `DelayIrTab.cpp` L1096-1136
- **問題**: `halfWindowMs = jlimit(0.5, 3.0, ...)` で上限 3.0ms、修飾キー考慮なし
- **対応**: 上限 1.0ms に縮小。`event.mods.isShiftDown() || event.mods.isAltDown()` でスナップ無効化。

### A-11: `DelayIrTab::paint()` の時間ラベルが `peakAligned` 考慮なし（W6-2 関連）
- **場所**: `DelayIrTab.cpp` L862-868
- **問題**: `peakAligned` 時も絶対 ms でラベル表示（0 ms がピーク位置ではない）
- **対応**: `peakAligned` 時は `ms - peakMs` で相対表示にする。

### A-12: `rescanDevices()` のフォールバックで配列インデックスずれ（W6-4 関連）
- **場所**: `AudioEngine.cpp` の `rescanDevices()`（要確認）
- **問題**: 集約デバイス除外後の配列に対し、除外前の `getDefaultDeviceIndex()` を添字として使用
- **対応**: 既定デバイス名を先に取得し、フィルタ済み配列で名前一致検索。仮想デバイス（VB-Cable等）を後回しにする優先度付け。

### A-13: `RtaSplAnalyzer` の時定数が 3 種類のみ（W7-1 関連）
- **場所**: `RtaSplAnalyzer.h` の `TimeConstant` enum
- **問題**: `fast`, `slow`, `medium`（0.5秒）のみ
- **対応**: `medium2` (2秒), `medium3` (3秒), `medium5` (5秒), `medium10` (10秒), `medium30` (30秒) 等を追加。指数平滑係数 `alpha = 1 - exp(-1/(tau*fs))` で計算。

### A-14: ピンクノイズ測定のコヒーレンス既定閾値 0.8 が厳しすぎる（W7-2 関連）
- **場所**: `TransferFunctionTab` / `FrequencyGraphView` / `SetupPage` の初期値
- **問題**: 異クロック集約デバイスやデュアル出力でコヒーレンスが下がる環境では全帯域がブランクされる
- **対応**: 既定値を 0.5 に変更。選択肢に 0.3, 0.4 追加。異クロック・デュアル出力検出時の警告表示追加。

### A-15: `analyseBand()` の明瞭度計算に `tailEnergy` 未反映（W7-3 関連）
- **場所**: `SweepAnalysis.cpp` `analyseBand()` L535-556
- **問題**: `total` に `tailEnergy` を加算していないため、Lundeby テール補正後の EDC と整合しない
- **対応**: `total += tailEnergy` を追加し、C50/C80/D50/Ts/MTI 計算に反映。

### A-16: 発振操作のログが主要経路で欠落（W7-5 関連）
- **場所**: `MainComponent.cpp` (Space/N/D), `LiveModeOverlay.cpp` (outputBadge), `BottomBar.cpp`, `LimitTestTab.cpp`
- **問題**: 開始・停止ログが出ていない経路が多数
- **対応**: 共通ヘルパー `logExcitationStart(trigger), logExcitationStop(trigger)` を作成し全経路で呼び出し。

### A-17: `EQProposer` に既存 EQ 考慮機能なし（W7-4 / Issue #164 関連）
- **場所**: `EQProposer.h/.cpp`
- **問題**: フラット前提でしか最適化できない
- **対応**: `EQProposalInput` に `existingBands` と `mode` 追加。`reoptimizeFromRaw` モードで逆算除去→素特性復元→最適化→合成のパイプライン実装。

---

## 【追加】テストケース拡充項目

各 Wave の完了条件に加え、以下の回帰テストを各テストファイルに追加すること。

| テストファイル | 追加テスト内容 |
|---|---|
| `DelayEstimatorTests.cpp` | 往復遅延 2400 サンプルの純電気系で仮遅延合わせ＋検証が合格し、合算往復遅延が `2400 ± 0.1` で復元。実部屋相当 IR で不合格。 |
| `RtaSplTests.cpp` | デバイス A 校正後、未登録デバイス B で `load()` が `offsetDb == 0.0` を返すこと。A に戻すと維持されること。新時定数のステップ応答・収束値。 |
| `SweepAnalysisTests.cpp` | RT60=0.5s 合成 IR で FDW 適用後の高域位相誤差が矩形窓比で大幅低減。スイープ由来フレームで `coherenceIsSnrProxy==true`。RT=3.0s/tail=5s で T20/T30 ±10%。 |
| `ImpulseResponseTests.cpp` | `refDelay=2673` で 290ms 後に残響ピークを持つフレームから生成した IR の `0..34ms` が 0 で偽ピークなし。 |
| `AudioTests.cpp` | Watchdog 3.0s タイムアウト：0.5-3.0s 遅延で誤停止せず、3.0s 超で停止。ピンク中の `setSweep()` でスイープ誤検知なし。フォールバック名ベース解決。 |
| `EQProposerTests.cpp` | 既知 PEQ 適用済み合成データで `reoptimizeFromRaw` が素特性復元し、少ないバンド数・低残差へ収束。 |

---

**以上**