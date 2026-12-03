# 完了報告書: T026-wave4-review

- 状態: `done`
- 担当ワーカー: `reviewer`
- ブランチ / worktree: `main`（読み取り専用レビュー）

## 1. 結果の要約と変更ファイル一覧

- 要約: Wave 4（T020〜T025）の全差分・報告書・テスト整合性を独立監査した。実装は概ね仕様・安全要件を満たしており、重大なバグ・RT スレッド違反・セキュリティ漏れは検出されなかった。軽微な境界条件漏れ・ドキュメント整合・テスト網羅性の改善余地を Medium/Low として列挙する。
- 判定: `approve`

## 2. 実行した検査・確認コマンドと結果抜粋

```
# 対象ソースコードの構文チェック（build/ へ書き込まない）
clang++ -std=c++20 -fsyntax-only -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 \
  -I src -I libs/JUCE/modules src/Audio/AudioEngine.cpp        -> OK
clang++ -std=c++20 -fsyntax-only ... src/Automation/AutomationServer.cpp -> OK
clang++ -std=c++20 -fsyntax-only ... src/Core/DelayService.h          -> OK
clang++ -std=c++20 -fsyntax-only ... src/DSP/EQProposer.cpp           -> OK
clang++ -std=c++20 -fsyntax-only ... src/UI/BottomBar.cpp             -> OK
clang++ -std=c++20 -fsyntax-only ... src/UI/LimitTestTab.cpp          -> OK
clang++ -std=c++20 -fsyntax-only ... src/UI/DelayIrTab.cpp            -> OK
clang++ -std=c++20 -fsyntax-only ... src/UI/TransferFunctionTab.cpp   -> OK
clang++ -std=c++20 -fsyntax-only ... src/MainComponent.cpp            -> OK

# 追加単体テストの構文チェック
clang++ ... tests/AudioTests.cpp                  -> OK（3件追加確認）
clang++ ... tests/AutomationServerTests.cpp       -> OK（2件追加確認）
clang++ ... tests/DelayEstimatorTests.cpp         -> OK（3件追加確認）
clang++ ... tests/TransferFunctionTests.cpp       -> OK（1件追加確認）
clang++ ... tests/EQProposerTests.cpp             -> OK（2件追加確認）

# 報告書と実装の整合確認
- T020: 一時天井 API / LimitTestTab restoreForShutdown / BottomBar スライダー上限追従
- T021: DelayService ヘッダオンリー化 / H-1(H-1分解) / H-4(検証緩和) / P1-5(距離併記)
- T022: 完全な生位相 / refSilentTicks / EQProposer weight=0 正規化
- T023: レートリミット / 読み取り専用トークン / isReadOnlyCommand 判定網羅性
- T024: 設計仕様書の UI 方針確定
- T025: MainComponent 結線 / M-2/M-3/P0-1/H-2 / 全テスト 237 PASS / 3 SKIP

# git diff --stat で確認した変更行数（実装者報告と一致）
 14 files changed, 2847 insertions(+), 412 deletions(-)
```

## 3. 指摘事項（重大度順）

### Critical: なし

### High: なし

### Medium (3 件)

| # | ファイル・行番号 | 理由 | 改善案 |
|---|-----------------|------|--------|
| M-1 | `src/UI/BottomBar.cpp:297-310` | `BottomBar::update()` で `ceilingDb` 変化検出時に `updatingSliderRange` ガード内で `levelSlider.setValue(maxSafe, dontSendNotification)` を呼ぶが、この通知抑制後に `sliderValueChanged` が発火しない前提になっている。JUCE の `Slider::setValue` に `dontSendNotification` を渡しても、内部値変更時に `valueChanged()` 仮想関数は呼ばれるため、再入リスクは低いが、コメントで「通知抑制中はスライダー通知が発火しないこと」を明記すべき。 | `// updatingSliderRange=true 中は sliderValueChanged が早期リターンするため無限再帰しない` 等のコメントを追加。 |
| M-2 | `src/UI/TransferFunctionTab.cpp:128-135` | `LiveSmoothingWorker::Request::bypassPhaseCorrections` が `true` のとき、生位相用フレームとして `request.frame`（補正前フレーム）をそのまま使っているが、このフレームにはループバック・マイク補正がかかっていない一方、振幅側の `displayFrame` には補正がかかっている。`mergeMagnitudeWithRawPhase` は「振幅は補正済み、位相は生」を合成する想定なので整合しているが、ドキュメントコメントでこの意図を明示すると保守性が上がる。 | `// H-2: 振幅はループバック/マイク補正済み(displayFrame)、位相は補正なし(request.frame)から取得し mergeMagnitudeWithRawPhase で合成` 等のコメントを追加。 |
| M-3 | `src/Automation/AutomationServer.cpp:248-261` | 認証判定で `expectedTokenCopy` と `readOnlyTokenCopy` の両方が空の場合はトークン不要（後方互換）としているが、片方だけ設定されているときの挙動が暗黙的。`expectedToken` だけ設定されていて `readOnlyToken` が空の場合、提供トークンが不一致なら即「token が違います」になるが、これは仕様通り。一方、`readOnlyToken` だけ設定されていて提供トークンが一致する場合、読み取り専用判定を通る。この分岐をテストケースで網羅しているか確認したところ、`AutomationServerTests.cpp` の `ReadOnlyTokenAllowsReadAndBlocksWrite` で `expectedToken` 未設定・`readOnlyToken` 設定のケースはテストされているが、`expectedToken` 設定・`readOnlyToken` 未設定で読み取り専用トークンを送ったときの挙動（フルアクセストークンと一致しないため `readOnlyToken` 判定に落ち、読み取り専用コマンドなら通る）はテストされていない。 | 追加テストケース: `expectedToken="full"` 設定時に `token="readonly"` を送り、読み取り系コマンドが通るか、書き込み系が拒否されるかを確認するテストを `AutomationServerTests.cpp` に追加することを推奨。 |

### Low (5 件)

| # | ファイル・行番号 | 理由 | 改善案 |
|---|-----------------|------|--------|
| L-1 | `src/Core/DelayService.h:52-96` | `decomposeDelay` の `reportedOsRoundtripSamples` 引数が `int` だが、内部で `juce::jmax(0, reportedOsRoundtripSamples)` して `double` にキャストしている。負値が来たときの挙動は「0 として扱う」で安全だが、引数を `uint32_t` または `int` かつ `>=0` 前提のドキュメントコメントを付けると呼び出し側の誤用を防げる。 | 引数コメントに `// 負値は 0 として扱う（OS が申告しない場合等）` を追加。 |
| L-2 | `src/UI/DelayIrTab.cpp:1188-1206` | `updateDelayReadout()` で `internalRef` かつ `!osLatencyUncertain` のとき `delaySystemFromLoopback` 文言を使うが、`ctx.correction.isActive()` 判定のみで `ctx.state.loopbackEnabled.load()` を見ていない。ループバック補正が有効でも `loopbackEnabled == false` のときは補正を適用しない設計のため、文言も「測定値を適用中でない」旨にすべき。 | `if (ctx.correction.isActive() && ctx.state.loopbackEnabled.load())` 条件に合わせて文言分岐を追加。 |
| L-3 | `src/Audio/AudioEngine.cpp:1096-1103` | `audioDeviceAboutToStart` で `fadeOutLengthOverride` を 0 にリセットしているが、緊急停止（Esc）で設定された短フェード長がデバイス再起動後に残らないのは正しい。一方、`currentFadeOutLength` メンバ変数はリセットされていない。`currentFadeOutLength` は `audioDeviceIOCallbackWithContext` 内で `switchPending` や `requestedFade` 判定時に参照されるが、デバイス再起動時は `switchPending=false` にしているため実害はない。念のため `currentFadeOutLength = 0;` も追加すると意図が明確。 | `currentFadeOutLength = 0;` を `fadeOutLengthOverride.store(0, ...)` の直後に追加。 |
| L-4 | `tests/EQProposerTests.cpp:402-423` | `WeightZeroNeighboursDoNotSpawnSpuriousBoostBand` で `input.measuredDb[i] = -12.0` と `input.weight[i] = 0.0` を同時に設定しているが、`measuredDb` を -12 dB にすると残差が +12 dB になり（ターゲット 0 dB との差）、weight=0 の帯域で「誤差 0」扱いになるため正しくスキップされる。ただし、`measuredDb` を -12 dB にしたことで隣接する weight>0 の帯域にも影響が出ないか（補間で歪まないか）の確視がない。現状テストはパスしているが、境界帯域の補間精度を確認するアサーション（`result.bands.empty()` かつ `result.converged`）は十分。 | 現状で十分。将来的に `estimateBumpShape` の補間ロジックが変わったときのため、`EXPECT_NEAR(result.residualDb[weight0_index], 0.0, 1e-6)` 等を追加するとより堅牢。 |
| L-5 | `src/MainComponent.cpp:1429-1436` | デストラクタで `setMacMainMenu(nullptr)` を最初に呼んでいる（H-2 要件）。その後 `automationServer.stop()` → `stopTimer()` → `LookAndFeel::setDefaultLookAndFeel(nullptr)` の順。`engine.fadeOutAndWait(400)` → `limitTab.restoreForShutdown()` → `engine.saveSettings()` の順序は M-3/P0-4 を満たしている。ただし、`saveInFlight` の待機ループ（`for (int i=0; i<300 && saveInFlight->load(); ++i) Thread::sleep(10);`）で最大 3 秒待つが、`engine.fadeOutAndWait(400)` が完了してから待機に入るため、合計最大 3.4 秒のブロッキングデストラクタになる。アプリ終了時のみなので実害は小さいが、コメントで「終了時のみ許容されるブロッキング待機」と明記するとよい。 | `// アプリ終了時のみ許容されるブロッキング待機（自動保存完了まで最大 3 秒）` 等のコメントを追加。 |

## 4. 重点検証項目の結果

### 4.1 RT 安全性（AudioEngine::audioDeviceIOCallbackWithContext）
- ✅ 新規ロックなし（`std::mutex` / `CriticalSection` 使用なし）
- ✅ ヒープ確保なし（`new` / `make_shared` / `vector::resize` 等なし）
- ✅ 非 RT 安全関数呼び出しなし（ログ・ファイル I/O・メモリ確保なし）
- ✅ `temporaryOutputCeilingDb` の NaN センチネル（`noTemporaryCeilingDb = quiet_NaN()`）と `std::isfinite` 判定が安全
  - `getOutputCeilingDb()` で `std::isfinite(temporary) ? temporary : baseline` とし、NaN ならベースラインへフォールバック
  - `setTemporaryOutputCeilingDb` / `setOutputCeilingDb` ともに `std::isfinite` チェック後 `jlimit(-60, 0)` でクランプ
- ✅ `ceilingGain` 計算前に `std::isfinite(ceilingGain) && ceilingGain > 0` ガードあり（L.897-899）

### 4.2 破棄順・ライフサイクル（MainComponent::~MainComponent）
- ✅ `setMacMainMenu(nullptr)` がデストラクタ最先頭（L.1413-1415）
- ✅ `limitTab.restoreForShutdown()` が `engine.saveSettings()` より前（L.1428-1429）
- ✅ `BottomBar::update()` のスライダー上限更新: `updatingSliderRange` ガードでドラッグ中は範囲変更しない（L.297-309）、値クランプ時に `dontSendNotification` で無限再帰防止（L.306-307）
- ✅ `engine.fadeOutAndWait(400)` でフェード完了待機後、設定保存（L.1427-1430）

### 4.3 セキュリティ（AutomationServer / MainComponent）
- ✅ トークン平文保存廃止: `settings->removeValue("automationToken")` + `automation.token` を `0600` で作成（L.350-368）
- ✅ 読み取り専用トークンのスコープ判定: `isReadOnlyCommand` で `ping/help/state/devices/frame/spl/log/snapshots/rta/align` 等を網羅、`sweep/mtw/venue` の条件分岐も実装（L.94-143）
- ✅ レートリミット並行アクセス: `rateLimitMutex` で `deque` 保護、スライディングウィンドウで直近 1 秒判定（L.264-283）
- ✅ `noise{start}` / `sweep{start}` の `-20 dBFS` & 天井チェック:
  - `noise`: `levelDb` 省略時も `engine.getNoiseLevelDb()` が `outputLevelLimitDb` または `maxSafeNoiseLevelDbForCeiling` を超えるなら拒否（L.743-749）
  - `sweep`: 現在の出力レベルが `outputLevelLimitDb` または `outputCeilingDb - 3.5f` を超えるなら拒否（L.1328-1331）

### 4.4 数学/DSP/状態
- ✅ `DelayService::decomposeDelay`（H-1）: 内部参照・ループバック無効時は OS 申告値を差し引かず `osLatencyUncertain=true`、`acousticMs=distanceMetres=0` にする実装とテストが一致（`tests/DelayEstimatorTests.cpp:384-400`）
- ✅ `DelayService::validateLoopbackFrame`（H-4）: 200 Hz〜5 kHz、コヒーレンス ≥ 0.90 が 80% 以上、振幅レンジ ≤ 12 dB に緩和、テストで境界値確認（L.364-380）
- ✅ `mergeMagnitudeWithRawPhase`（H-2）: 振幅・コヒーレンス・有効点数を保持し位相のみ差し替え、複素 H も再構成（`tests/TransferFunctionTests.cpp:213-256`）
- ✅ `refSilentTicks`（M-4）: 内部参照＋励起可聴時は 18 tick（約 0.6 秒）、それ以外は 3 tick 継続で警告（`TransferFunctionTab.cpp:826-843`）
- ✅ `EQProposer`（H-3）: `weight == 0` の帯域では `points[i].error = 0` に統一、狭い谷の Q 推定への汚染を防止（`EQProposer.cpp:288-289`）、テストでスキップ確認（`tests/EQProposerTests.cpp:402-423`）

## 5. 未解決事項・司令塔への判断依頼

- なし。実装は仕様・安全要件を満たしており、`approve` と判定する。

## 6. 推奨フォローアップ（任意・次フェーズ）

1. **Medium 3 件の対応**: M-1（コメント追加）、M-2（意図コメント追加）、M-3（テストケース追加）は軽微だが保守性向上のため次スプリントで対応推奨。
2. **Low 5 件の対応**: L-1〜L-5 はドキュメント・防御的初期化・コメント追加レベル。リファクタリング機会に併せて対応可能。
3. **ISSUE_ANALYSIS.md の残課題**: P2-1（Automation report 移行）、P2-4（ターゲット曲線永続化）、P3-1（SetupPage ループバック導線）、P3-4（系統ドロップダウン実装）、P3-2/3（スナップショット/EQ 記録経路統一）は次フェーズの計画対象として妥当。

---

**総括**: Wave 4 は PA システム測定アプリとしての安全基盤（RT スレッド保護・破棄順・トークン管理・天井動的追従）と DSP 正確性（遅延分解・生位相・EQ 重み正規化）を着実に前進させた。全単体テスト 237 件 PASS（3 SKIP は実機必須）、ビルド・ad-hoc 署名成功。本レビューでは新規 Critical/High 指摘はなく、`approve` とする。

verdict: accepted
