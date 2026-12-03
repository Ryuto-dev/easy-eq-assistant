# Easy EQ assistant - Issue Analysis & Validity Assessment

**作成日**: 2026-12-03  
**最終ファクトチェック**: 2026-12-03（Wave 0〜4 実装および直近コミット `80fcd2f` 反映後の現行コードベースと直接照合済み）  
**基準**: ゼロトラスト監査レポート (`.orchestra/reports/T003-zero-trust-audit.md`), 設計仕様書 (`docs/DESIGN_PA_REDESIGN_2026-12.md`), 仕様書 (`Easy EQ assistant 仕様書.md`), Wave 0〜4 報告書 (`.orchestra/reports/T005`〜`T019`, `T020`〜`T025`), 直近コミット (`80fcd2f`)

---

## 目次

1. [概要・ファクトチェック修正サマリー](#概要ファクトチェック修正サマリー)
2. [不具合修正 (Bug Fixes — 未解決・要対応)](#不具合修正-bug-fixes--未解決要対応)
3. [機能要望・改善 (Feature Requests & Enhancements — 未解決・残課題)](#機能要望改善-feature-requests--enhancements--未解決残課題)
4. [実装済み・解決済み項目](#実装済み解決済み項目)
5. [妥当性評価サマリー](#妥当性評価サマリー)
6. [推奨アクションプラン (優先度順)](#推奨アクションプラン-優先度順)
7. [付録: 参照ドキュメント・ファイルインデックス](#付録-参照ドキュメントファイルインデックス)

---

## 概要・ファクトチェック修正サマリー

本ドキュメントは、Easy EQ assistant プロジェクトにおける**すべての既知の課題**を「不具合修正」と「機能要望・改善」に分類し、現行コードベース（Wave 0〜4 および直近コミット `80fcd2f` 後）と照合したうえで**妥当性・優先度・実装状況**を評価したものである。

### 2026-12-03 ファクトチェックでの主な訂正点

旧版は 2026-12-01 時点の監査レポート (`T003-zero-trust-audit.md`) をそのまま「未着手」として転記していたため、Wave 0〜3 で既に解消・実装された項目や誤認が含まれていた。コードベース直接照合により以下を訂正した。

1. **Wave 0〜2 で既に解消・実装済みの項目を分離**
   - **C-1 / P0-2**（構成切替フェード競合）・**C-4 / P0-3**（レベルステップ測定クリップ隙間／遅延復元）・**C-3 主要部**（トークン `0600` ファイル化・本番モードガード・`-20 dBFS` 上限・入力検証）は Wave 0 (`T006`) および状態機械実装で対応済み。
   - **P1-1（T003 指摘分）**・**P1-2**（本番モードボタン/`L` キー/全画面オーバーレイ）・**P1-4**（`1`〜`5`/`L`/`Esc`/各種ショートカット）・**P2-1/P2-2/P2-3 コア**（ゼロ依存ネイティブ Report v2: CoreGraphics ベクタ PDF / ラスタ PDF 1.4 / 300 DPI PNG / 4種プリセット / セクション ON-OFF・並替・プレビュー）は Wave 1〜2 で実装済み。
   - これに伴い、旧版の `skia`/`pdfium`・`wkhtmltopdf`/`weasyprint` 提案および完了済みチェックボックスを削除した。
2. **重要度・メカニズムの誤認を訂正**
   - **C-2** は `outputCeilingDb`（ハードクリップ天井、既定 `0.0 dBFS`）と `outputLevelLimitDb`（確認ダイアログ閾値、既定 `-20.0 dBFS`）の混同があったため **Medium** へ引き下げ（ただし `outputCeilingDb < 0` 時の動的クレスト制限の抜けは残存）。
   - **H-3** は既に連続重み（smoothstep）化済みかつ `weight <= 0` の除外が仕様 4.1 準拠であるため **Low / 仕様通り** と再評価した。
   - **M-2** の「許可拒否時に `openInitialDevice()` が呼ばれない」は誤り（初期拒否時もユーザー拒否コールバック時も呼ばれている）。未実装なのは「起動後に OS 設定で許可へ変更した場合の自動再オープン」のみ。
   - **M-3** は「クラッシュ時に危険な天井が残る」のではなく、**「LimitTest 実行中に通常終了すると、`MainComponent::~MainComponent()` が `LimitTestTab::~LimitTestTab()` の復元より先に `engine.saveSettings()` を呼んで一時的な `outputCeilingDb` を保存してしまう」** ことが真のバグであり、重要度を **High** へ引き上げた。
3. **記載ミス・集計不整合の修正**
   - 旧版の `80fcd2f` 実装済み件数「12」→ 実際は **11 項目**。
   - `src/UI/MainComponent.cpp`（誤）→ `src/MainComponent.cpp`（正）、`recordEq` 呼び出し元の誤引用（`DelayIrTab.cpp` ではなく `EQTab.cpp` / `ApplyValues.cpp`）および各種行番号を更新した。

---

## 不具合修正 (Bug Fixes — 未解決・要対応)

> **注**: Wave 0〜3 で報告していた **C-1 / C-4** は解消済み、**C-2 / C-3** は主要部対策済みで残課題のみ **Medium** として整理していたが、Wave 4 (`T020`〜`T025`) ですべて解消した。現在、未解決の不具合項目はない。詳細は [実装済み・解決済み項目](#実装済み解決済み項目) を参照。

| 重要度 | 状況 |
|---|---|
| High (`M-3`, `H-1`, `H-2`, `H-4`) | ✅ すべて解決済み（Wave 4） |
| Medium (`C-2`, `C-3`, `M-1`, `M-2`, `M-4`) | ✅ すべて解決済み（Wave 4） |
| Low / 仕様通り (`H-3`) | ✅ 残点も解決済み（Wave 4） |

---

## 機能要望・改善 (Feature Requests & Enhancements — 未解決・残課題)

### 🎯 P0: 安全・致命的バグ修正 (即時対応)

| ID | 項目 | 具体的アクション | 妥当性 | 工数 | 依存 |
|---|---|---|---|---|---|
| **P0-1** | 自動化サーバの残余出力上限ガード・認証強化 | ✅ Wave 4 (`T023`, `T025`) で `noise{start}`（`levelDb` 省略時）・`sweep{start}` の出力レベル検証、レートリミット、読み取り専用トークン、`EasyEQAssistant.xml` 平文トークン廃止を実装済み | ✅ **必須** | 完了 | C-3 |
| **P0-4** | LimitTest 終了時・破棄時の天井設定保護と動的クレスト制限 | ✅ Wave 4 (`T020`, `T025`) で `AudioEngine` の一時天井 API と `limitTab.restoreForShutdown()` を結線し、`outputCeilingDb < 0` 時の動的クレスト制限も実装済み | ✅ **必須** | 完了 | M-3, C-2 |

### 🎯 P1: UX・操作フロー改善 (短期)

| ID | 項目 | 具体的アクション | 妥当性 | 工数 | 依存 |
|---|---|---|---|---|---|
| **P1-3** | 遅延測定・適用の単一エントリポイント化 | ✅ Wave 4 (`T021`, `T025`) で `DelayService` を新設し、`DelayIrTab`・Automation（`delay` / `delayDetect`）・セッションリセットの状態更新を同サービス経由に統一済み | ✅ **高** (保守性) | 完了 | 監査 §1.2 |
| **P1-5** | 用語・ラベルの視認性・妥当性チェック強調 | ✅ Wave 4 (`T021`) で `distanceCheckLabel` / `manualWarnLabel` の視認性改善とディレイタワー距離併記を実装済み | ✅ **中〜高** (仕様準拠) | 完了 | 監査 §1.3 |
| **P1-6** | UI 構成方針の確定（5ステップ維持 vs 3画面統合） | ✅ Wave 4 (`T024`) で設計仕様書を現行の 5 ステップ構成＋右インスペクタ実装へ整合させ、方針を確定済み | ✅ **判断済み** | 完了 | 設計書 §1.1, §2.2, §3 |

### 🎯 P2: レポート・プロジェクト永続化の完成 (中期)

| ID | 項目 | 具体的アクション | 妥当性 | 工数 | 依存 |
|---|---|---|---|---|---|
| **P2-1** *(残課題のみ)* | Report v2 への経路完全一本化とライブ SPL 履歴連携 | ネイティブ PDF/PNG 出力（`ReportModel`/`ReportLayout`/`ReportRenderer`/`ReportPdfMac.mm`/`ReportPdfRaster.cpp`/`ReportExporter`/`ReportDialog`）は Wave 2 で実装済み。残課題: (1) Automation `report` コマンド（`src/MainComponent.cpp:834-852`）を旧 HTML `RoomReport` から `report_v2::exportReport` へ移行、(2) `VenueTab.cpp:293-310` の重複した「レポート作成 (PDF/PNG)…」ボタン 2 個と未使用の旧 `exportReportPng()`/`exportRoomReport()` を整理、(3) `MainComponent.cpp:142-161` の `buildLiveSplSummary()` で `LiveModeOverlay::historySpl` を渡す | ✅ **高** (統合完了) | 1-2日 | Wave 2 T016 |
| **P2-2 / P2-3** *(残課題・任意)* | レポートの高度カスタマイズ（ロゴ・フォント・余白等） | プリセット 4 種・セクション ON/OFF・並び替え・用紙向き・テーマ・フッターメモ等は `ReportDialog` / `ReportModel` で実装済み。残るのはロゴ差し替え・フォントサイズ/余白調整・外部 HTML テンプレート要否の判断のみ | ✅ **低〜中** | 1-2日 | 設計書 §6 |
| **P2-4** | ターゲット曲線のプロジェクト保存・復元 | `ProjectStore` に `targetPoints` / `targetType`（フラット/傾斜/CSV）/ `tiltDb` / `csvTargetPoints` / `minFreq` / `maxFreq` を保存し、起動時・会場切替時に `EQTab` へ復元（仕様 6.4「前回のターゲットを呼び出し」） | ✅ **高** (仕様 6.4) | 1-2日 | 監査 §3.4 |

### 🎯 P3: 仕様準拠・アーキテクチャ統一 (継続)

| ID | 項目 | 具体的アクション | 妥当性 | 工数 | 依存 |
|---|---|---|---|---|---|
| **P3-1** | ループバック校正の UI 統合・自動検証緩和 | `SetupPage` の `Destination::loopback` から `pageDelay` 遷移だけでなく直接校正モーダルを開けるように統合し、`validateLoopbackFrame` 閾値を緩和（例: コヒーレンス `>= 0.9` / 振幅差 `±6 dB` 相当 / 帯域 `200 Hz〜5 kHz` 等） | ✅ **高** (運用性) | 1-2日 | H-4 |
| **P3-2** | スナップショット保存経路の統一 | `TransferFunctionTab::showSaveSnapshotDialog()` (`L.1316-1360`) と Automation `snapshotSave` (`MainComponent.cpp:1205-1248`) の保存処理を単一 `SnapshotService` へ統一（`BottomBar` は既に `TransferFunctionTab` へ委譲済み） | ✅ **中** (保守性) | 1-2日 | 監査 §1.2 |
| **P3-3** | EQ 案記録経路の統一 | 実際の `applyvalues::recordEq` 呼び出し元である `EQTab.cpp:338`、`ApplyValues.cpp:137` (`ApplySummaryPanel`)、`ApplyValues.cpp:295` (`SystemCard`) について、記録対象の系統・測定点文脈・ファサードを整理（`DelayIrTab.cpp:649-656` が呼んでいるのは `recordDelay`/`recordPolarity`） | ✅ **中** (保守性) | 1日 | 監査 §1.2 |
| **P3-4** *(残課題のみ)* | 系統管理モデルの完全単一化とヘッダ切替導線 | `ApplySheetPage` (`ApplyValues.cpp:280-342`) での系統編集・削除・ルーティング同期、および `MainComponent.cpp:108-124` の `onSystemSelected` 結線は実装済み。残課題: (1) `DelayIrTab` に残る系統 CRUD UI の整理、(2) `StatusStrip.cpp:530-535` の会場・系統エリアクリック時のドロップダウン実装（現状は `pageVenue` へ遷移するだけで `onSystemSelected` が発火しない）、(3) `ApplySheetPage`「この系統を測る」押下時の測定画面遷移の要否対応 | ✅ **高** (仕様準拠) | 1-2日 | 設計書 §2.1, §3.3.4 |

---

## 実装済み・解決済み項目

### A. Wave 0〜2 で実装・解消済みの項目（旧版で未着手とされていたもの）

| 元 ID | 項目 | 実装・解消内容 | 根拠コード / テスト / 報告書 |
|---|---|---|---|
| **C-1 / P0-2** | 構成切替時のフェード競合 | `AudioEngine.cpp:747-759` で `pendingResumeAfterSwitch` を消費・クリアし `command != stop` 時のみ `fadeStartEnvelope = 0.0f` から開始。切替フェード中の `stop` は `switchPending` クリア＋現在包絡から再基準化（`L.849-860`） | `src/Audio/AudioEngine.cpp:738-778, 820-874`, `tests/AudioTests.cpp:449-510` (`Audio.EmergencyStopDuringSwitchFadeIsMonotonicAndQuick`), T006 S-4 |
| **C-4 / P0-3** | レベルステップ測定のクリップ隙間・停止時サージ | `LimitTestTab.cpp:350-359` で初期値も `ceiling - crestDb` 検証。`L.568-574` で `stepLevel > ceiling - crestDb` なら `setNoiseLevelDb()` を**呼ぶ前に** `stopTest(false)` で終了。`stopTest()` はフェード完了（`!isExcitationAudible() && isExcitationIdle()`）まで天井復元を遅延 | `src/UI/LimitTestTab.cpp:349-403, 497-504, 558-578`, T006 S-1 / S-2 |
| **C-3 (主要部)** | 自動化サーバのトークン保護・本番モード/上限ガード | 平文ログ出力廃止し `automation.token` を `chmod 0600` で出力。本番モード時は `channel`/`setDevices`/`noise{start}`/`sweep{start}` 拒否。`noise` は `action` 先行検証・`isfinite`・`-20 dBFS` 超拒否・`[-60, -20]` クランプ | `src/MainComponent.cpp:341-395, 696-718, 763-796`, T006 S-3 |
| **H-3 (主要部)** | コヒーレンスゲートの連続重み化 | `EQTab.cpp:583-597` で `0/1` 二値から `[threshold - 0.25, threshold]` の smoothstep 連続重みへ改善 | `src/UI/EQTab.cpp:576-598`, `src/DSP/EQProposer.cpp:188-260` |
| **P1-1 (T003分)** | SideNav 2段構成＋折りたたみ＋右インスペクタ文脈表示 | `MainComponent.cpp:72-84` で `1〜5` 作業フローと `0` 道具を分離、`SideNav.cpp:10-99` で道具ドロワーを既定折りたたみ。`pageHasInspector()` (`MainComponent.cpp:1502-1506`) で `pageMeasure`/`pageDelay`/`pageEq` のみ右パネル表示 | `src/MainComponent.cpp:72-84, 1502-1522`, `src/UI/SideNav.cpp:10-99` |
| **P1-2** | 本番モードボタン・`L` キー・全画面隔離 | `StatusStrip` 右端に「本番モード」ボタン配置、`MainComponent.cpp:1882-1897` で入力欄非フォーカス時の `L` キー実装、`LiveModeOverlay` は不透明全画面で他ショートカットをブロック（軽微整理: `L.1887-1889` の重複 `TextEditor*` 判定） | `src/UI/StatusStrip.cpp:28-32`, `src/MainComponent.cpp:52-57, 1882-1897`, `src/UI/LiveModeOverlay.cpp:126` |
| **P1-4** | キーボードショートカット `1`〜`5` / `L` / `Esc` | `1`〜`5` ステップ遷移、`L` 本番モード、`Esc` 緊急停止（モーダル開時は `Shift+Esc`）、`Space`/`N`/`D`/`S`/`R`/`?` を実装済み | `src/MainComponent.cpp:1422-1472, 1871-1967` |
| **P2-1/P2-2/P2-3 (コア)** | ブラウザ非依存ネイティブ PDF/PNG レポート・カスタマイズ | `ReportModel` / `ReportLayout` / `ReportRenderer` / `ReportPdfMac.mm` (CoreGraphics ベクタ PDF) / `ReportPdfRaster.cpp` (200 DPI ラスタ PDF 1.4) / `writePngPages` (300 DPI PNG) / `ReportExporter` / `ReportDialog`（プレビュー・4種プリセット・セクション ON/OFF 並替・用紙向き・テーマ・フッターメモ）実装済み | `src/Core/ReportPdfBackend.h`, `src/Core/ReportPdfMac.mm`, `src/Core/ReportPdfRaster.cpp`, `src/Core/ReportExporter.h`, `src/Core/ReportModel.h`, `src/UI/ReportDialog.cpp`, `tests/ReportModelTests.cpp`, `tests/ReportPdfTests.cpp`, T013〜T016c |

### B. 直近コミット (`80fcd2f`) で実装済みの 11 項目

| 項目 | 実装内容 | 対応 Issue/仕様 | 検証状況 |
|---|---|---|---|
| **1+2 デュアル出力** | `AudioEngine::setOutputDual12()`, `TopBar` に「1+2 同時」選択肢追加 | 仕様 3.1, 3.3.4 | ✅ `tests/AudioTests.cpp:512` (`Audio.DualOutput12RoutesBothChannelsAndFormatsLabel`) |
| **セッションリセット** | `SweepSession::clearResult()`, `TransferFunctionTab::clearDisplayedData()`, `SetupPage` にリセットボタン | 仕様 6.2, 設計書 §3.1 | ✅ 実装済み (`MainComponent.cpp:1969-2005`, `SetupPage.cpp:83-87`) |
| **2秒スプラッシュ** | `SplashWindow::minimumMs = 2000`, フェードアウト前に `onReveal` コールバックでメインウィンドウ表示 | 設計書 §起動体験 | ✅ 実装済み (`src/UI/SplashWindow.h:20, 34-100`) |
| **デバイスホットプラグ** | `TopBar` に「再スキャン」ボタン、デバイスリスト世代管理で自動検知 | 設計書 §2.2 | ✅ 実装済み (`TopBar.cpp:63-70, 92-95`, `AudioEngine.cpp:1216-1333`) |
| **GainFinder UI** | `GainFinderMeter` 新規作成、Yamaha TF 風のゾーン表示・メッセージ、目標SPL/本番想定SPL入力 | 仕様 3.6, 設計書 §3.1 | ✅ 実装済み (`src/UI/GainFinderMeter.h`, `src/UI/RtaSplTab.cpp:724-775`) |
| **デバイス別 SPL 校正** | `SplCalibrationStore` 新規作成、入力デバイス名ごとに独立保存・読込・マイグレーション | 仕様 3.4, 監査 §2.3 | ✅ `tests/AudioTests.cpp:544` (`Audio.SplCalibrationStorePersistsPerInputDevice`) |
| **ピンクノイズコヒーレンス修正** | `MultiTimeWindow` のコヒーレンス計算改善、残響環境で高コヒーレンス維持、ノイズで低下 | 監査関連, 設計書 | ✅ `tests/MultiTimeWindowTests.cpp:176` (`MultiTimeWindow.ReverberantRoomKeepsHighCoherenceWhileNoiseLowersIt`) |
| **RT 解析修正** | `SweepAnalysis` で二重ピーク直接音でもブロードバンド RT 安定、中程度 SNR で Lundeby 尾部処理が打ち切りバイアス低減 | 監査関連, 仕様 3.3 | ✅ `tests/SweepAnalysisTests.cpp:298, 331` (`DoublePeakDirectSoundKeepsBroadbandRtStable`, `ModerateSnrLundebyTailReducesTruncationBias`) |
| **クロックドリフト改善** | ゼロドリフト時のジッターで誤発火しない、遅延エンゲージでも基準時刻 0 への外挿でオフセット飛ばない | 監査関連 | ✅ `tests/ClockDriftTests.cpp:236, 256` (`ZeroDriftWithRoomJitterDoesNotFalseTrigger`, `LateEngageDoesNotExtrapolateAcrossIdleMinutes`) |
| **ゲイン設定後の過不足警告** | `StatusStrip` に 1.2秒 EMA + ヒステリシス + 1.5秒持続判定でちらつき防止の警告表示 | 仕様 3.6, 設計書 | ✅ 実装済み (`src/UI/StatusStrip.cpp:77-164`) |
| **u8 プレフィックス統一** | SPL 校正ボタン等の UTF-8 文字列リテラルに `u8` 付与 | 規約 | ✅ 実装済み |

### C. Wave 4 (`T020`〜`T025`) で実装・解消済みの項目（2026-12-03）

| 元 ID | 項目 | 実装・解消内容 | 根拠コード / テスト / 報告書 |
|---|---|---|---|
| **M-3 / P0-4** | LimitTest 実行中の通常終了で一時天井が永続化される | `AudioEngine` に一時天井 API（`setTemporaryOutputCeilingDb` / `clearTemporaryOutputCeilingDb` / `hasTemporaryOutputCeiling`）を追加し、`LimitTestTab` はテスト中だけ一時天井を使う。`MainComponent::~MainComponent()` で `engine.saveSettings()` の前に `limitTab.restoreForShutdown()` を呼び、終了時の復元順を保証 | `src/Audio/AudioEngine.h`, `src/UI/LimitTestTab.cpp`, `src/MainComponent.cpp`, T020 / T025 |
| **C-2 / P0-4** | `outputCeilingDb < 0` 時の動的クレスト余裕不足 | `AudioEngine::maxSafeNoiseLevelDbForCeiling()` を追加し、`BottomBar` のレベルスライダ上限と自動化の開始時検証が天井に追従。`AudioTests` に回帰テスト追加 | `src/Audio/AudioEngine.h`, `src/UI/BottomBar.cpp`, `tests/AudioTests.cpp`, T020 |
| **C-3 / P0-1** | 自動化サーバの残余ガード不足 | `noise{start}`（`levelDb` 省略時）・`sweep{start}` 開始前の出力レベル検証、レートリミット（既定 60 req/s）、読み取り専用トークン（`EEA_AUTOMATION_RO_TOKEN`）、`automation.token` の 0600 ファイル化、`EasyEQAssistant.xml` の平文 `automationToken` 廃止を実装 | `src/MainComponent.cpp`, `src/Automation/AutomationServer.cpp`, `tests/AutomationServerTests.cpp`, T023 / T025 |
| **H-1** | 内部参照で OS 申告レイテンシを差し引いて空間伝播時間が負・過小になる | `DelayService::decomposeDelay()` にループバック有無・内部/外部参照の分解ロジックを集約し、ループバック無効の内部参照では OS 申告値を差し引かず `osLatencyUncertain` を立てる。UI も距離を断定しない表示へ変更 | `src/Core/DelayService.h`, `src/UI/DelayIrTab.cpp`, `tests/DelayEstimatorTests.cpp`, T021 |
| **H-2** | 生位相表示でループバック・マイク補正が残る | `UiState::showUncorrectedRawPhase` と `mergeMagnitudeWithRawPhase()` を追加し、位相だけを完全な生位相（遅延・ループバック・マイク補正を全バイパス）へ差し替え。macOS メニューバー「表示」から切り替え・設定保存にも対応 | `src/UI/UiContext.h`, `src/UI/TransferFunctionTab.cpp`, `src/MainComponent.cpp`, `tests/TransferFunctionTests.cpp`, T022 / T025 |
| **H-4** | ループバック検証の閾値が厳しすぎる | `DelayService::validateLoopbackFrame()` を 200 Hz〜5 kHz・コヒーレンス ≥ 0.90 が 80% 以上・振幅レンジ ≤ 12 dB（±6 dB）へ緩和 | `src/Core/DelayService.h`, `src/UI/DelayIrTab.cpp`, `tests/DelayEstimatorTests.cpp`, T021 |
| **M-1** | `audioDeviceError()` 停止時に発振中表示が残る | `consumeDeviceError()` / `checkInputHealth()` で停止デバイス時に `noiseState` を idle へ戻すよう修正 | `src/Audio/AudioEngine.cpp`, `src/UI/BottomBar.cpp`, `tests/AudioTests.cpp`, T020 |
| **M-2** | 起動後に OS 設定でマイク許可を付与しても再オープンしない | `lastMicStatus` / `lastMicPermissionCheckMs` を保持し、拒否状態から 2 秒間隔で `eeq::mic::getStatus()` を確認。許可へ変化したらログ出力し `engine.reopenDevices()` と SPL 校正再適用を行う | `src/MainComponent.h`, `src/MainComponent.cpp`, T025 |
| **M-4** | 発振開始直後のフェードイン中に Ref 無音警告が誤発火 | `refSilentTicks` 継続カウンタを追加し、内部参照＋励起可聴時は約 0.6 秒（18 tick）継続したときだけ警告 | `src/UI/TransferFunctionTab.cpp`, `tests/TransferFunctionTests.cpp`, T022 |
| **H-3 (残点)** | `estimateBumpShape()` が重みなし残差を参照 | `weight == 0` の帯域では `points[i].error` を 0 に統一し、コヒーレンスゲートと整合 | `src/DSP/EQProposer.cpp`, `tests/EQProposerTests.cpp`, T022 |
| **P1-3** | 遅延測定・適用の状態更新が分散 | `DelayService`（`applyDelaySamples` / `applyDelayMs` / `clearDelay` / `markPhaseMeasured`）を新設し、`DelayIrTab`・Automation（`delay` / `delayDetect`）・セッションリセットを同サービス経由へ統一 | `src/Core/DelayService.h`, `src/UI/DelayIrTab.cpp`, `src/MainComponent.cpp`, T021 / T025 |
| **P1-5** | 距離妥当性チェック・ズレ警告が埋没 | `distanceCheckLabel` / `manualWarnLabel` の文字サイズ・色・太字を強調し、ループバック無効時は距離を断定しない文言へ変更。ディレイタワーに距離を併記 | `src/UI/DelayIrTab.cpp`, `src/UI/Strings.h`, T021 |
| **P1-6** | UI 構成方針（5 ステップ vs 3 画面）が未確定 | 設計仕様書を現行の「作業の流れ 1〜5＋道具ドロワー＋右インスペクタ」実装へ整合させ、方針を確定 | `docs/DESIGN_PA_REDESIGN_2026-12.md`, T024 |

---

## 妥当性評価サマリー

### 評価基準
- ✅ **必須**: 安全性・仕様準拠・現場実用性の観点から不可欠
- ✅ **高**: 品質・保守性・UX 向上に大きく寄与
- ✅ **中**: あると望ましいが、回避策・暫定運用可能
- ⚠ **要検討 / 要判断**: 仕様と実装の方向性整理または設計決定が必要
- ℹ **仕様通り / 低**: 現行挙動が仕様に整合しており大きな修正不要

### カテゴリ別件数サマリー（現行ファクトチェック後）

| カテゴリ | 総数 | 未解決 | 解決済み | 備考 |
|---|---|---|---|---|
| **不具合: High** (`M-3`, `H-1`, `H-2`, `H-4`) | 4 | 0 | 4 | Wave 4 ですべて解消 |
| **不具合: Medium** (`C-2`, `C-3`, `M-1`, `M-2`, `M-4`) | 5 | 0 | 5 | Wave 4 ですべて解消 |
| **不具合: Low / 仕様通り** (`H-3`) | 1 | 0 | 1 | 残点も Wave 4 で解消 |
| **要望・改善: P0** (`P0-1`, `P0-4`) | 2 | 0 | 2 | Wave 4 で実装 |
| **要望・改善: P1** (`P1-3`, `P1-5`, `P1-6`) | 3 | 0 | 3 | Wave 4 で実装・方針確定 |
| **要望・改善: P2** (`P2-1`, `P2-2/P2-3`, `P2-4`) | 3 | 3 | 0 | 残課題 |
| **要望・改善: P3** (`P3-1`〜`P3-4`) | 4 | 4 | 0 | 残課題 |
| **解決済み累計 (Wave 0〜4 / `80fcd2f`)** | 32 | — | 32 (8 + 11 + 13) | — |

### 総合判定

1. **Critical Path（安全・現場信頼性）**
   - Wave 4 完了により、**P0-4 (`M-3` 破棄順バグ + `C-2` 動的クレスト制限)**、**P0-1 (`C-3` 省略時開始チェック・トークン整理)**、**H-4**、**H-1 / H-2** はすべて解消済み。安全面の未解決項目はない。
2. **統合・完成度向上のために計画的に対応すべき課題**
   - **P2-1 残課題**（Automation `report` の Report v2 移行・`VenueTab` 重複ボタン整理・SPL 履歴連携）と **P2-4**（ターゲット曲線永続化）。
   - **P3-4 残課題**（`StatusStrip` 系統ドロップダウン実装・`DelayIrTab` 重複 CRUD 整理）と **P3-1**（`SetupPage` ループバック導線）。
   - **P3-2 / P3-3** — スナップショット保存・EQ 記録経路のサービス集約。
3. **設計判断**
   - **P1-6** は Wave 4 (`T024`) で「現行の 5 ステップ構成＋右インスペクタ」を正式方針として設計仕様書へ反映済み。

---

## 推奨アクションプラン (優先度順)

### Phase 0: 即時（安全・現場信頼性） — ✅ 完了
- [x] **P0-4 (`M-3`, `C-2`)** 終了時の天井復元順序と `outputCeilingDb < 0` 時の動的クレスト制限（T020 / T025）
- [x] **P0-1 (`C-3`)** Automation 開始時検証・レートリミット・読み取り専用トークン・XML 平文トークン廃止（T023 / T025）
- [x] **H-4** ループバック検証閾値の緩和（T021）

### Phase 1: 短期（測定正確性・レポート/系統統合）
- [x] **H-1** 内部参照遅延分解の OS レイテンシフォールバック見直し（T021）
- [x] **H-2** 生位相表示の補正バイパス（T022 / T025）
- [x] **P1-5** 距離妥当性チェック・10% ズレ警告の視認性強化（T021）
- [ ] **P2-1 (残)** Automation `report` コマンドを `report_v2::exportReport` へ移行、`VenueTab` の重複ボタン/旧実装整理、`buildLiveSplSummary()` の `historyPoints` 連携
- [ ] **P3-4 (残)** `StatusStrip` 系統セレクタのドロップダウン実装と `DelayIrTab` 側重複 CRUD 整理

### Phase 2: 中期（サービス集約・永続化・抜け穴解消）
- [x] **P1-3** `DelayService` 単一エントリポイント化（T021 / T025）
- [x] **M-1 / M-2 / M-4** エラー停止時 `noiseState` 同期、マイク許可後再試行、フェードイン中 Ref 無音警告猶予（T020 / T022 / T025）
- [ ] **P2-4** ターゲット曲線（種別・傾斜・CSV 点・周波数範囲）の `ProjectStore` 保存・復元
- [ ] **P3-1** `SetupPage` からのループバック校正モーダル統合

### Phase 3: 継続・設計整理
- [x] **P1-6** UI 構成（5 ステップ維持）の方針確定（T024）
- [ ] **P3-2, P3-3** スナップショット保存・EQ 案記録経路のサービス統一
- [ ] **P2-2 / P2-3 (任意)** レポートのロゴ差し替え・余白/フォント微調整・HTML テンプレート拡張要否の検討

---

## 付録: 参照ドキュメント・ファイルインデックス

| ドキュメント | パス | 主要セクション |
|---|---|---|
| ゼロトラスト監査レポート | `.orchestra/reports/T003-zero-trust-audit.md` | 全体（2026-12-01 時点） |
| 設計仕様書 | `docs/DESIGN_PA_REDESIGN_2026-12.md` | §1-6 |
| 仕様書 | `Easy EQ assistant 仕様書.md` | §1-7 |
| Wave 0 PA 安全報告書 | `.orchestra/reports/T006-wave0-pa-safety.md` | S-1〜S-5, S-8 |
| Wave 1 報告書 | `.orchestra/reports/T009-wave1-theme-shell-setup.md`, `T010a`, `T010b`, `T011`, `T012b` | UI 刷新・結線 |
| Wave 2 レポート報告書 | `.orchestra/reports/T013-wave2-report-model.md`, `T014`, `T015`, `T016c` | Report v2 PDF/PNG |
| Wave 3 最終検証報告書 | `.orchestra/reports/T018-wave3-e2e-and-ci.md`, `T019-wave3-final-polish-and-verify.md` | E2E, CI |
| Wave 4 安全・サービス統合報告書 | `.orchestra/reports/T020-wave4-safety-ceiling-audio.md`, `T021`, `T022`, `T023`, `T024`, `T025` | PA 安全・DelayService・生位相・Automation・設計確定 |
| Wave 4 最終検証 | `.orchestra/reports/T025-wave4-main-wiring-and-verify.md` | 240 tests / 237 PASS / 3 SKIP、本体ビルド成功 |
| 直近コミット | `git show 80fcd2f` | 1+2 出力, GainFinder, SPL 校正ストア等 |

### 主要ファイル・関心箇所

| ファイル | 関心領域 |
|---|---|
| `src/Audio/AudioEngine.h` / `src/Audio/AudioEngine.cpp` | フェード状態機械 (`L.731-940, 1154-1177`), `outputCeilingDb` / `excitationCrestDb` (`H:L.219-231`, `cpp:L.880-883, 1015-1016, 1591-1603`), `audioDeviceError` (`L.1197-1214`) |
| `src/MainComponent.h` / `src/MainComponent.cpp` | 破棄順 (`h:L.113-138`, `cpp:L.1363-1392`), SideNav (`L.72-84`), インスペクタ (`L.1502-1506`), ショートカット (`L.1422-1472, 1871-1967`), 自動化サーバ (`L.319-396, 696-852, 1205-1248`) |
| `src/UI/SideNav.cpp` | 1〜5 ステップ表示・折りたたみ道具ドロワー (`L.10-99`) |
| `src/UI/StatusStrip.cpp` | 本番モードボタン (`L.28-32`), EMA ゲイン過不足警告 (`L.77-164`), 会場・系統エリア (`L.529-535`) |
| `src/UI/BottomBar.cpp` | 出力レベルスライダ上限 (`L.137`) と `-20 dBFS` 確認 (`L.380-450`) |
| `src/UI/SetupPage.cpp` | チェックリスト評価 (`L.104-335`), 導線 (`MainComponent.cpp:126-137`) |
| `src/UI/TransferFunctionTab.cpp` | `LiveSmoothingWorker` (`L.96-122`), `showRawPhase` (`L.721`), Ref 無音警告 (`L.797-801`), スナップショット保存 (`L.1262-1360`) |
| `src/UI/DelayIrTab.cpp` | ループバック検証 (`L.26-73`), 内部参照遅延分解 (`L.1189-1208`), 系統比較 22pt 表示 (`L.590, 1842-1878, 2080`), 系統 CRUD UI (`L.500-564`) |
| `src/UI/EQTab.cpp` / `src/DSP/EQProposer.cpp` | 連続コヒーレンス重み (`EQTab.cpp:583-598`), PEQ 最適化 (`EQProposer.cpp:188-487`), `recordEq` (`EQTab.cpp:338`) |
| `src/UI/ApplyValues.cpp` | `recordDelay` / `recordPolarity` / `recordEq` (`L.36-65`), `ApplySummaryPanel` (`L.137`), `SystemCard` (`L.280-342`) |
| `src/UI/LimitTestTab.cpp` | デストラクタ/天井復元 (`L.233-290`), ステップ/THD/熱圧縮安全上限 (`L.349-475, 497-504, 558-578`) |
| `src/UI/LiveModeOverlay.cpp` | 本番モード表示・ログ・ウォーターフォール・ロック機能 (`L.123-789`) |
| `src/UI/VenueTab.cpp` / `src/UI/ReportDialog.cpp` | ReportDialog 結線 (`VenueTab.cpp:293-310`), 旧実装残存 (`L.558-673`) |
| `src/Core/ReportModel.h` / `ReportExporter.h` / `ReportPdfBackend.h` | Report v2 モデル・ネイティブ PDF/PNG バックエンド |
| `src/Core/RoomReport.cpp` | 旧 HTML ルームレポート（Automation `report` コマンドから依然使用中） |
| `src/Core/ProjectStore.h` | プロジェクト永続化（ターゲット曲線未保存） |
| `src/Core/SplCalibrationStore.h` | デバイス別 SPL 校正永続化 |
