# タスク指示書: T047-wave2b2-ui-dialogs-part1

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、ビルド無しで 4 ファイルの UI モジュールを一括生成するタスクを高精度・高速に完遂できるため選定）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#188` / `#189` §4.5（`AoipDialog`）、`#181` Part 3 / `#77`（`OutputRoutingDialog`）

## 1. 目的と完了条件
- 目的:
  1. Dante / AES67 送受信設定および SAP ストリーム検出・統計確認ダイアログ（`AoipDialog`）を新規実装する。
  2. 出力チャンネル別の有効切替・トリム（`-24..+6 dB`）・別名・ルーティングプリセット保存/読込ダイアログ（`OutputRoutingDialog`）を新規実装する。
- 完了条件:
  - [ ] `src/UI/AoipDialog.h` & `src/UI/AoipDialog.cpp` を新規作成し、`namespace eeq::ui` に `AoipDialogContent`（`public juce::Component, private juce::Timer`）を実装する:
    - 前提 API（別タスクで `AoipTransport.h` / `AudioEngine.h` に追加される正確なシグネチャ — これをそのまま呼ぶこと）:
      - `enum class eeq::audio::AoipSampleFormat { pcm24Be, pcm16Be };`
      - `struct eeq::audio::AoipStreamInfo { juce::String id, name, multicastAddress, ptpClockId, sdpRaw; int port, sampleRate, numChannels, payloadType, samplesPerPacket; AoipSampleFormat format; juce::int64 lastSeenMs; };`
      - `struct eeq::audio::AoipTxConfig { bool enabled; juce::String streamName, multicastAddress, bindInterfaceIp; int port, sampleRate, numChannels, payloadType, samplesPerPacket, ttl; AoipSampleFormat format; bool sapAnnounceEnabled; int sapPort; juce::String sapAddress; };`
      - `struct eeq::audio::AoipRxConfig { bool enabled; juce::String multicastAddress, bindInterfaceIp; int port, sampleRate, numChannels, payloadType; AoipSampleFormat format; int loopChannelIndex, measChannelIndex; bool useForRef, useForMeas; int jitterBufferMs; };`
      - `struct eeq::audio::AoipStats { std::uint64_t txPacketsSent, rxPacketsReceived, rxPacketsLost, rxOutOfOrder, rxUnderruns, rxOverruns; int jitterFillSamples; bool txRunning, rxRunning, sapListening; juce::String lastError; };`
      - `struct eeq::audio::AudioEngine::AoipRoutingConfig { AoipTxConfig tx; AoipRxConfig rx; bool sapDiscoveryEnabled = false; };`
      - `bool AudioEngine::configureAoip (const AoipRoutingConfig& config, juce::String& errorOut);`
      - `void AudioEngine::stopAoip();`
      - `AudioEngine::AoipRoutingConfig AudioEngine::getAoipConfig() const;`
      - `AoipStats AudioEngine::getAoipStats() const;`
      - `std::vector<AoipStreamInfo> AudioEngine::getDiscoveredAoipStreams() const;`
      - `bool AudioEngine::isAoipActive() const noexcept;`
      - `juce::String AudioEngine::getAoipBackendName() const;`
    - UI 要素:
      - TX 設定: 有効トグル、ストリーム名、マルチキャスト IP、ポート、フォーマット (`L24` / `L16`)、ch 数 (`1..8`)、SAP アナウンストグル
      - RX 設定: 有効トグル、マルチキャスト IP、ポート、Loop ch (`ch 1..8`, 0-based `0..7`)、Meas ch (`ch 1..8`, 0-based `0..7`)、`Ref に使用` トグル、`Meas に使用` トグル、Jitter ms (`0..60`)
      - SAP 検出: SAP 有効トグル、検出ストリーム一覧 ComboBox、`RX に反映` ボタン（選択ストリームの IP / port / format / numChannels を RX 欄へ反映）
      - リアルタイム統計表示（10 Hz `timerCallback` で更新）: バックエンド名、TX 送信パケット数、RX 受信/ロス/アンダーラン/オーバーラン、ジッター充填、`lastError`
      - アクション: `適用` ボタン（`configureAoip` を呼び失敗時はエラー表示）、`停止` ボタン（`stopAoip`）
      - `static void show (juce::Component* parent, eeq::audio::AudioEngine& engine);`（`juce::DialogWindow::LaunchOptions` で非モーダル表示、幅約 640×560）
  - [ ] `src/UI/OutputRoutingDialog.h` & `src/UI/OutputRoutingDialog.cpp` を新規作成し、`namespace eeq::ui` に `OutputRoutingDialogContent` を実装する:
    - 使用する `AudioEngine` 既存 API（`src/Audio/AudioEngine.h` で確認済み）:
      - `getOpenedOutputChannels (juce::Array<int>& indicesOut, juce::StringArray& namesOut)`
      - `setOutputRoutingMask (std::uint64_t)` / `getOutputRoutingMask()`
      - `setOutputChannelTrimDb (int ch, float trimDb)` / `getOutputChannelTrimDb (int ch)`
      - `setOutputChannelName (int ch, const juce::String&)` / `getOutputChannelName (int ch)`
      - `AudioEngine::OutputRoutingPreset`（`name`, `routingMask`, `trimDb`, `channelNames`, `toVar()`, `fromVar()`）
      - `applyOutputRoutingPreset (const OutputRoutingPreset&)`
      - `AudioEngine::maxOutputTrimChannels` (64)
    - UI 要素:
      - スクロール可能リスト（`juce::Viewport`、`juce::jmax (8, openedIndices.size())` ch 分、上限 64ch）: 各行に有効トグル（`routingMask` ビット）、CH ラベル、別名エディタ（`setOutputChannelName`）、トリムスライダー（`-24.0..+6.0 dB`, 0.1 dB 刻み、`setOutputChannelTrimDb`）
      - プリセットバー: プリセット選択 ComboBox、名前エディタ、`保存`、`読込`（`applyOutputRoutingPreset` 後に全行 UI 更新）、`削除`、`トリム初期化 (0 dB)` ボタン
      - プリセットは `juce::PropertiesFile*` のキー `"outputRoutingPresetsJson"` に JSON 配列として保存・読込する（`juce::JSON::toString` / `juce::JSON::parse`）
      - `static void show (juce::Component* parent, eeq::audio::AudioEngine& engine, juce::PropertiesFile* settings);`
  - [ ] `.orchestra/reports/T047-wave2b2-ui-dialogs-part1.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/AoipDialog.h`
  - `src/UI/AoipDialog.cpp`
  - `src/UI/OutputRoutingDialog.h`
  - `src/UI/OutputRoutingDialog.cpp`
  - `.orchestra/reports/T047-wave2b2-ui-dialogs-part1.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Audio/AudioEngine.h`（特に L134-260 の `OutputRoutingPreset` とチャンネル別トリム API）
  - `src/UI/Theme.h`, `src/UI/Buttons.h`, `src/UI/ReportDialog.h`
- 制約:
  - **このタスク内では `cmake` / `make` / `ninja` を実行しないこと**。
  - `AoipDialog.cpp` は `AudioEngine.h` と `AoipTransport.h` をインクルードする形にする（`AoipTransport.h` は別タスク `T046` が並行作成中）。
  - 日本語文字列には必ず C++20 `u8"..."` を使用し、`juce::String (u8"...")` で構築すること。
  - JUCE 8 API に準拠すること（例: `juce::Font (juce::FontOptions (...))`、`juce::DialogWindow::LaunchOptions` の `content.setOwned(...)` と `launchAsync()`）。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T047-wave2b2-ui-dialogs-part1.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T047-wave2b2-ui-dialogs-part1.md` を作成して終了すること。
