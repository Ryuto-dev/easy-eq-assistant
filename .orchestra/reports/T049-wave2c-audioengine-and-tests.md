# 完了報告書: T049-wave2c-audioengine-and-tests

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  - `AudioEngine` に AoIP/AES67 の設定・送受信統合 API、RT 安全なオーディオコールバック処理（TX スクラッチ送信・RX の Ref/Meas 上書きとメーター更新）、`stopAoip()`／デストラクタでの安全停止、Wave 2B-2 のロックフリー連携フックを追加した。
  - `CMakeLists.txt` に `EEQ_ENABLE_INFERNO` オプション、Windows `ws2_32` リンク、Wave 2C/2B-2 の新規ソースファイルを追加した。
  - `tests/AoipTests.cpp` に実機・LAN 不要の決定論的な 5 単体テスト（SDP/SAP/RTP/ループバック統合/Inferno 既定無効）を新規作成した。
- 変更したファイル:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `CMakeLists.txt`
  - `tests/AoipTests.cpp`（新規）
  - `.orchestra/reports/T049-wave2c-audioengine-and-tests.md`（新規）

### 実装メモ
- `AudioEngine.h` では `AoipTransport.h` を include し、`MultiChannelSplMonitor` / `MultiMeasurementManager` は前方宣言のみ（`.cpp` で include）とした。
- `aoipTxScratch` / `aoipRxScratch` はコンストラクタと `audioDeviceAboutToStart` で `4096 * 8` floats を事前確保し、`audioDeviceIOCallbackWithContext` 内ではヒープ確保・ロック・ログを行わない。
- `aoipActiveTransport` は TX/RX/SAP のいずれかが有効な設定のときだけ設定し、`isAoipActive()` はそのポインタの有無で判定する（全無効の設定適用後は false）。
- `configureAoip` / `stopAoip` / `setAoipTransportForTesting` はいずれも先に `aoipActiveTransport.store(nullptr, release)` してから `stopTx` / `stopRx` / `stopSapDiscovery` を呼ぶ。ch 数は内部スクラッチ容量に合わせて 1..8 に正規化する。
- 指示書にあった `multiMgr->pushSamples(...)` は現行 `MultiMeasurementManager` に存在しないため、実 API である `multiMgr->routeAudioBlock (inputChannelData, numInputChannels, streamCount > 0 ? refStream.data() : nullptr, streamCount)` を呼び出すようにした。
- `tests/AoipTests.cpp` のループバックテストは、空き UDP ポートを `juce::DatagramSocket` で動的に取得し、`127.0.0.1`・`jitterBufferMs = 0`・`sapAnnounceEnabled = false`・`sapDiscoveryEnabled = false` で TX→RX→`refMeter`/`measMeter` 非ゼロ到達と `stopAoip()` 後の `txRunning`/`rxRunning == false` を検証する。

## 2. 実行したテスト・確認コマンドと結果抜粋
```text
（指示書 §3 の制約により、このタスク内では cmake / make / ninja によるビルド・テストは実行していません。
  司令塔による一括ビルド・検証待ちです。）
```

## 3. 未解決事項・司令塔への判断依頼
- `MultiMeasurementManager::pushSamples` というメソッドは存在しなかったため、同等の役割を持つ既存 API `routeAudioBlock` を呼び出す実装にしています（指示書のメソッド名との差異のみ。挙動は Ref/Meas 分配＋リング書き込みで意図どおりです）。
- `configureAoip` の TX/RX `numChannels` は内部スクラッチ（4096×8 floats）に合わせて 1..8 にクランプしています（UI 側も 1..8 に制限済み）。
- `isAoipActive()` は TX/RX/SAP のいずれかが有効な設定が成功したときだけ true を返します（全部無効の設定を適用した場合は false）。仕様上「トランスポート生成済みなら true」を期待する場合は調整します。


verdict: accepted
