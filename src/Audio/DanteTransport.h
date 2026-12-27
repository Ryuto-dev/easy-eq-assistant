#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "Core/JuceModules.h"
#include "Audio/Aes67Transport.h"
#include "Audio/AoipTransport.h"
#include "Audio/DanteMdns.h"
#include "Audio/DanteProtocol.h"
#include "Audio/NetInterfaceUtils.h"
#include "Audio/PtpClock.h"

namespace eeq::audio
{

struct DanteConfig
{
    juce::String deviceName = "EasyEQ-Assistant"; // clamped <= 31 bytes
    juce::String bindInterfaceIp;                 // empty => auto-pick non-loopback
    int sampleRate = 48000;                       // 48000 or 96000
    int txChannels = 2;                           // 1..8
    int rxChannels = 2;                           // 1..8
    int rxLatencyMs = 5;                          // 1..20 ms
    int txLatencyMs = 5;                          // 1..20 ms
    bool useAltPorts = false;                     // use kAltPortBase (14440..14443) or auto-fallback
    std::uint16_t customArcPort = 0;              // optional explicit port block base (for tests)
    bool enableMdns = true;                       // false for isolated loopback tests
    bool enablePtp = true;                        // false only for isolated unit tests
    bool enableConMon = true;                     // false for isolated loopback tests
    bool aes67InteropEnabled = false;             // when true & sr==48000, advertises AES67 flag + optional co-located Aes67Transport
    AoipTxConfig aes67Tx;
    AoipRxConfig aes67Rx;
    bool aes67SapDiscoveryEnabled = false;
};

struct DanteRxChannelStatus
{
    int localChannel = 0;
    juce::String localName;
    juce::String remoteHostname;
    juce::String remoteChannelName;
    dante::SubscriptionStatus status = dante::SubscriptionStatus::Unresolved;
    bool subscribed = false;
};

struct DanteStatus
{
    bool running = false;
    juce::String deviceName;
    juce::String boundIp;
    std::uint16_t arcPort = 0;
    std::uint16_t cmcPort = 0;
    std::uint16_t flowsControlPort = 0;
    std::uint16_t infoRequestPort = 0;
    int activeTxFlows = 0;
    int activeRxFlows = 0;
    PtpStatus ptp;
    std::vector<DanteRxChannelStatus> rxSubscriptions;
    std::vector<DanteDiscoveredDevice> discoveredDevices;
    juce::String lastError;
};

/**
 * Native Dante transport compatible with teodly/inferno wire protocol.
 *
 * Subsystems:
 *  - Control thread: ARC, CMC, Flows Control (dbcp1), ConMon/Info, mDNS subscription resolver
 *  - RX media thread: decodes 9-byte Dante audio packets into lock-free per-channel SPSC rings
 *  - TX media thread: paces packets from a lock-free shared TX history buffer per flow
 *  - Optional co-located Aes67Transport when aes67InteropEnabled is true at 48 kHz
 */
class DanteTransport final : public AoipTransport
{
public:
    static constexpr int kMaxChannels = dante::kMaxChannelsInFlow;
    static constexpr int kMaxFlows = dante::kMaxFlows;
    static constexpr std::size_t kRingCapacity = SpscFloatRing::capacity; // 65536 (power of two)

    DanteTransport();
    ~DanteTransport() override;

    // Lifecycle
    bool startDante (const DanteConfig& config);
    void stopDante();
    bool isRunning() const noexcept;

    // AoipTransport interface
    juce::String backendName() const override;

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

    // Dante-specific controls
    bool subscribeRxChannel (int localChannelIndex,
                             const juce::String& remoteHostname,
                             const juce::String& remoteChannelName);

    bool subscribeRxChannelDirectForTest (int localChannelIndex,
                                          const juce::String& remoteIp,
                                          std::uint16_t remoteFlowsControlPort,
                                          std::uint16_t remoteTxChannelId1Based,
                                          const juce::String& remoteHostname = "test-tx",
                                          const juce::String& remoteChannelName = "01",
                                          std::uint16_t fpp = 32);

    void unsubscribeRxChannel (int localChannelIndex);
    void refreshDiscovery();

    DanteStatus getDanteStatus() const;
    const PtpClock& getPtpClock() const noexcept;

    void setTxChannelName (int index, const juce::String& name);
    void setRxChannelName (int index, const juce::String& name);
    void setOnDeviceNameChanged (std::function<void (const juce::String&)> callback);

private:
    struct RxSubState
    {
        bool subscribed = false;
        bool pendingResolve = false;
        bool isDirect = false;
        std::string remoteHostname;
        std::string remoteChannelName;
        std::string directIp;
        std::uint16_t directCtrlPort = 0;
        std::uint16_t directTxChannelId1Based = 0;
        std::uint16_t directFpp = 32;
        dante::SubscriptionStatus status = dante::SubscriptionStatus::Unresolved;
        int boundFlowSlot = -1; // index into rxFlows_
    };

    struct TxFlowRuntime
    {
        bool active = false;
        bool isMulticast = false;
        bool needsKeepalives = true;
        std::uint16_t flowId = 0; // 1-based (slot + 1)
        std::uint16_t cookie = 0;
        std::string rxHostname;
        std::string rxFlowName;
        std::array<std::uint8_t, 4> dstIp {};
        std::uint32_t dstIpNetOrder = 0;
        std::uint16_t dstPort = 0;
        std::uint16_t fpp = 32;
        int bytesPerSample = 3;
        std::uint32_t latencyNs = 5000000;
        std::vector<std::optional<std::uint16_t>> localChannelIndices; // 0-based
        net::SocketHandle sock = net::kInvalidSocket;
        std::int64_t lastKeepaliveMs = 0;
        std::int64_t lastKeepalivePollMs = 0;
        std::uint64_t nextReadPos = 0;
        std::uint64_t nextTxTsSamples = 0;
        // Bumped whenever a configuration update resets nextTxTsSamples (e.g. an accepted FPP
        // change on an existing destination). The TX thread snapshots this and skips the
        // timestamp write-back if an in-flight iteration predates the reset.
        std::uint32_t scheduleGeneration = 0;
        bool prebuffered = false;
        bool hasSentAudio = false;
        std::int64_t nextSendTimeNs = 0;
        int mcastBundleId = 0;
    };

    struct RxFlowRuntime
    {
        bool active = false;
        bool isMulticast = false;
        bool sendKeepalives = false;
        std::uint16_t flowId = 0; // 1-based (slot + 1)
        dante::FlowHandle handle {};
        std::string ctrlIp;
        std::uint32_t ctrlIpNetOrder = 0;
        std::uint16_t ctrlPort = 0;
        std::string remoteHostname;
        std::string rxFlowName;
        std::string mcastIp;
        std::uint16_t localPort = 0;
        std::uint16_t fpp = 32;
        std::uint32_t latencySamples = 240;
        std::vector<std::optional<std::uint16_t>> txChannelIds1Based; // remote 1-based TX IDs
        std::vector<std::optional<int>> localChannelIndices;          // local 0-based RX indices
        net::SocketHandle sock = net::kInvalidSocket;
        std::uint32_t lastSrcIpNetOrder = 0;
        std::uint16_t lastSrcPort = 0;
        bool hasReceivedPacket = false;
        std::int64_t lastPacketTimeMs = 0;
        std::int64_t lastKeepaliveSentMs = 0;
    };

    bool bindControlPorts (const DanteConfig& config, const juce::String& bindIp);
    void closeControlPorts() noexcept;
    void closeAllFlowSockets() noexcept;

    void controlThreadLoop();
    void rxMediaThreadLoop();
    void txMediaThreadLoop();

    void handleArcPacket (const std::uint8_t* data, std::size_t len, const juce::String& srcIp, std::uint16_t srcPort);
    void handleCmcPacket (const std::uint8_t* data, std::size_t len, const juce::String& srcIp, std::uint16_t srcPort);
    void handleFlowsControlPacket (const std::uint8_t* data, std::size_t len, const juce::String& srcIp, std::uint16_t srcPort);
    void handleInfoRequestPacket (const std::uint8_t* data, std::size_t len, const juce::String& srcIp, std::uint16_t srcPort);

    void sendConMonStartupPackets();
    void sendConMonHeartbeat();
    void sendConMonChannelChange (const std::vector<std::size_t>& channelIndices);
    void sendMcastConMon (const std::vector<std::uint8_t>& pkt, const char* ip, std::uint16_t port);

    void processPendingSubscriptions();
    void resolveDirectSubscriptionGroup (const std::string& remoteIp,
                                         std::uint16_t remoteCtrlPort,
                                         std::uint16_t fpp,
                                         const std::string& remoteHostname,
                                         const std::vector<int>& localChannels);
    void resolveMdnsSubscription (int localCh);
    void teardownRxChannelBindingLocked (int localCh, std::vector<std::pair<std::string, std::pair<std::uint16_t, dante::FlowHandle>>>& stopsToSend);
    void sendFlowStopBestEffort (const std::string& ctrlIp, std::uint16_t ctrlPort, const dante::FlowHandle& handle);
    bool sendFlowControlRpc (const std::string& dstIp,
                             std::uint16_t dstPort,
                             const std::vector<std::uint8_t>& request,
                             std::uint16_t expectedOpcode,
                             std::vector<std::uint8_t>& responsePayloadOut,
                             int timeoutMs);

    void updateActiveRxChannelMaskLocked();
    void setLastError (const juce::String& err);

    static std::int64_t steadyNowMs() noexcept;
    static std::int64_t steadyNowNs() noexcept;
    static std::uint8_t peakToDanteByte (float peak) noexcept;

    // Config & runtime state
    DanteConfig config_;
    dante::DanteDeviceIdentity identity_;
    juce::String boundIp_;
    int sampleRate_ = 48000;
    int txChannelCountVal_ = 2;
    int rxChannelCountVal_ = 2;
    std::uint32_t rxLatencySamples_ = 240;
    std::uint32_t txLatencySamples_ = 240;

    std::atomic<bool> running_ { false };
    std::atomic<bool> stopRequested_ { false };
    std::atomic<bool> resolveNow_ { false };
    std::atomic<int> txChannelCount_ { 0 };
    std::atomic<int> rxChannelCount_ { 0 };
    std::atomic<std::uint8_t> activeRxChannelMask_ { 0 };
    std::atomic<bool> rxPrebuffered_ { false };
    std::atomic<bool> aes67InteropActive_ { false };
    std::atomic<bool> aes67TxRunning_ { false };
    std::atomic<bool> aes67RxRunning_ { false };
    std::atomic<bool> userTxActive_ { false };
    std::atomic<bool> userRxActive_ { false };

    // Sockets
    net::SocketHandle arcSock_ = net::kInvalidSocket;
    net::SocketHandle cmcSock_ = net::kInvalidSocket;
    net::SocketHandle flowsCtrlSock_ = net::kInvalidSocket;
    net::SocketHandle infoReqSock_ = net::kInvalidSocket;
    net::SocketHandle conMonTxSock_ = net::kInvalidSocket;

    // Subsystems
    PtpClock ptpClock_;
    DanteMdns mdns_;
    Aes67Transport aes67_;

    // Threads
    std::thread controlThread_;
    std::thread rxMediaThread_;
    std::thread txMediaThread_;

    // Protected state (control/status/flow metadata)
    mutable std::mutex stateMutex_;
    std::vector<dante::ChannelDesc> txChannels_;
    std::vector<dante::ChannelDesc> rxChannels_;
    std::vector<RxSubState> rxSubs_;
    std::array<TxFlowRuntime, kMaxFlows> txFlows_;
    std::array<RxFlowRuntime, kMaxFlows> rxFlows_;
    std::vector<net::SocketHandle> retiredTxSockets_;
    std::vector<std::pair<net::SocketHandle, std::string>> retiredRxSockets_;
    std::uint16_t flowCookieCounter_ = 1;
    std::uint16_t controlSeqnum_ = 1;
    std::uint16_t conMonSeqnum_ = 1;
    std::uint32_t rxFlowNameCounter_ = 1;
    std::function<void (const juce::String&)> onDeviceNameChanged_;
    juce::String lastError_;

    // Shared lock-free TX history buffer (single producer: audio thread; N readers: TX flows)
    // Heap-allocated in constructor to avoid placing ~4 MB of ring buffers on the stack.
    alignas (64) std::atomic<std::uint64_t> txWritePos_ { 0 };
    std::atomic<std::uint32_t> txLastBlockFrames_ { 0 };
    std::unique_ptr<std::array<std::array<float, kRingCapacity>, kMaxChannels>> txRing_;

    // Per-channel lock-free SPSC RX rings (single producer: RX media thread; single consumer: audio thread)
    std::unique_ptr<std::array<SpscFloatRing, kMaxChannels>> rxChannelRings_;

    // Lock-free peak meters (relaxed atomics, read/cleared by ConMon heartbeat)
    std::array<std::atomic<float>, kMaxChannels> txPeaks_ {};
    std::array<std::atomic<float>, kMaxChannels> rxPeaks_ {};

    // Counters
    std::atomic<std::uint64_t> txPacketsSent_ { 0 };
    std::atomic<std::uint64_t> txUnderruns_ { 0 };
    std::atomic<std::uint64_t> rxPacketsReceived_ { 0 };
    std::atomic<std::uint64_t> rxUnderruns_ { 0 };
    std::atomic<std::uint64_t> rxOverruns_ { 0 };

    JUCE_DECLARE_NON_COPYABLE (DanteTransport)
};

} // namespace eeq::audio
