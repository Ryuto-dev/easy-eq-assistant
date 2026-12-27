#include "PtpClock.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace eeq::audio
{

namespace
{

constexpr std::int64_t kNsPerSec = 1'000'000'000LL;
constexpr std::int64_t kStepThresholdNs = 50'000'000LL;        // 50 ms
constexpr std::int64_t kMinFreqEstDtNs = 50'000'000LL;         // 50 ms
constexpr std::int64_t kMasterTimeoutNs = 5'000'000'000LL;     // 5 s
constexpr std::int64_t kDelayReqIntervalNs = 2'000'000'000LL;  // 2 s
constexpr std::int64_t kMaxPathDelayNs = 10'000'000LL;         // 10 ms
constexpr double kMaxFreqScale = 200.0e-6;                     // +/-200 ppm
constexpr double kMaxRawDrift = 500.0e-6;                      // outlier clamp for frequency estimation
constexpr double kServoKp = 0.25;
constexpr double kServoKi = 0.04;
constexpr double kPhasePullGain = 0.25;

std::uint16_t readBeU16 (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t> ((static_cast<std::uint16_t> (p[0]) << 8)
                                       | static_cast<std::uint16_t> (p[1]));
}

std::uint32_t readBeU32 (const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t> (p[0]) << 24)
         | (static_cast<std::uint32_t> (p[1]) << 16)
         | (static_cast<std::uint32_t> (p[2]) << 8)
         |  static_cast<std::uint32_t> (p[3]);
}

std::uint64_t readBeU48 (const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint64_t> (p[0]) << 40)
         | (static_cast<std::uint64_t> (p[1]) << 32)
         | (static_cast<std::uint64_t> (p[2]) << 24)
         | (static_cast<std::uint64_t> (p[3]) << 16)
         | (static_cast<std::uint64_t> (p[4]) << 8)
         |  static_cast<std::uint64_t> (p[5]);
}

std::int64_t readBeI64 (const std::uint8_t* p) noexcept
{
    const std::uint64_t u = (static_cast<std::uint64_t> (p[0]) << 56)
                          | (static_cast<std::uint64_t> (p[1]) << 48)
                          | (static_cast<std::uint64_t> (p[2]) << 40)
                          | (static_cast<std::uint64_t> (p[3]) << 32)
                          | (static_cast<std::uint64_t> (p[4]) << 24)
                          | (static_cast<std::uint64_t> (p[5]) << 16)
                          | (static_cast<std::uint64_t> (p[6]) << 8)
                          |  static_cast<std::uint64_t> (p[7]);
    return static_cast<std::int64_t> (u);
}

void writeBeU16 (std::uint8_t* p, std::uint16_t v) noexcept
{
    p[0] = static_cast<std::uint8_t> ((v >> 8) & 0xFFu);
    p[1] = static_cast<std::uint8_t> (v & 0xFFu);
}

void writeBeU32 (std::uint8_t* p, std::uint32_t v) noexcept
{
    p[0] = static_cast<std::uint8_t> ((v >> 24) & 0xFFu);
    p[1] = static_cast<std::uint8_t> ((v >> 16) & 0xFFu);
    p[2] = static_cast<std::uint8_t> ((v >> 8) & 0xFFu);
    p[3] = static_cast<std::uint8_t> (v & 0xFFu);
}

void writeBeU48 (std::uint8_t* p, std::uint64_t v) noexcept
{
    p[0] = static_cast<std::uint8_t> ((v >> 40) & 0xFFu);
    p[1] = static_cast<std::uint8_t> ((v >> 32) & 0xFFu);
    p[2] = static_cast<std::uint8_t> ((v >> 24) & 0xFFu);
    p[3] = static_cast<std::uint8_t> ((v >> 16) & 0xFFu);
    p[4] = static_cast<std::uint8_t> ((v >> 8) & 0xFFu);
    p[5] = static_cast<std::uint8_t> (v & 0xFFu);
}

// IEEE 1588 EUI-64 expansion from 6-byte UUID/MAC: {a, b, c, 0xFF, 0xFE, d, e, f}
std::array<std::uint8_t, 8> expandUuidToEui64 (const std::uint8_t* uuid6) noexcept
{
    return { uuid6[0], uuid6[1], uuid6[2], 0xFFu, 0xFEu, uuid6[3], uuid6[4], uuid6[5] };
}

bool composeTimestampNs (std::uint64_t seconds, std::uint32_t nanos, std::int64_t& outNs) noexcept
{
    if (nanos >= static_cast<std::uint32_t> (kNsPerSec))
        return false;

    constexpr std::uint64_t kMaxSafeSec = static_cast<std::uint64_t> (std::numeric_limits<std::int64_t>::max() / kNsPerSec) - 1ULL;
    if (seconds > kMaxSafeSec)
        return false;

    outNs = static_cast<std::int64_t> (seconds) * kNsPerSec + static_cast<std::int64_t> (nanos);
    return true;
}

void splitTimestampNs (std::int64_t ns, std::uint64_t& outSec, std::uint32_t& outNanos) noexcept
{
    if (ns <= 0)
    {
        outSec = 0;
        outNanos = 0;
        return;
    }

    const auto u = static_cast<std::uint64_t> (ns);
    outSec = u / static_cast<std::uint64_t> (kNsPerSec);
    outNanos = static_cast<std::uint32_t> (u % static_cast<std::uint64_t> (kNsPerSec));
}

} // namespace

// -----------------------------------------------------------------------------
// Static wire-format helpers
// -----------------------------------------------------------------------------
bool PtpClock::parsePtpV1Sync (const std::uint8_t* data, std::size_t len, PtpSyncInfo& out) noexcept
{
    if (data == nullptr || len < 48)
        return false;

    if (readBeU16 (data + 0) != 1u)
        return false;

    if (data[32] != 0x00u)
        return false;

    const auto sec = readBeU32 (data + 40);
    const auto ns = readBeU32 (data + 44);
    std::int64_t originNs = 0;
    if (! composeTimestampNs (sec, ns, originNs))
        return false;

    const auto flags = readBeU16 (data + 34);

    out = {};
    out.version = 1;
    out.domain = 0;
    out.sequenceId = readBeU16 (data + 30);
    // IEEE 1588-2002 (PTPv1): PTP_ASSIST (two-step / Follow_Up follows) is bit 3 (0x0008).
    // (0x0200 is PTPv2 twoStepFlag, not PTPv1.)
    out.twoStep = (flags & 0x0008u) != 0u;
    out.clockId = expandUuidToEui64 (data + 22);
    out.sourcePortNumber = readBeU16 (data + 28);
    out.originTimestampNs = originNs;
    out.correctionNs = 0;
    return true;
}

bool PtpClock::parsePtpV1FollowUp (const std::uint8_t* data, std::size_t len, PtpFollowUpInfo& out) noexcept
{
    if (data == nullptr || len < 52)
        return false;

    if (readBeU16 (data + 0) != 1u)
        return false;

    if (data[32] != 0x02u)
        return false;

    const auto sec = readBeU32 (data + 44);
    const auto ns = readBeU32 (data + 48);
    std::int64_t preciseNs = 0;
    if (! composeTimestampNs (sec, ns, preciseNs))
        return false;

    out = {};
    out.version = 1;
    out.domain = 0;
    out.associatedSequenceId = readBeU16 (data + 42);
    out.clockId = expandUuidToEui64 (data + 22);
    out.preciseOriginTimestampNs = preciseNs;
    out.correctionNs = 0;
    return true;
}

bool PtpClock::parsePtpV1DelayResp (const std::uint8_t* data, std::size_t len, PtpDelayRespInfo& out) noexcept
{
    // IEEE 1588-2002 Delay_Resp layout:
    //   0..39: common header
    //  40..47: delayReceiptTimestamp (4B sec + 4B ns)
    //  48..49: reserved + requestingSourceCommunicationTechnology
    //  50..55: requestingSourceUuid (6B)
    //  56..57: requestingSourcePortId (2B)
    //  58..59: requestingSourceSequenceId (2B)
    if (data == nullptr || len < 60)
        return false;

    if (readBeU16 (data + 0) != 1u)
        return false;

    if (data[32] != 0x03u)
        return false;

    const auto sec = readBeU32 (data + 40);
    const auto ns = readBeU32 (data + 44);
    std::int64_t recvNs = 0;
    if (! composeTimestampNs (sec, ns, recvNs))
        return false;

    out = {};
    out.version = 1;
    out.domain = 0;
    out.sequenceId = readBeU16 (data + 58);
    out.receiveTimestampNs = recvNs;
    out.correctionNs = 0;
    out.requestingClockId = expandUuidToEui64 (data + 50);
    out.requestingPortNumber = readBeU16 (data + 56);
    return true;
}

bool PtpClock::parsePtpV2Sync (const std::uint8_t* data, std::size_t len, PtpSyncInfo& out) noexcept
{
    if (data == nullptr || len < 44)
        return false;

    const auto msgType = data[0] & 0x0Fu;
    const auto version = data[1] & 0x0Fu;
    if (msgType != 0x0u || version != 2u)
        return false;

    const auto sec = readBeU48 (data + 34);
    const auto ns = readBeU32 (data + 40);
    std::int64_t originNs = 0;
    if (! composeTimestampNs (sec, ns, originNs))
        return false;

    const auto flags = readBeU16 (data + 6);

    out = {};
    out.version = 2;
    out.domain = static_cast<int> (data[4]);
    out.sequenceId = readBeU16 (data + 30);
    out.twoStep = (flags & 0x0200u) != 0u;
    std::memcpy (out.clockId.data(), data + 20, 8);
    out.sourcePortNumber = readBeU16 (data + 28);
    out.originTimestampNs = originNs;
    out.correctionNs = readBeI64 (data + 8) >> 16;
    return true;
}

bool PtpClock::parsePtpV2FollowUp (const std::uint8_t* data, std::size_t len, PtpFollowUpInfo& out) noexcept
{
    if (data == nullptr || len < 44)
        return false;

    const auto msgType = data[0] & 0x0Fu;
    const auto version = data[1] & 0x0Fu;
    if (msgType != 0x8u || version != 2u)
        return false;

    const auto sec = readBeU48 (data + 34);
    const auto ns = readBeU32 (data + 40);
    std::int64_t preciseNs = 0;
    if (! composeTimestampNs (sec, ns, preciseNs))
        return false;

    out = {};
    out.version = 2;
    out.domain = static_cast<int> (data[4]);
    out.associatedSequenceId = readBeU16 (data + 30);
    std::memcpy (out.clockId.data(), data + 20, 8);
    out.preciseOriginTimestampNs = preciseNs;
    out.correctionNs = readBeI64 (data + 8) >> 16;
    return true;
}

bool PtpClock::parsePtpV2Announce (const std::uint8_t* data, std::size_t len, PtpAnnounceInfo& out) noexcept
{
    if (data == nullptr || len < 61)
        return false;

    const auto msgType = data[0] & 0x0Fu;
    const auto version = data[1] & 0x0Fu;
    if (msgType != 0xBu || version != 2u)
        return false;

    out = {};
    out.domain = static_cast<int> (data[4]);
    out.priority1 = data[47];
    out.priority2 = data[52];
    std::memcpy (out.grandmasterIdentity.data(), data + 53, 8);
    return true;
}

bool PtpClock::parsePtpV2DelayResp (const std::uint8_t* data, std::size_t len, PtpDelayRespInfo& out) noexcept
{
    if (data == nullptr || len < 54)
        return false;

    const auto msgType = data[0] & 0x0Fu;
    const auto version = data[1] & 0x0Fu;
    if (msgType != 0x9u || version != 2u)
        return false;

    const auto sec = readBeU48 (data + 34);
    const auto ns = readBeU32 (data + 40);
    std::int64_t recvNs = 0;
    if (! composeTimestampNs (sec, ns, recvNs))
        return false;

    out = {};
    out.version = 2;
    out.domain = static_cast<int> (data[4]);
    out.sequenceId = readBeU16 (data + 30);
    out.receiveTimestampNs = recvNs;
    out.correctionNs = readBeI64 (data + 8) >> 16;
    std::memcpy (out.requestingClockId.data(), data + 44, 8);
    out.requestingPortNumber = readBeU16 (data + 52);
    return true;
}

std::vector<std::uint8_t> PtpClock::buildPtpV1DelayReq (std::uint16_t seqId,
                                                        const std::array<std::uint8_t, 6>& ownUuid,
                                                        std::int64_t originNs)
{
    // IEEE 1588-2002 Delay_Req frame size is 124 bytes (40B header + 8B originTimestamp + payload).
    std::vector<std::uint8_t> pkt (124, 0);
    writeBeU16 (pkt.data() + 0, 1u);       // versionPTP = 1
    writeBeU16 (pkt.data() + 2, 1u);       // versionNetwork = 1
    std::memcpy (pkt.data() + 4, "_DFLT", 5); // subdomain
    pkt[20] = 0x01u;                       // messageType = Event
    pkt[21] = 0x01u;                       // sourceCommunicationTechnology = IEEE_802_3
    std::memcpy (pkt.data() + 22, ownUuid.data(), 6);
    writeBeU16 (pkt.data() + 28, 1u);      // sourcePortId = 1
    writeBeU16 (pkt.data() + 30, seqId);
    pkt[32] = 0x01u;                       // control = Delay_Req

    std::uint64_t sec = 0;
    std::uint32_t nanos = 0;
    splitTimestampNs (originNs, sec, nanos);
    writeBeU32 (pkt.data() + 40, static_cast<std::uint32_t> (sec & 0xFFFFFFFFULL));
    writeBeU32 (pkt.data() + 44, nanos);
    return pkt;
}

std::vector<std::uint8_t> PtpClock::buildPtpV2DelayReq (int domain,
                                                        std::uint16_t seqId,
                                                        const std::array<std::uint8_t, 8>& ownClockId,
                                                        std::int64_t originNs)
{
    std::vector<std::uint8_t> pkt (44, 0);
    pkt[0] = 0x01u;                        // messageType = Delay_Req
    pkt[1] = 0x02u;                        // versionPTP = 2
    writeBeU16 (pkt.data() + 2, 44u);      // messageLength
    pkt[4] = static_cast<std::uint8_t> (std::clamp (domain, 0, 127));
    std::memcpy (pkt.data() + 20, ownClockId.data(), 8);
    writeBeU16 (pkt.data() + 28, 1u);      // sourcePortIdentity.portNumber = 1
    writeBeU16 (pkt.data() + 30, seqId);
    pkt[32] = 0x01u;                       // controlField = Delay_Req
    pkt[33] = 0x7Fu;                       // logMessageInterval = default

    std::uint64_t sec = 0;
    std::uint32_t nanos = 0;
    splitTimestampNs (originNs, sec, nanos);
    writeBeU48 (pkt.data() + 34, sec);
    writeBeU32 (pkt.data() + 40, nanos);
    return pkt;
}

juce::String PtpClock::formatClockIdEui64 (const std::array<std::uint8_t, 8>& id)
{
    char buf[32] {};
    std::snprintf (buf, sizeof (buf),
                   "%02X-%02X-%02X-%02X-%02X-%02X-%02X-%02X",
                   id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7]);
    return juce::String (buf);
}

std::int64_t PtpClock::monotonicNowNs() noexcept
{
    using namespace std::chrono;
    return duration_cast<nanoseconds> (steady_clock::now().time_since_epoch()).count();
}

// -----------------------------------------------------------------------------
// Lifecycle & clock queries
// -----------------------------------------------------------------------------
PtpClock::PtpClock()
{
    const auto now = monotonicNowNs();
    PtpClockOverlay init;
    init.baseLocalNs = now;
    init.basePtpNs = now;
    init.freqScale = 0.0;
    init.ptpVersion = 0;
    init.locked = false;
    writeOverlay (init);
}

PtpClock::~PtpClock()
{
    stop();
}

bool PtpClock::start (const juce::String& bindInterfaceIp,
                      int preferredDomain,
                      bool enableV1,
                      bool enableV2)
{
    stop();

    preferredDomain_ = std::clamp (preferredDomain, 0, 127);
    enableV1_ = enableV1;
    enableV2_ = enableV2;
    bindInterfaceIp_ = bindInterfaceIp.trim();

    if (const auto info = net::findInterfaceByIp (bindInterfaceIp_))
    {
        ownUuid_ = info->mac;
    }
    else if (const auto def = net::pickDefaultNonLoopbackInterface())
    {
        ownUuid_ = def->mac;
    }
    else
    {
        ownUuid_ = { 0x02u, 0x00u, 0x5Eu, 0x00u, 0x01u, 0x01u };
    }
    ownClockId_ = expandUuidToEui64 (ownUuid_.data());

    const auto now = monotonicNowNs();
    {
        std::lock_guard<std::mutex> lock (stateMutex_);
        locked_ = false;
        activeVersion_ = 0;
        activeDomain_ = preferredDomain_;
        masterClockId_ = {};
        freqOffsetPpb_ = 0;
        lastOffsetNs_ = 0;
        meanPathDelayNs_ = 0;
        hasPathDelay_ = false;
        syncCount_ = 0;
        portBindRestricted_ = false;
        statusMessage_.clear();
        hasPrevSync_ = false;
        prevMasterTxNs_ = 0;
        prevLocalSyncRecvNs_ = 0;
        hasAnchor_ = false;
        anchorValidated_ = false;
        anchorMasterTxNs_ = 0;
        anchorLocalRecvNs_ = 0;
        lastSyncLocalRecvNs_ = 0;
        lastSyncMasterTxNs_ = 0;
        lastSyncPredictedPtpNs_ = 0;
        hasPendingSync_ = false;
        delayReqSeqId_ = 0;
        lastDelayReqLocalNs_ = now;
        lastDelayReqPtpNs_ = now;
        awaitingDelayResp_ = false;
    }

    PtpClockOverlay init;
    init.baseLocalNs = now;
    init.basePtpNs = now;
    init.freqScale = 0.0;
    init.ptpVersion = 0;
    init.locked = false;
    writeOverlay (init);

    eventSock_ = net::createUdpSocket();
    generalSock_ = net::createUdpSocket();

    bool bindOk = (eventSock_ != net::kInvalidSocket && generalSock_ != net::kInvalidSocket);
    if (bindOk)
    {
        net::setReuseAddrPort (eventSock_);
        net::setReuseAddrPort (generalSock_);
        net::setNonBlocking (eventSock_);
        net::setNonBlocking (generalSock_);
        net::setRecvBufferSize (eventSock_, 262144);
        net::setRecvBufferSize (generalSock_, 262144);
        net::setDscpTos (eventSock_, 46);   // EF for PTP event
        net::setDscpTos (generalSock_, 34); // AF41 for PTP general

        bindOk = net::bindUdp (eventSock_, {}, kPtpEventPort)
              && net::bindUdp (generalSock_, {}, kPtpGeneralPort);
    }

    if (! bindOk)
    {
        closeSockets();
        {
            std::lock_guard<std::mutex> lock (stateMutex_);
            portBindRestricted_ = true;
            statusMessage_ = juce::String (u8"UDP 319/320 権限不足: macOS では sudo 起動または外部 PTP 同期が必要です（フリーラン動作中）");
        }
        stopRequested_.store (false, std::memory_order_release);
        running_.store (true, std::memory_order_release);
        return true;
    }

    net::setMulticastTtlLoopIf (eventSock_, 1, true, bindInterfaceIp_);
    net::setMulticastTtlLoopIf (generalSock_, 1, true, bindInterfaceIp_);
    net::joinMulticastGroup (eventSock_, kPtpMulticastAddr, bindInterfaceIp_);
    net::joinMulticastGroup (generalSock_, kPtpMulticastAddr, bindInterfaceIp_);

    stopRequested_.store (false, std::memory_order_release);
    running_.store (true, std::memory_order_release);
    workerThread_ = std::thread ([this] { runLoop(); });
    return true;
}

void PtpClock::stop()
{
    stopRequested_.store (true, std::memory_order_release);
    if (workerThread_.joinable())
        workerThread_.join();

    closeSockets();
    running_.store (false, std::memory_order_release);
}

void PtpClock::closeSockets() noexcept
{
    if (eventSock_ != net::kInvalidSocket)
    {
        net::leaveMulticastGroup (eventSock_, kPtpMulticastAddr, bindInterfaceIp_);
        net::closeSocket (eventSock_);
        eventSock_ = net::kInvalidSocket;
    }

    if (generalSock_ != net::kInvalidSocket)
    {
        net::leaveMulticastGroup (generalSock_, kPtpMulticastAddr, bindInterfaceIp_);
        net::closeSocket (generalSock_);
        generalSock_ = net::kInvalidSocket;
    }
}

bool PtpClock::isRunning() const noexcept
{
    return running_.load (std::memory_order_acquire);
}

bool PtpClock::isLocked() const noexcept
{
    return ovLocked_.load (std::memory_order_acquire);
}

void PtpClock::writeOverlay (const PtpClockOverlay& next) noexcept
{
    const auto seq = overlaySeq_.load (std::memory_order_relaxed);
    overlaySeq_.store (seq + 1u, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);

    ovBaseLocalNs_.store (next.baseLocalNs, std::memory_order_relaxed);
    ovBasePtpNs_.store (next.basePtpNs, std::memory_order_relaxed);
    ovFreqScale_.store (next.freqScale, std::memory_order_relaxed);
    ovPtpVersion_.store (next.ptpVersion, std::memory_order_relaxed);
    ovLocked_.store (next.locked, std::memory_order_relaxed);

    overlaySeq_.store (seq + 2u, std::memory_order_release);
}

PtpClockOverlay PtpClock::getOverlay() const noexcept
{
    for (;;)
    {
        const auto seq1 = overlaySeq_.load (std::memory_order_acquire);
        if ((seq1 & 1u) != 0u)
            continue;

        PtpClockOverlay snap;
        snap.baseLocalNs = ovBaseLocalNs_.load (std::memory_order_relaxed);
        snap.basePtpNs   = ovBasePtpNs_.load (std::memory_order_relaxed);
        snap.freqScale   = ovFreqScale_.load (std::memory_order_relaxed);
        snap.ptpVersion  = ovPtpVersion_.load (std::memory_order_relaxed);
        snap.locked      = ovLocked_.load (std::memory_order_relaxed);

        std::atomic_thread_fence (std::memory_order_acquire);
        const auto seq2 = overlaySeq_.load (std::memory_order_relaxed);
        if (seq1 == seq2)
            return snap;
    }
}

std::int64_t PtpClock::nowPtpNs() const noexcept
{
    const auto ov = getOverlay();
    const auto nowLocal = monotonicNowNs();
    const auto dtLocal = nowLocal - ov.baseLocalNs;
    const auto scaledDt = static_cast<double> (dtLocal) * (1.0 + ov.freqScale);
    return ov.basePtpNs + static_cast<std::int64_t> (std::llround (scaledDt));
}

std::uint64_t PtpClock::nowInSampleRate (std::uint32_t sampleRate) const noexcept
{
    if (sampleRate == 0u)
        return 0u;

    const auto ns = nowPtpNs();
    if (ns <= 0)
        return 0u;

    const auto uns = static_cast<std::uint64_t> (ns);
    const auto sr = static_cast<std::uint64_t> (sampleRate);
    const auto sec = uns / static_cast<std::uint64_t> (kNsPerSec);
    const auto rem = uns % static_cast<std::uint64_t> (kNsPerSec);
    return sec * sr + (rem * sr) / static_cast<std::uint64_t> (kNsPerSec);
}

std::int64_t PtpClock::systemNsUntilSample (std::uint64_t targetSample, std::uint32_t sampleRate) const noexcept
{
    if (sampleRate == 0u)
        return 0;

    const auto sr = static_cast<std::uint64_t> (sampleRate);
    const auto sec = targetSample / sr;
    const auto rem = targetSample % sr;
    const auto targetPtpNs = static_cast<std::int64_t> (
        sec * static_cast<std::uint64_t> (kNsPerSec)
        + (rem * static_cast<std::uint64_t> (kNsPerSec)) / sr);

    const auto ov = getOverlay();
    const auto nowLocal = monotonicNowNs();
    const auto curPtpNs = ov.basePtpNs
                        + static_cast<std::int64_t> (std::llround (static_cast<double> (nowLocal - ov.baseLocalNs) * (1.0 + ov.freqScale)));

    const auto diffPtpNs = targetPtpNs - curPtpNs;
    const auto denom = 1.0 + ov.freqScale;
    return static_cast<std::int64_t> (std::llround (static_cast<double> (diffPtpNs) / denom));
}

PtpStatus PtpClock::getStatus() const
{
    PtpStatus status;
    status.running = running_.load (std::memory_order_acquire);

    std::lock_guard<std::mutex> lock (stateMutex_);
    status.locked = locked_;
    status.ptpVersion = activeVersion_;
    status.domain = activeDomain_;
    status.masterClockId = masterClockId_;
    status.masterClockIdText = formatClockIdEui64 (masterClockId_);
    status.freqOffsetPpb = freqOffsetPpb_;
    status.lastOffsetNs = lastOffsetNs_;
    status.meanPathDelayNs = meanPathDelayNs_;
    status.syncCount = syncCount_;
    status.portBindRestricted = portBindRestricted_;
    status.statusMessage = statusMessage_;
    return status;
}

void PtpClock::injectPacketForTest (int port, const std::uint8_t* data, std::size_t len, std::int64_t localRecvNs)
{
    handlePacket (port, data, len, localRecvNs);
}

void PtpClock::updateServoLocked (std::int64_t masterTxNs,
                                  std::int64_t localSyncRecvNs,
                                  int version,
                                  int domain,
                                  const std::array<std::uint8_t, 8>& clockId)
{
    // If already locked to a different PTP version that is still alive, ignore the other version.
    if (locked_ && activeVersion_ != 0 && activeVersion_ != version
        && (localSyncRecvNs - lastSyncLocalRecvNs_) < kMasterTimeoutNs)
    {
        return;
    }

    const auto currentOv = getOverlay();
    const bool masterChanged = (! locked_) || (activeVersion_ != version) || (masterClockId_ != clockId);

    const auto predictedPtpNs = currentOv.basePtpNs
                              + static_cast<std::int64_t> (std::llround (static_cast<double> (localSyncRecvNs - currentOv.baseLocalNs)
                                                                        * (1.0 + currentOv.freqScale)));
    const auto targetPtpNs = masterTxNs + meanPathDelayNs_;
    const auto offsetNs = targetPtpNs - predictedPtpNs;

    PtpClockOverlay nextOv = currentOv;
    nextOv.ptpVersion = static_cast<std::uint8_t> (version);
    nextOv.locked = true;

    const bool shouldStep = (syncCount_ == 0) || masterChanged || (std::abs (offsetNs) > kStepThresholdNs);
    if (shouldStep)
    {
        nextOv.baseLocalNs = localSyncRecvNs;
        nextOv.basePtpNs = targetPtpNs;
        nextOv.freqScale = 0.0;
        hasPrevSync_ = false;
        hasAnchor_ = true;
        anchorValidated_ = false;
        anchorMasterTxNs_ = masterTxNs;
        anchorLocalRecvNs_ = localSyncRecvNs;
    }
    else
    {
        const auto dtLocal = localSyncRecvNs - prevLocalSyncRecvNs_;
        const bool isOutlierSpike = (syncCount_ >= 8) && (std::abs (offsetNs) > 2'000'000LL);

        if (! hasAnchor_)
        {
            hasAnchor_ = true;
            anchorValidated_ = false;
            anchorMasterTxNs_ = masterTxNs;
            anchorLocalRecvNs_ = localSyncRecvNs;
        }
        else
        {
            const auto anchorDtLocal = localSyncRecvNs - anchorLocalRecvNs_;
            if (anchorDtLocal > kMinFreqEstDtNs)
            {
                const auto anchorDtMaster = masterTxNs - anchorMasterTxNs_;
                const double rawLongTermFreq = static_cast<double> (anchorDtMaster - anchorDtLocal)
                                             / static_cast<double> (anchorDtLocal);

                // A step/reacquisition anchor is seeded from a single Sync receive timestamp.
                // If that Sync was delayed in the OS/network stack, the anchor stays offset and every
                // later frequency estimate retains delay/interval bias. Validate the anchor on its
                // first interval: a receive-delay spike looks like a frequency error far outside the
                // servo range, in which case discard the suspect anchor and restart from this Sync.
                if (! anchorValidated_)
                {
                    if (std::abs (rawLongTermFreq) > kMaxFreqScale)
                    {
                        anchorMasterTxNs_ = masterTxNs;
                        anchorLocalRecvNs_ = localSyncRecvNs;
                        anchorValidated_ = false;
                    }
                    else
                    {
                        anchorValidated_ = true;
                    }
                }

                if (anchorValidated_)
                {
                    const double longTermFreq = std::clamp (rawLongTermFreq, -kMaxRawDrift, kMaxRawDrift);
                    const double effDt = static_cast<double> (std::max<std::int64_t> (dtLocal, 125'000'000LL));
                    const double phaseRateErr = std::clamp (static_cast<double> (offsetNs) / effDt,
                                                            -50.0e-6, 50.0e-6);

                    double alpha = (syncCount_ < 16) ? kServoKp : 0.06;
                    double ki = (syncCount_ < 16) ? kServoKi : 0.015;
                    if (isOutlierSpike)
                    {
                        alpha *= 0.25;
                        ki *= 0.25;
                    }

                    const double freqErr = longTermFreq - currentOv.freqScale;
                    nextOv.freqScale = std::clamp (currentOv.freqScale + alpha * freqErr + ki * phaseRateErr,
                                                   -kMaxFreqScale, kMaxFreqScale);

                    // Keep a 30..60s sliding baseline so crystal temperature drift is tracked smoothly
                    constexpr std::int64_t kMaxAnchorWindowNs = 60'000'000'000LL;
                    if (anchorDtLocal > kMaxAnchorWindowNs && ! isOutlierSpike)
                    {
                        anchorLocalRecvNs_ += anchorDtLocal / 2;
                        anchorMasterTxNs_ += anchorDtMaster / 2;
                    }
                }
            }
        }

        const double pullGain = (syncCount_ < 8) ? kPhasePullGain : (isOutlierSpike ? 0.02 : 0.08);
        const std::int64_t rawPhaseStep = static_cast<std::int64_t> (std::llround (static_cast<double> (offsetNs) * pullGain));
        const std::int64_t clampedPhaseStep = (syncCount_ < 8)
                                                  ? std::clamp<std::int64_t> (rawPhaseStep, -2'000'000LL, 2'000'000LL)
                                                  : std::clamp<std::int64_t> (rawPhaseStep, -100'000LL, 200'000LL);

        nextOv.baseLocalNs = localSyncRecvNs;
        nextOv.basePtpNs = predictedPtpNs + clampedPhaseStep;
    }

    writeOverlay (nextOv);

    locked_ = true;
    activeVersion_ = version;
    activeDomain_ = domain;
    masterClockId_ = clockId;
    freqOffsetPpb_ = static_cast<std::int32_t> (std::llround (nextOv.freqScale * 1.0e9));
    lastOffsetNs_ = shouldStep ? 0 : offsetNs;
    ++syncCount_;

    prevMasterTxNs_ = masterTxNs;
    prevLocalSyncRecvNs_ = localSyncRecvNs;
    hasPrevSync_ = true;

    lastSyncLocalRecvNs_ = localSyncRecvNs;
    lastSyncMasterTxNs_ = masterTxNs;
    lastSyncPredictedPtpNs_ = shouldStep ? targetPtpNs : predictedPtpNs;
}

void PtpClock::handlePacket (int port, const std::uint8_t* data, std::size_t len, std::int64_t localRecvNs)
{
    if (data == nullptr || len < 34)
        return;

    std::lock_guard<std::mutex> lock (stateMutex_);

    if (port == static_cast<int> (kPtpEventPort))
    {
        PtpSyncInfo sync;
        if (enableV2_ && parsePtpV2Sync (data, len, sync))
        {
            if (sync.domain != preferredDomain_)
                return;

            if (sync.twoStep)
            {
                hasPendingSync_ = true;
                pendingSyncVersion_ = 2;
                pendingSyncDomain_ = sync.domain;
                pendingSyncSeqId_ = sync.sequenceId;
                pendingSyncClockId_ = sync.clockId;
                pendingSyncLocalRecvNs_ = localRecvNs;
                pendingSyncCorrectionNs_ = sync.correctionNs;
            }
            else
            {
                hasPendingSync_ = false;
                updateServoLocked (sync.originTimestampNs + sync.correctionNs,
                                   localRecvNs, 2, sync.domain, sync.clockId);
            }
            return;
        }

        if (enableV1_ && parsePtpV1Sync (data, len, sync))
        {
            if (sync.twoStep)
            {
                hasPendingSync_ = true;
                pendingSyncVersion_ = 1;
                pendingSyncDomain_ = 0;
                pendingSyncSeqId_ = sync.sequenceId;
                pendingSyncClockId_ = sync.clockId;
                pendingSyncLocalRecvNs_ = localRecvNs;
                pendingSyncCorrectionNs_ = sync.correctionNs;
            }
            else
            {
                hasPendingSync_ = false;
                updateServoLocked (sync.originTimestampNs + sync.correctionNs,
                                   localRecvNs, 1, 0, sync.clockId);
            }
            return;
        }
    }
    else if (port == static_cast<int> (kPtpGeneralPort))
    {
        PtpFollowUpInfo followUp;
        if (enableV2_ && parsePtpV2FollowUp (data, len, followUp))
        {
            if (followUp.domain == preferredDomain_
                && hasPendingSync_
                && pendingSyncVersion_ == 2
                && pendingSyncSeqId_ == followUp.associatedSequenceId
                && pendingSyncClockId_ == followUp.clockId)
            {
                const auto masterTxNs = followUp.preciseOriginTimestampNs + pendingSyncCorrectionNs_ + followUp.correctionNs;
                hasPendingSync_ = false;
                updateServoLocked (masterTxNs, pendingSyncLocalRecvNs_, 2, followUp.domain, followUp.clockId);
            }
            return;
        }

        if (enableV1_ && parsePtpV1FollowUp (data, len, followUp))
        {
            if (hasPendingSync_
                && pendingSyncVersion_ == 1
                && pendingSyncSeqId_ == followUp.associatedSequenceId
                && pendingSyncClockId_ == followUp.clockId)
            {
                const auto masterTxNs = followUp.preciseOriginTimestampNs + pendingSyncCorrectionNs_ + followUp.correctionNs;
                hasPendingSync_ = false;
                updateServoLocked (masterTxNs, pendingSyncLocalRecvNs_, 1, 0, followUp.clockId);
            }
            return;
        }

        PtpDelayRespInfo delayResp;
        if (enableV2_ && parsePtpV2DelayResp (data, len, delayResp))
        {
            if (awaitingDelayResp_
                && activeVersion_ == 2
                && delayResp.domain == preferredDomain_
                && delayResp.sequenceId == delayReqSeqId_
                && delayResp.requestingClockId == ownClockId_)
            {
                const auto t1 = lastSyncMasterTxNs_;
                const auto t2 = lastSyncPredictedPtpNs_;
                const auto t3 = lastDelayReqPtpNs_;
                const auto t4 = delayResp.receiveTimestampNs - delayResp.correctionNs;
                const auto rawDelay = ((t2 - t1) + (t4 - t3)) / 2;
                if (rawDelay >= 0 && rawDelay <= kMaxPathDelayNs)
                {
                    meanPathDelayNs_ = hasPathDelay_ ? (meanPathDelayNs_ * 7 + rawDelay) / 8 : rawDelay;
                    hasPathDelay_ = true;
                }
                awaitingDelayResp_ = false;
            }
            return;
        }

        if (enableV1_ && parsePtpV1DelayResp (data, len, delayResp))
        {
            if (awaitingDelayResp_
                && activeVersion_ == 1
                && delayResp.sequenceId == delayReqSeqId_
                && delayResp.requestingClockId == ownClockId_)
            {
                const auto t1 = lastSyncMasterTxNs_;
                const auto t2 = lastSyncPredictedPtpNs_;
                const auto t3 = lastDelayReqPtpNs_;
                const auto t4 = delayResp.receiveTimestampNs;
                const auto rawDelay = ((t2 - t1) + (t4 - t3)) / 2;
                if (rawDelay >= 0 && rawDelay <= kMaxPathDelayNs)
                {
                    meanPathDelayNs_ = hasPathDelay_ ? (meanPathDelayNs_ * 7 + rawDelay) / 8 : rawDelay;
                    hasPathDelay_ = true;
                }
                awaitingDelayResp_ = false;
            }
            return;
        }
    }
}

void PtpClock::sendDelayReqIfDue (std::int64_t nowLocalNs)
{
    if (eventSock_ == net::kInvalidSocket)
        return;

    std::vector<std::uint8_t> packet;
    {
        std::lock_guard<std::mutex> lock (stateMutex_);
        if (! locked_ || (nowLocalNs - lastDelayReqLocalNs_) < kDelayReqIntervalNs)
            return;

        if ((nowLocalNs - lastSyncLocalRecvNs_) > kMasterTimeoutNs)
            return;

        ++delayReqSeqId_;
        const auto txPtpNs = nowPtpNs();
        lastDelayReqLocalNs_ = nowLocalNs;
        lastDelayReqPtpNs_ = txPtpNs;
        awaitingDelayResp_ = true;

        if (activeVersion_ == 2)
            packet = buildPtpV2DelayReq (activeDomain_, delayReqSeqId_, ownClockId_, txPtpNs);
        else if (activeVersion_ == 1)
            packet = buildPtpV1DelayReq (delayReqSeqId_, ownUuid_, txPtpNs);
    }

    if (! packet.empty())
        net::sendTo (eventSock_, packet.data(), packet.size(), kPtpMulticastAddr, kPtpEventPort);
}

void PtpClock::runLoop()
{
    net::setRealtimeAudioThreadPriority();

    std::array<std::uint8_t, 2048> buffer {};
    const net::SocketHandle sockets[2] = { eventSock_, generalSock_ };
    bool readable[2] = { false, false };

    while (! stopRequested_.load (std::memory_order_acquire))
    {
        const auto count = net::waitReadableMulti (sockets, 2, readable, 20);
        auto nowNs = monotonicNowNs();

        if (count > 0)
        {
            if (readable[0])
            {
                for (;;)
                {
                    const auto n = net::recvFrom (eventSock_, buffer.data(), buffer.size());
                    if (n <= 0)
                        break;
                    nowNs = monotonicNowNs();
                    handlePacket (static_cast<int> (kPtpEventPort), buffer.data(), static_cast<std::size_t> (n), nowNs);
                }
            }

            if (readable[1])
            {
                for (;;)
                {
                    const auto n = net::recvFrom (generalSock_, buffer.data(), buffer.size());
                    if (n <= 0)
                        break;
                    nowNs = monotonicNowNs();
                    handlePacket (static_cast<int> (kPtpGeneralPort), buffer.data(), static_cast<std::size_t> (n), nowNs);
                }
            }
        }

        {
            std::lock_guard<std::mutex> lock (stateMutex_);
            if (locked_ && lastSyncLocalRecvNs_ > 0 && (nowNs - lastSyncLocalRecvNs_) > kMasterTimeoutNs)
            {
                locked_ = false;
                auto ov = getOverlay();
                ov.locked = false;
                writeOverlay (ov);
            }
        }

        sendDelayReqIfDue (nowNs);
    }
}

} // namespace eeq::audio
