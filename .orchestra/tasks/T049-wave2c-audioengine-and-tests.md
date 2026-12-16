# タスク指示書: T049-wave2c-audioengine-and-tests

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` より、`AudioEngine` / `CMakeLists.txt` / テストファイルの統合実装で範囲遵守と自己修復力が高いため選定。枠切れ・タイムアウト時は自動フォールバック）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#188` / `#189`（Wave 2C §4.4, §4.6 ＋ Wave 2B-2 RT フック）

## 1. 目的と完了条件
- 目的:
  1. `AudioEngine` に Wave 2C（`AoipTransport` / `Aes67Transport`）の送受信統合 API・オーディオスレッド処理と、Wave 2B-2（`MultiChannelSplMonitor` / `MultiMeasurementManager`）のロックフリー連携フックを追加する。
  2. `CMakeLists.txt` に Wave 2C / Wave 2B-2 新規ファイル・`EEQ_ENABLE_INFERNO` オプション・Windows `ws2_32` リンクを追加する。
  3. `tests/AoipTests.cpp` に決定論的な 5 単体テストを実装する。
- 完了条件:
  - [ ] `src/Audio/AudioEngine.h` & `src/Audio/AudioEngine.cpp`:
    - `#include "AoipTransport.h"`, `#include "Aes67Transport.h"`, `#include "../DSP/MultiChannelSplMonitor.h"`, `#include "../DSP/MultiMeasurementManager.h"` を追加（ヘッダを軽く保つため `.h` では必要最小限を include / 前方宣言でも可）。
    - `struct AoipRoutingConfig { AoipTxConfig tx; AoipRxConfig rx; bool sapDiscoveryEnabled = false; };` を `AudioEngine` の public に定義する。
    - public API を追加:
      - `bool configureAoip (const AoipRoutingConfig& config, juce::String& errorOut);`
      - `void stopAoip();`
      - `[[nodiscard]] AoipRoutingConfig getAoipConfig() const;`
      - `[[nodiscard]] AoipStats getAoipStats() const;`
      - `[[nodiscard]] std::vector<AoipStreamInfo> getDiscoveredAoipStreams() const;`
      - `[[nodiscard]] bool isAoipActive() const noexcept;`
      - `[[nodiscard]] juce::String getAoipBackendName() const;`
      - `void setAoipTransportForTesting (std::unique_ptr<AoipTransport> customTransport);`
      - `void setMultiChannelSplMonitor (eeq::dsp::MultiChannelSplMonitor* monitor) noexcept;`
      - `void setMultiMeasurementManager (eeq::dsp::MultiMeasurementManager* manager) noexcept;`
    - RT 安全な状態管理:
      - コンストラクタと `audioDeviceAboutToStart` で `aoipTxScratch` / `aoipRxScratch` を事前確保（例: `4096 * 8` floats）し、`audioDeviceIOCallbackWithContext` 内ではヒープ確保・ロック・ログを行わないこと。
      - `std::unique_ptr<AoipTransport> aoipTransport;`（未設定時は `Aes67Transport` を生成）、`std::atomic<AoipTransport*> aoipActiveTransport { nullptr };`、TX/RX 有効フラグと ch インデックス・ch 数を atomic で共有し、`stopAoip()` や `configureAoip()` での再設定・破棄時はまず `aoipActiveTransport.store(nullptr, release)` してから `stopTx`/`stopRx`/`stopSapDiscovery` を呼ぶこと。
    - `audioDeviceIOCallbackWithContext`:
      - `if (auto* aoip = aoipActiveTransport.load (std::memory_order_acquire))`:
        - ループ前: RX 有効なら `rxFrames = aoip->popRxInterleaved (aoipRxScratch.data(), juce::jmin (numSamples, maxAoipFrames))`
        - サンプルループ内:
          - TX 有効なら安全天井クランプ後の `sample` を `aoipTxScratch[i * txCh + c]` (`0 <= c < txCh`) に格納
          - RX 有効かつ `i < rxFrames`: `useForRef` かつ `loopCh < rxCh` なら `refStream[i]` へ上書き（ピーク/RMS 二乗和も積算）；`useForMeas` かつ `measCh < rxCh` なら `measStream[i]` へ上書き（ピーク/RMS 二乗和も積算）
        - ループ後:
          - TX 有効なら `aoip->pushTxInterleaved (aoipTxScratch.data(), txFrames)`
          - RX 有効かつ `rxFrames > 0`: `useForRef` 時は `refMeter.peakLinear` / `refMeter.rmsLinear`、`useForMeas` 時は `measMeter.peakLinear` / `measMeter.rmsLinear` を更新
      - `if (auto* splMon = multiSplMonitorPtr.load (std::memory_order_acquire))`:
        `splMon->processBlock (inputChannelData, numInputChannels, numSamples);`
      - `if (auto* multiMgr = multiMeasurementMgrPtr.load (std::memory_order_acquire))`:
        `multiMgr->pushSamples (inputChannelData, numInputChannels, streamCount > 0 ? refStream.data() : nullptr, streamCount);`
    - `AudioEngine::~AudioEngine()`:
      - `multiSplMonitorPtr.store (nullptr, std::memory_order_release);`
      - `multiMeasurementMgrPtr.store (nullptr, std::memory_order_release);`
      - `stopAoip();`
      を `deviceManager.closeAudioDevice();` より前に実行する。
  - [ ] `CMakeLists.txt`:
    - `option(EEQ_ENABLE_INFERNO "Enable optional teodly/inferno Dante bridge" OFF)` を追加し、`EasyEQAssistant` と `EasyEQTests` 両方の `target_compile_definitions` に `EEQ_ENABLE_INFERNO=$<BOOL:${EEQ_ENABLE_INFERNO}>` を追加する。
    - `elseif(WIN32)` に `ws2_32` を `EasyEQAssistant` と `EasyEQTests` の `target_link_libraries` に追加する。
    - `EasyEQAssistant` へ追加: `src/Audio/AoipTransport.h`, `src/Audio/Aes67Transport.h`, `src/Audio/Aes67Transport.cpp`, `src/Audio/InfernoBridge.h`, `src/Audio/InfernoBridge.cpp`, `src/UI/AoipDialog.h`, `src/UI/AoipDialog.cpp`, `src/UI/OutputRoutingDialog.h`, `src/UI/OutputRoutingDialog.cpp`, `src/UI/MultiSplWebDialog.h`, `src/UI/MultiSplWebDialog.cpp`, `src/UI/MultiMeasureMacroDialog.h`, `src/UI/MultiMeasureMacroDialog.cpp`。
    - `EasyEQTests` へ追加: `src/Audio/Aes67Transport.cpp`, `src/Audio/InfernoBridge.cpp`, `tests/AoipTests.cpp`。
  - [ ] `tests/AoipTests.cpp` を新規作成し、実機・LAN 不要で決定論的に走る 5 テストを実装する:
    1. `TEST(AoipTests, SdpBuildAndParseRoundTrip)`
    2. `TEST(AoipTests, SapPacketEncodeDecode)`（アナウンスと削除フラグ両方）
    3. `TEST(AoipTests, RtpL24AndL16EncodeDecodeAccuracy)`（クリッピング保護含む）
    4. `TEST(AoipTests, UdpLoopbackTxRxAndAudioEngineIntegration)`（`127.0.0.1` のローカル高ポート・`jitterBufferMs = 0`・`sapAnnounceEnabled = false`・`AudioEngineCallbackTestAccess::prepare` & `renderWithInputs` を使って TX→RX→`refMeter`/`measMeter` 非ゼロ到達と `stopAoip()` クリーン停止を検証）
    5. `TEST(AoipTests, InfernoBridgeDefaultDisabledState)`（`isCompileTimeEnabled() == false`, `startTx`/`startRx` が `false` かつ案内付き `lastError`, `buildInstructions()` 非空）
  - [ ] `.orchestra/reports/T049-wave2c-audioengine-and-tests.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Audio/AudioEngine.h`
  - `src/Audio/AudioEngine.cpp`
  - `CMakeLists.txt`
  - `tests/AoipTests.cpp`
  - `.orchestra/reports/T049-wave2c-audioengine-and-tests.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`src/UI/*` や `AoipTransport.h` / `Aes67Transport.*` / `InfernoBridge.*` は触らない）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Audio/AoipTransport.h`, `src/Audio/Aes67Transport.h`, `src/Audio/InfernoBridge.h`
  - `tests/VirtualRig.h`, `tests/Wave2B2Tests.cpp`
- 制約:
  - **このタスク内では `cmake` / `make` / `ninja` によるビルドやテストを実行しないこと**（他タスク完了後に司令塔が一括ビルド・検証する）。
  - 非 ASCII 文字列には C++20 `u8"..."` を使用すること。
  - `AudioEngine.h` で既存の `OutputRoutingPreset` や `#77` / 安全天井 / ウォッチドッグ等の実装を壊さないこと。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T049-wave2c-audioengine-and-tests.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T049-wave2c-audioengine-and-tests.md` を作成して終了すること。
