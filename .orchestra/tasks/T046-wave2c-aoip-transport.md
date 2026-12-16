# タスク指示書: T046-wave2c-aoip-transport

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` より、明確なファイル分割を伴う 4〜5 ファイルの新規実装で高品質・低手戻りのため選定。枠枯渇時は `run_worker.py` で自動フォールバック）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#188` / `#189`（Wave 2C §4.1–4.3）

## 1. 目的と完了条件
- 目的:
  Dante Virtual Soundcard (DVS) を必須としない純 C++20 の AES67 双方向ネットワーク音声トランスポートと、任意有効化 (`EEQ_ENABLE_INFERNO`) の `teodly/inferno` ブリッジ抽象を実装する。
- 完了条件:
  - [ ] `src/Audio/AoipTransport.h` を新規作成し、`namespace eeq::audio` に以下を定義する:
    - `enum class AoipSampleFormat { pcm24Be, pcm16Be };`
    - `struct AoipStreamInfo`（`id`, `name`, `multicastAddress = "239.69.10.1"`, `ptpClockId`, `sdpRaw`, `port = 5004`, `sampleRate = 48000`, `numChannels = 2`, `payloadType = 98`, `samplesPerPacket = 48`, `format = AoipSampleFormat::pcm24Be`, `lastSeenMs = 0`）
    - `struct AoipTxConfig`（`enabled = false`, `streamName = "EasyEQ-Ref"`, `multicastAddress = "239.69.10.1"`, `bindInterfaceIp`, `port = 5004`, `sampleRate = 48000`, `numChannels = 2`, `payloadType = 98`, `samplesPerPacket = 48`, `ttl = 32`, `format = AoipSampleFormat::pcm24Be`, `sapAnnounceEnabled = true`, `sapPort = 9875`, `sapAddress = "239.255.255.255"`）
    - `struct AoipRxConfig`（`enabled = false`, `multicastAddress = "239.69.10.2"`, `bindInterfaceIp`, `port = 5004`, `sampleRate = 48000`, `numChannels = 2`, `payloadType = 98`, `format = AoipSampleFormat::pcm24Be`, `loopChannelIndex = 0`, `measChannelIndex = 1`, `useForRef = true`, `useForMeas = true`, `jitterBufferMs = 8`）
    - `struct AoipStats`（`txPacketsSent = 0`, `rxPacketsReceived = 0`, `rxPacketsLost = 0`, `rxOutOfOrder = 0`, `rxUnderruns = 0`, `rxOverruns = 0`, `jitterFillSamples = 0`, `txRunning = false`, `rxRunning = false`, `sapListening = false`, `lastError`）
    - `class AoipTransport`:
      - `virtual ~AoipTransport() = default;`
      - `virtual juce::String backendName() const = 0;`
      - `virtual bool startTx (const AoipTxConfig& config) = 0;`
      - `virtual void stopTx() = 0;`
      - `virtual bool startRx (const AoipRxConfig& config) = 0;`
      - `virtual void stopRx() = 0;`
      - `virtual bool startSapDiscovery (const juce::String& bindInterfaceIp = {}, const juce::String& sapAddress = "239.255.255.255", int sapPort = 9875) = 0;`
      - `virtual void stopSapDiscovery() = 0;`
      - `virtual int pushTxInterleaved (const float* interleavedSamples, int numFrames) noexcept = 0;`（ロックフリー・アロケーションフリー）
      - `virtual int popRxInterleaved (float* interleavedOut, int numFrames) noexcept = 0;`（ロックフリー・アロケーションフリー）
      - `virtual std::vector<AoipStreamInfo> getDiscoveredStreams() const = 0;`
      - `virtual AoipStats getStats() const = 0;`
  - [ ] `src/Audio/Aes67Transport.h` & `src/Audio/Aes67Transport.cpp` を新規作成する:
    - ワイヤープロトコル静的ヘルパ（ソケット不要で単体テスト可能）:
      - `buildSdp (const AoipTxConfig& cfg, const juce::String& originIp = "127.0.0.1", const juce::String& ptpClockId = "00-00-00-FF-FE-00-00-00")` と `parseSdp (const juce::String& sdp, AoipStreamInfo& out)`（`v=0`, `o=...`, `s=...`, `c=IN IP4 <addr>/<ttl>`, `m=audio <port> RTP/AVP <pt>`, `a=rtpmap:<pt> L24|L16/<sr>/<ch>`, `a=ptime:...`, `a=clock-domain:PTPv2 0`, `a=ts-refclk:ptp=IEEE1588-2008:...`, `a=mediaclk:direct=0` に対応）
      - `buildSapPacket (const juce::String& sdp, const juce::String& originIp, std::uint16_t msgIdHash, bool deletion = false)` と `parseSapPacket (const std::uint8_t* data, size_t len, juce::String& sdpOut, bool& isDeletionOut, std::uint16_t* msgIdHashOut = nullptr)`（RFC 2974、ペイロード型 `"application/sdp\0"`、ヘッダ最小 8 バイト + IPv4 4 バイト）
      - `encodeRtpPacket (std::uint8_t payloadType, std::uint16_t seq, std::uint32_t timestamp, std::uint32_t ssrc, AoipSampleFormat format, const float* interleaved, int numFrames, int numChannels, std::vector<std::uint8_t>& outPacket)` と `decodeRtpPacket (const std::uint8_t* data, size_t len, AoipSampleFormat format, int expectedChannels, std::uint8_t& payloadTypeOut, std::uint16_t& seqOut, std::uint32_t& timestampOut, std::vector<float>& interleavedOut)`（RFC 3550 12 バイト固定ヘッダ＋ビッグエンディアン L24 符号付き24bit / L16 符号付き16bit PCM、`[-1.0, 1.0]` クリッピング保護）
    - ロックフリー SPSC リングバッファ `SpscFloatRing`（2 の冪乗サイズ 65536 floats、`std::atomic<size_t>` head/tail + `memory_order_acquire`/`release`）
    - クロスプラットフォーム UDP ソケット実装:
      - Windows (`_WIN32`): `<winsock2.h>`, `<ws2tcpip.h>` を必ず他の全ヘッダより先頭で include し、RAII `WsaSession` で `WSAStartup`/`WSACleanup` 管理
      - POSIX: `<sys/socket.h>`, `<arpa/inet.h>`, `<netinet/in.h>`, `<poll.h>`, `<unistd.h>`
      - 先頭オクテットが `224..239` の場合のみマルチキャスト (`IP_ADD_MEMBERSHIP`, `IP_MULTICAST_TTL`, `IP_MULTICAST_LOOP`) を有効化し、ユニキャスト (`127.0.0.1` 等) は同一コードパスでマルチキャスト呼び出しをスキップして動作させる
      - RX / SAP ソケットには `SO_REUSEADDR`（および定義されていれば `SO_REUSEPORT`）を設定する
      - `poll()` / `select()` タイムアウト `<= 20 ms` により、`stopTx` / `stopRx` / `stopSapDiscovery` / デストラクタが `< 50 ms` で確実に停止・`join()` する
      - `jitterBufferMs` は `0..60` ms にクランプする。`jitterBufferMs == 0` のときは蓄積を待たず即座に `popRxInterleaved` で取り出せるようにし、それ以外は指定ミリ秒相当のサンプルが溜まったら再生開始する（蓄積完了フラグ・`rxUnderruns` / `rxOverruns` / `rxPacketsLost` / `rxOutOfOrder` / `jitterFillSamples` を正確に記録）
      - TX スレッドは `samplesPerPacket / sampleRate` 間隔で `txRing` からフレームを読み出して RTP パケット送信し、`sapAnnounceEnabled` 時は定期的に SAP アナウンス（停止時は削除パケット）を送信する
  - [ ] `src/Audio/InfernoBridge.h` & `src/Audio/InfernoBridge.cpp` を新規作成する:
    - `InfernoBridgeTransport final : public AoipTransport`
    - `static bool isCompileTimeEnabled() noexcept;`（`#if EEQ_ENABLE_INFERNO` で true/false）
    - `static juce::String buildInstructions();`（`-DEEQ_ENABLE_INFERNO=ON` と `teodly/inferno` ブリッジ手順を返す）
    - `EEQ_ENABLE_INFERNO == 0` のとき `startTx`/`startRx`/`startSapDiscovery` は `false` を返し、`getStats().lastError` に導入案内を設定する
    - `EEQ_ENABLE_INFERNO != 0` のとき内部の `Aes67Transport` へ委譲し、ローカル Inferno ブリッジ向けエンドポイントで動作する
  - [ ] `.orchestra/reports/T046-wave2c-aoip-transport.md` に作業報告書を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Audio/AoipTransport.h`
  - `src/Audio/Aes67Transport.h`
  - `src/Audio/Aes67Transport.cpp`
  - `src/Audio/InfernoBridge.h`
  - `src/Audio/InfernoBridge.cpp`
  - `.orchestra/reports/T046-wave2c-aoip-transport.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`AudioEngine.*`、`CMakeLists.txt`、`tests/*`、`src/UI/*` は別タスクが担当するため触らない）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Core/JuceModules.h`
  - `src/DSP/SampleRingBuffer.h`
- 制約:
  - **このタスク内では `cmake` / `make` / `ninja` によるビルドやテストを実行しないこと**（他タスク完了後に司令塔が一括ビルド・検証する）。
  - `pushTxInterleaved` と `popRxInterleaved` はオーディオスレッドから呼ばれるため、`std::mutex` やヒープ確保（`new`, `std::vector` リサイズ、文字列生成等）を絶対に使わないこと。
  - 非 ASCII 文字列には C++20 `u8"..."` または ASCII を使用し、既存コメント規約に沿うこと。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T046-wave2c-aoip-transport.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T046-wave2c-aoip-transport.md` を作成して終了すること。
