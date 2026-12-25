#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "Core/JuceModules.h"
#include "AoipTransport.h"

namespace eeq::audio
{

class PtpClock;

// ---- ワイヤープロトコル静的ヘルパ（ソケット不要で単体テスト可能）----

/** AoipTxConfig から AES67 の SDP を組み立てる。
    v=0 / o=... / s=... / c=IN IP4 <addr>/<ttl> / m=audio <port> RTP/AVP <pt> /
    a=rtpmap:<pt> L24|L16/<sr>/<ch> / a=ptime:... /
    a=clock-domain:PTPv2 0 / a=ts-refclk:ptp=IEEE1588-2008:... / a=mediaclk:direct=0
    を出力する。 */
juce::String buildSdp (const AoipTxConfig& cfg,
                       const juce::String& originIp = "127.0.0.1",
                       const juce::String& ptpClockId = "00-00-00-FF-FE-00-00-00");

/** AES67 の SDP を解析する。v=0 と m=audio が無い・形式不正なら false。 */
bool parseSdp (const juce::String& sdp, AoipStreamInfo& out);

/** RFC 2974 の SAP アナウンスパケット（IPv4 / application/sdp）を組み立てる。 */
std::vector<std::uint8_t> buildSapPacket (const juce::String& sdp,
                                          const juce::String& originIp,
                                          std::uint16_t msgIdHash,
                                          bool deletion = false);

/** RFC 2974 の SAP パケットを解析する。 */
bool parseSapPacket (const std::uint8_t* data,
                     size_t len,
                     juce::String& sdpOut,
                     bool& isDeletionOut,
                     std::uint16_t* msgIdHashOut = nullptr);

/** RFC 3550 の RTP パケットを組み立てる（12 バイト固定ヘッダ＋ビッグエンディアン PCM）。 */
void encodeRtpPacket (std::uint8_t payloadType,
                      std::uint16_t seq,
                      std::uint32_t timestamp,
                      std::uint32_t ssrc,
                      AoipSampleFormat format,
                      const float* interleaved,
                      int numFrames,
                      int numChannels,
                      std::vector<std::uint8_t>& outPacket);

/** RFC 3550 の RTP パケットを解析して float インターリーブ PCM に戻す。 */
bool decodeRtpPacket (const std::uint8_t* data,
                      size_t len,
                      AoipSampleFormat format,
                      int expectedChannels,
                      std::uint8_t& payloadTypeOut,
                      std::uint16_t& seqOut,
                      std::uint32_t& timestampOut,
                      std::vector<float>& interleavedOut);

// ---- ロックフリー SPSC リングバッファ（65536 floats、2 の冪乗）----

class SpscFloatRing
{
public:
    static constexpr std::size_t capacity = 65536;
    static_assert ((capacity & (capacity - 1)) == 0, "SpscFloatRing capacity must be a power of two");

    SpscFloatRing() noexcept = default;

    /** 書き手・読み手の両方が止まっているときだけ呼ぶこと */
    void reset() noexcept
    {
        head.store (0, std::memory_order_release);
        tail.store (0, std::memory_order_release);
    }

    std::size_t availableToRead() const noexcept
    {
        const auto h = head.load (std::memory_order_acquire);
        const auto t = tail.load (std::memory_order_relaxed);
        return h >= t ? h - t : 0;
    }

    std::size_t availableToWrite() const noexcept
    {
        const auto h = head.load (std::memory_order_relaxed);
        const auto t = tail.load (std::memory_order_acquire);
        const auto used = h >= t ? h - t : 0;
        return used >= capacity ? 0 : capacity - used;
    }

    std::size_t size() const noexcept { return availableToRead(); }

    /** 1 書き手だけから呼ぶ。書き込めた float 数を返す。 */
    std::size_t write (const float* src, std::size_t num) noexcept
    {
        if (src == nullptr || num == 0)
            return 0;

        const auto h = head.load (std::memory_order_relaxed);
        const auto t = tail.load (std::memory_order_acquire);
        const auto used = h >= t ? h - t : 0;
        if (used >= capacity)
            return 0;

        const auto freeCount = capacity - used;
        const auto n = num < freeCount ? num : freeCount;
        const auto start = h & (capacity - 1);
        const auto first = n < capacity - start ? n : capacity - start;

        std::memcpy (data.data() + start, src, first * sizeof (float));
        if (n > first)
            std::memcpy (data.data(), src + first, (n - first) * sizeof (float));

        head.store (h + n, std::memory_order_release);
        return n;
    }

    /** 1 読み手だけから呼ぶ。読み取れた float 数を返す。 */
    std::size_t read (float* dst, std::size_t num) noexcept
    {
        if (dst == nullptr || num == 0)
            return 0;

        const auto t = tail.load (std::memory_order_relaxed);
        const auto h = head.load (std::memory_order_acquire);
        const auto avail = h >= t ? h - t : 0;
        if (avail == 0)
            return 0;

        const auto n = num < avail ? num : avail;
        const auto start = t & (capacity - 1);
        const auto first = n < capacity - start ? n : capacity - start;

        std::memcpy (dst, data.data() + start, first * sizeof (float));
        if (n > first)
            std::memcpy (dst + first, data.data(), (n - first) * sizeof (float));

        tail.store (t + n, std::memory_order_release);
        return n;
    }

    std::size_t push (const float* src, std::size_t num) noexcept { return write (src, num); }
    std::size_t pop (float* dst, std::size_t num) noexcept { return read (dst, num); }

private:
    alignas (64) std::atomic<std::size_t> head { 0 }; // 書き込み位置（単調増加）
    alignas (64) std::atomic<std::size_t> tail { 0 }; // 読み出し位置（単調増加）
    std::array<float, capacity> data {};
};

// ---- 純 C++20 AES67 双方向トランスポート ----

class Aes67Transport final : public AoipTransport
{
public:
    Aes67Transport();
    ~Aes67Transport() override;

    juce::String backendName() const override;

    void setExternalPtpClock (const PtpClock* clock) noexcept;

    bool startTx (const AoipTxConfig& config) override;
    void stopTx() override;

    bool startRx (const AoipRxConfig& config) override;
    void stopRx() override;

    bool startSapDiscovery (const juce::String& bindInterfaceIp = {},
                            const juce::String& sapAddress = "239.255.255.255",
                            int sapPort = 9875) override;
    void stopSapDiscovery() override;

    int pushTxInterleaved (const float* interleavedSamples, int numFrames) noexcept override;
    int popRxInterleaved (float* interleavedOut, int numFrames) noexcept override;

    std::vector<AoipStreamInfo> getDiscoveredStreams() const override;
    AoipStats getStats() const override;

    // 静的ヘルパをクラス経由でも呼べるようにする（実装は上記のフリー関数へ委譲）
    static juce::String buildSdp (const AoipTxConfig& cfg,
                                  const juce::String& originIp = "127.0.0.1",
                                  const juce::String& ptpClockId = "00-00-00-FF-FE-00-00-00");
    static bool parseSdp (const juce::String& sdp, AoipStreamInfo& out);

    static std::vector<std::uint8_t> buildSapPacket (const juce::String& sdp,
                                                     const juce::String& originIp,
                                                     std::uint16_t msgIdHash,
                                                     bool deletion = false);
    static bool parseSapPacket (const std::uint8_t* data,
                                size_t len,
                                juce::String& sdpOut,
                                bool& isDeletionOut,
                                std::uint16_t* msgIdHashOut = nullptr);

    static void encodeRtpPacket (std::uint8_t payloadType,
                                 std::uint16_t seq,
                                 std::uint32_t timestamp,
                                 std::uint32_t ssrc,
                                 AoipSampleFormat format,
                                 const float* interleaved,
                                 int numFrames,
                                 int numChannels,
                                 std::vector<std::uint8_t>& outPacket);
    static bool decodeRtpPacket (const std::uint8_t* data,
                                 size_t len,
                                 AoipSampleFormat format,
                                 int expectedChannels,
                                 std::uint8_t& payloadTypeOut,
                                 std::uint16_t& seqOut,
                                 std::uint32_t& timestampOut,
                                 std::vector<float>& interleavedOut);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE (Aes67Transport)
};

} // namespace eeq::audio
