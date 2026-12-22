// クロスプラットフォーム UDP ソケットのため、Windows では winsock2.h / ws2tcpip.h を
// 他の全ヘッダより先頭で include する（windows.h との衝突回避）。
#if defined (_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
 #if defined (_MSC_VER)
  #pragma comment (lib, "ws2_32.lib")
 #endif
#else
 #include <arpa/inet.h>
 #include <cerrno>
 #include <fcntl.h>
 #include <netinet/in.h>
 #include <poll.h>
 #include <sys/socket.h>
 #include <unistd.h>
#endif

#include "Aes67Transport.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>

namespace eeq::audio
{

namespace
{

#ifdef _WIN32
using SocketHandle = SOCKET;
const SocketHandle invalidSocket = INVALID_SOCKET;

struct WsaSession
{
    WsaSession() noexcept
    {
        WSADATA data {};
        ok = (::WSAStartup (MAKEWORD (2, 2), &data) == 0);
    }

    ~WsaSession()
    {
        if (ok)
            ::WSACleanup();
    }

    bool ok = false;
};

bool ensureWinsock() noexcept
{
    static WsaSession session;
    return session.ok;
}
#else
using SocketHandle = int;
const SocketHandle invalidSocket = -1;

bool ensureWinsock() noexcept
{
    return true;
}
#endif

void closeSocket (SocketHandle s) noexcept
{
    if (s == invalidSocket)
        return;

#ifdef _WIN32
    ::closesocket (s);
#else
    ::close (s);
#endif
}

int lastSocketError() noexcept
{
#ifdef _WIN32
    return (int) ::WSAGetLastError();
#else
    return errno;
#endif
}

int setSockOpt (SocketHandle s, int level, int option, const void* value, int valueLen) noexcept
{
#ifdef _WIN32
    return ::setsockopt (s, level, option, reinterpret_cast<const char*> (value), valueLen);
#else
    return ::setsockopt (s, level, option, value, static_cast<socklen_t> (valueLen));
#endif
}

bool parseIpv4 (const juce::String& text, in_addr& out) noexcept
{
    const auto trimmed = text.trim();
    if (trimmed.isEmpty())
        return false;

    in_addr parsed {};
#ifdef _WIN32
    if (::InetPtonA (AF_INET, trimmed.toRawUTF8(), &parsed) != 1)
        return false;
#else
    if (::inet_pton (AF_INET, trimmed.toRawUTF8(), &parsed) != 1)
        return false;
#endif
    out = parsed;
    return true;
}

bool isMulticastIpv4 (const in_addr& address) noexcept
{
    const std::uint32_t hostOrder = ntohl (address.s_addr);
    const std::uint32_t firstOctet = (hostOrder >> 24) & 0xFFu;
    return firstOctet >= 224u && firstOctet <= 239u;
}

void setNonBlocking (SocketHandle s) noexcept
{
#ifdef _WIN32
    u_long mode = 1;
    ::ioctlsocket (s, FIONBIO, &mode);
#else
    const int flags = ::fcntl (s, F_GETFL, 0);
    if (flags >= 0)
        ::fcntl (s, F_SETFL, flags | O_NONBLOCK);
#endif
}

bool waitReadable (SocketHandle s, int timeoutMs) noexcept
{
#ifdef _WIN32
    fd_set readSet;
    FD_ZERO (&readSet);
    FD_SET (s, &readSet);
    timeval tv {};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    const int result = ::select (0, &readSet, nullptr, nullptr, &tv);
    return result > 0 && FD_ISSET (s, &readSet) != 0;
#else
    pollfd descriptor {};
    descriptor.fd = s;
    descriptor.events = POLLIN;
    const int result = ::poll (&descriptor, 1, timeoutMs);
    return result > 0 && (descriptor.revents & (POLLIN | POLLERR | POLLHUP)) != 0;
#endif
}

std::ptrdiff_t recvFromSocket (SocketHandle s, void* buffer, int bufferLen, sockaddr_in& from) noexcept
{
#ifdef _WIN32
    int fromLen = (int) sizeof (from);
    const int result = ::recvfrom (s, static_cast<char*> (buffer), bufferLen, 0,
                                   reinterpret_cast<sockaddr*> (&from), &fromLen);
    return (std::ptrdiff_t) result;
#else
    socklen_t fromLen = (socklen_t) sizeof (from);
    const ssize_t result = ::recvfrom (s, buffer, (size_t) bufferLen, 0,
                                       reinterpret_cast<sockaddr*> (&from), &fromLen);
    return (std::ptrdiff_t) result;
#endif
}

int bindSocket (SocketHandle s, const sockaddr_in& address) noexcept
{
#ifdef _WIN32
    return ::bind (s, reinterpret_cast<const sockaddr*> (&address), (int) sizeof (address));
#else
    return ::bind (s, reinterpret_cast<const sockaddr*> (&address), (socklen_t) sizeof (address));
#endif
}

int sendToSocket (SocketHandle s, const void* data, int dataLen, const sockaddr_in& destination) noexcept
{
#ifdef _WIN32
    return ::sendto (s, static_cast<const char*> (data), dataLen, 0,
                     reinterpret_cast<const sockaddr*> (&destination), (int) sizeof (destination));
#else
    return (int) ::sendto (s, data, (size_t) dataLen, 0,
                           reinterpret_cast<const sockaddr*> (&destination),
                           (socklen_t) sizeof (destination));
#endif
}

std::uint16_t computeMsgIdHash (const juce::String& text) noexcept
{
    std::uint32_t hash = 2166136261u;
    const char* utf8 = text.toRawUTF8();
    for (const unsigned char* p = reinterpret_cast<const unsigned char*> (utf8); p != nullptr && *p != 0; ++p)
    {
        hash ^= (std::uint32_t) *p;
        hash *= 16777619u;
    }
    return (std::uint16_t) ((hash >> 16) ^ (hash & 0xFFFFu));
}

void writeBe16 (std::uint8_t* dest, std::uint16_t value) noexcept
{
    dest[0] = (std::uint8_t) ((value >> 8) & 0xFFu);
    dest[1] = (std::uint8_t) (value & 0xFFu);
}

void writeBe32 (std::uint8_t* dest, std::uint32_t value) noexcept
{
    dest[0] = (std::uint8_t) ((value >> 24) & 0xFFu);
    dest[1] = (std::uint8_t) ((value >> 16) & 0xFFu);
    dest[2] = (std::uint8_t) ((value >> 8) & 0xFFu);
    dest[3] = (std::uint8_t) (value & 0xFFu);
}

std::uint16_t readBe16 (const std::uint8_t* src) noexcept
{
    return (std::uint16_t) (((std::uint16_t) src[0] << 8) | (std::uint16_t) src[1]);
}

std::uint32_t readBe32 (const std::uint8_t* src) noexcept
{
    return ((std::uint32_t) src[0] << 24)
         | ((std::uint32_t) src[1] << 16)
         | ((std::uint32_t) src[2] << 8)
         | (std::uint32_t) src[3];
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
    const juce::String clockId = ptpClockId.isNotEmpty() ? ptpClockId
                                                         : juce::String ("00-00-00-FF-FE-00-00-00");
    const juce::String multicast = cfg.multicastAddress.isNotEmpty() ? cfg.multicastAddress
                                                                     : juce::String ("239.69.10.1");

    const double ptimeMs = (double) samplesPerPacket * 1000.0 / (double) sampleRate;
    const juce::String ptimeText = std::abs (ptimeMs - std::round (ptimeMs)) < 1.0e-6
                                       ? juce::String ((int) std::llround (ptimeMs))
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
    sdp << "a=ts-refclk:ptp=IEEE1588-2008:" << clockId << "\r\n";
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
                ptpClockId = rest.substring (colon + 1).trim();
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
            const int samples = (int) std::llround (ptimeMs * (double) info.sampleRate / 1000.0);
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
    packet.reserve (28 + (size_t) sdp.getNumBytesAsUTF8());

    const std::uint8_t flags = (std::uint8_t) (0x20u | (deletion ? 0x04u : 0x00u)); // V=1, T=deletion
    packet.push_back (flags);
    packet.push_back (0); // authentication length (32-bit words)
    packet.push_back ((std::uint8_t) ((msgIdHash >> 8) & 0xFFu));
    packet.push_back ((std::uint8_t) (msgIdHash & 0xFFu));

    in_addr origin {};
    if (! parseIpv4 (originIp, origin))
        origin.s_addr = htonl (INADDR_ANY);

    const auto* originBytes = reinterpret_cast<const std::uint8_t*> (&origin.s_addr);
    for (int i = 0; i < 4; ++i)
        packet.push_back (originBytes[i]);

    static const char payloadType[] = "application/sdp";
    for (size_t i = 0; i < sizeof (payloadType); ++i) // NUL 終端を含む 16 バイト
        packet.push_back ((std::uint8_t) payloadType[i]);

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

    if (data == nullptr || len < 8)
        return false;

    const std::uint8_t flags = data[0];
    const std::uint8_t version = (std::uint8_t) ((flags >> 5) & 0x07u);
    if (version != 1)
        return false;

    const bool isIpv6 = (flags & 0x10u) != 0;
    const bool deletion = (flags & 0x04u) != 0;
    const std::uint8_t authWords = data[1];

    std::size_t pos = 4u + (isIpv6 ? 16u : 4u);
    pos += (std::size_t) authWords * 4u;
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
            reinterpret_cast<const char*> (data + typeStart), (int) (typeEnd - typeStart));
        if (! payloadType.equalsIgnoreCase ("application/sdp"))
            return false;

        std::size_t advance = (typeEnd - typeStart) + 1u; // NUL を含む
        advance = (advance + 3u) & ~(std::size_t) 3u;     // 32-bit 境界へパディング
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
                                         (int) (len - pos));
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
    const size_t bytesPerSample = (format == AoipSampleFormat::pcm16Be) ? 2u : 3u;
    const size_t totalSamples = (size_t) frames * (size_t) channels;
    const size_t payloadBytes = totalSamples * bytesPerSample;

    outPacket.resize (12u + payloadBytes);
    outPacket[0] = 0x80; // V=2, P=0, X=0, CC=0
    outPacket[1] = (std::uint8_t) (payloadType & 0x7Fu);
    writeBe16 (outPacket.data() + 2, seq);
    writeBe32 (outPacket.data() + 4, timestamp);
    writeBe32 (outPacket.data() + 8, ssrc);

    std::uint8_t* dest = outPacket.data() + 12u;
    for (size_t i = 0; i < totalSamples; ++i)
    {
        float sample = interleaved[i];
        if (! std::isfinite (sample))
            sample = 0.0f;
        sample = std::clamp (sample, -1.0f, 1.0f);

        if (format == AoipSampleFormat::pcm16Be)
        {
            const long rounded = std::lround ((double) sample * 32767.0);
            const int value = (int) std::clamp<long> (rounded, -32768L, 32767L);
            writeBe16 (dest, (std::uint16_t) (std::int16_t) value);
            dest += 2;
        }
        else
        {
            const long long rounded = std::llround ((double) sample * 8388607.0);
            const long long clamped = std::clamp<long long> (rounded, -8388608LL, 8388607LL);
            const std::uint32_t bits = (std::uint32_t) (std::int32_t) clamped;
            dest[0] = (std::uint8_t) ((bits >> 16) & 0xFFu);
            dest[1] = (std::uint8_t) ((bits >> 8) & 0xFFu);
            dest[2] = (std::uint8_t) (bits & 0xFFu);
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

    payloadTypeOut = (std::uint8_t) (data[1] & 0x7Fu);
    seqOut = readBe16 (data + 2);
    timestampOut = readBe32 (data + 4);

    size_t headerLen = 12u + (size_t) csrcCount * 4u;
    if (headerLen > len)
        return false;

    if (hasExtension)
    {
        if (headerLen + 4u > len)
            return false;
        const std::uint16_t extensionWords = readBe16 (data + headerLen + 2u);
        headerLen += 4u + (size_t) extensionWords * 4u;
        if (headerLen > len)
            return false;
    }

    size_t payloadLen = len - headerLen;
    if (hasPadding && payloadLen > 0)
    {
        const size_t padding = data[len - 1];
        if (padding == 0 || padding > payloadLen)
            return false;
        payloadLen -= padding;
    }

    const size_t bytesPerSample = (format == AoipSampleFormat::pcm16Be) ? 2u : 3u;
    const size_t bytesPerFrame = bytesPerSample * (size_t) expectedChannels;
    if (payloadLen % bytesPerFrame != 0)
        return false;

    const size_t frames = payloadLen / bytesPerFrame;
    const size_t totalSamples = frames * (size_t) expectedChannels;
    interleavedOut.resize (totalSamples);

    const std::uint8_t* src = data + headerLen;
    for (size_t i = 0; i < totalSamples; ++i)
    {
        float value = 0.0f;
        if (format == AoipSampleFormat::pcm16Be)
        {
            const std::int16_t sample = (std::int16_t) readBe16 (src);
            value = (float) sample / 32768.0f;
            src += 2;
        }
        else
        {
            std::uint32_t bits = ((std::uint32_t) src[0] << 16)
                               | ((std::uint32_t) src[1] << 8)
                               | (std::uint32_t) src[2];
            if ((bits & 0x800000u) != 0)
                bits |= 0xFF000000u;
            const std::int32_t sample = (std::int32_t) bits;
            value = (float) ((double) sample / 8388608.0);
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
    std::atomic<bool> rxPrebufferReady { false };

    std::atomic<bool> txRunning { false };
    std::atomic<bool> rxRunning { false };
    std::atomic<bool> sapListening { false };
    std::atomic<bool> txStop { false };
    std::atomic<bool> rxStop { false };
    std::atomic<bool> sapStop { false };

    std::atomic<std::uint64_t> txPacketsSent { 0 };
    std::atomic<std::uint64_t> rxPacketsReceived { 0 };
    std::atomic<std::uint64_t> rxPacketsLost { 0 };
    std::atomic<std::uint64_t> rxOutOfOrder { 0 };
    std::atomic<std::uint64_t> rxUnderruns { 0 };
    std::atomic<std::uint64_t> rxOverruns { 0 };
    std::atomic<int> jitterFillSamples { 0 };

    mutable std::mutex errorMutex;
    juce::String lastError;

    mutable std::mutex discoveredMutex;
    std::vector<AoipStreamInfo> discovered;

    std::thread txThread;
    std::thread rxThread;
    std::thread sapThread;

    SocketHandle txSocket = invalidSocket;
    SocketHandle rxSocket = invalidSocket;
    SocketHandle sapSocket = invalidSocket;

    void setError (const juce::String& message)
    {
        const std::lock_guard<std::mutex> lock (errorMutex);
        lastError = message;
    }

    void clearError()
    {
        setError (juce::String());
    }

    void upsertDiscovered (const AoipStreamInfo& info)
    {
        const std::lock_guard<std::mutex> lock (discoveredMutex);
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

    void removeDiscovered (const juce::String& id)
    {
        const std::lock_guard<std::mutex> lock (discoveredMutex);
        discovered.erase (std::remove_if (discovered.begin(), discovered.end(),
                                          [&id] (const AoipStreamInfo& s) { return s.id == id; }),
                          discovered.end());
    }

    AoipStats makeStats() const
    {
        AoipStats stats;
        stats.txPacketsSent = txPacketsSent.load (std::memory_order_relaxed);
        stats.rxPacketsReceived = rxPacketsReceived.load (std::memory_order_relaxed);
        stats.rxPacketsLost = rxPacketsLost.load (std::memory_order_relaxed);
        stats.rxOutOfOrder = rxOutOfOrder.load (std::memory_order_relaxed);
        stats.rxUnderruns = rxUnderruns.load (std::memory_order_relaxed);
        stats.rxOverruns = rxOverruns.load (std::memory_order_relaxed);
        stats.jitterFillSamples = jitterFillSamples.load (std::memory_order_relaxed);
        stats.txRunning = txRunning.load (std::memory_order_acquire);
        stats.rxRunning = rxRunning.load (std::memory_order_acquire);
        stats.sapListening = sapListening.load (std::memory_order_acquire);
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
}

juce::String Aes67Transport::backendName() const
{
    return juce::String ("AES67 (built-in RTP/SAP)");
}

// ---- TX ----

bool Aes67Transport::startTx (const AoipTxConfig& config)
{
    stopTx();
    auto& d = *impl;

    if (! ensureWinsock())
    {
        d.setError ("Winsock initialization failed");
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

    in_addr destination {};
    if (! parseIpv4 (config.multicastAddress, destination))
    {
        d.setError ("Invalid TX destination address");
        return false;
    }

    in_addr bindAddress {};
    const bool hasBind = config.bindInterfaceIp.isNotEmpty();
    if (hasBind && ! parseIpv4 (config.bindInterfaceIp, bindAddress))
    {
        d.setError ("Invalid TX bind interface address");
        return false;
    }

    const SocketHandle sock = ::socket (AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == invalidSocket)
    {
        d.setError ("Failed to create TX socket (" + juce::String (lastSocketError()) + ")");
        return false;
    }

    sockaddr_in local {};
    local.sin_family = AF_INET;
    local.sin_port = htons (0);
    local.sin_addr.s_addr = hasBind ? bindAddress.s_addr : htonl (INADDR_ANY);
    if (bindSocket (sock, local) != 0)
    {
        const int code = lastSocketError();
        closeSocket (sock);
        d.setError ("Failed to bind TX socket (" + juce::String (code) + ")");
        return false;
    }

    const int ttl = juce::jlimit (1, 255, config.ttl);
    if (isMulticastIpv4 (destination))
    {
        unsigned char ttlValue = (unsigned char) ttl;
        setSockOpt (sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttlValue, (int) sizeof (ttlValue));
        unsigned char loopValue = 1;
        setSockOpt (sock, IPPROTO_IP, IP_MULTICAST_LOOP, &loopValue, (int) sizeof (loopValue));
        if (hasBind)
            setSockOpt (sock, IPPROTO_IP, IP_MULTICAST_IF, &bindAddress, (int) sizeof (bindAddress));
    }

    setNonBlocking (sock);

    d.txRing.reset();
    d.txChannels.store (config.numChannels, std::memory_order_release);
    d.txPacketsSent.store (0, std::memory_order_relaxed);
    d.txStop.store (false, std::memory_order_release);
    d.txSocket = sock;
    d.txRunning.store (true, std::memory_order_release);
    d.clearError();

    const AoipTxConfig cfg = config;
    const bool hasBindCopy = hasBind;
    const in_addr bindCopy = bindAddress;

    d.txThread = std::thread ([this, sock, cfg, destination, hasBindCopy, bindCopy]()
    {
        auto& implRef = *impl;
        const int channels = juce::jmax (1, cfg.numChannels);
        const int framesPerPacket = juce::jmax (1, cfg.samplesPerPacket);
        const double sampleRate = cfg.sampleRate > 0 ? (double) cfg.sampleRate : 48000.0;

        auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration> (
            std::chrono::duration<double> ((double) framesPerPacket / sampleRate));
        if (interval.count() <= 0)
            interval = std::chrono::milliseconds (1);
        const auto safeInterval = interval;

        sockaddr_in dest {};
        dest.sin_family = AF_INET;
        dest.sin_port = htons ((unsigned short) cfg.port);
        dest.sin_addr = destination;

        std::vector<std::uint8_t> packet;
        packet.reserve (12u + (size_t) framesPerPacket * (size_t) channels * 3u);
        std::vector<float> txBuffer ((size_t) framesPerPacket * (size_t) channels, 0.0f);

        std::uint16_t sequence = 0;
        std::uint32_t timestamp = 0;
        const std::uint32_t ssrc = 0x45455131u; // "EEQ1"

        // SAP アナウンス用ソケット（TX スレッドが所有・終了時に削除パケット送信）
        SocketHandle sapSndSocket = invalidSocket;
        in_addr sapDestination {};
        bool sapSendReady = false;

        if (cfg.sapAnnounceEnabled && cfg.sapPort > 0 && cfg.sapPort <= 65535
            && parseIpv4 (cfg.sapAddress, sapDestination))
        {
            sapSndSocket = ::socket (AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sapSndSocket != invalidSocket)
            {
                sockaddr_in sapLocal {};
                sapLocal.sin_family = AF_INET;
                sapLocal.sin_port = htons (0);
                sapLocal.sin_addr.s_addr = hasBindCopy ? bindCopy.s_addr : htonl (INADDR_ANY);

                if (bindSocket (sapSndSocket, sapLocal) == 0)
                {
                    if (isMulticastIpv4 (sapDestination))
                    {
                        unsigned char ttlValue = 32;
                        setSockOpt (sapSndSocket, IPPROTO_IP, IP_MULTICAST_TTL, &ttlValue, (int) sizeof (ttlValue));
                        unsigned char loopValue = 1;
                        setSockOpt (sapSndSocket, IPPROTO_IP, IP_MULTICAST_LOOP, &loopValue, (int) sizeof (loopValue));
                        if (hasBindCopy)
                            setSockOpt (sapSndSocket, IPPROTO_IP, IP_MULTICAST_IF, &bindCopy, (int) sizeof (bindCopy));
                    }
                    setNonBlocking (sapSndSocket);
                    sapSendReady = true;
                }
                else
                {
                    implRef.setError ("Failed to initialize SAP announce socket (" + juce::String (lastSocketError()) + ")");
                    closeSocket (sapSndSocket);
                    sapSndSocket = invalidSocket;
                }
            }
            else
            {
                implRef.setError ("Failed to initialize SAP announce socket (" + juce::String (lastSocketError()) + ")");
            }
        }

        const juce::String originIp = cfg.bindInterfaceIp.isNotEmpty()
                                          ? cfg.bindInterfaceIp
                                          : juce::String ("127.0.0.1");
        const juce::String sdp = eeq::audio::buildSdp (cfg, originIp);
        const std::uint16_t msgIdHash = computeMsgIdHash (
            cfg.streamName + ":" + cfg.multicastAddress + ":" + juce::String (cfg.port));

        auto sendSapAnnounce = [&] (bool deletion)
        {
            if (! sapSendReady || sapSndSocket == invalidSocket)
                return;

            const auto sapPacket = eeq::audio::buildSapPacket (sdp, originIp, msgIdHash, deletion);
            sockaddr_in to {};
            to.sin_family = AF_INET;
            to.sin_port = htons ((unsigned short) cfg.sapPort);
            to.sin_addr = sapDestination;
            sendToSocket (sapSndSocket, sapPacket.data(), (int) sapPacket.size(), to);
        };

        sendSapAnnounce (false);
        auto nextSapTime = std::chrono::steady_clock::now() + std::chrono::seconds (1);
        auto nextSendTime = std::chrono::steady_clock::now();

        while (! implRef.txStop.load (std::memory_order_acquire))
        {
            auto now = std::chrono::steady_clock::now();

            if (sapSendReady && now >= nextSapTime)
            {
                sendSapAnnounce (false);
                nextSapTime += std::chrono::seconds (1);
                if (nextSapTime < now)
                    nextSapTime = now + std::chrono::seconds (1);
            }

            if (now >= nextSendTime)
            {
                std::fill (txBuffer.begin(), txBuffer.end(), 0.0f);
                const size_t wantFloats = (size_t) framesPerPacket * (size_t) channels;
                (void) implRef.txRing.read (txBuffer.data(), wantFloats);

                eeq::audio::encodeRtpPacket ((std::uint8_t) cfg.payloadType, sequence, timestamp, ssrc,
                                             cfg.format, txBuffer.data(), framesPerPacket, channels, packet);

                if (sendToSocket (sock, packet.data(), (int) packet.size(), dest) > 0)
                    implRef.txPacketsSent.fetch_add (1, std::memory_order_relaxed);

                ++sequence;
                timestamp += (std::uint32_t) framesPerPacket;
                nextSendTime += safeInterval;
                if (nextSendTime < now - std::chrono::milliseconds (100))
                    nextSendTime = now + safeInterval;
            }

            auto wakeTime = nextSendTime;
            if (sapSendReady && nextSapTime < wakeTime)
                wakeTime = nextSapTime;

            const auto nowAfter = std::chrono::steady_clock::now();
            auto waitDuration = wakeTime > nowAfter
                                    ? wakeTime - nowAfter
                                    : std::chrono::steady_clock::duration::zero();

            const auto maxWait = std::chrono::milliseconds (5);
            if (waitDuration > maxWait)
                waitDuration = maxWait;

            if (waitDuration > std::chrono::steady_clock::duration::zero())
                std::this_thread::sleep_for (waitDuration);
            else
                std::this_thread::yield();
        }

        if (sapSendReady)
        {
            sendSapAnnounce (true); // 停止時は SAP 削除パケットを送る
            closeSocket (sapSndSocket);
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
    if (d.txSocket != invalidSocket)
    {
        closeSocket (d.txSocket);
        d.txSocket = invalidSocket;
    }
    d.txRunning.store (false, std::memory_order_release);
}

// ---- RX ----

bool Aes67Transport::startRx (const AoipRxConfig& config)
{
    stopRx();
    auto& d = *impl;

    if (! ensureWinsock())
    {
        d.setError ("Winsock initialization failed");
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

    in_addr destination {};
    if (! parseIpv4 (config.multicastAddress, destination))
    {
        d.setError ("Invalid RX multicast address");
        return false;
    }

    const bool multicast = isMulticastIpv4 (destination);

    in_addr bindAddress {};
    const bool hasBind = config.bindInterfaceIp.isNotEmpty();
    if (hasBind && ! parseIpv4 (config.bindInterfaceIp, bindAddress))
    {
        d.setError ("Invalid RX bind interface address");
        return false;
    }

    const SocketHandle sock = ::socket (AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == invalidSocket)
    {
        d.setError ("Failed to create RX socket (" + juce::String (lastSocketError()) + ")");
        return false;
    }

    const int reuse = 1;
    setSockOpt (sock, SOL_SOCKET, SO_REUSEADDR, &reuse, (int) sizeof (reuse));
#ifdef SO_REUSEPORT
    setSockOpt (sock, SOL_SOCKET, SO_REUSEPORT, &reuse, (int) sizeof (reuse));
#endif

    sockaddr_in local {};
    local.sin_family = AF_INET;
    local.sin_port = htons ((unsigned short) config.port);
    if (multicast)
        local.sin_addr.s_addr = hasBind ? bindAddress.s_addr : htonl (INADDR_ANY);
    else
        local.sin_addr = destination;

    if (bindSocket (sock, local) != 0)
    {
        const int code = lastSocketError();
        closeSocket (sock);
        d.setError ("Failed to bind RX socket (" + juce::String (code) + ")");
        return false;
    }

    if (multicast)
    {
        ip_mreq membership {};
        membership.imr_multiaddr = destination;
        membership.imr_interface.s_addr = hasBind ? bindAddress.s_addr : htonl (INADDR_ANY);
        if (setSockOpt (sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, (int) sizeof (membership)) != 0)
        {
            const int code = lastSocketError();
            closeSocket (sock);
            d.setError ("Failed to join RX multicast group (" + juce::String (code) + ")");
            return false;
        }
    }

    setNonBlocking (sock);

    const int channels = juce::jmax (1, config.numChannels);
    const int jitterMs = juce::jlimit (0, 60, config.jitterBufferMs);
    int targetFrames = 0;
    if (jitterMs > 0)
    {
        targetFrames = juce::jmax (1, (int) std::llround (
            (double) jitterMs * (double) config.sampleRate / 1000.0));
        const int maxFrames = (int) (SpscFloatRing::capacity / (size_t) channels);
        targetFrames = juce::jmin (targetFrames, juce::jmax (1, maxFrames));
    }

    d.rxRing.reset();
    d.rxChannels.store (channels, std::memory_order_release);
    d.rxJitterTargetFrames.store (targetFrames, std::memory_order_release);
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
            if (! waitReadable (sock, 10))
                continue;

            for (int packetIndex = 0; packetIndex < 32 && ! implRef.rxStop.load (std::memory_order_acquire);
                 ++packetIndex)
            {
                sockaddr_in from {};
                const std::ptrdiff_t received = recvFromSocket (sock, receiveBuffer.data(),
                                                                (int) receiveBuffer.size(), from);
                if (received <= 0)
                    break;

                std::uint8_t payloadType = 0;
                std::uint16_t sequence = 0;
                std::uint32_t timestamp = 0;
                if (! eeq::audio::decodeRtpPacket (receiveBuffer.data(), (size_t) received, cfg.format,
                                                   sdpChannels, payloadType, sequence, timestamp, decoded))
                    continue;

                implRef.rxPacketsReceived.fetch_add (1, std::memory_order_relaxed);

                if (! haveSequence)
                {
                    haveSequence = true;
                    expectedSequence = (std::uint16_t) (sequence + 1);
                }
                else
                {
                    const std::int16_t diff = (std::int16_t) (sequence - expectedSequence);
                    if (diff == 0)
                    {
                        expectedSequence = (std::uint16_t) (sequence + 1);
                    }
                    else if (diff > 0)
                    {
                        implRef.rxPacketsLost.fetch_add ((std::uint64_t) (std::uint16_t) diff,
                                                         std::memory_order_relaxed);
                        expectedSequence = (std::uint16_t) (sequence + 1);
                    }
                    else
                    {
                        implRef.rxOutOfOrder.fetch_add (1, std::memory_order_relaxed);
                        continue; // 遅れて届いたパケットは順序維持のため捨てる
                    }
                }

                const size_t frames = decoded.size() / (size_t) sdpChannels;
                if (frames == 0)
                    continue;

                const size_t floats = frames * (size_t) sdpChannels;
                if (implRef.rxRing.availableToWrite() < floats)
                {
                    implRef.rxOverruns.fetch_add (1, std::memory_order_relaxed);
                    continue;
                }

                const size_t wrote = implRef.rxRing.write (decoded.data(), floats);
                if (wrote < floats)
                    implRef.rxOverruns.fetch_add (1, std::memory_order_relaxed);

                const int fillFrames = (int) (implRef.rxRing.availableToRead() / (size_t) sdpChannels);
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
    if (d.rxSocket != invalidSocket)
    {
        closeSocket (d.rxSocket);
        d.rxSocket = invalidSocket;
    }
    d.rxRunning.store (false, std::memory_order_release);
    d.rxPrebufferReady.store (false, std::memory_order_release);
}

// ---- SAP discovery ----

bool Aes67Transport::startSapDiscovery (const juce::String& bindInterfaceIp,
                                        const juce::String& sapAddress,
                                        int sapPort)
{
    stopSapDiscovery();
    auto& d = *impl;

    if (! ensureWinsock())
    {
        d.setError ("Winsock initialization failed");
        return false;
    }

    if (sapPort <= 0 || sapPort > 65535)
    {
        d.setError ("Invalid SAP port");
        return false;
    }

    in_addr sapGroup {};
    if (! parseIpv4 (sapAddress, sapGroup))
    {
        d.setError ("Invalid SAP address");
        return false;
    }

    const bool multicast = isMulticastIpv4 (sapGroup);

    in_addr bindAddress {};
    const bool hasBind = bindInterfaceIp.isNotEmpty();
    if (hasBind && ! parseIpv4 (bindInterfaceIp, bindAddress))
    {
        d.setError ("Invalid SAP bind interface address");
        return false;
    }

    const SocketHandle sock = ::socket (AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == invalidSocket)
    {
        d.setError ("Failed to create SAP socket (" + juce::String (lastSocketError()) + ")");
        return false;
    }

    const int reuse = 1;
    setSockOpt (sock, SOL_SOCKET, SO_REUSEADDR, &reuse, (int) sizeof (reuse));
#ifdef SO_REUSEPORT
    setSockOpt (sock, SOL_SOCKET, SO_REUSEPORT, &reuse, (int) sizeof (reuse));
#endif

    sockaddr_in local {};
    local.sin_family = AF_INET;
    local.sin_port = htons ((unsigned short) sapPort);
    if (multicast)
        local.sin_addr.s_addr = hasBind ? bindAddress.s_addr : htonl (INADDR_ANY);
    else
        local.sin_addr = sapGroup;

    if (bindSocket (sock, local) != 0)
    {
        const int code = lastSocketError();
        closeSocket (sock);
        d.setError ("Failed to bind SAP socket (" + juce::String (code) + ")");
        return false;
    }

    if (multicast)
    {
        ip_mreq membership {};
        membership.imr_multiaddr = sapGroup;
        membership.imr_interface.s_addr = hasBind ? bindAddress.s_addr : htonl (INADDR_ANY);
        if (setSockOpt (sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, (int) sizeof (membership)) != 0)
        {
            const int code = lastSocketError();
            closeSocket (sock);
            d.setError ("Failed to join SAP multicast group (" + juce::String (code) + ")");
            return false;
        }
    }

    setNonBlocking (sock);

    {
        const std::lock_guard<std::mutex> lock (d.discoveredMutex);
        d.discovered.clear();
    }

    d.sapStop.store (false, std::memory_order_release);
    d.sapSocket = sock;
    d.sapListening.store (true, std::memory_order_release);
    d.clearError();

    d.sapThread = std::thread ([this, sock]()
    {
        auto& implRef = *impl;
        std::vector<std::uint8_t> receiveBuffer (65536);

        while (! implRef.sapStop.load (std::memory_order_acquire))
        {
            if (! waitReadable (sock, 10))
                continue;

            for (int packetIndex = 0; packetIndex < 32 && ! implRef.sapStop.load (std::memory_order_acquire);
                 ++packetIndex)
            {
                sockaddr_in from {};
                const std::ptrdiff_t received = recvFromSocket (sock, receiveBuffer.data(),
                                                                (int) receiveBuffer.size(), from);
                if (received <= 0)
                    break;

                juce::String sdp;
                bool deletion = false;
                std::uint16_t msgIdHash = 0;
                if (! eeq::audio::parseSapPacket (receiveBuffer.data(), (size_t) received,
                                                  sdp, deletion, &msgIdHash))
                    continue;

                AoipStreamInfo info;
                const bool parsed = eeq::audio::parseSdp (sdp, info);
                if (deletion)
                {
                    if (parsed && info.id.isNotEmpty())
                        implRef.removeDiscovered (info.id);
                    continue;
                }

                if (! parsed)
                    continue;

                info.lastSeenMs = juce::Time::currentTimeMillis();
                implRef.upsertDiscovered (info);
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
    if (d.sapSocket != invalidSocket)
    {
        closeSocket (d.sapSocket);
        d.sapSocket = invalidSocket;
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

    const size_t freeFloats = d.txRing.availableToWrite();
    const size_t freeFrames = freeFloats / (size_t) channels;
    const size_t framesToWrite = std::min ((size_t) numFrames, freeFrames);
    if (framesToWrite == 0)
        return 0;

    const size_t written = d.txRing.write (interleavedSamples, framesToWrite * (size_t) channels);
    return (int) (written / (size_t) channels);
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

    const size_t availableFloats = d.rxRing.availableToRead();
    const size_t availableFrames = availableFloats / (size_t) channels;
    if (availableFrames == 0)
    {
        d.rxUnderruns.fetch_add (1, std::memory_order_relaxed);
        d.jitterFillSamples.store (0, std::memory_order_relaxed);
        return 0;
    }

    const size_t wantFrames = std::min ((size_t) numFrames, availableFrames);
    const size_t gotFloats = d.rxRing.read (interleavedOut, wantFrames * (size_t) channels);
    const int framesOut = (int) (gotFloats / (size_t) channels);

    d.jitterFillSamples.store ((int) (d.rxRing.availableToRead() / (size_t) channels),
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
