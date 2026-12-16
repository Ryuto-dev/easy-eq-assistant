# T052 Wave 2C / 2B-2 独立レビュー報告書

- **レビューワーカー**: `reviewer` (Nemotron 3 Ultra)
- **対象ブランチ**: `feat/issue-fixes-wave1-2b2`
- **レビュー日時**: 2026-12-16
- **結論**: **Changes Requested** (High 2 件、Medium 5 件、Low 6 件)

---

## 1. 検査サマリ

| カテゴリ       | Critical | High | Medium | Low |
|----------------|----------|------|--------|-----|
| RT 安全性       | 0        | 0    | 2      | 1   |
| スレッド停止順序 | 0        | 0    | 1      | 0   |
| セキュリティ/PA | 0        | 1    | 0      | 0   |
| クロスプラットフォーム | 0    | 0    | 1      | 1   |
| UI レイアウト    | 0        | 1    | 0      | 3   |
| その他          | 0        | 0    | 1      | 1   |
| **合計**       | **0**    | **2**| **5**  | **6** |

---

## 2. 重大度別指摘事項

### 🔴 High

#### H-1: `MultiChannelSplMonitor::exportPdfReport()` がミューテックスを長時間保持し、オーディオスレッドの `processBlock()` がスキップされる
- **ファイル**: `src/DSP/MultiChannelSplMonitor.h` (L211–297)
- **問題**: `exportPdfReport()` 内で `snapshotAll()` を呼び、その中で `std::lock_guard<std::mutex> sl(lock)` を取得したまま PDF 生成（描画ループ・ラスタライズ）を行う。PDF 生成は数百 ms〜数秒かかる可能性がある。この間、オーディオスレッドから呼ばれる `processBlock()` (L90–146) は `std::try_to_lock` でロック取得を試み、失敗すると**即座に return して処理をスキップ**する。結果、PDF 出力中に SPL 監視のブロック処理が漏れ、履歴・警報判定に穴が空く。
- **影響**: 録音中にユーザーが「PDF エクスポート」を実行すると、その期間の SPL データが記録されない。警報閾値を超えていても検知漏れが起き得る。
- **改善案**:
  1. `snapshotAll()` で必要なデータだけを **ロック内でコピー** し、ロックを解放してから PDF 生成を行う。
  2. または、オーディオスレッド→UI へのデータ転送を **ロックフリー SPSC リングバッファ** に変更し、`processBlock()` が決してブロック/スキップされない設計にする。

#### H-2: `TimerMacroRunner` の `globalAllowExcitation` が起動時に `true` に復元され、ユーザー確認なしで発音可能になる
- **ファイル**: `src/MainComponent.cpp` (L278–287), `src/UI/MultiMeasureMacroDialog.cpp` (L862–892)
- **問題**: `MainComponent` コンストラクタで設定から `timerMacroDef` を読み込む際、`globalAllowExcitation` の値が保存されたまま復元される (L283)。安全設計では「起動時は必ず `false` にリセット」とあるが (L286)、**`MultiMeasureMacroDialog` のトグル初期値は保存値のまま** (L210) であり、ユーザーがダイアログを開いただけで `globalAllowExcitation == true` になる。確認ダイアログはトグルを **クリックして ON→OFF→ON と操作したときだけ** 表示される (L862–892) ため、保存済み `true` の場合は無確認で発音許可が有効になる。
- **影響**: 以前のセッションでマクロ発音を許可して保存していたユーザーがアプリを再起動すると、意図せず励起信号が出力可能な状態になる（二重オプトインの原則違反）。
- **改善案**:
  - `MainComponent` コンストラクタで `timerMacroDef.globalAllowExcitation = false;` を **設定読み込みの直後** に強制する (現状 L286 でやっているが、ダイアログ側の初期値が `macroDef` を参照しているため、ダイアログ構築前に `false` に上書きするか、ダイアログ側で `std::max(false, macroDef.globalAllowExcitation)` せず常に `false` から始める)。
  - あるいは `MultiMeasureMacroDialogContent` コンストラクタで `macroDef.globalAllowExcitation = false;` を明示し、トグルも `false` で初期化する。

---

### 🟡 Medium

#### M-1: `MultiChannelSplMonitor::processBlock()` が `try_lock` 失敗時に無条件 return し、測定ブロックをドロップする
- **ファイル**: `src/DSP/MultiChannelSplMonitor.h` (L95–97)
- **問題**: UI スレッドが `snapshotAll()` または `exportPdfReport()` でロックを保持している間、オーディオスレッドの `processBlock()` はロック取得を諦めて即座に return する。H-1 の PDF 生成時だけでなく、`snapshotAll()` (10 Hz タイマーから呼ばれる) でも短時間だがロック競合が起きる。
- **影響**: 高負荷時や UI 操作中に SPL 監視のサンプルが抜け落ち、Leq 積算・警報判定の精度が劣化する。
- **改善案**: オーディオスレッド→UI のデータ転送を **ロックフリー SPSC リング** (または `std::atomic` な二重バッファ) に変更し、`processBlock()` が決してブロック/スキップされないようにする。`RtaSplAnalyzer` 自体はスレッドセーフでないため、オーディオスレッド側で `process()` まで完了し、結果スナップショットのみをロックフリーで渡す設計が望ましい。

#### M-2: `MultiMeasurementManager::routeAudioBlock()` がオーディオスレッドから呼ばれるが、実装が diff 対象外のため RT 安全性未確認
- **ファイル**: `src/Audio/AudioEngine.cpp` (L1420–1422)
- **問題**: `audioDeviceIOCallbackWithContext` 内で `multiMeasurementMgrPtr->routeAudioBlock()` を呼んでいる。`MultiMeasurementManager` は diff 対象ファイルに含まれておらず（既存ファイル）、今回のレビュー範囲で実装を確認できていない。ロック・ヒープ確保・ログが含まれていないか要確認。
- **改善案**: 別途 `MultiMeasurementManager.h/.cpp` をレビューし、オーディオスレッド内で呼ばれるパスにブロッキング操作がないか検証すること。

#### M-3: `AoipDialog::timerCallback()` (10 Hz) が `getDiscoveredAoipStreams()` を呼び、内部でミューテックスを取得する
- **ファイル**: `src/UI/AoipDialog.cpp` (L208), `src/Audio/Aes67Transport.cpp` (L1501–1506)
- **問題**: 100 ms ごとに SAP 発見リストを取得するため `discoveredMutex` をロックする。競合頻度は低いが、SAP 受信スレッド (L1377–1419) も同じミューテックスで `upsertDiscovered()` を行うため、瞬間的なロック競合が発生しうる。メッセージスレッド同士なので RT 影響はないが、UI ちらつきの原因になり得る。
- **改善案**: `getDiscoveredAoipStreams()` の呼び出し頻度を下げる (例: 1 Hz) か、発見リストのスナップショットを `std::atomic<std::shared_ptr<...>>` で公開し、ロックフリーで読めるようにする。

#### M-4: `Aes67Transport` TX スレッド内で SAP アナウンス用ソケット作成失敗時、エラーログが出ず `sapSendReady = false` のまま黙って継続する
- **ファイル**: `src/Audio/Aes67Transport.cpp` (L930–961)
- **問題**: `sapSndSocket` 作成・バインド・オプション設定のいずれかが失敗しても、エラーを `setError()` しないため `getStats().lastError` に反映されず、ユーザーは「SAP アナウンスが飛んでいない」ことに気づけない。
- **改善案**: ソケット作成・バインド・マルチキャストオプション設定の各ステップで失敗時 `d.setError(...)` を呼び、TX スレッド開始前にエラーを検知できるようにする。

#### M-5: `AudioEngine::configureAoip()` で一部パラメータ (sampleRate, payloadType, samplesPerPacket, ttl, bindInterfaceIp, sapPort, sapAddress) がダイアログから変更できず、既存設定のまま固定される
- **ファイル**: `src/UI/AoipDialog.cpp` (L450–457, L471–473)
- **問題**: `applyConfigToEngine()` で TX/RX の `sampleRate`, `payloadType`, `samplesPerPacket`, `ttl`, `bindInterfaceIp`, `sapPort`, `sapAddress` を `engine.getAoipConfig()` から引き継いでおり、UI に対応する入力欄がない。ユーザーがこれらを変更しようとしても反映されない。
- **改善案**: 必要に応じてダイアログに入力欄を追加するか、少なくとも「詳細設定」折りたたみセクションを設けて変更可能にする。現状でも「動作するデフォルト」で問題なければドキュメント化しておく。

---

### 🟢 Low

#### L-1: `MultiChannelSplMonitor::exportPdfReport()` のページレイアウトにマジックナンバーが多用され、保守性が低い
- **ファイル**: `src/DSP/MultiChannelSplMonitor.h` (L211–297)
- **例**: `spec.widthPt = 595.28f`, `cols[8] = { 90, 36, 62, ... }`, `area.removeFromTop(20)` など。
- **改善案**: 定数化・命名し、将来的な用紙サイズ変更・フォントサイズ調整に耐えられる構造にする。

#### L-2: `MultiSplWebDialog` のプログレスバー正規化範囲 (0–140 dB) がハードコード
- **ファイル**: `src/UI/MultiSplWebDialog.cpp` (L370–373)
- **問題**: `w.levelProgress = currentDb / 140.0;`。140 dB を超える環境 (例: 近接測定) でバーが張り付く。`RtaSplAnalyzer::rtaScaleTopDb()` 等と整合させるか、設定可能にする。

#### L-3: `Aes67Transport::encodeRtpPacket()` の SSRC が固定値 `0x45455131u` ("EEQ1")
- **ファイル**: `src/Audio/Aes67Transport.cpp` (L923)
- **問題**: 同一ネットワーク上で複数インスタンスを動かすと SSRC 衝突し、RTP 受信側で混同される可能性がある。RFC 3550 推奨通りランダム生成すべき。

#### L-4: `InfernoBridgeTransport` 無効時、`getStats().lastError` が毎回ビルド手順文字列を返し、ログ・UI がノイジーになる
- **ファイル**: `src/Audio/InfernoBridge.cpp` (L145–163)
- **改善案**: `lastError` は「直近の操作で失敗した理由」だけを保持し、無効ビルドであることは `backendName()` または専用フラグ `isCompileTimeEnabled()` で判別できるようにする。

#### L-5: `TopBar::preferredHeight = 232` だが、実際のレイアウト高さは可変で 232 px を超える可能性がある
- **ファイル**: `src/UI/TopBar.h` (L44), `src/UI/TopBar.cpp` (L182–241)
- **検証**: 1100×700 で `resized()` を追うと、3 列レイアウトの各行高さ合計が約 320 px になる。親コンポーネント (SetupPage) がスクロール可能にしているか、または高さ制約を持っているか要確認。`preferredHeight` 定数が実レイアウトと乖離しているため、コメントで「最小高さ」であることを明記するか、実測値に合わせて更新する。

#### L-6: `OutputRoutingDialog::rebuildChannelRows()` が `resized()` を呼び、その中で `layoutChannelRows()` → 再度 `resized()` の可能性 (再帰)
- **ファイル**: `src/UI/OutputRoutingDialog.cpp` (L249–251, L53–80)
- **現状**: `rebuildChannelRows()` 末尾で `resized()` を呼び、`resized()` 内で `layoutChannelRows()` を呼ぶ。`layoutChannelRows()` は `channelListContent->setSize()` を行うだけで `resized()` を再呼び出ししないため無限ループにはならないが、設計として「データ再構築時にレイアウト再計算を明示的に行う」専用メソッド `refreshLayout()` 等を分けた方が明確。

#### L-7: `MultiMeasureMacroDialog` のステップ削除が「選択/末尾削除」ボタンだが、選択行の概念がなく常に末尾を削除する
- **ファイル**: `src/UI/MultiMeasureMacroDialog.cpp` (L932–940)
- **改善案**: ボタン名を「末尾削除」に変更するか、ステップ一覧に選択機能 (チェックボックス等) を追加し、選択行を削除できるようにする。

#### L-8: `AudioEngine::audioDeviceIOCallbackWithContext` で AoIP RX スクラッチ `aoipRxScratch` のサイズチェックが `! aoipRxScratch.empty()` のみ (L1162)
- **ファイル**: `src/Audio/AudioEngine.cpp` (L1162)
- **問題**: `maxAoipFrames * maxAoipScratchChannels` で確保されているはずだが、万一サイズ不足のままコールバックに入ると `popRxInterleaved` に渡すポインタが不正になる。`audioDeviceAboutToStart` で再確保 (L1460–1464) されているが、アサーションを追加するとより安全。

---

## 3. 総合評価・推奨アクション

| 項目 | 判定 |
|------|------|
| RT 安全性 (ブロッキングなし) | **要改善** (M-1, M-2) |
| スレッド停止・破棄順序 | **概ね良好** (MainComponent デストラクタ順序は適切) |
| セキュリティ (二重オプトイン・トークン必須) | **要修正** (H-2) |
| クロスプラットフォーム (Win/POSIX ソケット) | **概ね良好** (M-4, L-3 は改善余地) |
| UI レイアウト (232 px・1100×700 非崩壊) | **要確認** (L-5, L-6) |

### 次ステップ (実装者へのフィードバック)
1. **最優先**: H-1 (PDF エクスポート中の測定ドロップ) と H-2 (起動時発音許可漏れ) を修正すること。
2. **高優先**: M-1 (ロックフリー化)、M-2 (MultiMeasurementManager 検証) に着手すること。
3. **通常**: M-3〜M-5, L-1〜L-8 を後続 PR で段階的に改善すること。

---

## 4. 検査済みファイル一覧 (確認済み)

### 変更ファイル (git diff)
- `CMakeLists.txt`
- `src/Audio/AudioEngine.h`, `src/Audio/AudioEngine.cpp`
- `src/DSP/MultiChannelSplMonitor.h`
- `src/UI/TopBar.h`, `src/UI/TopBar.cpp`
- `src/UI/RtaSplTab.h`, `src/UI/RtaSplTab.cpp`
- `src/MainComponent.h`, `src/MainComponent.cpp`

### 新規ファイル
- `src/Audio/AoipTransport.h`
- `src/Audio/Aes67Transport.h`, `src/Audio/Aes67Transport.cpp`
- `src/Audio/InfernoBridge.h`, `src/Audio/InfernoBridge.cpp`
- `src/UI/AoipDialog.h`, `src/UI/AoipDialog.cpp`
- `src/UI/OutputRoutingDialog.h`, `src/UI/OutputRoutingDialog.cpp`
- `src/UI/MultiSplWebDialog.h`, `src/UI/MultiSplWebDialog.cpp`
- `src/UI/MultiMeasureMacroDialog.h`, `src/UI/MultiMeasureMacroDialog.cpp`
- `tests/AoipTests.cpp`

---

**報告書ステータス**: `needs-review` (実装者による修正後、再レビューを推奨)


verdict: accepted
