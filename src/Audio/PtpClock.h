#pragma once

#include "Core/JuceModules.h"
#include "Audio/NetInterfaceUtils.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace eeq::audio
{

struct PtpClockOverlay
{
    std::int64_t baseLocalNs = 0;
    std::int64_t basePtpNs = 0;
    double freqScale = 0.0;
    std::uint8_t ptpVersion = 0;
    bool locked = false;
};

struct PtpStatus
{
    bool running = false;
    bool locked = false;
    int ptpVersion = 0;
    int domain = 0;
    std::array<std::uint8_t, 8> masterClockId {};
    juce::String masterClockIdText;
    std::int32_t freqOffsetPpb = 0;
    std::int64_t lastOffsetNs = 0;
    std::int64_t meanPathDelayNs = 0;
    std::uint64_t syncCount = 0;
    bool portBindRestricted = false;
    juce::String statusMessage;
};

struct PtpSyncInfo
{
    int version = 0;
    int domain = 0;
    std::uint16_t sequenceId = 0;
    bool twoStep = false;
    std::array<std::uint8_t, 8> clockId {};
    std::uint16_t sourcePortNumber = 1;
    std::int64_t originTimestampNs = 0;
    std::int64_t correctionNs = 0;
};

struct PtpFollowUpInfo
{
    int version = 0;
    int domain = 0;
    std::uint16_t associatedSequenceId = 0;
    std::array<std::uint8_t, 8> clockId {};
    std::int64_t preciseOriginTimestampNs = 0;
    std::int64_t correctionNs = 0;
};

struct PtpAnnounceInfo
{
    int domain = 0;
    std::array<std::uint8_t, 8> grandmasterIdentity {};
    std::uint8_t priority1 = 128;
    std::uint8_t priority2 = 128;
};

struct PtpDelayRespInfo
{
    int version = 0;
    int domain = 0;
    std::uint16_t sequenceId = 0;
    std::int64_t receiveTimestampNs = 0;
    std::int64_t correctionNs = 0;
    std::array<std::uint8_t, 8> requestingClockId {};
    std::uint16_t requestingPortNumber = 0;
};

/**
 * ユーザースペース PTPv1 (IEEE 1588-2002) / PTPv2 (IEEE 1588-2008, Domain 0) スレーブクロック。
 * RT オーディオスレッドからは seqlock によるロックフリー読み出しを提供する。
 * UDP 319/320 がバインドできない環境ではモノトニック・フリーラン動作へフォールバックする。
 */
class PtpClock
{
public:
    static constexpr std::uint16_t kPtpEventPort = 319;
    static constexpr std::uint16_t kPtpGeneralPort = 320;
    static constexpr const char* kPtpMulticastAddr = "224.0.1.129";

    PtpClock();
    ~PtpClock();

    PtpClock (const PtpClock&) = delete;
    PtpClock& operator= (const PtpClock&) = delete;

    // -------------------------------------------------------------------------
    // Pure static wire-format helpers (unit-testable without sockets)
    // -------------------------------------------------------------------------
    static bool parsePtpV1Sync (const std::uint8_t* data, std::size_t len, PtpSyncInfo& out) noexcept;
    static bool parsePtpV1FollowUp (const std::uint8_t* data, std::size_t len, PtpFollowUpInfo& out) noexcept;
    static bool parsePtpV2Sync (const std::uint8_t* data, std::size_t len, PtpSyncInfo& out) noexcept;
    static bool parsePtpV2FollowUp (const std::uint8_t* data, std::size_t len, PtpFollowUpInfo& out) noexcept;
    static bool parsePtpV2Announce (const std::uint8_t* data, std::size_t len, PtpAnnounceInfo& out) noexcept;
    static bool parsePtpV1DelayResp (const std::uint8_t* data, std::size_t len, PtpDelayRespInfo& out) noexcept;
    static bool parsePtpV2DelayResp (const std::uint8_t* data, std::size_t len, PtpDelayRespInfo& out) noexcept;

    static std::vector<std::uint8_t> buildPtpV1DelayReq (std::uint16_t seqId,
                                                          const std::array<std::uint8_t, 6>& ownUuid,
                                                          std::int64_t originNs);
    static std::vector<std::uint8_t> buildPtpV2DelayReq (int domain,
                                                          std::uint16_t seqId,
                                                          const std::array<std::uint8_t, 8>& ownClockId,
                                                          std::int64_t originNs);
    static juce::String formatClockIdEui64 (const std::array<std::uint8_t, 8>& id);

    static std::int64_t monotonicNowNs() noexcept;

    // -------------------------------------------------------------------------
    // Lifecycle & clock queries
    // -------------------------------------------------------------------------
    bool start (const juce::String& bindInterfaceIp,
                int preferredDomain = 0,
                bool enableV1 = true,
                bool enableV2 = true);
    void stop();

    bool isRunning() const noexcept;
    bool isLocked() const noexcept;

    std::int64_t nowPtpNs() const noexcept;
    std::uint64_t nowInSampleRate (std::uint32_t sampleRate) const noexcept;
    std::int64_t systemNsUntilSample (std::uint64_t targetSample, std::uint32_t sampleRate) const noexcept;

    PtpClockOverlay getOverlay() const noexcept;
    PtpStatus getStatus() const;

    void injectPacketForTest (int port, const std::uint8_t* data, std::size_t len, std::int64_t localRecvNs);

private:
    void writeOverlay (const PtpClockOverlay& next) noexcept;
    void handlePacket (int port, const std::uint8_t* data, std::size_t len, std::int64_t localRecvNs);
    void updateServoLocked (std::int64_t masterTxNs,
                            std::int64_t localSyncRecvNs,
                            int version,
                            int domain,
                            const std::array<std::uint8_t, 8>& clockId);
    void sendDelayReqIfDue (std::int64_t nowLocalNs);
    void runLoop();
    void closeSockets() noexcept;

    // Lock-free seqlock overlay for RT audio thread reads
    mutable std::atomic<std::uint64_t> overlaySeq_ { 0 };
    std::atomic<std::int64_t> ovBaseLocalNs_ { 0 };
    std::atomic<std::int64_t> ovBasePtpNs_ { 0 };
    std::atomic<double> ovFreqScale_ { 0.0 };
    std::atomic<std::uint8_t> ovPtpVersion_ { 0 };
    std::atomic<bool> ovLocked_ { false };

    // Configuration / lifecycle
    std::atomic<bool> running_ { false };
    std::atomic<bool> stopRequested_ { false };
    int preferredDomain_ = 0;
    bool enableV1_ = true;
    bool enableV2_ = true;
    juce::String bindInterfaceIp_;
    std::array<std::uint8_t, 6> ownUuid_ {};
    std::array<std::uint8_t, 8> ownClockId_ {};

    net::SocketHandle eventSock_ = net::kInvalidSocket;
    net::SocketHandle generalSock_ = net::kInvalidSocket;
    std::thread workerThread_;

    // Servo & status state (guarded by stateMutex_)
    mutable std::mutex stateMutex_;
    bool locked_ = false;
    int activeVersion_ = 0;
    int activeDomain_ = 0;
    std::array<std::uint8_t, 8> masterClockId_ {};
    std::int32_t freqOffsetPpb_ = 0;
    std::int64_t lastOffsetNs_ = 0;
    std::int64_t meanPathDelayNs_ = 0;
    bool hasPathDelay_ = false;
    std::uint64_t syncCount_ = 0;
    bool portBindRestricted_ = false;
    juce::String statusMessage_;

    bool hasPrevSync_ = false;
    std::int64_t prevMasterTxNs_ = 0;
    std::int64_t prevLocalSyncRecvNs_ = 0;
    bool hasAnchor_ = false;
    // False until the anchor seeded by a step/reacquisition has produced at least one plausible
    // frequency observation (filters out anchors contaminated by a delayed bootstrap Sync).
    bool anchorValidated_ = false;
    std::int64_t anchorMasterTxNs_ = 0;
    std::int64_t anchorLocalRecvNs_ = 0;
    std::int64_t lastSyncLocalRecvNs_ = 0;
    std::int64_t lastSyncMasterTxNs_ = 0;
    std::int64_t lastSyncPredictedPtpNs_ = 0;

    bool hasPendingSync_ = false;
    int pendingSyncVersion_ = 0;
    int pendingSyncDomain_ = 0;
    std::uint16_t pendingSyncSeqId_ = 0;
    std::array<std::uint8_t, 8> pendingSyncClockId_ {};
    std::int64_t pendingSyncLocalRecvNs_ = 0;
    std::int64_t pendingSyncCorrectionNs_ = 0;

    std::uint16_t delayReqSeqId_ = 0;
    std::int64_t lastDelayReqLocalNs_ = 0;
    std::int64_t lastDelayReqPtpNs_ = 0;
    bool awaitingDelayResp_ = false;
};

} // namespace eeq::audio
