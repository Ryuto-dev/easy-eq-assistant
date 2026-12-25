// Winsock ヘッダ衝突回避のため、ソケットユーティリティを先頭で include する。
#include "Audio/NetInterfaceUtils.h"
#include "Audio/DanteMdns.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace eeq::audio
{

namespace
{

constexpr std::uint16_t kTypeAny = 255;
constexpr std::uint32_t kDefaultTtl = 4500;
constexpr std::int64_t kDeviceExpiryMs = 180000;
constexpr std::size_t kMaxUdpPayload = 1200;
constexpr std::size_t kRecvBufSize = 4096;
constexpr int kMaxCompressionJumps = 16;

constexpr const char* kSvcArc = "_netaudio-arc._udp.local.";
constexpr const char* kSvcCmc = "_netaudio-cmc._udp.local.";
constexpr const char* kSvcChan = "_netaudio-chan._udp.local.";
constexpr const char* kSvcBund = "_netaudio-bund._udp.local.";
constexpr const char* kInAddrSuffix = "in-addr.local.";
constexpr const char* kOriginRecordName = "_inferno-response-origin.local.";

using SocketType = net::SocketHandle;

inline bool isSocketValid (SocketType s) noexcept
{
    return s != net::kInvalidSocket;
}

inline SocketType invalidSocketValue() noexcept
{
    return net::kInvalidSocket;
}

void appendU16Be (std::vector<std::uint8_t>& out, std::uint16_t v)
{
    out.push_back (static_cast<std::uint8_t> ((v >> 8) & 0xFF));
    out.push_back (static_cast<std::uint8_t> (v & 0xFF));
}

void appendU32Be (std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back (static_cast<std::uint8_t> ((v >> 24) & 0xFF));
    out.push_back (static_cast<std::uint8_t> ((v >> 16) & 0xFF));
    out.push_back (static_cast<std::uint8_t> ((v >> 8) & 0xFF));
    out.push_back (static_cast<std::uint8_t> (v & 0xFF));
}

bool readU16Be (const std::uint8_t* data, std::size_t len, std::size_t& offset, std::uint16_t& out) noexcept
{
    if (offset + 2 > len)
        return false;

    out = static_cast<std::uint16_t> ((static_cast<std::uint16_t> (data[offset]) << 8)
                                      | static_cast<std::uint16_t> (data[offset + 1]));
    offset += 2;
    return true;
}

bool readU32Be (const std::uint8_t* data, std::size_t len, std::size_t& offset, std::uint32_t& out) noexcept
{
    if (offset + 4 > len)
        return false;

    out = (static_cast<std::uint32_t> (data[offset]) << 24)
        | (static_cast<std::uint32_t> (data[offset + 1]) << 16)
        | (static_cast<std::uint32_t> (data[offset + 2]) << 8)
        | static_cast<std::uint32_t> (data[offset + 3]);
    offset += 4;
    return true;
}

std::string toLowerAscii (std::string s)
{
    for (char& ch : s)
        ch = static_cast<char> (std::tolower (static_cast<unsigned char> (ch)));
    return s;
}

std::string normalizeDnsName (const std::string& name)
{
    std::string lower = toLowerAscii (name);
    while (! lower.empty() && lower.back() == '.')
        lower.pop_back();
    return lower;
}

bool sameDnsName (const std::string& a, const std::string& b)
{
    return normalizeDnsName (a) == normalizeDnsName (b);
}

bool endsWithDnsSuffix (const std::string& normalizedName, const std::string& normalizedSuffix)
{
    if (normalizedName.size() <= normalizedSuffix.size() + 1)
        return false;

    const auto pos = normalizedName.size() - normalizedSuffix.size();
    return normalizedName[pos - 1] == '.'
        && normalizedName.compare (pos, normalizedSuffix.size(), normalizedSuffix) == 0;
}

std::string stripDnsSuffixPreserveCase (const std::string& name, const std::string& normalizedSuffix)
{
    std::string trimmed = name;
    while (! trimmed.empty() && trimmed.back() == '.')
        trimmed.pop_back();

    const std::string lower = toLowerAscii (trimmed);
    if (! endsWithDnsSuffix (lower, normalizedSuffix))
        return {};

    return trimmed.substr (0, trimmed.size() - normalizedSuffix.size() - 1);
}

bool parseIpv4Octets (const juce::String& ip, std::array<std::uint8_t, 4>& out) noexcept
{
    bool ok = false;
    const std::uint32_t netOrder = net::parseIpv4NetOrder (ip, &ok);
    if (! ok)
        return false;

    std::memcpy (out.data(), &netOrder, 4);
    return true;
}

juce::String formatIpv4Octets (const std::array<std::uint8_t, 4>& octets)
{
    std::uint32_t netOrder = 0;
    std::memcpy (&netOrder, octets.data(), 4);
    return net::formatIpv4NetOrder (netOrder);
}

std::string multicastIpToInAddrName (const std::array<std::uint8_t, 4>& octets)
{
    return std::to_string (octets[3]) + "."
         + std::to_string (octets[2]) + "."
         + std::to_string (octets[1]) + "."
         + std::to_string (octets[0]) + "."
         + kInAddrSuffix;
}

bool parseIntProperty (const std::map<std::string, std::string>& props, const std::string& key, std::uint64_t& out)
{
    const auto it = props.find (key);
    if (it == props.end() || it->second.empty())
        return false;

    const std::string& val = it->second;
    if (val.size() > 2 && val[0] == '0' && (val[1] == 'x' || val[1] == 'X'))
    {
        for (std::size_t i = 2; i < val.size(); ++i)
        {
            if (! std::isxdigit (static_cast<unsigned char> (val[i])))
                return false;
        }
        try
        {
            std::size_t idx = 0;
            out = std::stoull (val.substr (2), &idx, 16);
            return idx == val.size() - 2;
        }
        catch (...)
        {
            return false;
        }
    }

    for (char ch : val)
    {
        if (! std::isdigit (static_cast<unsigned char> (ch)))
            return false;
    }
    try
    {
        std::size_t idx = 0;
        out = std::stoull (val, &idx, 10);
        return idx == val.size();
    }
    catch (...)
    {
        return false;
    }
}

bool parseFppRange (const std::string& s, std::uint16_t& fppMaxOut, std::uint16_t& fppMinOut)
{
    const auto comma = s.find (',');
    if (comma == std::string::npos)
        return false;

    try
    {
        std::size_t i1 = 0;
        std::size_t i2 = 0;
        const auto a = std::stoul (s.substr (0, comma), &i1, 10);
        const auto b = std::stoul (s.substr (comma + 1), &i2, 10);
        if (i1 != comma || i2 != s.size() - comma - 1)
            return false;

        fppMaxOut = static_cast<std::uint16_t> (a);
        fppMinOut = static_cast<std::uint16_t> (b);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

bool encodeRecord (const MdnsRecord& rr, std::vector<std::uint8_t>& out)
{
    std::vector<std::uint8_t> rdata;

    switch (rr.type)
    {
        case DanteMdns::kTypeA:
            rdata.insert (rdata.end(), rr.ipv4.begin(), rr.ipv4.end());
            break;

        case DanteMdns::kTypePtr:
            if (! DanteMdns::encodeDnsName (rr.targetName, rdata))
                return false;
            break;

        case DanteMdns::kTypeTxt:
            if (rr.txtStrings.empty())
            {
                rdata.push_back (0);
            }
            else
            {
                for (const auto& entry : rr.txtStrings)
                {
                    const auto slen = std::min<std::size_t> (entry.size(), 255);
                    rdata.push_back (static_cast<std::uint8_t> (slen));
                    rdata.insert (rdata.end(), entry.data(), entry.data() + slen);
                }
            }
            break;

        case DanteMdns::kTypeSrv:
            appendU16Be (rdata, rr.srvPriority);
            appendU16Be (rdata, rr.srvWeight);
            appendU16Be (rdata, rr.srvPort);
            if (! DanteMdns::encodeDnsName (rr.targetName, rdata))
                return false;
            break;

        default:
            return false;
    }

    if (rdata.size() > std::numeric_limits<std::uint16_t>::max())
        return false;

    std::vector<std::uint8_t> encoded;
    if (! DanteMdns::encodeDnsName (rr.name, encoded))
        return false;

    appendU16Be (encoded, rr.type);
    const std::uint16_t rawClass = static_cast<std::uint16_t> ((rr.rrclass & 0x7FFF) | (rr.cacheFlush ? 0x8000 : 0));
    appendU16Be (encoded, rawClass);
    appendU32Be (encoded, rr.ttl);
    appendU16Be (encoded, static_cast<std::uint16_t> (rdata.size()));
    encoded.insert (encoded.end(), rdata.begin(), rdata.end());

    out.insert (out.end(), encoded.begin(), encoded.end());
    return true;
}

bool parseRecord (const std::uint8_t* data,
                  std::size_t len,
                  std::size_t& offset,
                  MdnsRecord& recOut,
                  bool& supportedOut)
{
    supportedOut = false;

    if (! DanteMdns::decodeDnsName (data, len, offset, recOut.name))
        return false;

    std::uint16_t rawClass = 0;
    std::uint16_t rdLength = 0;
    if (! readU16Be (data, len, offset, recOut.type)
        || ! readU16Be (data, len, offset, rawClass)
        || ! readU32Be (data, len, offset, recOut.ttl)
        || ! readU16Be (data, len, offset, rdLength))
        return false;

    if (offset + rdLength > len)
        return false;

    recOut.cacheFlush = (rawClass & 0x8000) != 0;
    recOut.rrclass = static_cast<std::uint16_t> (rawClass & 0x7FFF);

    const std::size_t rdataStart = offset;
    const std::size_t rdataEnd = offset + rdLength;

    switch (recOut.type)
    {
        case DanteMdns::kTypeA:
            if (rdLength == 4)
            {
                std::memcpy (recOut.ipv4.data(), data + rdataStart, 4);
                supportedOut = true;
            }
            break;

        case DanteMdns::kTypePtr:
        {
            std::size_t pos = rdataStart;
            if (DanteMdns::decodeDnsName (data, len, pos, recOut.targetName) && pos <= rdataEnd)
                supportedOut = true;
            break;
        }

        case DanteMdns::kTypeTxt:
        {
            std::size_t pos = rdataStart;
            bool ok = true;
            while (pos < rdataEnd)
            {
                const std::uint8_t slen = data[pos++];
                if (pos + slen > rdataEnd)
                {
                    ok = false;
                    break;
                }
                recOut.txtStrings.emplace_back (reinterpret_cast<const char*> (data + pos), slen);
                pos += slen;
            }
            if (ok)
                supportedOut = true;
            break;
        }

        case DanteMdns::kTypeSrv:
        {
            if (rdLength >= 6)
            {
                std::size_t pos = rdataStart;
                if (readU16Be (data, len, pos, recOut.srvPriority)
                    && readU16Be (data, len, pos, recOut.srvWeight)
                    && readU16Be (data, len, pos, recOut.srvPort)
                    && DanteMdns::decodeDnsName (data, len, pos, recOut.targetName)
                    && pos <= rdataEnd)
                    supportedOut = true;
            }
            break;
        }

        default:
            supportedOut = false;
            break;
    }

    offset = rdataEnd;
    return true;
}

MdnsRecord makePtrRecord (const std::string& name, const std::string& target, std::uint32_t ttl)
{
    MdnsRecord rr;
    rr.name = name;
    rr.type = DanteMdns::kTypePtr;
    rr.rrclass = DanteMdns::kClassIn;
    rr.cacheFlush = false;
    rr.ttl = ttl;
    rr.targetName = target;
    return rr;
}

MdnsRecord makeSrvRecord (const std::string& name,
                          const std::string& target,
                          std::uint16_t port,
                          std::uint32_t ttl)
{
    MdnsRecord rr;
    rr.name = name;
    rr.type = DanteMdns::kTypeSrv;
    rr.rrclass = DanteMdns::kClassIn;
    rr.cacheFlush = true;
    rr.ttl = ttl;
    rr.srvPriority = 0;
    rr.srvWeight = 0;
    rr.srvPort = port;
    rr.targetName = target;
    return rr;
}

MdnsRecord makeTxtRecord (const std::string& name,
                          std::vector<std::string> txts,
                          std::uint32_t ttl,
                          bool cacheFlush = true)
{
    MdnsRecord rr;
    rr.name = name;
    rr.type = DanteMdns::kTypeTxt;
    rr.rrclass = DanteMdns::kClassIn;
    rr.cacheFlush = cacheFlush;
    rr.ttl = ttl;
    rr.txtStrings = std::move (txts);
    return rr;
}

MdnsRecord makeARecord (const std::string& name,
                        const std::array<std::uint8_t, 4>& ipv4,
                        std::uint32_t ttl,
                        bool cacheFlush = true)
{
    MdnsRecord rr;
    rr.name = name;
    rr.type = DanteMdns::kTypeA;
    rr.rrclass = DanteMdns::kClassIn;
    rr.cacheFlush = cacheFlush;
    rr.ttl = ttl;
    rr.ipv4 = ipv4;
    return rr;
}

void addUniqueRecord (std::vector<MdnsRecord>& dest,
                      std::set<std::pair<std::string, std::uint16_t>>& seen,
                      const MdnsRecord& rr)
{
    const auto key = std::make_pair (normalizeDnsName (rr.name) + "|" + normalizeDnsName (rr.targetName), rr.type);
    if (seen.insert (key).second)
        dest.push_back (rr);
}

std::string formatPcmProperty (std::uint8_t bitsPerSample, std::uint8_t pcmType)
{
    std::ostringstream oss;
    oss << "pcm=" << static_cast<int> (bitsPerSample / 8)
        << " " << std::hex << static_cast<unsigned int> (pcmType);
    return oss.str();
}

std::int64_t nowMs() noexcept
{
    return static_cast<std::int64_t> (juce::Time::currentTimeMillis());
}

} // namespace

// ============================================================================
// Pure static DNS/mDNS wire-format codec
// ============================================================================

bool DanteMdns::encodeDnsName (const std::string& name, std::vector<std::uint8_t>& out)
{
    if (name.empty() || name == ".")
    {
        out.push_back (0);
        return true;
    }

    std::size_t endPos = name.size();
    if (name.back() == '.')
        --endPos;

    if (endPos == 0 || name[endPos - 1] == '.')
        return false;

    std::vector<std::uint8_t> encoded;
    encoded.reserve (endPos + 2);

    std::size_t start = 0;
    while (start < endPos)
    {
        std::size_t dot = name.find ('.', start);
        if (dot == std::string::npos || dot > endPos)
            dot = endPos;

        const std::size_t labelLen = dot - start;
        if (labelLen == 0 || labelLen > 63)
            return false;

        if (encoded.size() + 1 + labelLen + 1 > 255)
            return false;

        encoded.push_back (static_cast<std::uint8_t> (labelLen));
        encoded.insert (encoded.end(), name.data() + start, name.data() + dot);

        // Note: if any label ended up empty inside loop it was already rejected;
        start = dot + 1;
    }

    encoded.push_back (0);
    if (encoded.size() > 255)
        return false;

    out.insert (out.end(), encoded.begin(), encoded.end());
    return true;
}

bool DanteMdns::decodeDnsName (const std::uint8_t* data,
                               std::size_t len,
                               std::size_t& offsetInOut,
                               std::string& nameOut)
{
    if (data == nullptr || offsetInOut >= len)
        return false;

    std::size_t pos = offsetInOut;
    std::size_t endOffset = offsetInOut;
    bool jumped = false;
    int jumps = 0;
    std::size_t wireLen = 0;
    std::string result;

    while (true)
    {
        if (pos >= len)
            return false;

        const std::uint8_t b = data[pos];
        if (b == 0)
        {
            if (! jumped)
                endOffset = pos + 1;
            break;
        }

        if ((b & 0xC0) == 0xC0)
        {
            if (pos + 1 >= len)
                return false;
            if (++jumps > kMaxCompressionJumps)
                return false;

            const std::size_t ptr = (static_cast<std::size_t> (b & 0x3F) << 8)
                                  | static_cast<std::size_t> (data[pos + 1]);
            if (ptr >= len)
                return false;

            if (! jumped)
            {
                endOffset = pos + 2;
                jumped = true;
            }
            pos = ptr;
            continue;
        }

        if ((b & 0xC0) != 0 || b > 63)
            return false;

        const std::size_t labelLen = b;
        if (pos + 1 + labelLen > len)
            return false;
        if (wireLen + 1 + labelLen + 1 > 255)
            return false;

        if (! result.empty())
            result.push_back ('.');

        result.append (reinterpret_cast<const char*> (data + pos + 1), labelLen);
        wireLen += 1 + labelLen;
        pos += 1 + labelLen;
    }

    if (! result.empty())
        result.push_back ('.');

    offsetInOut = endOffset;
    nameOut = std::move (result);
    return true;
}

std::vector<std::uint8_t> DanteMdns::buildMdnsQueryPacket (const std::vector<MdnsQuestion>& questions)
{
    std::vector<std::uint8_t> body;
    std::uint16_t qdCount = 0;

    for (const auto& q : questions)
    {
        std::vector<std::uint8_t> encoded;
        if (! encodeDnsName (q.name, encoded))
            continue;

        appendU16Be (encoded, q.qtype);
        const std::uint16_t rawClass = static_cast<std::uint16_t> ((q.qclass & 0x7FFF) | (q.unicastResponse ? 0x8000 : 0));
        appendU16Be (encoded, rawClass);

        body.insert (body.end(), encoded.begin(), encoded.end());
        ++qdCount;
    }

    std::vector<std::uint8_t> packet;
    packet.reserve (12 + body.size());
    appendU16Be (packet, 0);        // ID
    appendU16Be (packet, 0x0000);   // Flags (standard query)
    appendU16Be (packet, qdCount);  // QDCOUNT
    appendU16Be (packet, 0);        // ANCOUNT
    appendU16Be (packet, 0);        // NSCOUNT
    appendU16Be (packet, 0);        // ARCOUNT
    packet.insert (packet.end(), body.begin(), body.end());
    return packet;
}

std::vector<std::uint8_t> DanteMdns::buildMdnsResponsePacket (const std::vector<MdnsRecord>& answers,
                                                              const std::vector<MdnsRecord>& additionals,
                                                              std::uint16_t id)
{
    std::vector<std::uint8_t> ansBody;
    std::uint16_t anCount = 0;
    for (const auto& rr : answers)
    {
        if (encodeRecord (rr, ansBody))
            ++anCount;
    }

    std::vector<std::uint8_t> addBody;
    std::uint16_t arCount = 0;
    for (const auto& rr : additionals)
    {
        if (encodeRecord (rr, addBody))
            ++arCount;
    }

    std::vector<std::uint8_t> packet;
    packet.reserve (12 + ansBody.size() + addBody.size());
    appendU16Be (packet, id);       // ID
    appendU16Be (packet, 0x8400);   // Flags: QR=1, AA=1
    appendU16Be (packet, 0);        // QDCOUNT
    appendU16Be (packet, anCount);  // ANCOUNT
    appendU16Be (packet, 0);        // NSCOUNT
    appendU16Be (packet, arCount);  // ARCOUNT
    packet.insert (packet.end(), ansBody.begin(), ansBody.end());
    packet.insert (packet.end(), addBody.begin(), addBody.end());
    return packet;
}

bool DanteMdns::parseMdnsPacket (const std::uint8_t* data, std::size_t len, MdnsPacket& out)
{
    out = {};

    if (data == nullptr || len < 12)
        return false;

    std::size_t offset = 0;
    std::uint16_t flags = 0;
    std::uint16_t qdCount = 0;
    std::uint16_t anCount = 0;
    std::uint16_t nsCount = 0;
    std::uint16_t arCount = 0;

    if (! readU16Be (data, len, offset, out.id)
        || ! readU16Be (data, len, offset, flags)
        || ! readU16Be (data, len, offset, qdCount)
        || ! readU16Be (data, len, offset, anCount)
        || ! readU16Be (data, len, offset, nsCount)
        || ! readU16Be (data, len, offset, arCount))
        return false;

    out.isResponse = (flags & 0x8000) != 0;
    out.authoritative = (flags & 0x0400) != 0;

    out.questions.reserve (qdCount);
    for (std::uint16_t i = 0; i < qdCount; ++i)
    {
        MdnsQuestion q;
        std::uint16_t rawClass = 0;
        if (! decodeDnsName (data, len, offset, q.name)
            || ! readU16Be (data, len, offset, q.qtype)
            || ! readU16Be (data, len, offset, rawClass))
            return false;

        q.unicastResponse = (rawClass & 0x8000) != 0;
        q.qclass = static_cast<std::uint16_t> (rawClass & 0x7FFF);
        out.questions.push_back (std::move (q));
    }

    out.answers.reserve (anCount);
    for (std::uint16_t i = 0; i < anCount; ++i)
    {
        MdnsRecord rr;
        bool supported = false;
        if (! parseRecord (data, len, offset, rr, supported))
            return false;
        if (supported)
            out.answers.push_back (std::move (rr));
    }

    // Authority セクションは安全にスキップする。
    for (std::uint16_t i = 0; i < nsCount; ++i)
    {
        MdnsRecord skipped;
        bool supported = false;
        if (! parseRecord (data, len, offset, skipped, supported))
            return false;
    }

    out.additionals.reserve (arCount);
    for (std::uint16_t i = 0; i < arCount; ++i)
    {
        MdnsRecord rr;
        bool supported = false;
        if (! parseRecord (data, len, offset, rr, supported))
            return false;
        if (supported)
            out.additionals.push_back (std::move (rr));
    }

    return true;
}

std::map<std::string, std::string> DanteMdns::parseTxtMap (const std::vector<std::string>& txtStrings)
{
    std::map<std::string, std::string> result;
    for (const auto& entry : txtStrings)
    {
        if (entry.empty())
            continue;

        const auto eq = entry.find ('=');
        if (eq == std::string::npos)
        {
            result[entry] = {};
        }
        else if (eq > 0)
        {
            result[entry.substr (0, eq)] = entry.substr (eq + 1);
        }
    }
    return result;
}

// ============================================================================
// DanteMdns::Impl (socket, responder, discovery, resolver cache)
// ============================================================================

struct DanteMdns::Impl
{
    struct BundleInfo
    {
        int bundleId = 0;
        std::vector<std::optional<int>> channelIndices;
        int fpp = 32;
        juce::String mcastIp;
        std::array<std::uint8_t, 4> mcastOctets {};
        std::uint16_t mcastPort = 4321;
    };

    struct ChannelBundlePtr
    {
        int bundleId = 0;
        int channelInBundle = 0;
    };

    struct CachedSrv
    {
        std::string targetName;
        std::uint16_t port = 0;
        std::int64_t updatedMs = 0;
    };

    struct CachedTxt
    {
        std::map<std::string, std::string> props;
        std::int64_t updatedMs = 0;
    };

    struct CachedA
    {
        std::array<std::uint8_t, 4> ipv4 {};
        std::int64_t updatedMs = 0;
    };

    struct ResolvedService
    {
        juce::String ip;
        std::uint16_t port = 0;
        std::map<std::string, std::string> props;
    };

    std::atomic<bool> running { false };
    std::atomic<bool> stopRequested { false };

    SocketType sock = invalidSocketValue();
    std::mutex sendMutex;
    std::thread workerThread;

    mutable std::mutex stateMutex;
    MdnsServiceConfig config;
    std::array<std::uint8_t, 4> selfIpv4 {};
    std::string selfOrigin;
    std::string selfHostFqdn;
    std::map<int, BundleInfo> bundles;
    std::map<int, ChannelBundlePtr> channelToBundle;
    std::map<std::string, DanteDiscoveredDevice> discoveredDevices; // key: lowercase hostname
    juce::String lastError;

    std::mutex cacheMutex;
    std::condition_variable cacheCv;
    std::map<std::string, CachedSrv> srvCache;
    std::map<std::string, CachedTxt> txtCache;
    std::map<std::string, CachedA> aCache;

    void setError (const juce::String& err)
    {
        std::lock_guard<std::mutex> lock (stateMutex);
        lastError = err;
    }

    bool sendRaw (const std::vector<std::uint8_t>& packet, const juce::String& dstIp, std::uint16_t dstPort)
    {
        if (packet.empty())
            return false;

        std::lock_guard<std::mutex> lock (sendMutex);
        if (! isSocketValid (sock))
            return false;

        const auto sent = net::sendTo (sock, packet.data(), packet.size(), dstIp, dstPort);
        return sent >= 0;
    }

    void sendResponseBatched (const std::vector<MdnsRecord>& records,
                              const std::vector<MdnsRecord>& additionals,
                              const juce::String& dstIp,
                              std::uint16_t dstPort)
    {
        if (records.empty())
            return;

        std::vector<MdnsRecord> batch;
        std::size_t approxBytes = 12;

        auto flushBatch = [&] (bool includeAdditionals)
        {
            if (batch.empty())
                return;

            const auto& add = includeAdditionals ? additionals : std::vector<MdnsRecord> {};
            auto pkt = DanteMdns::buildMdnsResponsePacket (batch, add, 0);
            if (pkt.size() > kMaxUdpPayload && ! add.empty())
            {
                pkt = DanteMdns::buildMdnsResponsePacket (batch, {}, 0);
                sendRaw (pkt, dstIp, dstPort);
                const auto addPkt = DanteMdns::buildMdnsResponsePacket (add, {}, 0);
                sendRaw (addPkt, dstIp, dstPort);
            }
            else
            {
                sendRaw (pkt, dstIp, dstPort);
            }
            batch.clear();
            approxBytes = 12;
        };

        for (const auto& rr : records)
        {
            std::size_t est = rr.name.size() + rr.targetName.size() + 24;
            for (const auto& t : rr.txtStrings)
                est += t.size() + 1;

            if (! batch.empty() && approxBytes + est > kMaxUdpPayload)
                flushBatch (false);

            batch.push_back (rr);
            approxBytes += est;
        }

        flushBatch (true);
    }

    // stateMutex を保持した状態で呼ぶこと
    std::string buildArcInstanceLocked() const
    {
        return config.friendlyHostname.toStdString() + "." + kSvcArc;
    }

    std::string buildCmcInstanceLocked() const
    {
        return config.friendlyHostname.toStdString() + "." + kSvcCmc;
    }

    std::string buildChanInstanceLocked (const juce::String& chName) const
    {
        return chName.toStdString() + "@" + config.friendlyHostname.toStdString() + "." + kSvcChan;
    }

    std::string buildBundInstanceLocked (int bundleId) const
    {
        return std::to_string (bundleId) + "@" + config.friendlyHostname.toStdString() + "." + kSvcBund;
    }

    std::vector<std::string> buildArcTxtLocked() const
    {
        return {
            "arcp_vers=2.7.41",
            "arcp_min=0.2.4",
            "router_vers=4.0.2",
            "router_info=" + config.boardName.toStdString(),
            "mf=" + config.manufacturer.toStdString(),
            "model=" + config.modelNumber.toStdString()
        };
    }

    std::vector<std::string> buildCmcTxtLocked() const
    {
        return {
            "id=" + config.deviceIdHex.toStdString(),
            "process=" + std::to_string (config.processId),
            "cmcp_vers=1.2.0",
            "cmcp_min=1.0.0",
            "server_vers=4.0.2",
            "channels=0x6000004d",
            "mf=" + config.manufacturer.toStdString(),
            "model=" + config.modelNumber.toStdString()
        };
    }

    std::vector<std::string> buildChanTxtLocked (int index, bool isDefault) const
    {
        const auto txCount = static_cast<std::uint16_t> (config.txFactoryNames.size());
        const auto nchan = std::min<std::uint16_t> (config.maxChannelsInFlow, txCount);

        std::vector<std::string> txt {
            "txtvers=2",
            "dbcp1=0x1102",
            "dbcp=0x1004",
            "id=" + std::to_string (index + 1),
            "rate=" + std::to_string (config.sampleRate),
            formatPcmProperty (config.bitsPerSample, config.pcmType),
            "enc=" + std::to_string (config.bitsPerSample),
            "en=" + std::to_string (config.bitsPerSample),
            "latency_ns=" + std::to_string (config.latencyNs),
            "fpp=" + std::to_string (config.fppMaxAdvertised) + "," + std::to_string (config.fppMin),
            "nchan=" + std::to_string (nchan)
        };

        if (isDefault)
            txt.emplace_back ("default");

        const auto bIt = channelToBundle.find (index);
        if (bIt != channelToBundle.end())
        {
            txt.push_back ("b." + std::to_string (bIt->second.bundleId)
                           + "=" + std::to_string (bIt->second.channelInBundle + 1));
        }

        return txt;
    }

    std::vector<std::string> buildBundleTxtLocked (const BundleInfo& bundle) const
    {
        const auto nchan = bundle.channelIndices.size();
        return {
            "txtvers=1",
            "id=" + std::to_string (bundle.bundleId),
            "nchan=" + std::to_string (nchan),
            "latency_ns=" + std::to_string (config.latencyNs),
            "fpp=" + std::to_string (bundle.fpp),
            "rate=" + std::to_string (config.sampleRate),
            "enc=" + std::to_string (config.bitsPerSample),
            "a.0=" + bundle.mcastIp.toStdString(),
            "p.0=" + std::to_string (bundle.mcastPort)
        };
    }

    void appendChannelRecordsLocked (int index,
                                     const juce::String& chName,
                                     bool isDefault,
                                     std::uint32_t ttl,
                                     std::vector<MdnsRecord>& out) const
    {
        const std::string inst = buildChanInstanceLocked (chName);
        out.push_back (makePtrRecord (kSvcChan, inst, ttl));
        out.push_back (makeSrvRecord (inst, selfHostFqdn, config.flowsControlPort, ttl));
        out.push_back (makeTxtRecord (inst, buildChanTxtLocked (index, isDefault), ttl));
    }

    void appendBundleRecordsLocked (const BundleInfo& bundle,
                                    std::uint32_t ttl,
                                    std::vector<MdnsRecord>& out) const
    {
        const std::string inst = buildBundInstanceLocked (bundle.bundleId);
        out.push_back (makePtrRecord (kSvcBund, inst, ttl));
        out.push_back (makeSrvRecord (inst, selfHostFqdn, config.flowsControlPort, ttl));
        out.push_back (makeTxtRecord (inst, buildBundleTxtLocked (bundle), ttl));
    }

    void sendAllAnnouncements (std::uint32_t ttl)
    {
        std::vector<MdnsRecord> arcCmcRecords;
        std::vector<MdnsRecord> chanRecords;
        std::vector<MdnsRecord> bundRecords;
        MdnsRecord hostA;

        {
            std::lock_guard<std::mutex> lock (stateMutex);
            if (config.friendlyHostname.isEmpty())
                return;

            hostA = makeARecord (selfHostFqdn, selfIpv4, ttl);

            const std::string arcInst = buildArcInstanceLocked();
            arcCmcRecords.push_back (makePtrRecord (kSvcArc, arcInst, ttl));
            arcCmcRecords.push_back (makeSrvRecord (arcInst, selfHostFqdn, config.arcPort, ttl));
            arcCmcRecords.push_back (makeTxtRecord (arcInst, buildArcTxtLocked(), ttl));

            const std::string cmcInst = buildCmcInstanceLocked();
            arcCmcRecords.push_back (makePtrRecord (kSvcCmc, cmcInst, ttl));
            arcCmcRecords.push_back (makeSrvRecord (cmcInst, selfHostFqdn, config.cmcPort, ttl));
            arcCmcRecords.push_back (makeTxtRecord (cmcInst, buildCmcTxtLocked(), ttl));

            arcCmcRecords.push_back (hostA);

            for (std::size_t i = 0; i < config.txFactoryNames.size(); ++i)
            {
                const juce::String& factoryName = config.txFactoryNames[i];
                if (factoryName.isNotEmpty())
                    appendChannelRecordsLocked (static_cast<int> (i), factoryName, true, ttl, chanRecords);

                if (i < config.txFriendlyNames.size())
                {
                    const juce::String& friendlyName = config.txFriendlyNames[i];
                    if (friendlyName.isNotEmpty() && friendlyName != factoryName)
                        appendChannelRecordsLocked (static_cast<int> (i), friendlyName, false, ttl, chanRecords);
                }
            }

            for (const auto& [bundleId, info] : bundles)
            {
                juce::ignoreUnused (bundleId);
                appendBundleRecordsLocked (info, ttl, bundRecords);
            }
        }

        sendResponseBatched (arcCmcRecords, {}, DanteMdns::kMdnsMulticastIp, DanteMdns::kMdnsPort);

        if (! chanRecords.empty())
            sendResponseBatched (chanRecords, ttl > 0 ? std::vector<MdnsRecord> { hostA } : std::vector<MdnsRecord> {},
                                 DanteMdns::kMdnsMulticastIp, DanteMdns::kMdnsPort);

        if (! bundRecords.empty())
            sendResponseBatched (bundRecords, ttl > 0 ? std::vector<MdnsRecord> { hostA } : std::vector<MdnsRecord> {},
                                 DanteMdns::kMdnsMulticastIp, DanteMdns::kMdnsPort);
    }

    void handleQuery (const MdnsPacket& pkt, const juce::String& srcIp, std::uint16_t srcPort)
    {
        if (pkt.questions.empty())
            return;

        std::vector<MdnsRecord> answers;
        std::vector<MdnsRecord> additionals;
        std::set<std::pair<std::string, std::uint16_t>> ansSeen;
        std::set<std::pair<std::string, std::uint16_t>> addSeen;
        bool replyUnicast = (srcPort != DanteMdns::kMdnsPort);

        {
            std::lock_guard<std::mutex> lock (stateMutex);
            if (config.friendlyHostname.isEmpty())
                return;

            const MdnsRecord hostA = makeARecord (selfHostFqdn, selfIpv4, kDefaultTtl);
            const std::string arcInst = buildArcInstanceLocked();
            const std::string cmcInst = buildCmcInstanceLocked();

            auto addArcRecords = [&] (bool ptrRequested, std::uint16_t qtype)
            {
                if (ptrRequested)
                {
                    addUniqueRecord (answers, ansSeen, makePtrRecord (kSvcArc, arcInst, kDefaultTtl));
                    addUniqueRecord (additionals, addSeen, makeSrvRecord (arcInst, selfHostFqdn, config.arcPort, kDefaultTtl));
                    addUniqueRecord (additionals, addSeen, makeTxtRecord (arcInst, buildArcTxtLocked(), kDefaultTtl));
                    addUniqueRecord (additionals, addSeen, hostA);
                    return;
                }

                const auto srv = makeSrvRecord (arcInst, selfHostFqdn, config.arcPort, kDefaultTtl);
                const auto txt = makeTxtRecord (arcInst, buildArcTxtLocked(), kDefaultTtl);
                if (qtype == DanteMdns::kTypeSrv || qtype == kTypeAny)
                    addUniqueRecord (answers, ansSeen, srv);
                else
                    addUniqueRecord (additionals, addSeen, srv);

                if (qtype == DanteMdns::kTypeTxt || qtype == kTypeAny)
                    addUniqueRecord (answers, ansSeen, txt);
                else
                    addUniqueRecord (additionals, addSeen, txt);

                addUniqueRecord (additionals, addSeen, hostA);
            };

            auto addCmcRecords = [&] (bool ptrRequested, std::uint16_t qtype)
            {
                if (ptrRequested)
                {
                    addUniqueRecord (answers, ansSeen, makePtrRecord (kSvcCmc, cmcInst, kDefaultTtl));
                    addUniqueRecord (additionals, addSeen, makeSrvRecord (cmcInst, selfHostFqdn, config.cmcPort, kDefaultTtl));
                    addUniqueRecord (additionals, addSeen, makeTxtRecord (cmcInst, buildCmcTxtLocked(), kDefaultTtl));
                    addUniqueRecord (additionals, addSeen, hostA);
                    return;
                }

                const auto srv = makeSrvRecord (cmcInst, selfHostFqdn, config.cmcPort, kDefaultTtl);
                const auto txt = makeTxtRecord (cmcInst, buildCmcTxtLocked(), kDefaultTtl);
                if (qtype == DanteMdns::kTypeSrv || qtype == kTypeAny)
                    addUniqueRecord (answers, ansSeen, srv);
                else
                    addUniqueRecord (additionals, addSeen, srv);

                if (qtype == DanteMdns::kTypeTxt || qtype == kTypeAny)
                    addUniqueRecord (answers, ansSeen, txt);
                else
                    addUniqueRecord (additionals, addSeen, txt);

                addUniqueRecord (additionals, addSeen, hostA);
            };

            auto addChanRecords = [&] (int idx, const juce::String& chName, bool isDefault,
                                       bool ptrRequested, std::uint16_t qtype)
            {
                const std::string inst = buildChanInstanceLocked (chName);
                const auto srv = makeSrvRecord (inst, selfHostFqdn, config.flowsControlPort, kDefaultTtl);
                const auto txt = makeTxtRecord (inst, buildChanTxtLocked (idx, isDefault), kDefaultTtl);

                if (ptrRequested)
                {
                    addUniqueRecord (answers, ansSeen, makePtrRecord (kSvcChan, inst, kDefaultTtl));
                    addUniqueRecord (additionals, addSeen, srv);
                    addUniqueRecord (additionals, addSeen, txt);
                    addUniqueRecord (additionals, addSeen, hostA);
                    return;
                }

                if (qtype == DanteMdns::kTypeSrv || qtype == kTypeAny)
                    addUniqueRecord (answers, ansSeen, srv);
                else
                    addUniqueRecord (additionals, addSeen, srv);

                if (qtype == DanteMdns::kTypeTxt || qtype == kTypeAny)
                    addUniqueRecord (answers, ansSeen, txt);
                else
                    addUniqueRecord (additionals, addSeen, txt);

                addUniqueRecord (additionals, addSeen, hostA);
            };

            auto addBundRecords = [&] (const BundleInfo& bundle, bool ptrRequested, std::uint16_t qtype)
            {
                const std::string inst = buildBundInstanceLocked (bundle.bundleId);
                const auto srv = makeSrvRecord (inst, selfHostFqdn, config.flowsControlPort, kDefaultTtl);
                const auto txt = makeTxtRecord (inst, buildBundleTxtLocked (bundle), kDefaultTtl);

                if (ptrRequested)
                {
                    addUniqueRecord (answers, ansSeen, makePtrRecord (kSvcBund, inst, kDefaultTtl));
                    addUniqueRecord (additionals, addSeen, srv);
                    addUniqueRecord (additionals, addSeen, txt);
                    addUniqueRecord (additionals, addSeen, hostA);
                    return;
                }

                if (qtype == DanteMdns::kTypeSrv || qtype == kTypeAny)
                    addUniqueRecord (answers, ansSeen, srv);
                else
                    addUniqueRecord (additionals, addSeen, srv);

                if (qtype == DanteMdns::kTypeTxt || qtype == kTypeAny)
                    addUniqueRecord (answers, ansSeen, txt);
                else
                    addUniqueRecord (additionals, addSeen, txt);

                addUniqueRecord (additionals, addSeen, hostA);
            };

            for (const auto& q : pkt.questions)
            {
                bool matchedThisQuestion = false;
                const auto qt = q.qtype;

                // PTR service-type browsing
                if ((qt == DanteMdns::kTypePtr || qt == kTypeAny) && sameDnsName (q.name, kSvcArc))
                {
                    addArcRecords (true, qt);
                    matchedThisQuestion = true;
                }
                else if ((qt == DanteMdns::kTypePtr || qt == kTypeAny) && sameDnsName (q.name, kSvcCmc))
                {
                    addCmcRecords (true, qt);
                    matchedThisQuestion = true;
                }
                else if ((qt == DanteMdns::kTypePtr || qt == kTypeAny) && sameDnsName (q.name, kSvcChan))
                {
                    for (std::size_t i = 0; i < config.txFactoryNames.size(); ++i)
                    {
                        const auto& factoryName = config.txFactoryNames[i];
                        if (factoryName.isNotEmpty())
                            addChanRecords (static_cast<int> (i), factoryName, true, true, qt);
                        if (i < config.txFriendlyNames.size())
                        {
                            const auto& friendlyName = config.txFriendlyNames[i];
                            if (friendlyName.isNotEmpty() && friendlyName != factoryName)
                                addChanRecords (static_cast<int> (i), friendlyName, false, true, qt);
                        }
                    }
                    matchedThisQuestion = ! config.txFactoryNames.empty();
                }
                else if ((qt == DanteMdns::kTypePtr || qt == kTypeAny) && sameDnsName (q.name, kSvcBund))
                {
                    for (const auto& [bundleId, info] : bundles)
                    {
                        juce::ignoreUnused (bundleId);
                        addBundRecords (info, true, qt);
                        matchedThisQuestion = true;
                    }
                }
                // Specific SRV/TXT/ANY instance queries
                else if ((qt == DanteMdns::kTypeSrv || qt == DanteMdns::kTypeTxt || qt == kTypeAny)
                         && sameDnsName (q.name, arcInst))
                {
                    addArcRecords (false, qt);
                    matchedThisQuestion = true;
                }
                else if ((qt == DanteMdns::kTypeSrv || qt == DanteMdns::kTypeTxt || qt == kTypeAny)
                         && sameDnsName (q.name, cmcInst))
                {
                    addCmcRecords (false, qt);
                    matchedThisQuestion = true;
                }
                else if ((qt == DanteMdns::kTypeA || qt == kTypeAny) && sameDnsName (q.name, selfHostFqdn))
                {
                    addUniqueRecord (answers, ansSeen, hostA);
                    matchedThisQuestion = true;
                }
                else if (qt == DanteMdns::kTypeSrv || qt == DanteMdns::kTypeTxt || qt == kTypeAny)
                {
                    for (std::size_t i = 0; i < config.txFactoryNames.size(); ++i)
                    {
                        const auto& factoryName = config.txFactoryNames[i];
                        if (factoryName.isNotEmpty() && sameDnsName (q.name, buildChanInstanceLocked (factoryName)))
                        {
                            addChanRecords (static_cast<int> (i), factoryName, true, false, qt);
                            matchedThisQuestion = true;
                            break;
                        }
                        if (i < config.txFriendlyNames.size())
                        {
                            const auto& friendlyName = config.txFriendlyNames[i];
                            if (friendlyName.isNotEmpty() && friendlyName != factoryName
                                && sameDnsName (q.name, buildChanInstanceLocked (friendlyName)))
                            {
                                addChanRecords (static_cast<int> (i), friendlyName, false, false, qt);
                                matchedThisQuestion = true;
                                break;
                            }
                        }
                    }

                    if (! matchedThisQuestion)
                    {
                        for (const auto& [bundleId, info] : bundles)
                        {
                            if (sameDnsName (q.name, buildBundInstanceLocked (bundleId)))
                            {
                                addBundRecords (info, false, qt);
                                matchedThisQuestion = true;
                                break;
                            }
                        }
                    }
                }

                // Multicast IP reservation queries (<d>.<c>.<b>.<a>.in-addr.local.)
                if (! matchedThisQuestion
                    && (qt == DanteMdns::kTypeA || qt == DanteMdns::kTypePtr || qt == kTypeAny))
                {
                    for (const auto& [bundleId, info] : bundles)
                    {
                        juce::ignoreUnused (bundleId);
                        const std::string mcastName = multicastIpToInAddrName (info.mcastOctets);
                        if (sameDnsName (q.name, mcastName))
                        {
                            if (qt == DanteMdns::kTypePtr)
                                addUniqueRecord (answers, ansSeen, makePtrRecord (kInAddrSuffix, mcastName, kDefaultTtl));
                            else
                                addUniqueRecord (answers, ansSeen, makeARecord (mcastName, selfIpv4, kDefaultTtl));

                            addUniqueRecord (additionals, addSeen,
                                             makeTxtRecord (kOriginRecordName, { selfOrigin }, kDefaultTtl, false));
                            matchedThisQuestion = true;
                            break;
                        }
                    }
                }

                if (matchedThisQuestion && q.unicastResponse)
                    replyUnicast = true;
            }
        }

        if (answers.empty())
            return;

        if (replyUnicast)
            sendResponseBatched (answers, additionals, srcIp, srcPort);
        else
            sendResponseBatched (answers, additionals, DanteMdns::kMdnsMulticastIp, DanteMdns::kMdnsPort);
    }

    bool isSelfOriginPacket (const MdnsPacket& pkt, const juce::String& srcIp) const
    {
        bool isLocal = (srcIp == "127.0.0.1");
        std::string expectedOrigin;
        {
            std::lock_guard<std::mutex> lock (stateMutex);
            if (srcIp == config.ipv4)
                isLocal = true;
            expectedOrigin = selfOrigin;
        }

        if (! isLocal || expectedOrigin.empty())
            return false;

        for (const auto& rr : pkt.additionals)
        {
            if (rr.type == DanteMdns::kTypeTxt && sameDnsName (rr.name, kOriginRecordName))
            {
                if (! rr.txtStrings.empty()
                    && toLowerAscii (rr.txtStrings.front()) == toLowerAscii (expectedOrigin))
                    return true;
            }
        }
        return false;
    }

    void handleResponse (const MdnsPacket& pkt, const juce::String& srcIp)
    {
        if (isSelfOriginPacket (pkt, srcIp))
            return;

        const std::int64_t ts = nowMs();
        std::vector<MdnsRecord> allRecords;
        allRecords.reserve (pkt.answers.size() + pkt.additionals.size());
        allRecords.insert (allRecords.end(), pkt.answers.begin(), pkt.answers.end());
        allRecords.insert (allRecords.end(), pkt.additionals.begin(), pkt.additionals.end());

        bool cacheUpdated = false;
        {
            std::lock_guard<std::mutex> lock (cacheMutex);
            for (const auto& rr : allRecords)
            {
                const std::string key = normalizeDnsName (rr.name);
                if (rr.type == DanteMdns::kTypeA)
                {
                    if (rr.ttl == 0)
                        aCache.erase (key);
                    else
                        aCache[key] = CachedA { rr.ipv4, ts };
                    cacheUpdated = true;
                }
                else if (rr.type == DanteMdns::kTypeSrv)
                {
                    if (rr.ttl == 0)
                        srvCache.erase (key);
                    else
                        srvCache[key] = CachedSrv { normalizeDnsName (rr.targetName), rr.srvPort, ts };
                    cacheUpdated = true;
                }
                else if (rr.type == DanteMdns::kTypeTxt)
                {
                    if (rr.ttl == 0)
                        txtCache.erase (key);
                    else
                        txtCache[key] = CachedTxt { DanteMdns::parseTxtMap (rr.txtStrings), ts };
                    cacheUpdated = true;
                }
            }
        }

        if (cacheUpdated)
            cacheCv.notify_all();

        // Update discovered Dante devices list
        updateDiscoveredDevices (allRecords, srcIp, ts);
    }

    void updateDiscoveredDevices (const std::vector<MdnsRecord>& records,
                                  const juce::String& srcIp,
                                  std::int64_t ts)
    {
        const std::string arcSuffixNorm = normalizeDnsName (kSvcArc);
        const std::string chanSuffixNorm = normalizeDnsName (kSvcChan);

        // First collect any A records in this packet
        std::map<std::string, juce::String> hostIps;
        for (const auto& rr : records)
        {
            if (rr.type == DanteMdns::kTypeA && rr.ttl > 0)
            {
                const std::string host = stripDnsSuffixPreserveCase (rr.name, "local");
                if (! host.empty())
                    hostIps[toLowerAscii (host)] = formatIpv4Octets (rr.ipv4);
            }
        }

        std::lock_guard<std::mutex> lock (stateMutex);
        const std::string selfHostLower = toLowerAscii (config.friendlyHostname.toStdString());

        auto findOrCreateDevice = [&] (const std::string& hostPreserved) -> DanteDiscoveredDevice*
        {
            if (hostPreserved.empty())
                return nullptr;
            const std::string hostLower = toLowerAscii (hostPreserved);
            if (! selfHostLower.empty() && hostLower == selfHostLower)
                return nullptr;

            auto& dev = discoveredDevices[hostLower];
            if (dev.hostname.isEmpty())
                dev.hostname = juce::String (hostPreserved);
            dev.lastSeenMs = ts;

            const auto ipIt = hostIps.find (hostLower);
            if (ipIt != hostIps.end())
                dev.ip = ipIt->second;
            else if (dev.ip.isEmpty() && srcIp.isNotEmpty())
                dev.ip = srcIp;

            return &dev;
        };

        for (const auto& rr : records)
        {
            if (rr.type == DanteMdns::kTypePtr)
            {
                if (sameDnsName (rr.name, kSvcArc))
                {
                    const std::string host = stripDnsSuffixPreserveCase (rr.targetName, arcSuffixNorm);
                    if (! host.empty())
                    {
                        const std::string hostLower = toLowerAscii (host);
                        if (rr.ttl == 0)
                            discoveredDevices.erase (hostLower);
                        else
                            findOrCreateDevice (host);
                    }
                }
                else if (sameDnsName (rr.name, kSvcChan))
                {
                    const std::string inst = stripDnsSuffixPreserveCase (rr.targetName, chanSuffixNorm);
                    const auto at = inst.rfind ('@');
                    if (at != std::string::npos && at > 0 && at + 1 < inst.size())
                    {
                        const std::string chName = inst.substr (0, at);
                        const std::string host = inst.substr (at + 1);
                        const std::string hostLower = toLowerAscii (host);
                        const juce::String chJuce (chName);

                        if (rr.ttl == 0)
                        {
                            const auto it = discoveredDevices.find (hostLower);
                            if (it != discoveredDevices.end())
                            {
                                auto& chs = it->second.txChannels;
                                chs.erase (std::remove (chs.begin(), chs.end(), chJuce), chs.end());
                            }
                        }
                        else if (auto* dev = findOrCreateDevice (host))
                        {
                            if (std::find (dev->txChannels.begin(), dev->txChannels.end(), chJuce)
                                == dev->txChannels.end())
                                dev->txChannels.push_back (chJuce);
                        }
                    }
                }
            }
            else if (rr.type == DanteMdns::kTypeSrv)
            {
                const std::string arcHost = stripDnsSuffixPreserveCase (rr.name, arcSuffixNorm);
                if (! arcHost.empty() && rr.ttl > 0)
                {
                    if (auto* dev = findOrCreateDevice (arcHost))
                    {
                        dev->arcPort = rr.srvPort;
                        const std::string tgtHost = stripDnsSuffixPreserveCase (rr.targetName, "local");
                        const auto ipIt = hostIps.find (toLowerAscii (tgtHost));
                        if (ipIt != hostIps.end())
                            dev->ip = ipIt->second;
                    }
                }
            }
            else if (rr.type == DanteMdns::kTypeTxt && rr.ttl > 0)
            {
                const std::string arcHost = stripDnsSuffixPreserveCase (rr.name, arcSuffixNorm);
                if (! arcHost.empty())
                {
                    if (auto* dev = findOrCreateDevice (arcHost))
                    {
                        const auto props = DanteMdns::parseTxtMap (rr.txtStrings);
                        if (const auto mfIt = props.find ("mf"); mfIt != props.end())
                            dev->manufacturer = juce::String (mfIt->second);
                        if (const auto modelIt = props.find ("model"); modelIt != props.end())
                            dev->model = juce::String (modelIt->second);
                    }
                }
            }
        }
    }

    void pruneExpiredDevices (std::int64_t ts)
    {
        std::lock_guard<std::mutex> lock (stateMutex);
        for (auto it = discoveredDevices.begin(); it != discoveredDevices.end();)
        {
            if (ts - it->second.lastSeenMs > kDeviceExpiryMs)
                it = discoveredDevices.erase (it);
            else
                ++it;
        }
    }

    std::optional<ResolvedService> resolveService (const std::string& fqdn, int timeoutMs)
    {
        if (! running.load (std::memory_order_acquire))
        {
            setError ("mDNS is not running");
            return std::nullopt;
        }

        const std::string key = normalizeDnsName (fqdn);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (std::max (timeoutMs, 50));
        auto nextQueryAt = std::chrono::steady_clock::now();
        std::string lastTargetAsked;

        auto sendSrvTxtQuery = [&]()
        {
            const std::vector<MdnsQuestion> qs {
                MdnsQuestion { fqdn, DanteMdns::kTypeSrv, DanteMdns::kClassIn, false },
                MdnsQuestion { fqdn, DanteMdns::kTypeTxt, DanteMdns::kClassIn, false }
            };
            const auto pkt = DanteMdns::buildMdnsQueryPacket (qs);
            sendRaw (pkt, DanteMdns::kMdnsMulticastIp, DanteMdns::kMdnsPort);
        };

        auto sendAQuery = [&] (const std::string& targetHost)
        {
            std::string targetFqdn = targetHost;
            if (! targetFqdn.empty() && targetFqdn.back() != '.')
                targetFqdn.push_back ('.');

            const std::vector<MdnsQuestion> qs {
                MdnsQuestion { targetFqdn, DanteMdns::kTypeA, DanteMdns::kClassIn, false }
            };
            const auto pkt = DanteMdns::buildMdnsQueryPacket (qs);
            sendRaw (pkt, DanteMdns::kMdnsMulticastIp, DanteMdns::kMdnsPort);
        };

        while (! stopRequested.load (std::memory_order_acquire))
        {
            std::string pendingATarget;
            {
                std::lock_guard<std::mutex> lock (cacheMutex);
                const auto srvIt = srvCache.find (key);
                const auto txtIt = txtCache.find (key);
                if (srvIt != srvCache.end() && txtIt != txtCache.end())
                {
                    const auto aIt = aCache.find (srvIt->second.targetName);
                    if (aIt != aCache.end())
                    {
                        ResolvedService out;
                        out.ip = formatIpv4Octets (aIt->second.ipv4);
                        out.port = srvIt->second.port;
                        out.props = txtIt->second.props;
                        return out;
                    }
                    pendingATarget = srvIt->second.targetName;
                }
            }

            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline)
                break;

            if (! pendingATarget.empty() && pendingATarget != lastTargetAsked)
            {
                sendAQuery (pendingATarget);
                lastTargetAsked = pendingATarget;
            }

            if (now >= nextQueryAt)
            {
                sendSrvTxtQuery();
                if (! pendingATarget.empty())
                    sendAQuery (pendingATarget);
                nextQueryAt = now + std::chrono::milliseconds (450);
            }

            const auto waitUntil = std::min (deadline, nextQueryAt);
            std::unique_lock<std::mutex> lock (cacheMutex);
            cacheCv.wait_until (lock, waitUntil);
        }

        return std::nullopt;
    }

    void workerLoop()
    {
        std::vector<std::uint8_t> recvBuf (kRecvBufSize);

        // 起動直後に 2 回（0ms / 250ms 間隔）アナウンスし、その後は 30 秒周期。
        sendAllAnnouncements (kDefaultTtl);
        auto nextAnnounceAt = std::chrono::steady_clock::now() + std::chrono::milliseconds (250);
        auto nextPruneAt = std::chrono::steady_clock::now() + std::chrono::seconds (5);

        while (! stopRequested.load (std::memory_order_acquire))
        {
            if (net::waitReadable (sock, 20))
            {
                while (! stopRequested.load (std::memory_order_acquire))
                {
                    juce::String srcIp;
                    std::uint16_t srcPort = 0;
                    const auto received = net::recvFrom (sock, recvBuf.data(), recvBuf.size(), &srcIp, &srcPort);
                    if (received <= 0)
                        break;

                    MdnsPacket pkt;
                    if (! DanteMdns::parseMdnsPacket (recvBuf.data(), static_cast<std::size_t> (received), pkt))
                        continue;

                    if (pkt.isResponse)
                        handleResponse (pkt, srcIp);
                    else
                        handleQuery (pkt, srcIp, srcPort);
                }
            }

            const auto now = std::chrono::steady_clock::now();
            if (! stopRequested.load (std::memory_order_acquire) && now >= nextAnnounceAt)
            {
                sendAllAnnouncements (kDefaultTtl);
                nextAnnounceAt = now + std::chrono::seconds (30);
            }

            if (now >= nextPruneAt)
            {
                pruneExpiredDevices (nowMs());
                nextPruneAt = now + std::chrono::seconds (5);
            }
        }

        // 終了時に TTL=0 の goodbye パケットを送信する。
        sendAllAnnouncements (0);
    }
};

// ============================================================================
// DanteMdns public API
// ============================================================================

DanteMdns::DanteMdns()
    : impl (std::make_unique<Impl>())
{
}

DanteMdns::~DanteMdns()
{
    stop();
}

bool DanteMdns::start (const MdnsServiceConfig& config)
{
    stop();

    std::array<std::uint8_t, 4> ipv4Octets {};
    if (! parseIpv4Octets (config.ipv4, ipv4Octets))
    {
        impl->setError ("Invalid IPv4 address for mDNS: " + config.ipv4);
        return false;
    }

    if (config.friendlyHostname.isEmpty())
    {
        impl->setError ("mDNS friendlyHostname is empty");
        return false;
    }

    if (! net::ensureSocketsInitialized())
    {
        impl->setError ("Failed to initialize sockets");
        return false;
    }

    auto sock = net::createUdpSocket();
    if (! isSocketValid (sock))
    {
        impl->setError ("Failed to create UDP socket for mDNS");
        return false;
    }

    net::setReuseAddrPort (sock);
    net::setNonBlocking (sock);

    std::uint16_t boundPort = 0;
    if (! net::bindUdp (sock, "", kMdnsPort, &boundPort))
    {
        net::closeSocket (sock);
        impl->setError ("Failed to bind UDP port 5353 for mDNS");
        return false;
    }

    if (! net::joinMulticastGroup (sock, kMdnsMulticastIp, config.ipv4))
    {
        net::closeSocket (sock);
        impl->setError ("Failed to join multicast group 224.0.0.251 on " + config.ipv4);
        return false;
    }

    net::setMulticastTtlLoopIf (sock, 255, true, config.ipv4);

    {
        std::lock_guard<std::mutex> lock (impl->stateMutex);
        impl->config = config;
        impl->selfIpv4 = ipv4Octets;
        impl->selfHostFqdn = config.friendlyHostname.toStdString() + ".local.";
        impl->selfOrigin = config.deviceIdHex.toStdString() + "," + std::to_string (config.processId);
        impl->lastError.clear();
    }

    {
        std::lock_guard<std::mutex> lock (impl->sendMutex);
        impl->sock = sock;
    }

    impl->stopRequested.store (false, std::memory_order_release);
    impl->running.store (true, std::memory_order_release);
    impl->workerThread = std::thread ([this]() { impl->workerLoop(); });
    return true;
}

void DanteMdns::stop()
{
    impl->stopRequested.store (true, std::memory_order_release);
    impl->cacheCv.notify_all();

    if (impl->workerThread.joinable())
        impl->workerThread.join();

    {
        std::lock_guard<std::mutex> lock (impl->sendMutex);
        if (isSocketValid (impl->sock))
        {
            net::closeSocket (impl->sock);
            impl->sock = invalidSocketValue();
        }
    }

    impl->running.store (false, std::memory_order_release);
}

bool DanteMdns::isRunning() const noexcept
{
    return impl->running.load (std::memory_order_acquire);
}

void DanteMdns::updateTxChannelName (int index, const juce::String& friendlyName)
{
    if (index < 0)
        return;

    std::vector<MdnsRecord> goodbyeRecords;
    std::vector<MdnsRecord> announceRecords;
    std::vector<MdnsRecord> additionals;

    {
        std::lock_guard<std::mutex> lock (impl->stateMutex);
        const auto uIdx = static_cast<std::size_t> (index);
        if (uIdx >= impl->config.txFactoryNames.size())
            return;

        if (impl->config.txFriendlyNames.size() < impl->config.txFactoryNames.size())
            impl->config.txFriendlyNames.resize (impl->config.txFactoryNames.size());

        const juce::String oldFriendly = impl->config.txFriendlyNames[uIdx];
        if (oldFriendly == friendlyName)
            return;

        const juce::String factoryName = impl->config.txFactoryNames[uIdx];
        impl->config.txFriendlyNames[uIdx] = friendlyName;

        if (impl->running.load (std::memory_order_acquire))
        {
            if (oldFriendly.isNotEmpty() && oldFriendly != factoryName)
                impl->appendChannelRecordsLocked (index, oldFriendly, false, 0, goodbyeRecords);

            if (factoryName.isNotEmpty())
                impl->appendChannelRecordsLocked (index, factoryName, true, kDefaultTtl, announceRecords);

            if (friendlyName.isNotEmpty() && friendlyName != factoryName)
                impl->appendChannelRecordsLocked (index, friendlyName, false, kDefaultTtl, announceRecords);

            additionals.push_back (makeARecord (impl->selfHostFqdn, impl->selfIpv4, kDefaultTtl));
        }
    }

    if (! goodbyeRecords.empty())
        impl->sendResponseBatched (goodbyeRecords, {}, kMdnsMulticastIp, kMdnsPort);

    if (! announceRecords.empty())
        impl->sendResponseBatched (announceRecords, additionals, kMdnsMulticastIp, kMdnsPort);
}

void DanteMdns::setMulticastBundle (int bundleId,
                                    const std::vector<std::optional<int>>& channelIndices,
                                    int fpp,
                                    const juce::String& mcastIp,
                                    std::uint16_t mcastPort)
{
    std::array<std::uint8_t, 4> mcastOctets {};
    if (! parseIpv4Octets (mcastIp, mcastOctets))
    {
        impl->setError ("Invalid multicast IP for bundle: " + mcastIp);
        return;
    }

    std::vector<MdnsRecord> announceRecords;
    std::vector<MdnsRecord> additionals;

    {
        std::lock_guard<std::mutex> lock (impl->stateMutex);

        std::set<int> affectedChannels;
        for (auto it = impl->channelToBundle.begin(); it != impl->channelToBundle.end();)
        {
            if (it->second.bundleId == bundleId)
            {
                affectedChannels.insert (it->first);
                it = impl->channelToBundle.erase (it);
            }
            else
            {
                ++it;
            }
        }

        Impl::BundleInfo info;
        info.bundleId = bundleId;
        info.channelIndices = channelIndices;
        info.fpp = fpp;
        info.mcastIp = mcastIp;
        info.mcastOctets = mcastOctets;
        info.mcastPort = mcastPort;
        impl->bundles[bundleId] = info;

        for (std::size_t chInBundle = 0; chInBundle < channelIndices.size(); ++chInBundle)
        {
            if (channelIndices[chInBundle].has_value())
            {
                const int chIdx = *channelIndices[chInBundle];
                impl->channelToBundle[chIdx] = Impl::ChannelBundlePtr { bundleId, static_cast<int> (chInBundle) };
                affectedChannels.insert (chIdx);
            }
        }

        if (impl->running.load (std::memory_order_acquire))
        {
            impl->appendBundleRecordsLocked (info, kDefaultTtl, announceRecords);

            for (int chIdx : affectedChannels)
            {
                if (chIdx < 0 || static_cast<std::size_t> (chIdx) >= impl->config.txFactoryNames.size())
                    continue;

                const auto uIdx = static_cast<std::size_t> (chIdx);
                const auto& factoryName = impl->config.txFactoryNames[uIdx];
                if (factoryName.isNotEmpty())
                    impl->appendChannelRecordsLocked (chIdx, factoryName, true, kDefaultTtl, announceRecords);

                if (uIdx < impl->config.txFriendlyNames.size())
                {
                    const auto& friendlyName = impl->config.txFriendlyNames[uIdx];
                    if (friendlyName.isNotEmpty() && friendlyName != factoryName)
                        impl->appendChannelRecordsLocked (chIdx, friendlyName, false, kDefaultTtl, announceRecords);
                }
            }

            additionals.push_back (makeARecord (impl->selfHostFqdn, impl->selfIpv4, kDefaultTtl));
        }
    }

    if (! announceRecords.empty())
        impl->sendResponseBatched (announceRecords, additionals, kMdnsMulticastIp, kMdnsPort);
}

void DanteMdns::removeMulticastBundle (int bundleId)
{
    std::vector<MdnsRecord> goodbyeRecords;
    std::vector<MdnsRecord> chanUpdates;
    std::vector<MdnsRecord> additionals;

    {
        std::lock_guard<std::mutex> lock (impl->stateMutex);

        const auto bIt = impl->bundles.find (bundleId);
        if (bIt == impl->bundles.end())
            return;

        std::set<int> affectedChannels;
        for (auto it = impl->channelToBundle.begin(); it != impl->channelToBundle.end();)
        {
            if (it->second.bundleId == bundleId)
            {
                affectedChannels.insert (it->first);
                it = impl->channelToBundle.erase (it);
            }
            else
            {
                ++it;
            }
        }

        if (impl->running.load (std::memory_order_acquire))
        {
            impl->appendBundleRecordsLocked (bIt->second, 0, goodbyeRecords);

            for (int chIdx : affectedChannels)
            {
                if (chIdx < 0 || static_cast<std::size_t> (chIdx) >= impl->config.txFactoryNames.size())
                    continue;

                const auto uIdx = static_cast<std::size_t> (chIdx);
                const auto& factoryName = impl->config.txFactoryNames[uIdx];
                if (factoryName.isNotEmpty())
                    impl->appendChannelRecordsLocked (chIdx, factoryName, true, kDefaultTtl, chanUpdates);

                if (uIdx < impl->config.txFriendlyNames.size())
                {
                    const auto& friendlyName = impl->config.txFriendlyNames[uIdx];
                    if (friendlyName.isNotEmpty() && friendlyName != factoryName)
                        impl->appendChannelRecordsLocked (chIdx, friendlyName, false, kDefaultTtl, chanUpdates);
                }
            }

            additionals.push_back (makeARecord (impl->selfHostFqdn, impl->selfIpv4, kDefaultTtl));
        }

        impl->bundles.erase (bIt);
    }

    if (! goodbyeRecords.empty())
        impl->sendResponseBatched (goodbyeRecords, {}, kMdnsMulticastIp, kMdnsPort);

    if (! chanUpdates.empty())
        impl->sendResponseBatched (chanUpdates, additionals, kMdnsMulticastIp, kMdnsPort);
}

std::optional<DanteAdvertisedChannel> DanteMdns::queryChannel (const juce::String& txHostname,
                                                               const juce::String& txChannelName,
                                                               int timeoutMs)
{
    if (txHostname.isEmpty() || txChannelName.isEmpty())
        return std::nullopt;

    const std::string fqdn = txChannelName.toStdString() + "@" + txHostname.toStdString() + "." + kSvcChan;
    const auto resolved = impl->resolveService (fqdn, timeoutMs);
    if (! resolved.has_value())
        return std::nullopt;

    const auto& props = resolved->props;

    std::uint64_t nchan = 0;
    std::uint64_t chId = 0;
    std::uint64_t enc = 0;
    std::uint64_t dbcp1 = 0;
    std::uint64_t latencyNs = 0;
    std::uint64_t rate = 48000;

    if (! parseIntProperty (props, "nchan", nchan)
        || ! parseIntProperty (props, "id", chId)
        || ! (parseIntProperty (props, "enc", enc) || parseIntProperty (props, "en", enc))
        || ! parseIntProperty (props, "dbcp1", dbcp1)
        || ! parseIntProperty (props, "latency_ns", latencyNs))
        return std::nullopt;

    parseIntProperty (props, "rate", rate);

    const auto fppIt = props.find ("fpp");
    if (fppIt == props.end())
        return std::nullopt;

    std::uint16_t fppMax = 0;
    std::uint16_t fppMin = 0;
    if (! parseFppRange (fppIt->second, fppMax, fppMin))
        return std::nullopt;

    DanteAdvertisedChannel out;
    out.ip = resolved->ip;
    out.port = resolved->port;
    out.txHostname = txHostname;
    out.txChannelName = txChannelName;
    out.txChannelId = static_cast<std::uint16_t> (chId);
    out.channelsPerFlow = static_cast<int> (nchan);
    out.bitsPerSample = static_cast<int> (enc);
    out.sampleRate = static_cast<int> (rate);
    out.dbcp1 = static_cast<std::uint16_t> (dbcp1);
    out.fppMin = fppMin;
    out.fppMax = fppMax;
    out.minRxLatencyNs = static_cast<std::uint32_t> (latencyNs);

    for (const auto& [k, v] : props)
    {
        if (k.size() > 2 && k[0] == 'b' && k[1] == '.')
        {
            try
            {
                const int bid = std::stoi (k.substr (2));
                const int chInBundle = std::stoi (v);
                if (chInBundle > 0)
                {
                    out.hasMulticast = true;
                    out.bundleId = bid;
                    out.channelInBundle = chInBundle - 1;
                }
            }
            catch (...)
            {
            }
            break;
        }
    }

    return out;
}

std::optional<DanteAdvertisedBundle> DanteMdns::queryBundle (const juce::String& bundleFullName,
                                                             int timeoutMs)
{
    if (bundleFullName.isEmpty())
        return std::nullopt;

    std::string fqdn = bundleFullName.toStdString();
    const std::string bundSuffixNorm = normalizeDnsName (kSvcBund);
    if (! endsWithDnsSuffix (normalizeDnsName (fqdn), bundSuffixNorm))
    {
        while (! fqdn.empty() && fqdn.back() == '.')
            fqdn.pop_back();
        fqdn += ".";
        fqdn += kSvcBund;
    }

    const auto resolved = impl->resolveService (fqdn, timeoutMs);
    if (! resolved.has_value())
        return std::nullopt;

    const auto& props = resolved->props;

    std::uint64_t nchan = 0;
    std::uint64_t bundleId = 0;
    std::uint64_t enc = 0;
    std::uint64_t fpp = 0;
    std::uint64_t latencyNs = 0;
    std::uint64_t rate = 48000;
    std::uint64_t port = 0;

    if (! parseIntProperty (props, "nchan", nchan)
        || ! parseIntProperty (props, "id", bundleId)
        || ! (parseIntProperty (props, "enc", enc) || parseIntProperty (props, "en", enc))
        || ! parseIntProperty (props, "fpp", fpp)
        || ! parseIntProperty (props, "latency_ns", latencyNs)
        || ! parseIntProperty (props, "p.0", port))
        return std::nullopt;

    parseIntProperty (props, "rate", rate);

    const auto ipIt = props.find ("a.0");
    if (ipIt == props.end() || ipIt->second.empty())
        return std::nullopt;

    DanteAdvertisedBundle out;
    out.bundleFullName = bundleFullName;
    out.channelsPerFlow = static_cast<int> (nchan);
    out.bundleId = static_cast<int> (bundleId);
    out.bitsPerSample = static_cast<int> (enc);
    out.sampleRate = static_cast<int> (rate);
    out.fpp = static_cast<std::uint16_t> (fpp);
    out.minRxLatencyNs = static_cast<std::uint32_t> (latencyNs);
    out.mediaIp = juce::String (ipIt->second);
    out.mediaPort = static_cast<std::uint16_t> (port);
    return out;
}

void DanteMdns::sendDiscoveryBrowse()
{
    if (! isRunning())
        return;

    const std::vector<MdnsQuestion> qs {
        MdnsQuestion { kSvcArc, kTypePtr, kClassIn, false },
        MdnsQuestion { kSvcChan, kTypePtr, kClassIn, false }
    };
    const auto pkt = buildMdnsQueryPacket (qs);
    impl->sendRaw (pkt, kMdnsMulticastIp, kMdnsPort);
}

std::vector<DanteDiscoveredDevice> DanteMdns::getDiscoveredDevices() const
{
    const std::int64_t ts = nowMs();
    std::vector<DanteDiscoveredDevice> result;

    std::lock_guard<std::mutex> lock (impl->stateMutex);
    result.reserve (impl->discoveredDevices.size());
    for (auto it = impl->discoveredDevices.begin(); it != impl->discoveredDevices.end();)
    {
        if (ts - it->second.lastSeenMs > kDeviceExpiryMs)
        {
            it = impl->discoveredDevices.erase (it);
            continue;
        }
        result.push_back (it->second);
        ++it;
    }

    return result;
}

juce::String DanteMdns::getLastError() const
{
    std::lock_guard<std::mutex> lock (impl->stateMutex);
    return impl->lastError;
}

} // namespace eeq::audio
