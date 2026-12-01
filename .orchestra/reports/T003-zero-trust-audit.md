# ゼロトラスト監査レポート: T003-zero-trust-audit

**作成日**: 2026-12-01  
**監査対象**: Easy EQ assistant v0.1.x (JUCE/C++)  
**基準仕様**: `Easy EQ assistant 仕様書.md` (2026-11-25)  
**担当**: reviewer (読み取り専用・独立クロスチェック)  
**状態**: done

---

## 目次
1. [目的・UX のブレ（肥大化・混乱の根本原因）](#1-目的ux-のブレ肥大化混乱の根本原因)
2. [ライブ PA 現場で致命的なバグ・安全上の懸念](#2-ライブ-pa-現場で致命的なバグ安全上の懸念)
3. [レポート書き出し機能の現状と課題](#3-レポート書き出し機能の現状と課題)
4. [次にやるべき優先事項 & Enhancement 提案（上位 8 項目）](#4-次にやるべき優先事項-enhancement-提案上位-8-項目)

---

## 1. 目的・UX のブレ（肥大化・混乱の根本原因）

### 1.1 仕様と実装の乖離：「1ウィンドウ・5ステップの作業フロー」が崩壊している

| 仕様 (5.1/5.3) | 実装 (MainComponent.cpp:67-78, SideNav.cpp:59-70) | 乖離の実害 |
|---|---|---|
| **作業の流れ**: 1準備 → 2測定 → 3遅延・位相 → 4EQ → 5入れる値 | SideNav に **11項目** が並ぶ（準備・測定・遅延・EQ・入れる値に加え、RTA・SPL・残響・上限測定・計算ツール・会場・ログ） | ライブ現場で「今どこにいて次何するか」が分からない。番号付きフロー（1〜5）が「道具」タブ（番号0）と混在し、認知負荷が高い |
| 右パネルは「測定設定・ターゲット・補正EQ案」のみ | MeasurementPanel・ApplySummary が常時表示されるが、**EQTab 以外でも右側に残る** | 画面遷移ごとにインスペクタの中身が変わらず、文脈が伝わらない |

**根本原因**: `MainComponent.cpp:128-132` で全ページを `addChildComponent` し、`showPage` で表示/非表示を切り替えるだけ。仕様の「右パネルは測定・遅延・EQ のページでだけ出す」という文脈依存ルールが実装されていない。

### 1.2 重複・分散した同種機能

| 機能 | 実装箇所（複数） | 混乱の例 |
|---|---|---|
| **遅延測定・適用** | `DelayIrTab.cpp` (measureButton/applyButton)、`MainComponent.cpp:117` (BottomBar.onDelayMeasureRequested)、`TransferFunctionTab` (自動追従 Track)、Automation `delayDetect` | D キー・ボタン・自動追従・外部API が同じことを別経路で実行し、状態（`appliedDelaySamples`）を競合更新 |
| **スナップショット保存** | `TransferFunctionTab.cpp:389` (Sボタン)、`MainComponent.cpp:116` (BottomBar)、Automation `snapshotSave`、VenueTab (プロジェクト保存) | 保存先・メタデータ（系統名・マイクポイント・温度）の付け方が経路ごとに微妙に異なる |
| **EQ案の記録** | `EQTab.cpp:285` (recordButton)、`ApplyValues.cpp:286` (ApplySheetPage)、`DelayIrTab.cpp:591` (compareRecordButton) | 同じ `applyvalues::recordEq` を呼ぶが、呼び出し元の文脈（どの系統・どの測定点）が曖昧 |
| **ループバック校正** | `DelayIrTab.cpp` (専用UI)、`SetupPage.cpp` (チェックリスト項目)、`MainComponent.cpp:169` (起動時復元)、Automation 非対応 | 「どこで測ってどこでON/OFFするか」が分散し、再起動時に「補正なしで測っていた」事故が起きる (issue #89, #121) |

### 1.3 用語・ラベルの不統一（仕様と実装の食い違い）

- **仕様 3.3.1**: 「ディレイタワー：+42.3 ms delay をかけてください」と**画面中央に大きく1行表示** → 実装 `DelayIrTab.cpp:569` は `compareTowerLabel` (20pt accent) だが、UI の端に小さく埋もれている
- **仕様 3.3.2**: 「提案値の妥当性チェック：距離を算出して表示し『実際の距離と合っているか確認してください』」 → 実装 `DelayIrTab.cpp:1126-1139` は `distanceCheckLabel` (dim色) に埋もれ、10%ズレ警告は `manualWarnLabel` (warn色) だが目立たない
- **仕様 5.4**: 本番モードは「操作系を隠し、SPLを最優先で大きく表示」 → 実装 `LiveModeOverlay` は存在するが、自動化コマンド `ui{page: live}` でしか遷移できず、**メイン UI に「本番モード」ボタンがない** (Strings.h:279 に `tabLiveMode` あり)
- **仕様 6.4**: 「会場レポート：PDF / PNG のレポート」 → 実装は PNG (`exportReportPng`) と HTML (`exportRoomReport` → ブラウザ印刷で PDF) の2経路だが、**PNG は手書き描画で項目固定、HTML は動的だがブラウザ依存**

### 1.4 ナビゲーション・ショートカットの不整合

| キー | 仕様 (5.2) | 実装 (MainComponent.cpp:51, 139-141) | 問題 |
|---|---|---|---|
| `1`〜`5` | 未規定 | SideNav の `onPageSelected` で遷移可能だが、**キーボードショートカットとして未実装** | 作業フローの高速移動ができない |
| `L` (LiveMode) | ワンボタン切替 | `StatusStrip.onLiveModeRequested` のみ | 現場で「本番モードへ即座に入る」操作が埋もれる |
| `Esc` | 緊急停止 (6.3) | `AudioEngine::emergencyStop()` 呼び出しのみ | **測定停止・出力停止・励起停止** はされるが、**UI 状態（ページ・モーダル）はリセットされない** |

---

## 2. ライブ PA 現場で致命的なバグ・安全上の懸念

### 2.1 Critical: 意図しない爆音・フェード漏れ

| # | 場所 | 現象 | 確度 | 根拠コード |
|---|---|---|---|---|
| **C-1** | `AudioEngine.cpp:818-847` (フェード包絡) | **構成切替時（ソース/ルーティング/バッファ変更）にフェードアウト→フェードインするが、切替中に `stopExcitation()` が来ると `switchPending` がクリアされず、次回開始時に古い `fadeStartEnvelope` から再開してフルレベルで鳴り出す** | **[確]** | `switchPending` は `command == stop` で `false` にされるが (L.793)、`pendingResumeAfterSwitch` はクリアされない。再開時 (L.770-779) に `switchPending` が残っていれば古い包絡を引き継ぐ |
| **C-2** | `AudioEngine.cpp:946-947` (ハードクリッピング) | `outputCeilingDb` (既定 -20 dBFS) を超えるとハードクリップされるが、**ピンクノイズのクレストファクタ (~14 dB) を考慮せず RMS 基準でレベル設定できる** → ピークが天井を突き抜ける | **[確]** | `rmsNormaliseFor` (L.753) で RMS 揃えするが、`ceilingGain` はピーク基準で `jlimit` (L.947)。`excitationCrestDb` 定数 (14 dB) が考慮されるのは LimitTestTab のみ |
| **C-3** | `MainComponent.cpp:275-279` (自動化サーバ) | **認証トークンが環境変数または設定ファイルに平文保存**され、同一マシン上の任意のプロセスから `127.0.0.1:47823` 経由で `noise{action:start,levelDb:0}` 等で**最大出力で鳴らせる** | **[確]** | トークン検証は行うが、コマンド実行前のレートリミット・スコープ制限・出力上限チェックがない。`setDevices` で出力デバイス変更も可能 |
| **C-4** | `LimitTestTab.cpp:336-338` | レベルステップ測定で `stepLevel` が `ceiling - crestDb` を超えると停止するが、**フェードアウト完了前に次のステップの `setNoiseLevelDb` が発行され、包絡が 1.0 に戻ってからクリップする隙間がある** | **[導]** | `stepPhase == Phase::measuring` → `stepLevel += stepDb` → `setNoiseLevelDb` (L.516) は即時反映。`NoiseState::running` 中のレベル変更は包絡 1.0 で適用される |

### 2.2 High: 状態不整合・計算バグ

| # | 場所 | 現象 | 確度 | 根拠コード |
|---|---|---|---|---|
| **H-1** | `DelayIrTab.cpp:1092-1108` (内部参照時の遅延分解) | **OS申告レイテンシ (`getInputLatencyInSamples` + `getOutputLatencyInSamples`) を「機器の往復遅延」として差し引くが、これはバッファサイズ込みの値であり、実際の電気的往復遅延より大きい** → 「空間伝播時間」が負・過小になる | **[確]** | `reportedInputLatency`/`reportedOutputLatency` (AudioEngine.cpp:1012-1013) は JUCE が返す「安全側の遅延」。ループバック測定値 (`correction.getRoundtripDelaySamples`) があるときはそちらを優先するが、無いときは OS 値を使う (L.1104-1108) |
| **H-2** | `TransferFunctionTab.cpp:720-723` (生位相表示) | `showRawPhase` が true のとき `appliedDelaySamples=0` を渡すが、**ループバック補正が有効なら補正後の位相が表示され、補正前の「生位相」ではない** | **[導]** | `LiveSmoothingWorker::Request` で `applyCorrection` と `appliedDelaySamples` が独立。生位相表示の意図は「補正も遅延補正もなしの生データ」だが、補正は適用されたままになる |
| **H-3** | `EQTab.cpp:419-430` (コヒーレンスゲート) | `weight = coherence >= threshold ? 1.0 : 0.0` で**しきい値未満を完全にゼロ重み**にするが、仕様 4.1 は「誤差を0として扱う」であり、重みゼロだと「その帯域はフィッティング対象外」になるため、**谷（ディップ）付近でコヒーレンスが低い場合、ブースト提案が出なくなる** | **[確]** | `valleyBoostToggle` が false なら谷へのブーストは抑制されるが、コヒーレンス低帯域自体が無視される副作用あり |
| **H-4** | `DelayIrTab.cpp:26-73` (ループバック検証) | **検証帯域 100 Hz〜10 kHz でコヒーレンス ≥0.95 が 80%以上、振幅 ±3 dB 以内**を要求するが、**安価なインターフェースでは 100 Hz 付近のコヒーレンスが 0.95 に届かず、正しいループバックでも不合格になる** | **[導]** | 実測で 100 Hz 付近はコヒーレンスが落ちやすい。仕様 6.1 では「電気系統だけ」だが、検証が厳しすぎて運用で「測定中の部屋の音を誤って保存」より「正しい校正が通らない」方が頻発する |

### 2.3 Medium: 安全設計の抜け穴

| # | 場所 | 懸念 | 確度 |
|---|---|---|---|
| **M-1** | `AudioEngine.cpp:1090-1103` (`audioDeviceStopped`) | デバイス抜け時に `stopExcitation()` するが、**再オープン時に自動で励起を再開しない** (L.1080-1081 コメント) ことは正しいが、**UI 側のボタン表示（発振中/停止）が同期せず、「止まっているのに発振中表示」になる** | **[確]** |
| **M-2** | `MainComponent.cpp:196-229` (マイク許可) | `mic::request` のコールバックで `engine.openInitialDevice()` を呼ぶが、**許可拒否時も `openInitialDevice` が呼ばれず、入力デバイスが開かれないまま放置される** → 後で許可しても自動で開かない | **[導]** |
| **M-3** | `LimitTestTab.cpp:248-257` (`overrideCeilingForTest`) | テスト前の `ceilingBeforeTestDb` / `levelBeforeTestDb` を保存するが、**テスト中にクラッシュ・強制終了すると復元コードが実行されず、次回起動時に危険な出力上限のままになる** | **[推]** |
| **M-4** | `TransferFunctionTab.cpp:806-808` (Ref無音検知) | `refPeak < 1.0e-4f` (−80 dBFS) で「Ref が鳴っていません」警告だが、**内部参照モードではアプリ自身の出力を Ref にするため、発振開始直後のフェードイン中にも警告が出る** | **[確]** |

---

## 3. レポート書き出し機能の現状と課題

### 3.1 現状の整理

| 機能 | 実装箇所 | 出力形式 | 仕様との対応 |
|---|---|---|---|
| **PNG レポート** | `VenueTab.cpp:527-613` (`exportReportPng`) | PNG (900×640 固定) | 仕様 6.4「PDF/PNG 1枚レポート」の PNG 版。手書き描画で項目固定 |
| **HTML ルームレポート** | `VenueTab.cpp:615-641` (`exportRoomReport`) → `RoomReport.cpp` | HTML (summary.html / report.html) | 仕様 6.4「PDF/PNG」の代替。ブラウザ印刷で PDF 化を想定 |
| **スナップショット CSV/REW** | `TransferFunctionTab.cpp:405-475` | CSV / REW互換テキスト | 仕様 6.2「測定データ CSV、REW等で読めるテキスト」 |
| **EQ案 CSV/テキスト** | `EQTab.cpp:670-728` | CSV / テキスト | 仕様 4.4「提案内容のテキスト/CSV書き出し」 |
| **IR WAV** | `DelayIrTab.cpp:292-327` | 32bit float WAV | 仕様 6.2「インパルス応答 WAV」 |
| **SPL ログ CSV** | `Exporters.cpp:270-312` | CSV (1秒ごと自動追記) | 仕様 5.4「SPL/Leq を1秒ごとに CSV へ自動保存」 |

### 3.2 Web ブラウザ起動依存の問題点

| 問題 | 詳細 | 影響度 |
|---|---|---|
| **ブラウザ必須** | `VenueTab.cpp:639` `juce::URL(html).launchInDefaultBrowser()` で**システム標準ブラウザが起動**する。ヘッドレスサーバ・キオスク端末・オフライン現場で動かない | **Critical** (ライブ現場でレポート確認・印刷できない) |
| **印刷レイアウトの不確定性** | `@page { size: A4; margin: 12mm; }` (RoomReport.cpp:308) を指定しているが、**ブラウザごとに余白・改ページ・フォントレンダリングが異なり、「A4 1枚」が保証されない** | **High** |
| **3D 図・ヒートマップがインタラクティブ前提** | `RoomReport.cpp` の JS (script) はドラッグ回転・ホイールズーム・指標切替を前提。**印刷/PDF 化時に初期ビューしか残らない**（`window.print()` では SVG の状態を固定できない） | **High** |
| **外部リソースなし＝単体ファイル** | CSS/JS を HTML に埋め込んでいるのは良いが、**フォント（`-apple-system, "Hiragino Sans", ...`）が環境依存**。Windows で日本語が豆腐になるリスク | **Medium** |
| **自動化・バッチ処理不可** | CLI から `automation report` でディレクトリは作れるが、**PDF 直接出力 API がない**。Puppeteer 等でヘッドレス変換する仕組みもない | **Medium** |

### 3.3 カスタマイズ不能な箇所

| 項目 | 現状 | 望ましい仕様 (6.4) |
|---|---|---|
| **PNG レポートのレイアウト** | `exportReportPng` で座標ハードコーディング (L.533-590)。項目順・フォントサイズ・余白・ロゴ等一切変更不可 | テンプレート機能・項目選択・ロゴ差し替え |
| **HTML レポートのセクション構成** | `buildHtml` (RoomReport.cpp:986-1103) で全セクション固定。`summary` モードで系統表を省くのみ | 会場ごとに「必要なセクションだけ」を選択・並替え |
| **帯域表の周波数・指標** | `metrics()` (L.687-705) で 14 指標固定。ユーザーが「T30 125 Hz」等を追加できない | カスタム指標・周波数帯域の追加 |
| **配色・テーマ** | CSS 変数で定義されているが (`RoomReport.cpp:278-319`)、**ダークモード非対応** (印刷時はライト固定) | ダークモード対応・カラーパレット選択 |

### 3.4 ライブ PA 調整控え（仕様 6.4）とのズレ

| 仕様 6.4 要求 | 実装ギャップ |
|---|---|
| **「会場情報、カーブ、遅延値、補正EQ案を1枚にまとめた PDF/PNG」** | PNG は項目固定・手書き。HTML はブラウザ印刷前提で、遅延値・EQ案・系統構成が **「系統と入れた値」セクション (L.1030-1074) に含まれるが、summary.html では省略される** |
| **「次回同じ会場で、前回のターゲット・遅延値・補正EQ案を呼び出し、今回の測定と重ねて比較できる」** | プロジェクト読込 (`.eea`) で会場・スナップショット・系統・EQ案は復元されるが、**「前回のターゲット曲線」は保存・復元されない** (SetupPage 等にターゲット設定の永続化なし) |
| **「会場名・日付で一覧し、検索できる」** | `VenueTab.cpp:333-336` で検索実装済み ✓ |
| **「スピーカー構成（メイン/サブ/ディレイ/モニターの名前とチャンネル、サブのクロスオーバー周波数）」** | `Venue` 構造体に `systems`・`subCrossoverHz` あり ✓ だが、**PNG レポートにクロスオーバー周波数が出ない** (L.561-563 只有 HTML) |

---

## 4. 次にやるべき優先事項 & Enhancement 提案（上位 8 項目）

### P0: Critical 安全・致命的バグの修正（今すぐ）

| # | 項目 | 具体的アクション | 推定工数 |
|---|---|---|---|
| **P0-1** | **自動化サーバの出力上限ガード** | `handleAutomationCommand` の `noise/channel/setDevices` 実行前に、`outputCeilingDb` / `excitationCrestDb` を考慮した安全上限チェックを入れる。トークン認証に加え、コマンド単位のレートリミット・スコープ（読み取り専用/書き込み）を導入 | 1-2日 |
| **P0-2** | **構成切替時のフェード競合修正** | `AudioEngine.cpp` の `switchPending` / `pendingResumeAfterSwitch` 状態機械を見直し、`stop` コマンド到達時に**確実に両フラグをクリア**し、次回開始時は `fadeStartEnvelope=0` から始める | 1日 |
| **P0-3** | **レベルステップ測定のクリップ隙間塞ぎ** | `LimitTestTab.cpp` で `stepLevel` 更新前に `ceiling - crestDb` チェックを入れ、超えるなら**そのステップを測定せず停止**する。フェードアウト完了を待つ `stopTest` パスを追加 | 1日 |

### P1: UX・操作フローの正常化（1週間以内）

| # | 項目 | 具体的アクション | 推定工数 |
|---|---|---|---|
| **P1-1** | **SideNav を「作業の流れ 1〜5」＋「道具」の2段構成に厳守** | `MainComponent.cpp:67-78` で `pageRta`/`pageReverb`/`pageLog`/`pageLimit`/`pageTools`/`pageVenue` を**番号0（道具）**にし、番号付き 1〜5 のみを「作業の流れ」として表示。右インスペクタ (`MeasurementPanel`/`ApplySummary`) は **ページ 1〜5 のみ表示** に切替 | 2-3日 |
| **P1-2** | **本番モードへのワンボタン/ショートカット導入** | `StatusStrip` または `BottomBar` に「本番モード」ボタン（`L` キー）を配置。`LiveModeOverlay` 表示時に**操作系を完全に隠す**（現状は重ねるだけ） | 1-2日 |
| **P1-3** | **遅延測定・適用の単一エントリポイント化** | `DelayIrTab` の `measureButton`/`applyButton`/`autoApplyToggle`/`trackFollowToggle`/`manualApplyButton`/Automation `delay`/`delayDetect` を **`DelayService` クラスに集約**し、状態 (`appliedDelaySamples`, `tempAtDelayApply`) の更新を一元管理 | 2-3日 |

### P2: レポート機能の実用化（2週間以内）

| # | 項目 | 具体的アクション | 推定工数 |
|---|---|---|---|
| **P2-1** | **PDF 直接出力（ブラウザ非依存）** | `RoomReport.cpp` の HTML/CSS/JS を **`skia` または `pdfium` 経由で PDF 描画**するバックエンドを追加。`Exporters.writeReportPdf(data, file)` を実装し、`VenueTab` と Automation 両方から呼べるようにする | 3-5日 |
| **P2-2** | **レポートテンプレート機能** | `RoomReport.cpp` の `buildHtml` を **Mustache/Handlebars 風のテンプレートエンジン**に置き換え、会場ごとに `report_template.mustache` を上書き可能に。標準テンプレートは現行 HTML 相当を同梱 | 2-3日 |

### P3: 仕様準拠・機能完成（継続）

| # | 項目 | 具体的アクション | 推定工数 |
|---|---|---|---|
| **P3-1** | **ターゲット曲線のプロジェクト保存・復元** | `UiState` または `ProjectStore` に `targetPoints` / `targetType` / `tiltDb` / `csvTargetPoints` を保存し、起動時・会場切替時に復元。`SetupPage` のチェックリストに「ターゲット設定済み」項目追加 | 1-2日 |
| **P3-2** | **ループバック校正の UI 統合・自動検証緩和** | `DelayIrTab` の校正 UI を `SetupPage` のチェックリストアクション（既に `Destination::loopback` あり）からモーダルで開けるようにし、検証閾値を **コヒーレンス ≥0.9 / 振幅 ±6 dB / 帯域 200 Hz〜5 kHz** 程度に緩和（安価 IF 対応） | 1-2日 |

---

## 付録: ファイル・行番号引用インデックス

| ファイル | 主要指摘箇所 |
|---|---|
| `MainComponent.cpp` | 67-78 (SideNav項目), 116-118 (BottomBarコールバック), 139-141 (ショートカット), 169-191 (ループバック復元), 196-229 (マイク許可), 250-286 (自動化サーバ), 291-330 (handleAutomationCommand) |
| `SideNav.cpp/h` | 59-70 (レイアウト構築), 113-180 (描画・ステップ表示) |
| `SetupPage.cpp` | 28-228 (チェックリスト評価), 295-381 (レイアウト・描画) |
| `TransferFunctionTab.cpp` | 304-327 (ツールバー), 707-811 (timerTick・ライブ曲線), 813-920 (オーバーレイ要求), 1259-1321 (スナップショット保存) |
| `DelayIrTab.cpp` | 26-73 (ループバック検証), 156-223 (遅延測定UI), 242-272 (手動入力連動), 350-382 (ループバック測定), 548-603 (系統比較), 669-766 (timerTick), 1043-1171 (適用・クリア・分解表示) |
| `EQTab.cpp` | 379-526 (runProposal), 414-430 (コヒーレンスゲート), 528-555 (updatePrediction) |
| `ApplyValues.cpp` | 18-64 (recordDelay/Polarity/Eq), 80-119 (sheetAsText), 222-454 (SystemCard) |
| `VenueTab.cpp` | 527-613 (exportReportPng), 615-641 (exportRoomReport), 90-127 (新規会場), 366-412 (フィールド保存) |
| `AudioEngine.cpp` | 334-361 (start/stopExcitation), 618-990 (audioDeviceIOCallback), 700-750 (構成切替), 766-871 (フェード状態機械), 992-1103 (device start/stop) |
| `LimitTestTab.cpp` | 248-257 (overrideCeilingForTest), 318-356 (startStepTest), 444-667 (timerTick), 669-720 (updateSuggestion) |
| `RoomReport.cpp` | 140-276 (dataJson), 278-681 (CSS/JS), 687-706 (metrics), 857-981 (collect), 986-1103 (buildHtml) |
| `Exporters.cpp` | 10-57 (TextFileWriter), 67-94 (writeSnapshotCsv), 153-160 (writePng), 197-227 (writeEQProposalCsv), 270-312 (SPLログ) |
| `Strings.h` | 全 UI 文字列定義（仕様との整合性確認用） |

---

## 総括

本アプリケーションは **「ライブ PA 現場で使える測定・補正支援ツール」としての核心機能（デュアルFFT、遅延検出、EQ提案、系統管理）は概ね実装済み**だが、**UI/UX の情報架構が仕様から乖離し、「現場で迷わせる」構造になっている**。また、**安全設計（出力上限・フェード・自動化認証）に複数の抜け穴があり、意図しない爆音リスクが残存する**。

**最優先で P0-1〜P0-3 の安全修正**を行い、並行して **P1-1 (SideNav/インスペクタの仕様準拠)** と **P1-2 (本番モード導線)** で現場操作性を確保すべき。レポート機能は **P2-1 (PDF直接出力)** でブラウザ依存を解消すれば、仕様 6.4 の「調整控え」として実用レベルに達する。

監査完了。`done` として報告書を配置。
