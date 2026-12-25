#pragma once

#include <cstdint>
#include <vector>

#include "Core/JuceModules.h"

namespace eeq::audio
{

// AES67 (RTP + SAP) / Inferno ブリッジで共通のネットワーク音声トランスポート抽象。
// オーディオスレッドからは pushTxInterleaved / popRxInterleaved のみを呼ぶ。
// どちらもロックフリー・アロケーションフリーでなければならない。

enum class AoipMode
{
    nativeDante,          // ネイティブ Dante（teodly/inferno 互換プロトコル）
    nativeDanteWithAes67, // ネイティブ Dante + AES67 互換モード（48 kHz）
    aes67Only             // AES67 単体モード（48 kHz）
};

enum class AoipSampleFormat
{
    pcm24Be, // L24 (24-bit big-endian signed PCM)
    pcm16Be  // L16 (16-bit big-endian signed PCM)
};

struct AoipStreamInfo
{
    juce::String id;
    juce::String name;
    juce::String multicastAddress = "239.69.10.1";
    juce::String ptpClockId;
    juce::String sdpRaw;
    int port = 5004;
    int sampleRate = 48000;
    int numChannels = 2;
    int payloadType = 98;
    int samplesPerPacket = 48;
    AoipSampleFormat format = AoipSampleFormat::pcm24Be;
    juce::int64 lastSeenMs = 0;
};

struct AoipTxConfig
{
    bool enabled = false;
    juce::String streamName = "EasyEQ-Ref";
    juce::String multicastAddress = "239.69.10.1";
    juce::String bindInterfaceIp;
    int port = 5004;
    int sampleRate = 48000;
    int numChannels = 2;
    int payloadType = 98;
    int samplesPerPacket = 48;
    int ttl = 32;
    AoipSampleFormat format = AoipSampleFormat::pcm24Be;
    bool sapAnnounceEnabled = true;
    int sapPort = 9875;
    juce::String sapAddress = "239.255.255.255";
};

struct AoipRxConfig
{
    bool enabled = false;
    juce::String multicastAddress = "239.69.10.2";
    juce::String bindInterfaceIp;
    int port = 5004;
    int sampleRate = 48000;
    int numChannels = 2;
    int payloadType = 98;
    AoipSampleFormat format = AoipSampleFormat::pcm24Be;
    int loopChannelIndex = 0;
    int measChannelIndex = 1;
    bool useForRef = true;
    bool useForMeas = true;
    int jitterBufferMs = 8;
};

struct AoipStats
{
    std::uint64_t txPacketsSent = 0;
    std::uint64_t txUnderruns = 0;
    std::uint64_t rxPacketsReceived = 0;
    std::uint64_t rxPacketsLost = 0;
    std::uint64_t rxOutOfOrder = 0;
    std::uint64_t rxUnderruns = 0;
    std::uint64_t rxOverruns = 0;
    int jitterFillSamples = 0;
    bool txRunning = false;
    bool rxRunning = false;
    bool sapListening = false;
    bool ptpLocked = false;
    int ptpVersion = 0;
    std::int32_t ptpFreqOffsetPpb = 0;
    juce::String ptpMasterId;
    juce::String lastError;
};

class AoipTransport
{
public:
    virtual ~AoipTransport() = default;

    virtual juce::String backendName() const = 0;

    virtual bool startTx (const AoipTxConfig& config) = 0;
    virtual void stopTx() = 0;

    virtual bool startRx (const AoipRxConfig& config) = 0;
    virtual void stopRx() = 0;

    virtual bool startSapDiscovery (const juce::String& bindInterfaceIp = {},
                                    const juce::String& sapAddress = "239.255.255.255",
                                    int sapPort = 9875) = 0;
    virtual void stopSapDiscovery() = 0;

    /** オーディオスレッドから呼ぶ。インターリーブ float を TX リングへ入れ、受け付けたフレーム数を返す。
        ロックフリー・アロケーションフリー。 */
    virtual int pushTxInterleaved (const float* interleavedSamples, int numFrames) noexcept = 0;

    /** オーディオスレッドから呼ぶ。RX リングからインターリーブ float を取り出し、取り出せたフレーム数を返す。
        ロックフリー・アロケーションフリー。 */
    virtual int popRxInterleaved (float* interleavedOut, int numFrames) noexcept = 0;

    virtual std::vector<AoipStreamInfo> getDiscoveredStreams() const = 0;
    virtual AoipStats getStats() const = 0;
};

} // namespace eeq::audio
