#include "Aes67Transport.h"
#include "NetInterfaceUtils.h"
#include "PtpClock.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <thread>

namespace eeq::audio
{

namespace
{

constexpr juce::int64 kSapStreamExpiryMs = 120000;
constexpr int kAes67AudioDscpAf41 = 34;

std::uint16_t computeMsgIdHash (const juce::String& text) noexcept
{
    std::uint32_t hash = 2166136261u;
    const char* utf8 = text.toRawUTF8();
    for (const auto* p = reinterpret_cast<const unsigned char*> (utf8); p != nullptr && *p != 0; ++p)
    {
        hash ^= static_cast<std::uint32_t> (*p);
        hash *= 16777619u;
    }
    return static_cast<std::uint16_t> ((hash >> 16) ^ (hash & 0xFFFFu));
}

void writeBe16 (std::uint8_t* dest, std::uint16_t value) noexcept
{
    dest[0] = static_cast<std::uint8_t> ((value >> 8) & 0xFFu);
    dest[1] = static_cast<std::uint8_t> (value & 0xFFu);
}

void writeBe32 (std::uint8_t* dest, std::uint32_t value) noexcept
{
    dest[0] = static_cast<std::uint8_t> ((value >> 24) & 0xFFu);
    dest[1] = static_cast<std::uint8_t> ((value >> 16) & 0xFFu);
    dest[2] = static_cast<std::uint8_t> ((value >> 8) & 0xFFu);
    dest[3] = static_cast<std::uint8_t> (value & 0xFFu);
}

std::uint16_t readBe16 (const std::uint8_t* src) noexcept
{
    return static_cast<std::uint16_t> ((static_cast<std::uint16_t> (src[0]) << 8)
                                     | static_cast<std::uint16_t> (src[1]));
}

std::uint32_t readBe32 (const std::uint8_t* src) noexcept
{
    return (static_cast<std::uint32_t> (src[0]) << 24)
         | (static_cast<std::uint32_t> (src[1]) << 16)
         | (static_cast<std::uint32_t> (src[2]) << 8)
         | static_cast<std::uint32_t> (src[3]);
}

bool hasTrailingDomainSuffix (const juce::String& text) noexcept
{
    const int lastColon = text.lastIndexOfChar (':');
    if (lastColon <= 0 || lastColon + 1 >= text.length())
        return false;

    for (int i = lastColon + 1; i < text.length(); ++i)
    {
        const auto c = text[i];
        if (c < '0' || c > '9')
            return false;
    }
    return true;
}

juce::String resolveEffectiveInterfaceIp (const juce::String& configuredIp, bool isMulticast)
{
    const auto trimmed = configuredIp.trim();
    if (trimmed.isNotEmpty())
        return trimmed;

    if (isMulticast)
    {
        if (const auto iface = net::pickDefaultNonLoopbackInterface();
            iface.has_value() && iface->ipv4.isNotEmpty())
        {
            return iface->ipv4;
        }
    }

    return {};
}

std::uint32_t generateRandomSsrc() noexcept
{
    std::random_device rd;
    const std::uint32_t hi = static_cast<std::uint32_t> (rd());
    const std::uint32_t lo = static_cast<std::uint32_t> (rd());
    const std::uint32_t ssrc = (hi << 16) ^ lo;
    return ssrc != 0u ? ssrc : 0x45455131u;
}

} // anonymous namespace

// ============================================================================
// SDP
// ============================================================================

juce::String buildSdp (const AoipTxConfig& cfg,
                       const juce::String& originIp,
                       const juce::String& ptpClockId)
{
    const int sampleRate = cfg.sampleRate > 0 ? cfg.sampleRate : 48000;
    const int channels = cfg.numChannels > 0 ? cfg.numChannels : 2;
    const int payloadType = juce::jlimit (0, 127, cfg.payloadType);
    const int samplesPerPacket = cfg.samplesPerPacket > 0 ? cfg.samplesPerPacket : 48;
    const int port = cfg.port > 0 ? cfg.port : 5004;
    const int ttl = juce::jlimit (1, 255, cfg.ttl);

    const juce::String codec = cfg.format == AoipSampleFormat::pcm16Be ? juce::String ("L16")
                                                                       : juce::String ("L24");
    const juce::String streamName = cfg.streamName.isNotEmpty() ? cfg.streamName : juce::String ("EasyEQ-Ref");
    const juce::String origin = originIp.isNotEmpty() ? originIp : juce::String ("127.0.0.1");
    const juce::String rawClockId = ptpClockId.isNotEmpty() ? ptpClockId.trim()
                                                            : juce::String ("00-00-00-FF-FE-00-00-00");
    const juce::String clockIdWithDomain = hasTrailingDomainSuffix (rawClockId)
                                               ? rawClockId
                                               : (rawClockId + ":0");
    const juce::String multicast = cfg.multicastAddress.isNotEmpty() ? cfg.multicastAddress
                                                                     : juce::String ("239.69.10.1");

    const double ptimeMs = static_cast<double> (samplesPerPacket) * 1000.0 / static_cast<double> (sampleRate);
    const juce::String ptimeText = std::abs (ptimeMs - std::round (ptimeMs)) < 1.0e-6
                                       ? juce::String (static_cast<int> (std::llround (ptimeMs)))
                                       : juce::String::formatted ("%.3f", ptimeMs);

    juce::String sdp;
    sdp << "v=0\r\n";
    sdp << "o=- 1 1 IN IP4 " << origin << "\r\n";
    sdp << "s=" << streamName << "\r\n";
    sdp << "c=IN IP4 " << multicast << "/" << ttl << "\r\n";
    sdp << "t=0 0\r\n";
    sdp << "m=audio " << port << " RTP/AVP " << payloadType << "\r\n";
    sdp << "a=rtpmap:" << payloadType << " " << codec << "/" << sampleRate << "/" << channels << "\r\n";
    sdp << "a=ptime:" << ptimeText << "\r\n";
    sdp << "a=clock-domain:PTPv2 0\r\n";
    sdp << "a=ts-refclk:ptp=IEEE1588-2008:" << clockIdWithDomain << "\r\n";
    sdp << "a=mediaclk:direct=0\r\n";
    return sdp;
}

bool parseSdp (const juce::String& sdp, AoipStreamInfo& out)
{
    if (sdp.isEmpty())
        return false;

    const auto normalized = sdp.replace ("\r\n", "\n").replace ("\r", "\n");
    const auto lines = juce::StringArray::fromLines (normalized);

    bool sawVersionZero = false;
    bool sawMedia = false;
    bool sawRtpmap = false;
    bool rtpmapSupported = true;

    juce::String streamName;
    juce::String connectionAddress;
    juce::String ptpClockId;
    juce::String ptimeText;
    int port = 5004;
    int mediaPayloadType = -1;
    int rtpmapPayloadType = -1;
    int rtpmapSampleRate = 48000;
    int rtpmapChannels = 2;
    AoipSampleFormat rtpmapFormat = AoipSampleFormat::pcm24Be;

    for (const auto& rawLine : lines)
    {
        const auto line = rawLine.trim();
        if (line.isEmpty())
            continue;

        if (line.startsWith ("v="))
        {
            if (line.substring (2).trim() != "0")
                return false;
            sawVersionZero = true;
        }
        else if (line.startsWith ("s="))
        {
            streamName = line.substring (2).trim();
        }
        else if (line.startsWith ("m=audio "))
        {
            const auto tokens = juce::StringArray::fromTokens (line.substring (2).trim(), " \t", "");
            if (tokens.size() < 4)
                return false;

            port = tokens[1].getIntValue();
            if (port <= 0 || port > 65535)
                return false;

            mediaPayloadType = tokens[3].getIntValue();
            sawMedia = true;
        }
        else if (line.startsWith ("c=IN IP4 "))
        {
            auto address = line.substring (9).trim();
            const int slash = address.indexOfChar ('/');
            if (slash >= 0)
                address = address.substring (0, slash).trim();
            if (address.isNotEmpty())
                connectionAddress = address;
        }
        else if (line.startsWith ("a=rtpmap:"))
        {
            const auto rest = line.substring (9).trim();
            const int space = rest.indexOfChar (' ');
            if (space > 0)
            {
                const int pt = rest.substring (0, space).trim().getIntValue();
                const auto codecSpec = rest.substring (space + 1).trim();
                const auto parts = juce::StringArray::fromTokens (codecSpec, "/", "");
                if (parts.size() >= 1)
                {
                    const auto codec = parts[0].trim().toUpperCase();
                    if (codec == "L24")
                        rtpmapFormat = AoipSampleFormat::pcm24Be;
                    else if (codec == "L16")
                        rtpmapFormat = AoipSampleFormat::pcm16Be;
                    else
                        rtpmapSupported = false;

                    rtpmapPayloadType = pt;
                    rtpmapSampleRate = parts.size() >= 2 ? parts[1].trim().getIntValue() : 48000;
                    rtpmapChannels = parts.size() >= 3 ? parts[2].trim().getIntValue() : 2;
                    if (rtpmapSampleRate <= 0)
                        rtpmapSampleRate = 48000;
                    if (rtpmapChannels <= 0)
                        rtpmapChannels = 2;
                    sawRtpmap = true;
                }
            }
        }
        else if (line.startsWith ("a=ptime:"))
        {
            ptimeText = line.substring (8).trim();
        }
        else if (line.startsWith ("a=ts-refclk:"))
        {
            const auto rest = line.substring (12).trim();
            const int colon = rest.indexOfChar (':');
            if (colon > 0 && rest.substring (0, colon).startsWithIgnoreCase ("ptp="))
            {
                auto candidate = rest.substring (colon + 1).trim();
                if (hasTrailingDomainSuffix (candidate))
                    candidate = candidate.substring (0, candidate.lastIndexOfChar (':')).trim();
                ptpClockId = candidate;
            }
        }
    }

    if (! sawVersionZero || ! sawMedia)
        return false;

    if (sawRtpmap)
    {
        if (mediaPayloadType >= 0 && rtpmapPayloadType >= 0 && rtpmapPayloadType != mediaPayloadType)
            return false;

        if (! rtpmapSupported)
            return false;
    }

    AoipStreamInfo info;
    info.name = streamName;
    info.multicastAddress = connectionAddress.isNotEmpty() ? connectionAddress : info.multicastAddress;
    info.ptpClockId = ptpClockId;
    info.port = port;
    info.payloadType = mediaPayloadType >= 0 ? mediaPayloadType : 98;
    if (sawRtpmap)
    {
        info.format = rtpmapFormat;
        info.sampleRate = rtpmapSampleRate;
        info.numChannels = rtpmapChannels;
    }

    if (ptimeText.isNotEmpty())
    {
        const double ptimeMs = ptimeText.getDoubleValue();
        if (ptimeMs > 0.0)
        {
            const int samples = static_cast<int> (std::llround (ptimeMs * static_cast<double> (info.sampleRate) / 1000.0));
            if (samples > 0)
                info.samplesPerPacket = samples;
        }
    }

    info.id = info.name.isNotEmpty() ? info.name
                                     : info.multicastAddress + ":" + juce::String (info.port);
    info.sdpRaw = sdp;
    out = info;
    return true;
}

// ============================================================================
// SAP (RFC 2974)
// ============================================================================

std::vector<std::uint8_t> buildSapPacket (const juce::String& sdp,
                                          const juce::String& originIp,
                                          std::uint16_t msgIdHash,
                                          bool deletion)
{
    std::vector<std::uint8_t> packet;
    packet.reserve (28u + static_cast<std::size_t> (sdp.getNumBytesAsUTF8()));

    const auto flags = static_cast<std::uint8_t> (0x20u | (deletion ? 0x04u : 0x00u)); // V=1, T=deletion
    packet.push_back (flags);
    packet.push_back (0); // authentication length (32-bit words)
    packet.push_back (static_cast<std::uint8_t> ((msgIdHash >> 8) & 0xFFu));
    packet.push_back (static_cast<std::uint8_t> (msgIdHash & 0xFFu));

    bool originOk = false;
    const std::uint32_t originNetOrder = net::parseIpv4NetOrder (originIp, &originOk);
    const std::uint32_t addrToWrite = originOk ? originNetOrder : 0u;
    const auto* originBytes = reinterpret_cast<const std::uint8_t*> (&addrToWrite);
    for (int i = 0; i < 4; ++i)
        packet.push_back (originBytes[i]);

    static const char payloadType[] = "application/sdp";
    for (std::size_t i = 0; i < sizeof (payloadType); ++i) // NUL 終端を含む 16 バイト
        packet.push_back (static_cast<std::uint8_t> (payloadType[i]));

    if (! deletion)
    {
        const char* utf8 = sdp.toRawUTF8();
        const auto len = std::strlen (utf8);
        const auto* bytes = reinterpret_cast<const std::uint8_t*> (utf8);
        packet.insert (packet.end(), bytes, bytes + len);
    }

    return packet;
}

bool parseSapPacket (const std::uint8_t* data,
                     size_t len,
                     juce::String& sdpOut,
                     bool& isDeletionOut,
                     std::uint16_t* msgIdHashOut)
{
    sdpOut = juce::String();
    isDeletionOut = false;
    if (msgIdHashOut != nullptr)
        *msgIdHashOut = 0;

    if (data == nullptr || len < 8u)
        return false;

    const std::uint8_t flags = data[0];
    const auto version = static_cast<std::uint8_t> ((flags >> 5) & 0x07u);
    if (version != 1)
        return false;

    const bool isIpv6 = (flags & 0x10u) != 0;
    const bool deletion = (flags & 0x04u) != 0;
    const std::uint8_t authWords = data[1];

    std::size_t pos = 4u + (isIpv6 ? 16u : 4u);
    pos += static_cast<std::size_t> (authWords) * 4u;
    if (pos > len)
        return false;

    const std::uint16_t msgIdHash = readBe16 (data + 2);
    if (msgIdHashOut != nullptr)
        *msgIdHashOut = msgIdHash;
    isDeletionOut = deletion;

    if (pos < len)
    {
        const std::size_t typeStart = pos;
        std::size_t typeEnd = typeStart;
        while (typeEnd < len && data[typeEnd] != 0)
            ++typeEnd;
        if (typeEnd >= len)
            return false;

        const juce::String payloadType = juce::String::fromUTF8 (
            reinterpret_cast<const char*> (data + typeStart), static_cast<int> (typeEnd - typeStart));
        if (! payloadType.equalsIgnoreCase ("application/sdp"))
            return false;

        std::size_t advance = (typeEnd - typeStart) + 1u; // NUL を含む
        advance = (advance + 3u) & ~static_cast<std::size_t> (3u); // 32-bit 境界へパディング
        pos = typeStart + advance;
        if (pos > len)
            return false;
    }
    else if (! deletion)
    {
        return false;
    }

    if (pos < len)
    {
        sdpOut = juce::String::fromUTF8 (reinterpret_cast<const char*> (data + pos),
                                         static_cast<int> (len - pos));
    }

    if (! deletion && sdpOut.isEmpty())
        return false;

    return true;
}

// ============================================================================
// RTP (RFC 3550)
// ============================================================================

void encodeRtpPacket (std::uint8_t payloadType,
                      std::uint16_t seq,
                      std::uint32_t timestamp,
                      std::uint32_t ssrc,
                      AoipSampleFormat format,
                      const float* interleaved,
                      int numFrames,
                      int numChannels,
                      std::vector<std::uint8_t>& outPacket)
{
    outPacket.clear();

    const int channels = numChannels > 0 ? numChannels : 0;
    const int frames = (interleaved != nullptr && channels > 0 && numFrames > 0) ? numFrames : 0;
    const std::size_t bytesPerSample = (format == AoipSampleFormat::pcm16Be) ? 2u : 3u;
    const std::size_t totalSamples = static_cast<std::size_t> (frames) * static_cast<std::size_t> (channels);
    const std::size_t payloadBytes = totalSamples * bytesPerSample;

    outPacket.resize (12u + payloadBytes);
    outPacket[0] = 0x80; // V=2, P=0, X=0, CC=0
    outPacket[1] = static_cast<std::uint8_t> (payloadType & 0x7Fu);
    writeBe16 (outPacket.data() + 2, seq);
    writeBe32 (outPacket.data() + 4, timestamp);
    writeBe32 (outPacket.data() + 8, ssrc);

    std::uint8_t* dest = outPacket.data() + 12u;
    for (std::size_t i = 0; i < totalSamples; ++i)
    {
        float sample = interleaved[i];
        if (! std::isfinite (sample))
            sample = 0.0f;
        sample = std::clamp (sample, -1.0f, 1.0f);

        if (format == AoipSampleFormat::pcm16Be)
        {
            const long rounded = std::lround (static_cast<double> (sample) * 32767.0);
            const auto value = static_cast<int> (std::clamp<long> (rounded, -32768L, 32767L));
            writeBe16 (dest, static_cast<std::uint16_t> (static_cast<std::int16_t> (value)));
            dest += 2;
        }
        else
        {
            const long long rounded = std::llround (static_cast<double> (sample) * 8388607.0);
            const long long clamped = std::clamp<long long> (rounded, -8388608LL, 8388607LL);
            const auto bits = static_cast<std::uint32_t> (static_cast<std::int32_t> (clamped));
            dest[0] = static_cast<std::uint8_t> ((bits >> 16) & 0xFFu);
            dest[1] = static_cast<std::uint8_t> ((bits >> 8) & 0xFFu);
            dest[2] = static_cast<std::uint8_t> (bits & 0xFFu);
            dest += 3;
        }
    }
}

bool decodeRtpPacket (const std::uint8_t* data,
                      size_t len,
                      AoipSampleFormat format,
                      int expectedChannels,
                      std::uint8_t& payloadTypeOut,
                      std::uint16_t& seqOut,
                      std::uint32_t& timestampOut,
                      std::vector<float>& interleavedOut)
{
    interleavedOut.clear();

    if (data == nullptr || len < 12u || expectedChannels <= 0)
        return false;

    const std::uint8_t firstByte = data[0];
    const int version = (firstByte >> 6) & 0x03;
    if (version != 2)
        return false;

    const bool hasPadding = (firstByte & 0x20u) != 0;
    const bool hasExtension = (firstByte & 0x10u) != 0;
    const int csrcCount = firstByte & 0x0Fu;

    payloadTypeOut = static_cast<std::uint8_t> (data[1] & 0x7Fu);
    seqOut = readBe16 (data + 2);
    timestampOut = readBe32 (data + 4);

    std::size_t headerLen = 12u + static_cast<std::size_t> (csrcCount) * 4u;
    if (headerLen > len)
        return false;

    if (hasExtension)
    {
        if (headerLen + 4u > len)
            return false;
        const std::uint16_t extensionWords = readBe16 (data + headerLen + 2u);
        headerLen += 4u + static_cast<std::size_t> (extensionWords) * 4u;
        if (headerLen > len)
            return false;
    }

    std::size_t payloadLen = len - headerLen;
    if (hasPadding && payloadLen > 0)
    {
        const std::size_t padding = data[len - 1];
        if (padding == 0 || padding > payloadLen)
            return false;
        payloadLen -= padding;
    }

    const std::size_t bytesPerSample = (format == AoipSampleFormat::pcm16Be) ? 2u : 3u;
    const std::size_t bytesPerFrame = bytesPerSample * static_cast<std::size_t> (expectedChannels);
    if (payloadLen % bytesPerFrame != 0)
        return false;

    const std::size_t frames = payloadLen / bytesPerFrame;
    const std::size_t totalSamples = frames * static_cast<std::size_t> (expectedChannels);
    interleavedOut.resize (totalSamples);

    const std::uint8_t* src = data + headerLen;
    for (std::size_t i = 0; i < totalSamples; ++i)
    {
        float value = 0.0f;
        if (format == AoipSampleFormat::pcm16Be)
        {
            const auto sample = static_cast<std::int16_t> (readBe16 (src));
            value = static_cast<float> (sample) / 32768.0f;
            src += 2;
        }
        else
        {
            std::uint32_t bits = (static_cast<std::uint32_t> (src[0]) << 16)
                               | (static_cast<std::uint32_t> (src[1]) << 8)
                               | static_cast<std::uint32_t> (src[2]);
            if ((bits & 0x800000u) != 0)
                bits |= 0xFF000000u;
            const auto sample = static_cast<std::int32_t> (bits);
            value = static_cast<float> (static_cast<double> (sample) / 8388608.0);
            src += 3;
        }
        interleavedOut[i] = std::clamp (value, -1.0f, 1.0f);
    }

    return true;
}

// ============================================================================
// Aes67Transport implementation
// ============================================================================

struct Aes67Transport::Impl
{
    SpscFloatRing txRing;
    SpscFloatRing rxRing;

    std::atomic<int> txChannels { 2 };
    std::atomic<int> rxChannels { 2 };
    std::atomic<int> rxJitterTargetFrames { 0 };
    std::atomic<int> rxJitterMaxFrames { 0 };
    std::atomic<bool> rxPrebufferReady { false };

    std::atomic<bool> txRunning { false };
    std::atomic<bool> rxRunning { false };
    std::atomic<bool> sapListening { false };
    std::atomic<bool> txStop { false };
    std::atomic<bool> rxStop { false };
    std::atomic<bool> sapStop { false };

    std::atomic<std::uint64_t> txPacketsSent { 0 };
    std::atomic<std::uint64_t> txUnderruns { 0 };
    std::atomic<std::uint64_t> rxPacketsReceived { 0 };
    std::atomic<std::uint64_t> rxPacketsLost { 0 };
    std::atomic<std::uint64_t> rxOutOfOrder { 0 };
    std::atomic<std::uint64_t> rxUnderruns { 0 };
    std::atomic<std::uint64_t> rxOverruns { 0 };
    std::atomic<int> jitterFillSamples { 0 };

    std::atomic<const PtpClock*> externalPtpClock { nullptr };
    std::mutex ptpMutex;
    PtpClock internalPtpClock;
    std::atomic<bool> internalPtpStarted { false };

    mutable std::mutex errorMutex;
    juce::String lastError;

    mutable std::mutex discoveredMutex;
    std::vector<AoipStreamInfo> discovered;
    std::map<std::uint16_t, juce::String> msgIdHashToStreamId;

    std::thread txThread;
    std::thread rxThread;
    std::thread sapThread;

    net::SocketHandle txSocket = net::kInvalidSocket;
    net::SocketHandle rxSocket = net::kInvalidSocket;
    net::SocketHandle sapSocket = net::kInvalidSocket;

    void setError (const juce::String& message)
    {
        const std::lock_guard<std::mutex> lock (errorMutex);
        lastError = message;
    }

    void clearError()
    {
        setError (juce::String());
    }

    const PtpClock* activePtpClock() const noexcept
    {
        if (const auto* ext = externalPtpClock.load (std::memory_order_acquire))
            return ext;
        if (internalPtpStarted.load (std::memory_order_acquire))
            return &internalPtpClock;
        return nullptr;
    }

    void ensureInternalPtpForMulticast (const juce::String& effectiveBindIp)
    {
        const std::lock_guard<std::mutex> lock (ptpMutex);
        if (externalPtpClock.load (std::memory_order_acquire) != nullptr)
            return;
        if (internalPtpStarted.load (std::memory_order_acquire))
            return;

        // PTPv2-only mode; never fail TX/RX if UDP 319/320 is restricted.
        (void) internalPtpClock.start (effectiveBindIp, 0, false, true);
        internalPtpStarted.store (internalPtpClock.isRunning(), std::memory_order_release);
    }

    void stopInternalPtpIfIdle()
    {
        const std::lock_guard<std::mutex> lock (ptpMutex);
        if (! txRunning.load (std::memory_order_acquire)
            && ! rxRunning.load (std::memory_order_acquire))
        {
            if (internalPtpStarted.exchange (false, std::memory_order_acq_rel))
                internalPtpClock.stop();
        }
    }

    void forceStopInternalPtp()
    {
        const std::lock_guard<std::mutex> lock (ptpMutex);
        if (internalPtpStarted.exchange (false, std::memory_order_acq_rel))
            internalPtpClock.stop();
    }

    void upsertDiscovered (const AoipStreamInfo& info, std::uint16_t msgIdHash)
    {
        const std::lock_guard<std::mutex> lock (discoveredMutex);
        msgIdHashToStreamId[msgIdHash] = info.id;
        for (auto& existing : discovered)
        {
            if (existing.id == info.id)
            {
                existing = info;
                return;
            }
        }
        discovered.push_back (info);
    }

    void removeDiscoveredByHashOrId (std::uint16_t msgIdHash, const juce::String& idFromSdp)
    {
        const std::lock_guard<std::mutex> lock (discoveredMutex);

        juce::String targetId = idFromSdp;
        if (const auto it = msgIdHashToStreamId.find (msgIdHash); it != msgIdHashToStreamId.end())
        {
            if (targetId.isEmpty())
                targetId = it->second;
            msgIdHashToStreamId.erase (it);
        }

        if (targetId.isNotEmpty())
        {
            discovered.erase (std::remove_if (discovered.begin(), discovered.end(),
                                              [&targetId] (const AoipStreamInfo& s) { return s.id == targetId; }),
                              discovered.end());
        }
    }

    void expireStaleStreams (juce::int64 nowMs)
    {
        const std::lock_guard<std::mutex> lock (discoveredMutex);

        std::vector<juce::String> expiredIds;
        discovered.erase (std::remove_if (discovered.begin(), discovered.end(),
                                          [nowMs, &expiredIds] (const AoipStreamInfo& s)
                                          {
                                              if (s.lastSeenMs > 0 && (nowMs - s.lastSeenMs) > kSapStreamExpiryMs)
                                              {
                                                  expiredIds.push_back (s.id);
                                                  return true;
                                              }
                                              return false;
                                          }),
                          discovered.end());

        if (! expiredIds.empty())
        {
            for (auto it = msgIdHashToStreamId.begin(); it != msgIdHashToStreamId.end();)
            {
                if (std::find (expiredIds.begin(), expiredIds.end(), it->second) != expiredIds.end())
                    it = msgIdHashToStreamId.erase (it);
                else
                    ++it;
            }
        }
    }

    AoipStats makeStats() const
    {
        AoipStats stats;
        stats.txPacketsSent = txPacketsSent.load (std::memory_order_relaxed);
        stats.txUnderruns = txUnderruns.load (std::memory_order_relaxed);
        stats.rxPacketsReceived = rxPacketsReceived.load (std::memory_order_relaxed);
        stats.rxPacketsLost = rxPacketsLost.load (std::memory_order_relaxed);
        stats.rxOutOfOrder = rxOutOfOrder.load (std::memory_order_relaxed);
        stats.rxUnderruns = rxUnderruns.load (std::memory_order_relaxed);
        stats.rxOverruns = rxOverruns.load (std::memory_order_relaxed);
        stats.jitterFillSamples = jitterFillSamples.load (std::memory_order_relaxed);
        stats.txRunning = txRunning.load (std::memory_order_acquire);
        stats.rxRunning = rxRunning.load (std::memory_order_acquire);
        stats.sapListening = sapListening.load (std::memory_order_acquire);

        if (const PtpClock* ptp = activePtpClock(); ptp != nullptr)
        {
            const auto ptpStatus = ptp->getStatus();
            stats.ptpLocked = ptpStatus.locked;
            stats.ptpVersion = ptpStatus.ptpVersion;
            stats.ptpFreqOffsetPpb = ptpStatus.freqOffsetPpb;
            stats.ptpMasterId = ptpStatus.masterClockIdText;
        }

        {
            const std::lock_guard<std::mutex> lock (errorMutex);
            stats.lastError = lastError;
        }
        return stats;
    }
};

Aes67Transport::Aes67Transport()
    : impl (std::make_unique<Impl>())
{
}

Aes67Transport::~Aes67Transport()
{
    stopTx();
    stopRx();
    stopSapDiscovery();
    impl->forceStopInternalPtp();
}

juce::String Aes67Transport::backendName() const
{
    return juce::String ("AES67 (built-in RTP/SAP)");
}

void Aes67Transport::setExternalPtpClock (const PtpClock* clock) noexcept
{
    impl->externalPtpClock.store (clock, std::memory_order_release);
}

// ---- TX ----

bool Aes67Transport::startTx (const AoipTxConfig& config)
{
    stopTx();
    auto& d = *impl;

    if (! net::ensureSocketsInitialized())
    {
        d.setError ("Socket initialization failed");
        return false;
    }

    if (config.port <= 0 || config.port > 65535)
    {
        d.setError ("Invalid TX port");
        return false;
    }
    if (config.sampleRate <= 0)
    {
        d.setError ("Invalid TX sample rate");
        return false;
    }
    if (config.numChannels <= 0 || config.numChannels > 64)
    {
        d.setError ("Invalid TX channel count");
        return false;
    }
    if (config.samplesPerPacket <= 0 || config.samplesPerPacket > 65536)
    {
        d.setError ("Invalid TX samples per packet");
        return false;
    }
    if (config.payloadType < 0 || config.payloadType > 127)
    {
        d.setError ("Invalid TX payload type");
        return false;
    }

    bool dstOk = false;
    const std::uint32_t dstNetOrder = net::parseIpv4NetOrder (config.multicastAddress, &dstOk);
    if (! dstOk)
    {
        d.setError ("Invalid TX destination address");
        return false;
    }

    const bool multicast = net::isMulticastIpv4Text (config.multicastAddress);

    if (config.bindInterfaceIp.trim().isNotEmpty())
    {
        bool bindOk = false;
        (void) net::parseIpv4NetOrder (config.bindInterfaceIp, &bindOk);
        if (! bindOk)
        {
            d.setError ("Invalid TX bind interface address");
            return false;
        }
    }

    const juce::String effectiveBindIp = resolveEffectiveInterfaceIp (config.bindInterfaceIp, multicast);
    const juce::String originIp = effectiveBindIp.isNotEmpty() ? effectiveBindIp
                                                               : juce::String ("127.0.0.1");

    const net::SocketHandle sock = net::createUdpSocket();
    if (sock == net::kInvalidSocket)
    {
        d.setError ("Failed to create TX socket (" + juce::String (net::lastSocketError()) + ")");
        return false;
    }

    if (! net::bindUdp (sock, effectiveBindIp, 0))
    {
        const int code = net::lastSocketError();
        net::closeSocket (sock);
        d.setError ("Failed to bind TX socket (" + juce::String (code) + ")");
        return false;
    }

    // AES67 audio media uses DSCP AF41 (34).
    (void) net::setDscpTos (sock, kAes67AudioDscpAf41);

    const int ttl = juce::jlimit (1, 255, config.ttl);
    if (multicast)
        (void) net::setMulticastTtlLoopIf (sock, ttl, true, effectiveBindIp);

    (void) net::setNonBlocking (sock);

    if (multicast)
        d.ensureInternalPtpForMulticast (effectiveBindIp);

    d.txRing.reset();
    d.txChannels.store (config.numChannels, std::memory_order_release);
    d.txPacketsSent.store (0, std::memory_order_relaxed);
    d.txUnderruns.store (0, std::memory_order_relaxed);
    d.txStop.store (false, std::memory_order_release);
    d.txSocket = sock;
    d.txRunning.store (true, std::memory_order_release);
    d.clearError();

    const AoipTxConfig cfg = config;

    d.txThread = std::thread ([this, sock, cfg, dstNetOrder, originIp]()
    {
        net::HighResTimerGuard timerGuard;

        auto& implRef = *impl;
        const int channels = juce::jmax (1, cfg.numChannels);
        const int framesPerPacket = juce::jmax (1, cfg.samplesPerPacket);
        const double sampleRate = cfg.sampleRate > 0 ? static_cast<double> (cfg.sampleRate) : 48000.0;

        auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration> (
            std::chrono::duration<double> (static_cast<double> (framesPerPacket) / sampleRate));
        if (interval.count() <= 0)
            interval = std::chrono::milliseconds (1);
        const auto safeInterval = interval;

        std::vector<std::uint8_t> packet;
        packet.reserve (12u + static_cast<std::size_t> (framesPerPacket) * static_cast<std::size_t> (channels) * 3u);
        std::vector<float> txBuffer (static_cast<std::size_t> (framesPerPacket) * static_cast<std::size_t> (channels), 0.0f);

        std::uint16_t sequence = 0;
        std::uint32_t timestamp = 0;
        const std::uint32_t ssrc = generateRandomSsrc();
        bool txStreamStarted = false;

        // SAP アナウンス用ソケット（TX スレッドが所有・終了時に削除パケット送信）
        net::SocketHandle sapSndSocket = net::kInvalidSocket;
        std::uint32_t sapDstNetOrder = 0;
        bool sapDstOk = false;
        bool sapSendReady = false;

        if (cfg.sapAnnounceEnabled && cfg.sapPort > 0 && cfg.sapPort <= 65535)
        {
            sapDstNetOrder = net::parseIpv4NetOrder (cfg.sapAddress, &sapDstOk);
            if (sapDstOk)
            {
                const bool sapMulticast = net::isMulticastIpv4Text (cfg.sapAddress);
                const juce::String sapBindIp = resolveEffectiveInterfaceIp (cfg.bindInterfaceIp, sapMulticast);

                sapSndSocket = net::createUdpSocket();
                if (sapSndSocket != net::kInvalidSocket)
                {
                    if (net::bindUdp (sapSndSocket, sapBindIp, 0))
                    {
                        if (sapMulticast)
                            (void) net::setMulticastTtlLoopIf (sapSndSocket, 32, true, sapBindIp);
                        (void) net::setNonBlocking (sapSndSocket);
                        sapSendReady = true;
                    }
                    else
                    {
                        implRef.setError ("Failed to initialize SAP announce socket ("
                                          + juce::String (net::lastSocketError()) + ")");
                        net::closeSocket (sapSndSocket);
                        sapSndSocket = net::kInvalidSocket;
                    }
                }
                else
                {
                    implRef.setError ("Failed to initialize SAP announce socket ("
                                      + juce::String (net::lastSocketError()) + ")");
                }
            }
        }

        auto resolveCurrentPtpClockId = [&implRef]() -> juce::String
        {
            if (const PtpClock* ptp = implRef.activePtpClock(); ptp != nullptr && ptp->isLocked())
            {
                const auto masterText = ptp->getStatus().masterClockIdText;
                if (masterText.isNotEmpty())
                    return masterText;
            }
            return juce::String ("00-00-00-FF-FE-00-00-00");
        };

        juce::String currentClockId = resolveCurrentPtpClockId();
        juce::String sdp = eeq::audio::buildSdp (cfg, originIp, currentClockId);
        const std::uint16_t msgIdHash = computeMsgIdHash (
            cfg.streamName + ":" + cfg.multicastAddress + ":" + juce::String (cfg.port));

        auto sendSapAnnounce = [&] (bool deletion)
        {
            if (! sapSendReady || sapSndSocket == net::kInvalidSocket)
                return;

            if (! deletion)
            {
                const auto latestClockId = resolveCurrentPtpClockId();
                if (latestClockId != currentClockId)
                {
                    currentClockId = latestClockId;
                    sdp = eeq::audio::buildSdp (cfg, originIp, currentClockId);
                }
            }

            const auto sapPacket = eeq::audio::buildSapPacket (sdp, originIp, msgIdHash, deletion);
            (void) net::sendToRaw (sapSndSocket, sapPacket.data(), sapPacket.size(),
                                   sapDstNetOrder, static_cast<std::uint16_t> (cfg.sapPort));
        };

        int sapAnnouncementsSent = 0;
        sendSapAnnounce (false);
        ++sapAnnouncementsSent;
        auto nextSapTime = std::chrono::steady_clock::now() + std::chrono::seconds (1);
        auto nextSendTime = std::chrono::steady_clock::now();

        while (! implRef.txStop.load (std::memory_order_acquire))
        {
            auto now = std::chrono::steady_clock::now();

            if (sapSendReady && now >= nextSapTime)
            {
                sendSapAnnounce (false);
                ++sapAnnouncementsSent;
                // First 3 announcements rapid (1s apart), then every 5s for fast discovery.
                const auto sapInterval = sapAnnouncementsSent < 3
                                             ? std::chrono::seconds (1)
                                             : std::chrono::seconds (5);
                nextSapTime += sapInterval;
                if (nextSapTime < now)
                    nextSapTime = now + sapInterval;
            }

            if (now >= nextSendTime)
            {
                std::fill (txBuffer.begin(), txBuffer.end(), 0.0f);
                const std::size_t wantFloats = static_cast<std::size_t> (framesPerPacket) * static_cast<std::size_t> (channels);
                const std::size_t gotFloats = implRef.txRing.read (txBuffer.data(), wantFloats);
                if (gotFloats > 0)
                    txStreamStarted = true;
                if (txStreamStarted && gotFloats < wantFloats)
                    implRef.txUnderruns.fetch_add (1, std::memory_order_relaxed);

                const PtpClock* ptp = implRef.activePtpClock();
                const bool ptpLocked = (ptp != nullptr && ptp->isLocked());
                if (ptpLocked)
                {
                    timestamp = static_cast<std::uint32_t> (
                        ptp->nowInSampleRate (static_cast<std::uint32_t> (cfg.sampleRate)) & 0xFFFFFFFFu);
                }

                eeq::audio::encodeRtpPacket (static_cast<std::uint8_t> (cfg.payloadType), sequence, timestamp, ssrc,
                                             cfg.format, txBuffer.data(), framesPerPacket, channels, packet);

                if (net::sendToRaw (sock, packet.data(), packet.size(),
                                    dstNetOrder, static_cast<std::uint16_t> (cfg.port)) > 0)
                {
                    implRef.txPacketsSent.fetch_add (1, std::memory_order_relaxed);
                }

                ++sequence;
                if (! ptpLocked)
                    timestamp += static_cast<std::uint32_t> (framesPerPacket);

                nextSendTime += safeInterval;
                if (nextSendTime < now - std::chrono::milliseconds (100))
                    nextSendTime = now + safeInterval;
            }

            auto wakeTime = nextSendTime;
            if (sapSendReady && nextSapTime < wakeTime)
                wakeTime = nextSapTime;

            const auto nowAfter = std::chrono::steady_clock::now();
            const auto maxWake = nowAfter + std::chrono::milliseconds (5);
            if (wakeTime > maxWake)
                wakeTime = maxWake;

            if (wakeTime > nowAfter)
                net::sleepPreciseUntil (wakeTime);
            else
                std::this_thread::yield();
        }

        if (sapSendReady)
        {
            sendSapAnnounce (true); // 停止時は SAP 削除パケットを送る
            net::closeSocket (sapSndSocket);
        }
    });

    return true;
}

void Aes67Transport::stopTx()
{
    auto& d = *impl;
    d.txStop.store (true, std::memory_order_release);
    if (d.txThread.joinable())
        d.txThread.join();
    if (d.txSocket != net::kInvalidSocket)
    {
        net::closeSocket (d.txSocket);
        d.txSocket = net::kInvalidSocket;
    }
    d.txRunning.store (false, std::memory_order_release);
    d.stopInternalPtpIfIdle();
}

// ---- RX ----

bool Aes67Transport::startRx (const AoipRxConfig& config)
{
    stopRx();
    auto& d = *impl;

    if (! net::ensureSocketsInitialized())
    {
        d.setError ("Socket initialization failed");
        return false;
    }

    if (config.port <= 0 || config.port > 65535)
    {
        d.setError ("Invalid RX port");
        return false;
    }
    if (config.sampleRate <= 0)
    {
        d.setError ("Invalid RX sample rate");
        return false;
    }
    if (config.numChannels <= 0 || config.numChannels > 64)
    {
        d.setError ("Invalid RX channel count");
        return false;
    }

    bool dstOk = false;
    (void) net::parseIpv4NetOrder (config.multicastAddress, &dstOk);
    if (! dstOk)
    {
        d.setError ("Invalid RX multicast address");
        return false;
    }

    const bool multicast = net::isMulticastIpv4Text (config.multicastAddress);

    if (config.bindInterfaceIp.trim().isNotEmpty())
    {
        bool bindOk = false;
        (void) net::parseIpv4NetOrder (config.bindInterfaceIp, &bindOk);
        if (! bindOk)
        {
            d.setError ("Invalid RX bind interface address");
            return false;
        }
    }

    const juce::String effectiveBindIp = resolveEffectiveInterfaceIp (config.bindInterfaceIp, multicast);

    const net::SocketHandle sock = net::createUdpSocket();
    if (sock == net::kInvalidSocket)
    {
        d.setError ("Failed to create RX socket (" + juce::String (net::lastSocketError()) + ")");
        return false;
    }

    (void) net::setReuseAddrPort (sock);
    (void) net::setRecvBufferSize (sock, 1024 * 1024);

    // Bind multicast sockets to INADDR_ANY for cross-platform (Windows/macOS/Linux) compatibility.
    const juce::String bindIpForSocket = multicast ? juce::String() : config.multicastAddress;
    if (! net::bindUdp (sock, bindIpForSocket, static_cast<std::uint16_t> (config.port)))
    {
        const int code = net::lastSocketError();
        net::closeSocket (sock);
        d.setError ("Failed to bind RX socket (" + juce::String (code) + ")");
        return false;
    }

    if (multicast)
    {
        if (! net::joinMulticastGroup (sock, config.multicastAddress, effectiveBindIp))
        {
            const int code = net::lastSocketError();
            net::closeSocket (sock);
            d.setError ("Failed to join RX multicast group (" + juce::String (code) + ")");
            return false;
        }
    }

    (void) net::setNonBlocking (sock);

    if (multicast)
        d.ensureInternalPtpForMulticast (effectiveBindIp);

    const int channels = juce::jmax (1, config.numChannels);
    const int jitterMs = juce::jlimit (0, 60, config.jitterBufferMs);
    const int ringMaxFrames = juce::jmax (1, static_cast<int> (SpscFloatRing::capacity / static_cast<std::size_t> (channels)));

    int targetFrames = 0;
    int maxFrames = 0;
    if (jitterMs > 0)
    {
        targetFrames = juce::jmax (1, static_cast<int> (std::llround (
            static_cast<double> (jitterMs) * static_cast<double> (config.sampleRate) / 1000.0)));
        targetFrames = juce::jmin (targetFrames, ringMaxFrames);

        const int driftBoundFrames = std::max (targetFrames * 3,
                                               targetFrames + std::max (1, config.sampleRate / 20));
        maxFrames = juce::jmin (driftBoundFrames, ringMaxFrames);
    }

    d.rxRing.reset();
    d.rxChannels.store (channels, std::memory_order_release);
    d.rxJitterTargetFrames.store (targetFrames, std::memory_order_release);
    d.rxJitterMaxFrames.store (maxFrames, std::memory_order_release);
    d.rxPrebufferReady.store (jitterMs <= 0, std::memory_order_release);
    d.jitterFillSamples.store (0, std::memory_order_relaxed);
    d.rxPacketsReceived.store (0, std::memory_order_relaxed);
    d.rxPacketsLost.store (0, std::memory_order_relaxed);
    d.rxOutOfOrder.store (0, std::memory_order_relaxed);
    d.rxUnderruns.store (0, std::memory_order_relaxed);
    d.rxOverruns.store (0, std::memory_order_relaxed);
    d.rxStop.store (false, std::memory_order_release);
    d.rxSocket = sock;
    d.rxRunning.store (true, std::memory_order_release);
    d.clearError();

    const AoipRxConfig cfg = config;

    d.rxThread = std::thread ([this, sock, cfg]()
    {
        auto& implRef = *impl;
        const int sdpChannels = juce::jmax (1, cfg.numChannels);
        std::vector<std::uint8_t> receiveBuffer (65536);
        std::vector<float> decoded;

        bool haveSequence = false;
        std::uint16_t expectedSequence = 0;

        while (! implRef.rxStop.load (std::memory_order_acquire))
        {
            if (! net::waitReadable (sock, 10))
                continue;

            for (int packetIndex = 0; packetIndex < 32 && ! implRef.rxStop.load (std::memory_order_acquire);
                 ++packetIndex)
            {
                const std::ptrdiff_t received = net::recvFrom (sock, receiveBuffer.data(), receiveBuffer.size());
                if (received <= 0)
                    break;

                std::uint8_t payloadType = 0;
                std::uint16_t sequence = 0;
                std::uint32_t timestamp = 0;
                if (! eeq::audio::decodeRtpPacket (receiveBuffer.data(), static_cast<std::size_t> (received),
                                                   cfg.format, sdpChannels, payloadType, sequence, timestamp, decoded))
                    continue;

                implRef.rxPacketsReceived.fetch_add (1, std::memory_order_relaxed);

                if (! haveSequence)
                {
                    haveSequence = true;
                    expectedSequence = static_cast<std::uint16_t> (sequence + 1);
                }
                else
                {
                    const auto diff = static_cast<std::int16_t> (sequence - expectedSequence);
                    if (diff == 0)
                    {
                        expectedSequence = static_cast<std::uint16_t> (sequence + 1);
                    }
                    else if (diff > 0)
                    {
                        implRef.rxPacketsLost.fetch_add (static_cast<std::uint64_t> (static_cast<std::uint16_t> (diff)),
                                                         std::memory_order_relaxed);
                        expectedSequence = static_cast<std::uint16_t> (sequence + 1);
                    }
                    else if (diff < -1000)
                    {
                        // Sender likely restarted; re-sync sequence tracking to accept the new stream.
                        expectedSequence = static_cast<std::uint16_t> (sequence + 1);
                    }
                    else
                    {
                        implRef.rxOutOfOrder.fetch_add (1, std::memory_order_relaxed);
                        continue; // 遅れて届いたパケットは順序維持のため捨てる
                    }
                }

                const std::size_t frames = decoded.size() / static_cast<std::size_t> (sdpChannels);
                if (frames == 0)
                    continue;

                const std::size_t floats = frames * static_cast<std::size_t> (sdpChannels);
                if (implRef.rxRing.availableToWrite() < floats)
                {
                    implRef.rxOverruns.fetch_add (1, std::memory_order_relaxed);
                    continue;
                }

                const std::size_t wrote = implRef.rxRing.write (decoded.data(), floats);
                if (wrote < floats)
                    implRef.rxOverruns.fetch_add (1, std::memory_order_relaxed);

                const int fillFrames = static_cast<int> (implRef.rxRing.availableToRead() / static_cast<std::size_t> (sdpChannels));
                implRef.jitterFillSamples.store (fillFrames, std::memory_order_relaxed);

                const int target = implRef.rxJitterTargetFrames.load (std::memory_order_relaxed);
                if (target > 0 && ! implRef.rxPrebufferReady.load (std::memory_order_relaxed)
                    && fillFrames >= target)
                {
                    implRef.rxPrebufferReady.store (true, std::memory_order_release);
                }
            }
        }
    });

    return true;
}

void Aes67Transport::stopRx()
{
    auto& d = *impl;
    d.rxStop.store (true, std::memory_order_release);
    if (d.rxThread.joinable())
        d.rxThread.join();
    if (d.rxSocket != net::kInvalidSocket)
    {
        net::closeSocket (d.rxSocket);
        d.rxSocket = net::kInvalidSocket;
    }
    d.rxRunning.store (false, std::memory_order_release);
    d.rxPrebufferReady.store (false, std::memory_order_release);
    d.stopInternalPtpIfIdle();
}

// ---- SAP discovery ----

bool Aes67Transport::startSapDiscovery (const juce::String& bindInterfaceIp,
                                        const juce::String& sapAddress,
                                        int sapPort)
{
    stopSapDiscovery();
    auto& d = *impl;

    if (! net::ensureSocketsInitialized())
    {
        d.setError ("Socket initialization failed");
        return false;
    }

    if (sapPort <= 0 || sapPort > 65535)
    {
        d.setError ("Invalid SAP port");
        return false;
    }

    bool sapOk = false;
    (void) net::parseIpv4NetOrder (sapAddress, &sapOk);
    if (! sapOk)
    {
        d.setError ("Invalid SAP address");
        return false;
    }

    const bool multicast = net::isMulticastIpv4Text (sapAddress);

    if (bindInterfaceIp.trim().isNotEmpty())
    {
        bool bindOk = false;
        (void) net::parseIpv4NetOrder (bindInterfaceIp, &bindOk);
        if (! bindOk)
        {
            d.setError ("Invalid SAP bind interface address");
            return false;
        }
    }

    const juce::String effectiveBindIp = resolveEffectiveInterfaceIp (bindInterfaceIp, multicast);

    const net::SocketHandle sock = net::createUdpSocket();
    if (sock == net::kInvalidSocket)
    {
        d.setError ("Failed to create SAP socket (" + juce::String (net::lastSocketError()) + ")");
        return false;
    }

    (void) net::setReuseAddrPort (sock);

    const juce::String bindIpForSocket = multicast ? juce::String() : sapAddress;
    if (! net::bindUdp (sock, bindIpForSocket, static_cast<std::uint16_t> (sapPort)))
    {
        const int code = net::lastSocketError();
        net::closeSocket (sock);
        d.setError ("Failed to bind SAP socket (" + juce::String (code) + ")");
        return false;
    }

    if (multicast)
    {
        if (! net::joinMulticastGroup (sock, sapAddress, effectiveBindIp))
        {
            const int code = net::lastSocketError();
            net::closeSocket (sock);
            d.setError ("Failed to join SAP multicast group (" + juce::String (code) + ")");
            return false;
        }
    }

    (void) net::setNonBlocking (sock);

    {
        const std::lock_guard<std::mutex> lock (d.discoveredMutex);
        d.discovered.clear();
        d.msgIdHashToStreamId.clear();
    }

    d.sapStop.store (false, std::memory_order_release);
    d.sapSocket = sock;
    d.sapListening.store (true, std::memory_order_release);
    d.clearError();

    d.sapThread = std::thread ([this, sock]()
    {
        auto& implRef = *impl;
        std::vector<std::uint8_t> receiveBuffer (65536);
        auto nextExpiryCheck = std::chrono::steady_clock::now() + std::chrono::seconds (5);

        while (! implRef.sapStop.load (std::memory_order_acquire))
        {
            const auto now = std::chrono::steady_clock::now();
            if (now >= nextExpiryCheck)
            {
                implRef.expireStaleStreams (juce::Time::currentTimeMillis());
                nextExpiryCheck = now + std::chrono::seconds (5);
            }

            if (! net::waitReadable (sock, 10))
                continue;

            for (int packetIndex = 0; packetIndex < 32 && ! implRef.sapStop.load (std::memory_order_acquire);
                 ++packetIndex)
            {
                const std::ptrdiff_t received = net::recvFrom (sock, receiveBuffer.data(), receiveBuffer.size());
                if (received <= 0)
                    break;

                juce::String sdp;
                bool deletion = false;
                std::uint16_t msgIdHash = 0;
                if (! eeq::audio::parseSapPacket (receiveBuffer.data(), static_cast<std::size_t> (received),
                                                  sdp, deletion, &msgIdHash))
                    continue;

                AoipStreamInfo info;
                const bool parsed = sdp.isNotEmpty() && eeq::audio::parseSdp (sdp, info);
                if (deletion)
                {
                    implRef.removeDiscoveredByHashOrId (msgIdHash, parsed ? info.id : juce::String());
                    continue;
                }

                if (! parsed)
                    continue;

                info.lastSeenMs = juce::Time::currentTimeMillis();
                implRef.upsertDiscovered (info, msgIdHash);
            }
        }
    });

    return true;
}

void Aes67Transport::stopSapDiscovery()
{
    auto& d = *impl;
    d.sapStop.store (true, std::memory_order_release);
    if (d.sapThread.joinable())
        d.sapThread.join();
    if (d.sapSocket != net::kInvalidSocket)
    {
        net::closeSocket (d.sapSocket);
        d.sapSocket = net::kInvalidSocket;
    }
    d.sapListening.store (false, std::memory_order_release);
}

// ---- オーディオスレッド API（ロックフリー・アロケーションフリー）----

int Aes67Transport::pushTxInterleaved (const float* interleavedSamples, int numFrames) noexcept
{
    if (interleavedSamples == nullptr || numFrames <= 0)
        return 0;

    auto& d = *impl;
    if (! d.txRunning.load (std::memory_order_acquire))
        return 0;

    const int channels = d.txChannels.load (std::memory_order_relaxed);
    if (channels <= 0)
        return 0;

    const std::size_t freeFloats = d.txRing.availableToWrite();
    const std::size_t freeFrames = freeFloats / static_cast<std::size_t> (channels);
    const std::size_t framesToWrite = std::min (static_cast<std::size_t> (numFrames), freeFrames);
    if (framesToWrite == 0)
        return 0;

    const std::size_t written = d.txRing.write (interleavedSamples, framesToWrite * static_cast<std::size_t> (channels));
    return static_cast<int> (written / static_cast<std::size_t> (channels));
}

int Aes67Transport::popRxInterleaved (float* interleavedOut, int numFrames) noexcept
{
    if (interleavedOut == nullptr || numFrames <= 0)
        return 0;

    auto& d = *impl;
    if (! d.rxRunning.load (std::memory_order_acquire))
        return 0;

    const int channels = d.rxChannels.load (std::memory_order_relaxed);
    if (channels <= 0)
        return 0;

    if (! d.rxPrebufferReady.load (std::memory_order_acquire))
        return 0;

    std::size_t availableFrames = d.rxRing.availableToRead() / static_cast<std::size_t> (channels);
    if (availableFrames == 0)
    {
        d.rxUnderruns.fetch_add (1, std::memory_order_relaxed);
        d.jitterFillSamples.store (0, std::memory_order_relaxed);
        return 0;
    }

    // Drift-bounded trimming performed strictly on the single SPSC reader thread.
    const int targetFrames = d.rxJitterTargetFrames.load (std::memory_order_relaxed);
    const int maxFrames = d.rxJitterMaxFrames.load (std::memory_order_relaxed);
    if (targetFrames > 0 && maxFrames > targetFrames && availableFrames > static_cast<std::size_t> (maxFrames))
    {
        std::size_t framesToDrop = availableFrames - static_cast<std::size_t> (targetFrames);
        std::array<float, 1024> discardScratch {};
        const std::size_t maxChunkFrames = discardScratch.size() / static_cast<std::size_t> (channels);
        while (framesToDrop > 0 && maxChunkFrames > 0)
        {
            const std::size_t chunkFrames = std::min (framesToDrop, maxChunkFrames);
            const std::size_t droppedFloats = d.rxRing.read (discardScratch.data(),
                                                             chunkFrames * static_cast<std::size_t> (channels));
            if (droppedFloats == 0)
                break;
            framesToDrop -= droppedFloats / static_cast<std::size_t> (channels);
        }
        d.rxOverruns.fetch_add (1, std::memory_order_relaxed);
        availableFrames = d.rxRing.availableToRead() / static_cast<std::size_t> (channels);
    }

    const std::size_t wantFrames = std::min (static_cast<std::size_t> (numFrames), availableFrames);
    const std::size_t gotFloats = d.rxRing.read (interleavedOut, wantFrames * static_cast<std::size_t> (channels));
    const int framesOut = static_cast<int> (gotFloats / static_cast<std::size_t> (channels));

    d.jitterFillSamples.store (static_cast<int> (d.rxRing.availableToRead() / static_cast<std::size_t> (channels)),
                               std::memory_order_relaxed);

    if (framesOut < numFrames)
        d.rxUnderruns.fetch_add (1, std::memory_order_relaxed);

    return framesOut;
}

std::vector<AoipStreamInfo> Aes67Transport::getDiscoveredStreams() const
{
    const auto& d = *impl;
    const std::lock_guard<std::mutex> lock (d.discoveredMutex);
    return d.discovered;
}

AoipStats Aes67Transport::getStats() const
{
    return impl->makeStats();
}

// ---- 静的ヘルパのクラス経由フォワーダ ----

juce::String Aes67Transport::buildSdp (const AoipTxConfig& cfg,
                                       const juce::String& originIp,
                                       const juce::String& ptpClockId)
{
    return eeq::audio::buildSdp (cfg, originIp, ptpClockId);
}

bool Aes67Transport::parseSdp (const juce::String& sdp, AoipStreamInfo& out)
{
    return eeq::audio::parseSdp (sdp, out);
}

std::vector<std::uint8_t> Aes67Transport::buildSapPacket (const juce::String& sdp,
                                                          const juce::String& originIp,
                                                          std::uint16_t msgIdHash,
                                                          bool deletion)
{
    return eeq::audio::buildSapPacket (sdp, originIp, msgIdHash, deletion);
}

bool Aes67Transport::parseSapPacket (const std::uint8_t* data,
                                     size_t len,
                                     juce::String& sdpOut,
                                     bool& isDeletionOut,
                                     std::uint16_t* msgIdHashOut)
{
    return eeq::audio::parseSapPacket (data, len, sdpOut, isDeletionOut, msgIdHashOut);
}

void Aes67Transport::encodeRtpPacket (std::uint8_t payloadType,
                                      std::uint16_t seq,
                                      std::uint32_t timestamp,
                                      std::uint32_t ssrc,
                                      AoipSampleFormat format,
                                      const float* interleaved,
                                      int numFrames,
                                      int numChannels,
                                      std::vector<std::uint8_t>& outPacket)
{
    eeq::audio::encodeRtpPacket (payloadType, seq, timestamp, ssrc, format, interleaved,
                                 numFrames, numChannels, outPacket);
}

bool Aes67Transport::decodeRtpPacket (const std::uint8_t* data,
                                      size_t len,
                                      AoipSampleFormat format,
                                      int expectedChannels,
                                      std::uint8_t& payloadTypeOut,
                                      std::uint16_t& seqOut,
                                      std::uint32_t& timestampOut,
                                      std::vector<float>& interleavedOut)
{
    return eeq::audio::decodeRtpPacket (data, len, format, expectedChannels,
                                        payloadTypeOut, seqOut, timestampOut, interleavedOut);
}

} // namespace eeq::audio
