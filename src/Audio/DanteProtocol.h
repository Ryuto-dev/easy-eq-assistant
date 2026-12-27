#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace eeq::audio::dante
{

// ============================================================================
// Constants
// ============================================================================

inline constexpr std::uint16_t kArcPort = 4440;
inline constexpr std::uint16_t kCmcPort = 8800;
inline constexpr std::uint16_t kFlowsControlPort = 4455;
inline constexpr std::uint16_t kInfoRequestPort = 8700;
inline constexpr std::uint16_t kAltPortBase = 14440;

inline constexpr const char* kDeviceInfoMulticastIp = "224.0.0.231";
inline constexpr std::uint16_t kDeviceInfoPort = 8702;

inline constexpr const char* kHeartbeatMulticastIp = "224.0.0.233";
inline constexpr std::uint16_t kHeartbeatPort = 8708;

inline constexpr std::uint16_t kMulticastMediaPort = 4321;

inline constexpr std::size_t kReqRespHeaderSize = 10;
inline constexpr std::size_t kMcastHeaderSize = 32;
inline constexpr std::size_t kAudioHeaderSize = 9;
inline constexpr std::size_t kArcPacketSizeSoftLimit = 800;

inline constexpr std::array<std::uint8_t, 2> kKeepaliveBytes { 0x13, 0x37 };
inline constexpr std::int64_t kTxClockOffsetNs = -500000;

inline constexpr std::uint16_t kDbcp1Version = 0x1102;
inline constexpr std::uint16_t kCodeOk = 1;
inline constexpr std::uint16_t kCodeMore = 0x8112;
inline constexpr std::uint16_t kArcOpcode2320ResponseCode = 0x30;
inline constexpr std::uint16_t kFlowErrNotFound = 0x0103;
inline constexpr std::uint16_t kFlowErrSampleRateMismatch = 0x0301;
inline constexpr std::uint16_t kFlowErrInvalidRequest = 0x0302;
inline constexpr std::uint16_t kFlowErrTooManyTxFlows = 0x0315;

inline constexpr std::uint16_t kFppMin = 2;
inline constexpr std::uint16_t kFppMax = 256;
inline constexpr std::uint16_t kFppMaxAdvertised = 32;
inline constexpr std::uint16_t kMaxChannelsInFlow = 8;
inline constexpr std::uint16_t kMaxFlows = 32;

inline constexpr std::size_t kMaxHostnameLength = 31;

// ============================================================================
// Types
// ============================================================================

enum class SubscriptionStatus : std::uint32_t
{
    Unresolved = 1,
    InProgress = 8,
    TooManyTxFlows = 0x14,
    TxFail = 0x15,
    ReceivingUnicast = 0x01010009,
    ReceivingMulticast = 0x0101000a
};

struct DanteDeviceIdentity
{
    std::array<std::uint8_t, 4> ip {};
    std::array<std::uint8_t, 4> netmask {};
    std::array<std::uint8_t, 4> gateway {};
    std::array<std::uint8_t, 6> mac {};
    std::uint16_t linkSpeedMbps = 1000;
    std::string boardName = "EasyEQ-AoIP";
    std::string manufacturer = "EasyEQ";
    std::string modelName = "EasyEQ-Assistant";
    std::string modelNumber = "_000000000000000b";
    std::array<std::uint8_t, 8> factoryDeviceId {};
    std::uint16_t processId = 0;
    std::string vendorString = "Audinate";
    std::string friendlyHostname = "EasyEQ-Assistant"; // clamped <= 31 chars in helpers
    std::string factoryHostname = "EasyEQ-0000";       // clamped <= 31 chars in helpers
    std::uint32_t sampleRate = 48000;
    std::uint8_t bitsPerSample = 24;
    std::uint8_t pcmType = 0x0e;
    std::uint32_t rxLatencyNs = 5000000;
    std::uint32_t txLatencyNs = 5000000;
    std::uint16_t arcPort = kArcPort;
    std::uint16_t cmcPort = kCmcPort;
    std::uint16_t flowsControlPort = kFlowsControlPort;
    std::uint16_t infoRequestPort = kInfoRequestPort;
    bool aes67Supported = false;
};

struct ChannelDesc
{
    std::string factoryName;
    std::string friendlyName;
};

struct RxChannelSubInfo
{
    std::string txChannelName;
    std::string txHostname;
    SubscriptionStatus status = SubscriptionStatus::Unresolved;
    bool hasSubscription = false;
};

struct TxFlowDesc
{
    std::uint16_t flowId = 1; // 1-based
    std::string rxHostname;   // empty (+ empty rxFlowName) => multicast (flow_type = 2)
    std::string rxFlowName;   // non-empty => unicast (flow_type = 0x11)
    std::array<std::uint8_t, 4> dstIp {};
    std::uint16_t dstPort = 0;
    std::vector<std::optional<std::uint16_t>> localChannelIndices; // 0-based, nullopt => unused
    std::uint32_t latencyNs = 5000000;
};

struct RxFlowDesc
{
    std::uint16_t flowId = 1; // 1-based
    std::uint16_t rxPort = 0;
    std::uint32_t latencySamples = 240;
    std::vector<std::vector<bool>> channelsMap;
};

struct ReqRespPacket
{
    std::uint16_t startCode = 0;
    std::uint16_t totalLength = 0;
    std::uint16_t seqnum = 0;
    std::uint16_t opcode1 = 0;
    std::uint16_t opcode2 = 0;
    const std::uint8_t* content = nullptr;
    std::size_t contentLen = 0;
};

struct RenameRequest
{
    std::uint16_t channelId = 0; // 1-based
    std::string newName;
};

struct MulticastTxCreateRequest
{
    std::uint16_t flowId = 0;                                    // 1-based
    std::vector<std::optional<std::uint16_t>> channelIndices;    // 0-based
};

struct ChannelSubscriptionRequest
{
    std::uint16_t localChannelId = 0; // 1-based
    std::string txChannelName;        // empty => unsubscribe
    std::string txHostname;           // empty => unsubscribe
};

using FlowHandle = std::array<std::uint8_t, 6>;

struct FlowRequest0100
{
    std::string rxHostname;
    std::string rxFlowName;
    std::uint32_t sampleRate = 48000;
    std::uint32_t bitsPerSample = 24;
    std::uint16_t fpp = 32;
    std::array<std::uint8_t, 4> rxIp {};
    std::uint16_t rxPort = 0;
    std::vector<std::optional<std::uint16_t>> txChannelIndices; // 0-based
};

// ============================================================================
// Generic Req/Resp framing
// ============================================================================

bool parseReqRespPacket (const std::uint8_t* data, std::size_t len, ReqRespPacket& out) noexcept;

std::vector<std::uint8_t> buildReqRespPacket (std::uint16_t startCode,
                                              std::uint16_t seqnum,
                                              std::uint16_t opcode1,
                                              std::uint16_t opcode2,
                                              const std::uint8_t* content,
                                              std::size_t contentLen);

std::optional<std::size_t> extractPaginateStartIndex (const std::uint8_t* content,
                                                      std::size_t len) noexcept;

// ============================================================================
// ARC response builders (opcode2 returned with paginated responses)
// ============================================================================

std::vector<std::uint8_t> buildArcChannelsAndFlowsCountResponse (const DanteDeviceIdentity& id,
                                                                 std::uint16_t txCount,
                                                                 std::uint16_t rxCount);

std::vector<std::uint8_t> buildArcGetDeviceNameResponse (const DanteDeviceIdentity& id);

std::vector<std::uint8_t> buildArcGetDeviceNamesResponse (const DanteDeviceIdentity& id);

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcReceiveChannelsResponse (
    const DanteDeviceIdentity& id,
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<ChannelDesc>& rxChannels,
    const std::vector<RxChannelSubInfo>& subs);

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcTransmitChannelsResponse (
    const DanteDeviceIdentity& id,
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<ChannelDesc>& txChannels);

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcTransmitFriendlyNamesResponse (
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<ChannelDesc>& txChannels);

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcQueryTxFlowsResponse (
    const DanteDeviceIdentity& id,
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<TxFlowDesc>& flows);

std::pair<std::uint16_t, std::vector<std::uint8_t>> buildArcQueryRxFlowsResponse (
    const DanteDeviceIdentity& id,
    const std::uint8_t* reqContent,
    std::size_t reqLen,
    const std::vector<RxFlowDesc>& flows);

std::vector<std::uint8_t> buildArcOpcode1100Response();
std::vector<std::uint8_t> buildArcOpcode1102Response();
std::vector<std::uint8_t> buildArcClockDomain3300Response();

// ============================================================================
// ARC request parsers (+ test client builder)
// ============================================================================

std::vector<RenameRequest> parseArcRenameTxChannelsRequest (const std::uint8_t* content, std::size_t len);
std::vector<RenameRequest> parseArcRenameRxChannelsRequest (const std::uint8_t* content, std::size_t len);

std::vector<MulticastTxCreateRequest> parseArcCreateMulticastTxFlowRequest (const std::uint8_t* content,
                                                                            std::size_t len);

// Returns 1-based flow IDs to delete.
std::vector<std::uint16_t> parseArcDeleteMulticastTxFlowRequest (const std::uint8_t* content,
                                                                 std::size_t len);

std::vector<ChannelSubscriptionRequest> parseArcSetSubscriptionsRequest (const std::uint8_t* content,
                                                                         std::size_t len);

// Returns ARC 0x3010 request content payload (wrap with buildReqRespPacket to send on wire).
std::vector<std::uint8_t> buildArcSetSubscriptionsRequest (
    const std::vector<ChannelSubscriptionRequest>& reqs);

// Returns 1-based local channel ID, or std::nullopt if invalid.
std::optional<std::uint16_t> parseArcRemoveSubscription3014 (const std::uint8_t* content,
                                                             std::size_t len);

// ============================================================================
// CMC
// ============================================================================

std::vector<std::uint8_t> buildCmcDeviceAdvertisementResponse (const DanteDeviceIdentity& id);

// ============================================================================
// Flows Control (dbcp1 = 0x1102)
// ============================================================================

bool parseFlowRequest0100 (const std::uint8_t* wholePacket,
                           std::size_t wholeLen,
                           FlowRequest0100& out);

bool parseFlowStop0101 (const std::uint8_t* content,
                        std::size_t len,
                        FlowHandle& handleOut);

bool parseFlowUpdate0102 (const std::uint8_t* content,
                          std::size_t len,
                          FlowHandle& handleOut,
                          std::vector<std::optional<std::uint16_t>>& txChannelIndicesOut);

std::vector<std::uint8_t> buildFlowRequest0100 (
    std::uint16_t seqnum,
    const std::string& rxHostname,
    const std::string& rxFlowName,
    const std::array<std::uint8_t, 4>& rxIp,
    std::uint16_t rxPort,
    std::uint32_t sampleRate,
    std::uint32_t bitsPerSample,
    std::uint16_t fpp,
    const std::vector<std::optional<std::uint16_t>>& txChannelIds1Based);

std::vector<std::uint8_t> buildFlowStop0101 (std::uint16_t seqnum, const FlowHandle& handle);

std::vector<std::uint8_t> buildFlowUpdate0102 (
    std::uint16_t seqnum,
    const FlowHandle& handle,
    const std::vector<std::optional<std::uint16_t>>& txChannelIds1Based);

// ============================================================================
// ConMon / Info Multicast (32-byte header)
// ============================================================================

std::vector<std::uint8_t> buildMcastPacket (std::uint16_t startCode,
                                            std::uint16_t seqnum,
                                            const DanteDeviceIdentity& id,
                                            const std::array<std::uint8_t, 8>& opcode,
                                            const std::uint8_t* content,
                                            std::size_t contentLen);

std::vector<std::uint8_t> buildBoardInfoPacket (std::uint16_t seqnum, const DanteDeviceIdentity& id);

std::vector<std::uint8_t> buildProductInfoPacket (std::uint16_t seqnum, const DanteDeviceIdentity& id);

std::vector<std::uint8_t> buildClockStatsPacket (std::uint16_t seqnum,
                                                 const DanteDeviceIdentity& id,
                                                 std::int32_t freqOffsetPpb,
                                                 const std::array<std::uint8_t, 8>& masterClockId,
                                                 bool pllLocked);

std::vector<std::uint8_t> buildNetworkInfoPacket (std::uint16_t seqnum, const DanteDeviceIdentity& id);

std::vector<std::uint8_t> buildHeartbeatPacket (std::uint16_t seqnum,
                                                const DanteDeviceIdentity& id,
                                                std::optional<std::int32_t> freqOffsetPpb,
                                                const std::vector<std::uint8_t>& rxPeaks,
                                                const std::vector<std::uint8_t>& txPeaks,
                                                const std::vector<std::uint32_t>& rxFlowLatencies);

std::vector<std::uint8_t> buildChannelChangeNotification (
    std::uint16_t seqnum,
    const DanteDeviceIdentity& id,
    const std::vector<std::size_t>& channelIndices);

// ============================================================================
// Dante Audio Media Packet (9-byte header + big-endian signed PCM)
// ============================================================================

void encodeDanteAudioPacket (std::uint64_t packetTsSamples,
                             std::uint32_t sampleRate,
                             int bytesPerSample,
                             int numChannels,
                             int numFrames,
                             const float* interleaved,
                             std::vector<std::uint8_t>& out);

bool decodeDanteAudioPacket (const std::uint8_t* data,
                             std::size_t len,
                             std::uint32_t sampleRate,
                             int bytesPerSample,
                             int numChannels,
                             std::uint64_t& packetTsOut,
                             std::vector<float>& interleavedOut);

} // namespace eeq::audio::dante
