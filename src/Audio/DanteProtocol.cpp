#include "Audio/DanteProtocol.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace eeq::audio::dante
{
namespace
{

// ============================================================================
// Big-endian read / write helpers
// ============================================================================

inline std::uint16_t readBe16 (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8)
                                      | static_cast<std::uint16_t>(p[1]));
}

inline std::uint32_t readBe32 (const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 24)
           | (static_cast<std::uint32_t>(p[1]) << 16)
           | (static_cast<std::uint32_t>(p[2]) << 8)
           | static_cast<std::uint32_t>(p[3]);
}

inline void writeBe16At (std::vector<std::uint8_t>& buf, std::size_t pos, std::uint16_t v) noexcept
{
    buf[pos] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
    buf[pos + 1] = static_cast<std::uint8_t>(v & 0xffu);
}

inline void writeBe32At (std::vector<std::uint8_t>& buf, std::size_t pos, std::uint32_t v) noexcept
{
    buf[pos] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
    buf[pos + 1] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
    buf[pos + 2] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
    buf[pos + 3] = static_cast<std::uint8_t>(v & 0xffu);
}

inline void appendU8 (std::vector<std::uint8_t>& buf, std::uint8_t v)
{
    buf.push_back(v);
}

inline void appendBe16 (std::vector<std::uint8_t>& buf, std::uint16_t v)
{
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
    buf.push_back(static_cast<std::uint8_t>(v & 0xffu));
}

inline void appendBe32 (std::vector<std::uint8_t>& buf, std::uint32_t v)
{
    buf.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
    buf.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
    buf.push_back(static_cast<std::uint8_t>(v & 0xffu));
}

inline void appendBeI32 (std::vector<std::uint8_t>& buf, std::int32_t v)
{
    appendBe32(buf, static_cast<std::uint32_t>(v));
}

inline void appendBytes (std::vector<std::uint8_t>& buf, const std::uint8_t* src, std::size_t len)
{
    if (src != nullptr && len > 0)
        buf.insert(buf.end(), src, src + len);
}

inline void appendZeros (std::vector<std::uint8_t>& buf, std::size_t count)
{
    buf.insert(buf.end(), count, 0u);
}

inline void alignBuf (std::vector<std::uint8_t>& buf, std::size_t alignment)
{
    const std::size_t rem = buf.size() % alignment;
    if (rem != 0)
        appendZeros(buf, alignment - rem);
}

inline std::string clampedHostname (const std::string& name)
{
    if (name.size() <= kMaxHostnameLength)
        return name;
    return name.substr(0, kMaxHostnameLength);
}

inline std::uint16_t appendCString (std::vector<std::uint8_t>& buf, const std::string& s)
{
    const auto offset = static_cast<std::uint16_t>(buf.size());
    buf.insert(buf.end(), s.begin(), s.end());
    buf.push_back(0u);
    return offset;
}

inline std::uint16_t appendCStringOrZero (std::vector<std::uint8_t>& buf, const std::string& s)
{
    if (s.empty())
        return 0;
    return appendCString(buf, s);
}

inline void writeFixedStr (std::vector<std::uint8_t>& buf,
                           std::size_t offset,
                           std::size_t maxLen,
                           const std::string& s) noexcept
{
    if (offset >= buf.size())
        return;
    const std::size_t avail = std::min(maxLen, buf.size() - offset);
    const std::size_t copyLen = std::min(avail, s.size());
    if (copyLen > 0)
        std::memcpy(buf.data() + offset, s.data(), copyLen);
}

inline bool readCStringBounded (const std::uint8_t* data,
                                std::size_t len,
                                std::size_t offset,
                                std::string& out)
{
    if (data == nullptr || offset >= len)
        return false;
    const std::uint8_t* start = data + offset;
    const std::size_t maxLen = len - offset;
    const void* nul = std::memchr(start, 0, maxLen);
    if (nul == nullptr)
        return false;
    const auto strLen = static_cast<std::size_t>(static_cast<const std::uint8_t*>(nul) - start);
    out.assign(reinterpret_cast<const char*>(start), strLen);
    return true;
}

// ============================================================================
// Common ARC descriptor writers (matching proto_arc.rs byte-for-byte)
// ============================================================================

inline void appendCommonChannelsDescriptor (std::vector<std::uint8_t>& buf,
                                            const DanteDeviceIdentity& id)
{
    // proto_arc::CommonChannelsDescriptor (16 bytes)
    appendBe32(buf, id.sampleRate);
    appendU8(buf, 1);                              // unknown1_1
    appendU8(buf, 1);                              // unknown2_1
    appendBe16(buf, id.bitsPerSample);             // bits_per_sample_1
    appendBe16(buf, 0x0400);                       // unknown3_400
    appendBe16(buf, id.bitsPerSample);             // bits_per_sample_2
    appendBe16(buf, id.bitsPerSample);             // bits_per_sample_3
    appendBe16(buf, id.pcmType);                   // pcm_type
}

inline void appendDestinationSocketDescriptor (std::vector<std::uint8_t>& buf,
                                               std::uint16_t port,
                                               const std::array<std::uint8_t, 4>& addr)
{
    // proto_arc::DestinationSocketDescriptor (8 bytes)
    appendBe16(buf, 0x8002);
    appendBe16(buf, port);
    appendBytes(buf, addr.data(), addr.size());
}

// Generic ARC pagination helper matching proto_arc::paginate_make_response.
// Working buffer starts with kReqRespHeaderSize (10) zero bytes so buf.size()
// directly equals the on-wire offset relative to the packet start.
template <typename TransformFn>
std::pair<std::uint16_t, std::vector<std::uint8_t>> paginateArcResponse (
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    std::uint8_t spaceItems,
    std::size_t totalSourceCount,
    std::size_t itemSize,
    TransformFn&& transform)
{
    const auto startIndexOpt = extractPaginateStartIndex(reqContent, reqLen);
    if (!startIndexOpt.has_value())
        return { static_cast<std::uint16_t>(0xffff), {} };

    const std::size_t startIndex = *startIndexOpt;

    std::vector<std::uint8_t> buf;
    buf.reserve(kArcPacketSizeSoftLimit + 64);
    appendZeros(buf, kReqRespHeaderSize);
    appendU8(buf, spaceItems);
    appendU8(buf, 0);

    if (spaceItems == 0)
    {
        return { kCodeOk, std::vector<std::uint8_t>(buf.begin() + static_cast<std::ptrdiff_t>(kReqRespHeaderSize),
                                                    buf.end()) };
    }

    appendZeros(buf, static_cast<std::size_t>(spaceItems) * itemSize);

    std::size_t itemPos = kReqRespHeaderSize + 2;
    std::size_t actualItems = 0;
    bool haveMore = false;
    std::vector<std::uint8_t> serializedItem;
    serializedItem.reserve(itemSize);

    for (std::size_t i = startIndex; i < totalSourceCount; ++i)
    {
        if (actualItems >= static_cast<std::size_t>(spaceItems))
        {
            haveMore = true;
            break;
        }
        serializedItem.clear();
        if (!transform(i, buf, serializedItem))
            continue;

        if (serializedItem.size() == itemSize)
            std::memcpy(buf.data() + itemPos, serializedItem.data(), itemSize);

        itemPos += itemSize;
        ++actualItems;

        if (buf.size() >= kArcPacketSizeSoftLimit && (i + 1) < totalSourceCount)
        {
            haveMore = true;
            break;
        }
    }

    buf[kReqRespHeaderSize + 1] = static_cast<std::uint8_t>(actualItems);

    const std::uint16_t code = haveMore ? kCodeMore : kCodeOk;
    std::vector<std::uint8_t> payload(buf.begin() + static_cast<std::ptrdiff_t>(kReqRespHeaderSize),
                                      buf.end());
    return { code, std::move(payload) };
}

} // namespace

// ============================================================================
// Generic Req/Resp framing
// ============================================================================

bool parseReqRespPacket (const std::uint8_t* data, std::size_t len, ReqRespPacket& out) noexcept
{
    if (data == nullptr || len < kReqRespHeaderSize)
        return false;

    const std::uint16_t startCode = readBe16(data);
    const std::uint16_t totalLength = readBe16(data + 2);
    const std::uint16_t seqnum = readBe16(data + 4);
    const std::uint16_t opcode1 = readBe16(data + 6);
    const std::uint16_t opcode2 = readBe16(data + 8);

    if (totalLength < kReqRespHeaderSize || static_cast<std::size_t>(totalLength) > len)
        return false;

    out.startCode = startCode;
    out.totalLength = totalLength;
    out.seqnum = seqnum;
    out.opcode1 = opcode1;
    out.opcode2 = opcode2;
    out.content = data + kReqRespHeaderSize;
    out.contentLen = static_cast<std::size_t>(totalLength) - kReqRespHeaderSize;
    return true;
}

std::vector<std::uint8_t> buildReqRespPacket (std::uint16_t startCode,
                                              std::uint16_t seqnum,
                                              std::uint16_t opcode1,
                                              std::uint16_t opcode2,
                                              const std::uint8_t* content,
                                              std::size_t contentLen)
{
    const std::size_t maxContent = static_cast<std::size_t>(std::numeric_limits<std::uint16_t>::max())
                                   - kReqRespHeaderSize;
    const std::size_t clampedLen = (content != nullptr) ? std::min(contentLen, maxContent) : 0;
    const auto totalLen = static_cast<std::uint16_t>(kReqRespHeaderSize + clampedLen);

    std::vector<std::uint8_t> pkt;
    pkt.reserve(totalLen);
    appendBe16(pkt, startCode);
    appendBe16(pkt, totalLen);
    appendBe16(pkt, seqnum);
    appendBe16(pkt, opcode1);
    appendBe16(pkt, opcode2);
    appendBytes(pkt, content, clampedLen);
    return pkt;
}

std::optional<std::size_t> extractPaginateStartIndex (const std::uint8_t* content,
                                                      std::size_t len) noexcept
{
    if (content == nullptr || len < 4)
        return std::nullopt;
    const std::uint16_t raw = readBe16(content + 2);
    if (raw == 0)
        return std::nullopt;
    return static_cast<std::size_t>(raw - 1);
}

// ============================================================================
// ARC response builders
// ============================================================================

std::vector<std::uint8_t> buildArcChannelsAndFlowsCountResponse (const DanteDeviceIdentity& id,
                                                                 std::uint16_t txCount,
                                                                 std::uint16_t rxCount)
{
    (void) id;
    // proto_arc::channels_and_flows_count::Response (34 bytes)
    std::vector<std::uint8_t> buf;
    buf.reserve(34);
    appendU8(buf, 0x00);                                                 // unknown1_0
    appendU8(buf, 0x30);                                                 // flags2: supports_tx_channel_rename (bit4) | supports_tx_multicast (bit5)
    appendBe16(buf, txCount);                                            // tx_channels_count
    appendBe16(buf, rxCount);                                            // rx_channels_count
    appendBe16(buf, 4);                                                  // unknown2_4
    appendBe16(buf, std::min<std::uint16_t>(kMaxChannelsInFlow, txCount)); // max_channels_in_flow
    appendBe16(buf, 8);                                                  // unknown4_8
    appendBe16(buf, kMaxFlows);                                          // max_tx_flows
    appendBe16(buf, kMaxFlows);                                          // max_rx_flows
    appendBe16(buf, static_cast<std::uint16_t>(txCount + rxCount));      // unknown5_total_channels
    appendBe16(buf, 1);                                                  // unknown6_1
    appendBe16(buf, 1);                                                  // unknown7_1
    appendZeros(buf, 12);                                                // unknown8_0 ([u16; 6])
    return buf;
}

std::vector<std::uint8_t> buildArcGetDeviceNameResponse (const DanteDeviceIdentity& id)
{
    const std::string friendly = clampedHostname(id.friendlyHostname);
    std::vector<std::uint8_t> buf;
    buf.reserve(friendly.size() + 1);
    appendCString(buf, friendly);
    return buf;
}

std::vector<std::uint8_t> buildArcGetDeviceNamesResponse (const DanteDeviceIdentity& id)
{
    // proto_arc::get_device_names::ResponseHeader (38 bytes, 19 x u16)
    constexpr std::size_t kHeaderSize = 38;

    const std::string friendly = clampedHostname(id.friendlyHostname);
    const std::string factory = clampedHostname(id.factoryHostname);

    std::vector<std::uint8_t> buf;
    buf.reserve(kHeaderSize + friendly.size() + factory.size() + id.boardName.size() + 16);
    appendZeros(buf, kHeaderSize);

    const auto offsetOf = [&buf]() -> std::uint16_t
    {
        return static_cast<std::uint16_t>(buf.size() + kReqRespHeaderSize);
    };

    const std::uint16_t friendlyOffset = offsetOf();
    appendCString(buf, friendly);
    const std::uint16_t factoryOffset = offsetOf();
    appendCString(buf, factory);
    const std::uint16_t boardOffset = offsetOf();
    appendCString(buf, id.boardName);
    const std::uint16_t revOffset = offsetOf();
    static constexpr const char kRevStr[] = ":705";
    appendBytes(buf, reinterpret_cast<const std::uint8_t*>(kRevStr), sizeof(kRevStr)); // includes '\0'

    // Fill header fields at byte offsets matching proto_arc::get_device_names::ResponseHeader
    // 0..2:   unknown1_0 = 0
    // 2..4:   unknown2_0 = 0
    // 4..6:   unknown3_0 = 0
    writeBe16At(buf, 6, boardOffset);
    writeBe16At(buf, 8, revOffset);
    // 10..12: unknown4_0 = 0
    writeBe16At(buf, 12, friendlyOffset);
    writeBe16At(buf, 14, factoryOffset);
    writeBe16At(buf, 16, friendlyOffset);
    // 18..30: unknown5_0 ([u16; 6]) = 0
    writeBe16At(buf, 30, 0x2729); // start_code
    // 32..34: unknown6_0 = 0
    writeBe16At(buf, 34, 0x1102); // unknown_opcode_1102
    // 36..38: unknown7_0 = 0

    return buf;
}

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcReceiveChannelsResponse (
    const DanteDeviceIdentity& id,
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<ChannelDesc>& rxChannels,
    const std::vector<RxChannelSubInfo>& subs)
{
    // proto_arc::get_receive_channels::ChannelDescriptor (20 bytes)
    constexpr std::size_t kItemSize = 20;
    const auto spaceItems = static_cast<std::uint8_t>(std::min<std::size_t>(rxChannels.size(), 32));
    std::uint16_t commonDescriptorOffset = 0;

    return paginateArcResponse(
        reqContent,
        reqLen,
        spaceItems,
        rxChannels.size(),
        kItemSize,
        [&](std::size_t idx, std::vector<std::uint8_t>& buf, std::vector<std::uint8_t>& item) -> bool
        {
            if (commonDescriptorOffset == 0)
            {
                commonDescriptorOffset = static_cast<std::uint16_t>(buf.size());
                appendCommonChannelsDescriptor(buf, id);
            }

            std::uint16_t txChannelNameOffset = 0;
            std::uint16_t txHostnameOffset = 0;
            std::uint32_t statusValue = 0;

            if (idx < subs.size() && subs[idx].hasSubscription)
            {
                txChannelNameOffset = appendCString(buf, subs[idx].txChannelName);
                txHostnameOffset = appendCString(buf, subs[idx].txHostname);
                statusValue = static_cast<std::uint32_t>(subs[idx].status);
            }

            const std::uint16_t friendlyNameOffset = appendCString(buf, rxChannels[idx].friendlyName);

            appendBe16(item, static_cast<std::uint16_t>(idx + 1)); // channel_id (1-based)
            appendBe16(item, 6);                                   // unknown1_6
            appendBe16(item, commonDescriptorOffset);
            appendBe16(item, txChannelNameOffset);
            appendBe16(item, txHostnameOffset);
            appendBe16(item, friendlyNameOffset);
            appendBe32(item, statusValue);
            appendBe32(item, 0);                                   // unknown2_0
            return true;
        });
}

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcTransmitChannelsResponse (
    const DanteDeviceIdentity& id,
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<ChannelDesc>& txChannels)
{
    // proto_arc::get_transmit_channels::ChannelDescriptor (8 bytes)
    constexpr std::size_t kItemSize = 8;
    const auto spaceItems = static_cast<std::uint8_t>(std::min<std::size_t>(txChannels.size(), 32));
    std::uint16_t commonDescriptorOffset = 0;

    return paginateArcResponse(
        reqContent,
        reqLen,
        spaceItems,
        txChannels.size(),
        kItemSize,
        [&](std::size_t idx, std::vector<std::uint8_t>& buf, std::vector<std::uint8_t>& item) -> bool
        {
            if (commonDescriptorOffset == 0)
            {
                commonDescriptorOffset = static_cast<std::uint16_t>(buf.size());
                appendCommonChannelsDescriptor(buf, id);
            }

            const std::uint16_t nameOffset = appendCString(buf, txChannels[idx].factoryName);

            appendBe16(item, static_cast<std::uint16_t>(idx + 1)); // channel_id (1-based)
            appendBe16(item, 7);                                   // unknown1_7
            appendBe16(item, commonDescriptorOffset);
            appendBe16(item, nameOffset);
            return true;
        });
}

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcTransmitFriendlyNamesResponse (
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<ChannelDesc>& txChannels)
{
    // proto_arc::get_transmit_channels_friendly_names::ChannelDescriptor (6 bytes)
    constexpr std::size_t kItemSize = 6;
    const auto spaceItems = static_cast<std::uint8_t>(std::min<std::size_t>(txChannels.size(), 32));
    bool wroteLeadingZero = false;

    return paginateArcResponse(
        reqContent,
        reqLen,
        spaceItems,
        txChannels.size(),
        kItemSize,
        [&](std::size_t idx, std::vector<std::uint8_t>& buf, std::vector<std::uint8_t>& item) -> bool
        {
            if (!wroteLeadingZero)
            {
                appendBe32(buf, 0);
                wroteLeadingZero = true;
            }

            const auto channelId = static_cast<std::uint16_t>(idx + 1);
            const std::uint16_t friendlyNameOffset = appendCString(buf, txChannels[idx].friendlyName);

            appendBe16(item, channelId);
            appendBe16(item, channelId);
            appendBe16(item, friendlyNameOffset);
            return true;
        });
}

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcQueryTxFlowsResponse (
    const DanteDeviceIdentity& id,
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<TxFlowDesc>& flows)
{
    // Each table entry is a big-endian u16 offset to FlowDescriptorHeader.
    constexpr std::size_t kItemSize = 2;
    const auto spaceItems = static_cast<std::uint8_t>(std::min<std::uint16_t>(kMaxFlows, 16));

    return paginateArcResponse(
        reqContent,
        reqLen,
        spaceItems,
        flows.size(),
        kItemSize,
        [&](std::size_t idx, std::vector<std::uint8_t>& buf, std::vector<std::uint8_t>& item) -> bool
        {
            const TxFlowDesc& flow = flows[idx];
            const std::string flowName = std::to_string(flow.flowId) + "_" + std::to_string(id.processId);

            const std::uint16_t localTxFlowNameOffset = appendCString(buf, flowName);
            const std::uint16_t remoteHostnameOffset = appendCStringOrZero(buf, flow.rxHostname);
            const std::uint16_t remoteRxFlowNameOffset = appendCStringOrZero(buf, flow.rxFlowName);
            const bool isMulticast = (remoteHostnameOffset == 0 && remoteRxFlowNameOffset == 0);

            alignBuf(buf, 4);
            const auto receiverSocketDescriptorOffset = static_cast<std::uint16_t>(buf.size());
            appendDestinationSocketDescriptor(buf, flow.dstPort, flow.dstIp);

            // proto_arc::query_tx_flows::NamesDescriptor (20 bytes)
            const auto namesDescriptorOffset = static_cast<std::uint16_t>(buf.size());
            appendBe16(buf, 0x0a00);
            appendBe16(buf, 1);
            appendBe16(buf, remoteHostnameOffset);
            appendBe16(buf, remoteRxFlowNameOffset);
            appendBe16(buf, 0x0010);
            appendBe16(buf, localTxFlowNameOffset);
            if (isMulticast)
            {
                appendBe32(buf, flow.latencyNs);
                appendBe32(buf, 0);
            }
            else
            {
                appendZeros(buf, 8);
            }

            // proto_arc::query_tx_flows::FlowDescriptorHeader (18 bytes)
            const auto mainDescriptorOffset = static_cast<std::uint16_t>(buf.size());
            appendBe16(buf, flow.flowId);
            appendBe16(buf, isMulticast ? static_cast<std::uint16_t>(2) : static_cast<std::uint16_t>(0x11));
            appendBe32(buf, id.sampleRate);
            appendBe16(buf, 0);
            appendBe16(buf, id.bitsPerSample);
            appendBe16(buf, 1);
            appendBe16(buf, static_cast<std::uint16_t>(flow.localChannelIndices.size()));
            appendBe16(buf, receiverSocketDescriptorOffset);

            for (const auto& ch : flow.localChannelIndices)
                appendBe16(buf, ch.has_value() ? static_cast<std::uint16_t>(*ch + 1) : 0);

            // proto_arc::query_tx_flows::FlowDescriptorFooter (2 bytes)
            appendBe16(buf, namesDescriptorOffset);

            appendBe16(item, mainDescriptorOffset);
            return true;
        });
}

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcQueryRxFlowsResponse (
    const DanteDeviceIdentity& id,
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<RxFlowDesc>& flows)
{
    constexpr std::size_t kItemSize = 2;
    const auto spaceItems = static_cast<std::uint8_t>(std::min<std::uint16_t>(kMaxFlows, 16));
    const std::uint64_t sr = (id.sampleRate > 0) ? id.sampleRate : 48000;

    return paginateArcResponse(
        reqContent,
        reqLen,
        spaceItems,
        flows.size(),
        kItemSize,
        [&](std::size_t idx, std::vector<std::uint8_t>& buf, std::vector<std::uint8_t>& item) -> bool
        {
            const RxFlowDesc& flow = flows[idx];

            alignBuf(buf, 4);
            const auto receiverSocketDescriptorOffset = static_cast<std::uint16_t>(buf.size());
            appendDestinationSocketDescriptor(buf, flow.rxPort, id.ip);

            // proto_arc::query_rx_flows::Descriptor2 (16 bytes)
            const auto descriptor2Offset = static_cast<std::uint16_t>(buf.size());
            const std::uint64_t latencyNs64 = (static_cast<std::uint64_t>(flow.latencySamples) * 1'000'000'000ULL) / sr;
            const auto latencyNs = static_cast<std::uint32_t>(
                std::min<std::uint64_t>(latencyNs64, std::numeric_limits<std::uint32_t>::max()));
            appendBe16(buf, 9);
            appendBe16(buf, 1);
            appendBe16(buf, 0x0800);
            appendBe16(buf, 0);
            appendBe32(buf, latencyNs);
            appendBe32(buf, 0);

            std::size_t maxBits = 0;
            for (const auto& mask : flow.channelsMap)
                maxBits = std::max(maxBits, mask.size());
            const std::size_t wordsPerBitmask = std::max<std::size_t>(1, (maxBits + 15) / 16);

            std::vector<std::uint16_t> bitmaskOffsets;
            bitmaskOffsets.reserve(flow.channelsMap.size());
            for (const auto& mask : flow.channelsMap)
            {
                bitmaskOffsets.push_back(static_cast<std::uint16_t>(buf.size()));
                std::size_t chi = 0;
                for (std::size_t w = 0; w < wordsPerBitmask; ++w)
                {
                    std::uint16_t word = 0;
                    for (std::uint16_t bit = 0; bit < 16; ++bit)
                    {
                        if (chi < mask.size() && mask[chi])
                            word |= static_cast<std::uint16_t>(1u << bit);
                        ++chi;
                    }
                    appendBe16(buf, word);
                }
            }

            alignBuf(buf, 4);
            // proto_arc::query_rx_flows::FlowDescriptorHeader (20 bytes)
            const auto mainDescriptorOffset = static_cast<std::uint16_t>(buf.size());
            appendBe16(buf, flow.flowId);
            appendBe16(buf, 1);
            appendBe32(buf, id.sampleRate);
            appendBe16(buf, 0);
            appendBe16(buf, id.bitsPerSample);
            appendBe16(buf, 1);
            appendBe16(buf, static_cast<std::uint16_t>(flow.channelsMap.size()));
            appendBe16(buf, static_cast<std::uint16_t>(wordsPerBitmask));
            appendBe16(buf, receiverSocketDescriptorOffset);

            for (const std::uint16_t pos : bitmaskOffsets)
                appendBe16(buf, pos);

            // proto_arc::query_rx_flows::FlowDescriptorFooter (2 bytes)
            appendBe16(buf, descriptor2Offset);

            appendBe16(item, mainDescriptorOffset);
            return true;
        });
}

std::vector<std::uint8_t> buildArcOpcode1100Response()
{
    return std::vector<std::uint8_t>(110, 0u);
}

std::vector<std::uint8_t> buildArcOpcode1102Response()
{
    return std::vector<std::uint8_t>(94, 0u);
}

std::vector<std::uint8_t> buildArcClockDomain3300Response()
{
    return { 0x38, 0x00, 0x38, 0xfd, 0x38, 0xfe, 0x38, 0xff };
}

// ============================================================================
// ARC request parsers (+ test client builder)
// ============================================================================

std::vector<RenameRequest> parseArcRenameTxChannelsRequest (const std::uint8_t* content, std::size_t len)
{
    // proto_arc::rename_tx_channels::SingleChannelRenameRequest (6 bytes)
    constexpr std::size_t kItemSize = 6;
    std::vector<RenameRequest> out;
    if (content == nullptr || len < 2)
        return out;

    const std::size_t maxItems = (len - 2) / kItemSize;
    const std::size_t count = std::min(static_cast<std::size_t>(content[1]), maxItems);
    out.reserve(count);

    for (std::size_t i = 0; i < count; ++i)
    {
        const std::uint8_t* item = content + 2 + i * kItemSize;
        // item[0..2]: unknown1_0
        const std::uint16_t channelId = readBe16(item + 2);
        const std::uint16_t rawOffset = readBe16(item + 4);
        if (channelId == 0 || rawOffset <= kReqRespHeaderSize)
            continue;

        const std::size_t nameOffset = static_cast<std::size_t>(rawOffset) - kReqRespHeaderSize;
        std::string newName;
        if (!readCStringBounded(content, len, nameOffset, newName))
            continue;

        out.push_back(RenameRequest { channelId, std::move(newName) });
    }
    return out;
}

std::vector<RenameRequest> parseArcRenameRxChannelsRequest (const std::uint8_t* content, std::size_t len)
{
    // proto_arc::rename_rx_channels::SingleChannelRenameRequest (4 bytes)
    constexpr std::size_t kItemSize = 4;
    std::vector<RenameRequest> out;
    if (content == nullptr || len < 2)
        return out;

    const std::size_t maxItems = (len - 2) / kItemSize;
    const std::size_t count = std::min(static_cast<std::size_t>(content[1]), maxItems);
    out.reserve(count);

    for (std::size_t i = 0; i < count; ++i)
    {
        const std::uint8_t* item = content + 2 + i * kItemSize;
        const std::uint16_t channelId = readBe16(item);
        const std::uint16_t rawOffset = readBe16(item + 2);
        if (channelId == 0 || rawOffset <= kReqRespHeaderSize)
            continue;

        const std::size_t nameOffset = static_cast<std::size_t>(rawOffset) - kReqRespHeaderSize;
        std::string newName;
        if (!readCStringBounded(content, len, nameOffset, newName))
            continue;

        out.push_back(RenameRequest { channelId, std::move(newName) });
    }
    return out;
}

std::vector<MulticastTxCreateRequest> parseArcCreateMulticastTxFlowRequest (const std::uint8_t* content,
                                                                            std::size_t len)
{
    constexpr std::size_t kDescHeaderSize = 16; // proto_arc::create_multicast_tx_flow::FlowDescriptorHeader
    constexpr std::size_t kDescFooterSize = 2;  // FlowDescriptorFooter

    std::vector<MulticastTxCreateRequest> out;
    if (content == nullptr || len < 2)
        return out;

    const std::size_t maxItems = (len - 2) / 2;
    const std::size_t count = std::min(static_cast<std::size_t>(content[1]), maxItems);
    out.reserve(count);

    for (std::size_t i = 0; i < count; ++i)
    {
        const std::uint16_t rawOffset = readBe16(content + 2 + i * 2);
        if (rawOffset < kReqRespHeaderSize)
            continue;

        const std::size_t descOffset = static_cast<std::size_t>(rawOffset) - kReqRespHeaderSize;
        if (descOffset > len || (len - descOffset) < kDescHeaderSize)
            continue;

        const std::uint8_t* hdr = content + descOffset;
        const std::uint16_t flowId = readBe16(hdr);
        const std::uint16_t flowType = readBe16(hdr + 2);
        const std::uint16_t channelsCount = readBe16(hdr + 14);

        if (flowType != 2 || flowId == 0 || flowId > kMaxFlows)
            continue;

        const std::size_t afterHeader = descOffset + kDescHeaderSize;
        const std::size_t channelsBytes = static_cast<std::size_t>(channelsCount) * 2;
        if (afterHeader > len || (len - afterHeader) < channelsBytes + kDescFooterSize)
            continue;

        MulticastTxCreateRequest req;
        req.flowId = flowId;
        req.channelIndices.reserve(channelsCount);
        for (std::size_t c = 0; c < channelsCount; ++c)
        {
            const std::uint16_t chId = readBe16(content + afterHeader + c * 2);
            if (chId > 0)
                req.channelIndices.emplace_back(static_cast<std::uint16_t>(chId - 1));
            else
                req.channelIndices.emplace_back(std::nullopt);
        }
        out.push_back(std::move(req));
    }
    return out;
}

std::vector<std::uint16_t> parseArcDeleteMulticastTxFlowRequest (const std::uint8_t* content,
                                                                 std::size_t len)
{
    std::vector<std::uint16_t> out;
    if (content == nullptr || len < 4)
        return out;

    const std::size_t requested = readBe16(content);
    const std::size_t maxItems = (len - 4) / 2;
    const std::size_t count = std::min(requested, maxItems);
    out.reserve(count);

    for (std::size_t i = 0; i < count; ++i)
    {
        const std::uint16_t id = readBe16(content + 4 + i * 2);
        if (id > 0)
            out.push_back(id);
    }
    return out;
}

std::vector<ChannelSubscriptionRequest> parseArcSetSubscriptionsRequest (const std::uint8_t* content,
                                                                         std::size_t len)
{
    // proto_arc::set_channels_subscriptions::SingleChannelSubscriptionRequest (6 bytes)
    constexpr std::size_t kItemSize = 6;
    std::vector<ChannelSubscriptionRequest> out;
    if (content == nullptr || len < 2)
        return out;

    const std::size_t maxItems = (len - 2) / kItemSize;
    const std::size_t count = std::min(static_cast<std::size_t>(content[1]), maxItems);
    out.reserve(count);

    for (std::size_t i = 0; i < count; ++i)
    {
        const std::uint8_t* item = content + 2 + i * kItemSize;
        const std::uint16_t localChannelId = readBe16(item);
        const std::uint16_t txChOffset = readBe16(item + 2);
        const std::uint16_t txHostOffset = readBe16(item + 4);

        if (localChannelId == 0)
            continue;

        ChannelSubscriptionRequest req;
        req.localChannelId = localChannelId;

        if (txChOffset == 0 && txHostOffset == 0)
        {
            out.push_back(std::move(req));
            continue;
        }

        if (txChOffset < kReqRespHeaderSize || txHostOffset < kReqRespHeaderSize)
            continue;

        const std::size_t chOff = static_cast<std::size_t>(txChOffset) - kReqRespHeaderSize;
        const std::size_t hostOff = static_cast<std::size_t>(txHostOffset) - kReqRespHeaderSize;
        if (!readCStringBounded(content, len, chOff, req.txChannelName)
            || !readCStringBounded(content, len, hostOff, req.txHostname))
        {
            continue;
        }

        out.push_back(std::move(req));
    }
    return out;
}

std::vector<std::uint8_t> buildArcSetSubscriptionsRequest (
    const std::vector<ChannelSubscriptionRequest>& reqs)
{
    constexpr std::size_t kItemSize = 6;
    const std::size_t count = std::min<std::size_t>(reqs.size(), 255);

    std::vector<std::uint8_t> buf;
    buf.reserve(2 + count * kItemSize + 64);
    appendU8(buf, static_cast<std::uint8_t>(count));
    appendU8(buf, static_cast<std::uint8_t>(count));
    appendZeros(buf, count * kItemSize);

    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& req = reqs[i];
        std::uint16_t txChOffset = 0;
        std::uint16_t txHostOffset = 0;

        if (!req.txChannelName.empty() && !req.txHostname.empty())
        {
            txChOffset = static_cast<std::uint16_t>(buf.size() + kReqRespHeaderSize);
            appendCString(buf, req.txChannelName);
            txHostOffset = static_cast<std::uint16_t>(buf.size() + kReqRespHeaderSize);
            appendCString(buf, req.txHostname);
        }

        const std::size_t itemPos = 2 + i * kItemSize;
        writeBe16At(buf, itemPos, req.localChannelId);
        writeBe16At(buf, itemPos + 2, txChOffset);
        writeBe16At(buf, itemPos + 4, txHostOffset);
    }

    return buf;
}

std::optional<std::uint16_t> parseArcRemoveSubscription3014 (const std::uint8_t* content,
                                                             std::size_t len)
{
    if (content == nullptr || len < 6)
        return std::nullopt;
    const std::uint16_t localChannelId = readBe16(content + 4);
    if (localChannelId == 0)
        return std::nullopt;
    return localChannelId;
}

// ============================================================================
// CMC
// ============================================================================

std::vector<std::uint8_t> buildCmcDeviceAdvertisementResponse (const DanteDeviceIdentity& id)
{
    // proto_cmc::DeviceAdvertisement (22 bytes)
    std::vector<std::uint8_t> buf;
    buf.reserve(22);
    appendBe16(buf, id.processId);
    appendBytes(buf, id.factoryDeviceId.data(), id.factoryDeviceId.size());
    appendBe16(buf, 1);                      // unknown1_1
    appendBe16(buf, 0);                      // unknown2_0
    appendBytes(buf, id.ip.data(), id.ip.size());
    appendBe16(buf, id.infoRequestPort);
    appendBe16(buf, 0);                      // unknown3_0
    return buf;
}

// ============================================================================
// Flows Control (dbcp1 = 0x1102)
// ============================================================================

bool parseFlowRequest0100 (const std::uint8_t* wholePacket,
                           std::size_t wholeLen,
                           FlowRequest0100& out)
{
    ReqRespPacket pkt;
    if (!parseReqRespPacket(wholePacket, wholeLen, pkt))
        return false;

    const std::uint8_t* c = pkt.content;
    const std::size_t cLen = pkt.contentLen;
    if (cLen < 16)
        return false;

    const std::uint16_t hostnameOffset = readBe16(c);
    const std::uint32_t sampleRate = readBe32(c + 2);
    const std::uint32_t bitsPerSample = readBe32(c + 6);
    // c[10..12] is expected to be 1
    const std::uint16_t numChannels = readBe16(c + 12);
    const std::uint16_t remoteDescrOffset = readBe16(c + 14);

    const std::size_t channelsBytes = static_cast<std::size_t>(numChannels) * 2;
    const std::size_t tailOffset = 16 + channelsBytes + 6;
    if (tailOffset > cLen || (cLen - tailOffset) < 4)
        return false;

    const std::uint16_t fpp = readBe16(c + tailOffset);
    const std::uint16_t rxFlowNameOffset = readBe16(c + tailOffset + 2);

    std::string hostname;
    std::string rxFlowName;
    if (!readCStringBounded(wholePacket, wholeLen, hostnameOffset, hostname))
        return false;
    if (!readCStringBounded(wholePacket, wholeLen, rxFlowNameOffset, rxFlowName))
        return false;

    if (static_cast<std::size_t>(remoteDescrOffset) > wholeLen
        || (wholeLen - static_cast<std::size_t>(remoteDescrOffset)) < 8)
    {
        return false;
    }

    const std::uint8_t* remDescr = wholePacket + remoteDescrOffset;
    const std::uint16_t rxPort = readBe16(remDescr + 2);
    std::array<std::uint8_t, 4> rxIp {};
    std::memcpy(rxIp.data(), remDescr + 4, 4);

    std::vector<std::optional<std::uint16_t>> txChannelIndices;
    txChannelIndices.reserve(numChannels);
    for (std::size_t i = 0; i < numChannels; ++i)
    {
        const std::uint16_t chId = readBe16(c + 16 + i * 2);
        if (chId > 0)
            txChannelIndices.emplace_back(static_cast<std::uint16_t>(chId - 1));
        else
            txChannelIndices.emplace_back(std::nullopt);
    }

    out.rxHostname = std::move(hostname);
    out.rxFlowName = std::move(rxFlowName);
    out.sampleRate = sampleRate;
    out.bitsPerSample = bitsPerSample;
    out.fpp = fpp;
    out.rxIp = rxIp;
    out.rxPort = rxPort;
    out.txChannelIndices = std::move(txChannelIndices);
    return true;
}

bool parseFlowStop0101 (const std::uint8_t* content,
                        std::size_t len,
                        FlowHandle& handleOut)
{
    if (content == nullptr || len < handleOut.size())
        return false;
    std::memcpy(handleOut.data(), content, handleOut.size());
    return true;
}

bool parseFlowUpdate0102 (const std::uint8_t* content,
                          std::size_t len,
                          FlowHandle& handleOut,
                          std::vector<std::optional<std::uint16_t>>& txChannelIndicesOut)
{
    if (content == nullptr || len < 8)
        return false;

    std::memcpy(handleOut.data(), content, handleOut.size());
    const std::uint16_t numChannels = readBe16(content + 6);
    const std::size_t channelsBytes = static_cast<std::size_t>(numChannels) * 2;
    if ((len - 8) < channelsBytes)
        return false;

    txChannelIndicesOut.clear();
    txChannelIndicesOut.reserve(numChannels);
    for (std::size_t i = 0; i < numChannels; ++i)
    {
        const std::uint16_t chId = readBe16(content + 8 + i * 2);
        if (chId > 0)
            txChannelIndicesOut.emplace_back(static_cast<std::uint16_t>(chId - 1));
        else
            txChannelIndicesOut.emplace_back(std::nullopt);
    }
    return true;
}

std::vector<std::uint8_t> buildFlowRequest0100 (
    std::uint16_t seqnum,
    const std::string& rxHostname,
    const std::string& rxFlowName,
    const std::array<std::uint8_t, 4>& rxIp,
    std::uint16_t rxPort,
    std::uint32_t sampleRate,
    std::uint32_t bitsPerSample,
    std::uint16_t fpp,
    const std::vector<std::optional<std::uint16_t>>& txChannelIds1Based)
{
    const std::size_t numChannels = txChannelIds1Based.size();
    const std::size_t stringsOffset = 0x26 + numChannels * 2 + kReqRespHeaderSize;

    std::vector<std::uint8_t> strings;
    strings.reserve(rxHostname.size() + rxFlowName.size() + 24);
    appendCString(strings, rxHostname);
    const auto rxFlowNameOffset = static_cast<std::uint16_t>(strings.size() + stringsOffset);
    appendCString(strings, rxFlowName);
    while ((strings.size() + stringsOffset) % 8 != 0)
        appendU8(strings, 0);
    const auto remoteDescrOffset = static_cast<std::uint16_t>(strings.size() + stringsOffset);
    appendBe16(strings, 0x0802);
    appendBe16(strings, rxPort);
    appendBytes(strings, rxIp.data(), rxIp.size());

    std::vector<std::uint8_t> body;
    body.reserve(0x26 + numChannels * 2 + strings.size());
    appendBe16(body, static_cast<std::uint16_t>(stringsOffset));
    appendBe32(body, sampleRate);
    appendBe32(body, bitsPerSample);
    appendBe16(body, 1);
    appendBe16(body, static_cast<std::uint16_t>(numChannels));
    appendBe16(body, remoteDescrOffset);
    for (const auto& ch : txChannelIds1Based)
        appendBe16(body, ch.value_or(0));
    appendBe16(body, static_cast<std::uint16_t>(0x1c + 2 * numChannels));
    appendBe16(body, 0x0a00);
    appendBe16(body, 0x0002);
    appendBe16(body, fpp);
    appendBe16(body, rxFlowNameOffset);
    appendZeros(body, 12);
    appendBytes(body, strings.data(), strings.size());

    return buildReqRespPacket(kDbcp1Version, seqnum, 0x0100, 0, body.data(), body.size());
}

std::vector<std::uint8_t> buildFlowStop0101 (std::uint16_t seqnum, const FlowHandle& handle)
{
    return buildReqRespPacket(kDbcp1Version, seqnum, 0x0101, 0, handle.data(), handle.size());
}

std::vector<std::uint8_t> buildFlowUpdate0102 (
    std::uint16_t seqnum,
    const FlowHandle& handle,
    const std::vector<std::optional<std::uint16_t>>& txChannelIds1Based)
{
    std::vector<std::uint8_t> body;
    body.reserve(8 + txChannelIds1Based.size() * 2);
    appendBytes(body, handle.data(), handle.size());
    appendBe16(body, static_cast<std::uint16_t>(txChannelIds1Based.size()));
    for (const auto& ch : txChannelIds1Based)
        appendBe16(body, ch.value_or(0));

    return buildReqRespPacket(kDbcp1Version, seqnum, 0x0102, 0, body.data(), body.size());
}

// ============================================================================
// ConMon / Info Multicast (32-byte header)
// ============================================================================

std::vector<std::uint8_t> buildMcastPacket (std::uint16_t startCode,
                                            std::uint16_t seqnum,
                                            const DanteDeviceIdentity& id,
                                            const std::array<std::uint8_t, 8>& opcode,
                                            const std::uint8_t* content,
                                            std::size_t contentLen)
{
    const std::size_t maxContent = static_cast<std::size_t>(std::numeric_limits<std::uint16_t>::max())
                                   - kMcastHeaderSize;
    const std::size_t clampedLen = (content != nullptr) ? std::min(contentLen, maxContent) : 0;
    const auto totalLen = static_cast<std::uint16_t>(kMcastHeaderSize + clampedLen);

    std::vector<std::uint8_t> vendor(8, 0x20u); // space-padded per info_mcast_server.rs
    writeFixedStr(vendor, 0, 8, id.vendorString);

    std::vector<std::uint8_t> pkt;
    pkt.reserve(totalLen);
    appendBe16(pkt, startCode);
    appendBe16(pkt, totalLen);
    appendBe16(pkt, seqnum);
    appendBe16(pkt, id.processId);
    appendBytes(pkt, id.factoryDeviceId.data(), id.factoryDeviceId.size());
    appendBytes(pkt, vendor.data(), vendor.size());
    appendBytes(pkt, opcode.data(), opcode.size());
    appendBytes(pkt, content, clampedLen);
    return pkt;
}

std::vector<std::uint8_t> buildBoardInfoPacket (std::uint16_t seqnum, const DanteDeviceIdentity& id)
{
    std::vector<std::uint8_t> content(200, 0u);
    // Firmware version
    content[0] = 4; content[1] = 1; content[2] = 0; content[3] = 6;
    content[0x23] = 2;
    // Hardware version
    content[4] = 4; content[5] = 1; content[6] = 0; content[7] = 3;
    content[0x27] = 1;
    // Boot version
    content[0x28] = 1; content[0x29] = 0; content[0x2a] = 0; content[0x2b] = 0;

    content[0x14] = id.aes67Supported ? 0x04u : 0x00u;
    content[0x15] = 0x00u;
    content[0x16] = 0x10u;
    content[0x17] = 0x00u;
    content[0xbb] = 0x1fu;

    writeFixedStr(content, 12, 8, id.boardName);
    writeFixedStr(content, 0x38, 16, id.boardName);

    static constexpr std::array<std::uint8_t, 8> kOpcode { 0x07, 0x2a, 0x00, 0x60, 0, 0, 0, 0 };
    return buildMcastPacket(0xffff, seqnum, id, kOpcode, content.data(), content.size());
}

std::vector<std::uint8_t> buildProductInfoPacket (std::uint16_t seqnum, const DanteDeviceIdentity& id)
{
    std::vector<std::uint8_t> content(336, 0u);
    writeFixedStr(content, 0, 8, id.manufacturer);
    writeFixedStr(content, 8, 8, id.boardName);
    // Product version bytes at 0x1c..0x20
    content[0x1c] = 1; content[0x1d] = 0; content[0x1e] = 0; content[0x1f] = 0;
    writeFixedStr(content, 0x2c, 16, id.manufacturer);
    writeFixedStr(content, 0xac, 16, id.modelName);

    static constexpr std::array<std::uint8_t, 8> kOpcode { 0x07, 0x2a, 0x00, 0xc0, 0, 0, 0, 0 };
    return buildMcastPacket(0xffff, seqnum, id, kOpcode, content.data(), content.size());
}

std::vector<std::uint8_t> buildClockStatsPacket (std::uint16_t seqnum,
                                                 const DanteDeviceIdentity& id,
                                                 std::int32_t freqOffsetPpb,
                                                 const std::array<std::uint8_t, 8>& masterClockId,
                                                 bool pllLocked)
{
    // Matches info_mcast_server.rs::send_clock_stats (112 bytes content)
    std::vector<std::uint8_t> content;
    content.reserve(112);
    appendU8(content, 0x00);
    appendU8(content, 0x03);
    appendU8(content, 0x00);
    appendU8(content, pllLocked ? 0x03u : 0x01u);
    appendU8(content, 0x00);
    appendU8(content, 0x00);
    appendU8(content, 0x00);
    appendU8(content, 0x9f);
    appendBeI32(content, freqOffsetPpb);
    appendBytes(content, id.mac.data(), id.mac.size());
    appendBe16(content, 0);
    appendBytes(content, masterClockId.data(), masterClockId.size());
    appendBytes(content, masterClockId.data(), masterClockId.size());
    appendZeros(content, 76);

    static constexpr std::array<std::uint8_t, 8> kOpcode { 0x07, 0x2a, 0x00, 0x20, 0, 0, 0, 0 };
    return buildMcastPacket(0xffff, seqnum, id, kOpcode, content.data(), content.size());
}

std::vector<std::uint8_t> buildNetworkInfoPacket (std::uint16_t seqnum, const DanteDeviceIdentity& id)
{
    // Matches info_mcast_server.rs::send_network_info (64 bytes content)
    std::vector<std::uint8_t> content;
    content.reserve(64);
    const std::uint8_t prefix[6] { 0x00, 0x01, 0x00, 0x00, 0x00, 0x00 };
    appendBytes(content, prefix, sizeof(prefix));
    appendBe16(content, id.linkSpeedMbps);
    appendBe16(content, 1);
    appendBytes(content, id.mac.data(), id.mac.size());
    appendBytes(content, id.ip.data(), id.ip.size());
    appendBytes(content, id.netmask.data(), id.netmask.size());
    appendBytes(content, id.gateway.data(), id.gateway.size());
    appendBytes(content, id.gateway.data(), id.gateway.size()); // DNS placeholder
    appendU8(content, 0x00);
    appendU8(content, 0x18);
    appendU8(content, 0x00);
    appendU8(content, 0x30);
    appendZeros(content, 28);

    static constexpr std::array<std::uint8_t, 8> kOpcode { 0x07, 0x2a, 0x00, 0x11, 0, 0, 0, 0 };
    return buildMcastPacket(0xffff, seqnum, id, kOpcode, content.data(), content.size());
}

std::vector<std::uint8_t> buildHeartbeatPacket (std::uint16_t seqnum,
                                                const DanteDeviceIdentity& id,
                                                std::optional<std::int32_t> freqOffsetPpb,
                                                const std::vector<std::uint8_t>& rxPeaks,
                                                const std::vector<std::uint8_t>& txPeaks,
                                                const std::vector<std::uint32_t>& rxFlowLatencies)
{
    std::vector<std::uint8_t> content;

    if (freqOffsetPpb.has_value())
    {
        // Section 0x8001: frequency offset (16 bytes)
        appendBe16(content, 16);
        appendBe16(content, 0x8001);
        appendBe16(content, 4);
        appendBe16(content, 4);
        appendBe16(content, seqnum);
        appendBe16(content, 0);
        appendBeI32(content, *freqOffsetPpb);

        // Section 0x8002: peak meters
        const std::size_t totalPeaks = txPeaks.size() + rxPeaks.size();
        if (totalPeaks > 0)
        {
            const std::size_t rawLen = 24 + totalPeaks;
            const std::size_t paddedLen = (rawLen + 3u) & ~std::size_t(3u);
            appendBe16(content, static_cast<std::uint16_t>(rawLen));
            appendBe16(content, 0x8002);
            appendBe16(content, 4);
            appendBe16(content, static_cast<std::uint16_t>(12 + totalPeaks));
            appendBe16(content, seqnum);
            appendBe16(content, 0);
            appendBe16(content, static_cast<std::uint16_t>(txPeaks.size()));
            appendBe16(content, 0);
            appendBe16(content, static_cast<std::uint16_t>(rxPeaks.size()));
            appendBe16(content, 0);
            appendBe16(content, 24);
            appendBe16(content, 0);
            appendBytes(content, txPeaks.data(), txPeaks.size());
            appendBytes(content, rxPeaks.data(), rxPeaks.size());
            if (paddedLen > rawLen)
                appendZeros(content, paddedLen - rawLen);
        }

        // Section 0x8003: RX flow latencies
        if (!rxFlowLatencies.empty())
        {
            const std::size_t flowsCount = rxFlowLatencies.size();
            const std::size_t sectionLen = 24 + flowsCount * 4;
            appendBe16(content, static_cast<std::uint16_t>(sectionLen));
            appendBe16(content, 0x8003);
            appendBe16(content, 4);
            appendBe16(content, static_cast<std::uint16_t>(12 + flowsCount * 4));
            appendBe16(content, seqnum);
            appendBe16(content, 0);
            appendBe16(content, static_cast<std::uint16_t>(flowsCount));
            appendBe16(content, 0);
            appendBe16(content, 24);
            appendBe16(content, 0);
            appendBe32(content, id.sampleRate);

            constexpr std::uint32_t kMaxLatency = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
            for (const std::uint32_t lat : rxFlowLatencies)
                appendBe32(content, std::min(lat, kMaxLatency));
        }
    }

    static constexpr std::array<std::uint8_t, 8> kOpcode { 0x00, 0x08, 0x00, 0x01, 0x10, 0x00, 0x00, 0x00 };
    return buildMcastPacket(0xfffe, seqnum, id, kOpcode, content.data(), content.size());
}

std::vector<std::uint8_t> buildChannelChangeNotification (
    std::uint16_t seqnum,
    const DanteDeviceIdentity& id,
    const std::vector<std::size_t>& channelIndices)
{
    std::vector<std::uint8_t> content(3, 0u);
    constexpr std::size_t kOffset = 2;

    for (const std::size_t ch : channelIndices)
    {
        const std::size_t byteIdx = ch / 8;
        const std::uint8_t bitMask = static_cast<std::uint8_t>(1u << (ch % 8));
        if (byteIdx >= (content.size() - kOffset))
            content.resize(byteIdx + kOffset + 1, 0u);
        content[byteIdx + kOffset] |= bitMask;
    }

    const auto maskLen = static_cast<std::uint16_t>(content.size() - kOffset);
    writeBe16At(content, 0, maskLen);

    static constexpr std::array<std::uint8_t, 8> kOpcode { 0x07, 0x2a, 0x01, 0x02, 0x00, 0x00, 0x00, 0x00 };
    return buildMcastPacket(0xffff, seqnum, id, kOpcode, content.data(), content.size());
}

// ============================================================================
// Dante Audio Media Packet (9-byte header + big-endian signed PCM)
// ============================================================================

void encodeDanteAudioPacket (std::uint64_t packetTsSamples,
                             std::uint32_t sampleRate,
                             int bytesPerSample,
                             int numChannels,
                             int numFrames,
                             const float* interleaved,
                             std::vector<std::uint8_t>& out)
{
    out.clear();
    if (sampleRate == 0
        || (bytesPerSample != 2 && bytesPerSample != 3 && bytesPerSample != 4)
        || numChannels <= 0
        || numFrames < 0)
    {
        return;
    }

    const std::size_t totalSamples = static_cast<std::size_t>(numFrames) * static_cast<std::size_t>(numChannels);
    if (totalSamples > 0 && interleaved == nullptr)
        return;

    const std::size_t payloadBytes = totalSamples * static_cast<std::size_t>(bytesPerSample);
    out.resize(kAudioHeaderSize + payloadBytes, 0u);

    out[0] = 0x02u;
    const auto seconds = static_cast<std::uint32_t>(packetTsSamples / sampleRate);
    const auto subsec = static_cast<std::uint32_t>(packetTsSamples % sampleRate);
    writeBe32At(out, 1, seconds);
    writeBe32At(out, 5, subsec);

    std::uint8_t* dst = out.data() + kAudioHeaderSize;
    for (std::size_t i = 0; i < totalSamples; ++i)
    {
        float s = interleaved[i];
        if (!std::isfinite(s))
            s = 0.0f;
        else if (s > 1.0f)
            s = 1.0f;
        else if (s < -1.0f)
            s = -1.0f;

        if (bytesPerSample == 2)
        {
            const std::int64_t q = std::clamp<std::int64_t>(
                std::llround(static_cast<double>(s) * 32768.0), -32768LL, 32767LL);
            const auto u = static_cast<std::uint16_t>(static_cast<std::int16_t>(q));
            dst[0] = static_cast<std::uint8_t>((u >> 8) & 0xffu);
            dst[1] = static_cast<std::uint8_t>(u & 0xffu);
            dst += 2;
        }
        else if (bytesPerSample == 3)
        {
            const std::int64_t q = std::clamp<std::int64_t>(
                std::llround(static_cast<double>(s) * 8388608.0), -8388608LL, 8388607LL);
            const auto u = static_cast<std::uint32_t>(static_cast<std::int32_t>(q));
            dst[0] = static_cast<std::uint8_t>((u >> 16) & 0xffu);
            dst[1] = static_cast<std::uint8_t>((u >> 8) & 0xffu);
            dst[2] = static_cast<std::uint8_t>(u & 0xffu);
            dst += 3;
        }
        else
        {
            const std::int64_t q = std::clamp<std::int64_t>(
                std::llround(static_cast<double>(s) * 2147483648.0), -2147483648LL, 2147483647LL);
            const auto u = static_cast<std::uint32_t>(static_cast<std::int32_t>(q));
            dst[0] = static_cast<std::uint8_t>((u >> 24) & 0xffu);
            dst[1] = static_cast<std::uint8_t>((u >> 16) & 0xffu);
            dst[2] = static_cast<std::uint8_t>((u >> 8) & 0xffu);
            dst[3] = static_cast<std::uint8_t>(u & 0xffu);
            dst += 4;
        }
    }
}

bool decodeDanteAudioPacket (const std::uint8_t* data,
                             std::size_t len,
                             std::uint32_t sampleRate,
                             int bytesPerSample,
                             int numChannels,
                             std::uint64_t& packetTsOut,
                             std::vector<float>& interleavedOut)
{
    if (data == nullptr
        || len < kAudioHeaderSize
        || sampleRate == 0
        || (bytesPerSample != 2 && bytesPerSample != 3 && bytesPerSample != 4)
        || numChannels <= 0)
    {
        return false;
    }

    const std::uint32_t seconds = readBe32(data + 1);
    const std::uint32_t subsec = readBe32(data + 5);
    packetTsOut = static_cast<std::uint64_t>(seconds) * static_cast<std::uint64_t>(sampleRate)
                  + static_cast<std::uint64_t>(subsec);

    const std::size_t audioBytes = len - kAudioHeaderSize;
    const std::size_t stride = static_cast<std::size_t>(numChannels) * static_cast<std::size_t>(bytesPerSample);
    const std::size_t numFrames = audioBytes / stride;
    const std::size_t totalSamples = numFrames * static_cast<std::size_t>(numChannels);

    interleavedOut.resize(totalSamples);
    const std::uint8_t* src = data + kAudioHeaderSize;

    for (std::size_t i = 0; i < totalSamples; ++i)
    {
        if (bytesPerSample == 2)
        {
            const auto v = static_cast<std::int16_t>(
                (static_cast<std::uint16_t>(src[0]) << 8)
                | static_cast<std::uint16_t>(src[1]));
            interleavedOut[i] = static_cast<float>(static_cast<double>(v) / 32768.0);
            src += 2;
        }
        else if (bytesPerSample == 3)
        {
            const std::uint32_t u = (static_cast<std::uint32_t>(src[0]) << 24)
                                    | (static_cast<std::uint32_t>(src[1]) << 16)
                                    | (static_cast<std::uint32_t>(src[2]) << 8);
            const std::int32_t v = static_cast<std::int32_t>(u) >> 8;
            interleavedOut[i] = static_cast<float>(static_cast<double>(v) / 8388608.0);
            src += 3;
        }
        else
        {
            const auto v = static_cast<std::int32_t>(readBe32(src));
            interleavedOut[i] = static_cast<float>(static_cast<double>(v) / 2147483648.0);
            src += 4;
        }
    }

    return true;
}

} // namespace eeq::audio::dante
