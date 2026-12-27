#include "Audio/DanteTransport.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

#if defined (_WIN32)
 #include <process.h>
#else
 #include <unistd.h>
#endif

namespace eeq::audio
{
namespace
{

constexpr std::int64_t kKeepaliveIntervalMs = 250;
constexpr std::int64_t kKeepalivePollIntervalMs = 30;
constexpr std::int64_t kTxFlowTimeoutMs = 6000;
constexpr std::int64_t kRxFlowWatchdogMs = 6000;
constexpr std::int64_t kConMonIntervalMs = 1000;
constexpr std::int64_t kResolveRetryMs = 1000;
constexpr int kAudioBytesPerSample = 3; // 24-bit big-endian signed PCM
constexpr std::size_t kUdpMaxBuf = 4096;

std::string clampUtf8 (const juce::String& s, std::size_t maxBytes)
{
    const std::string raw = s.toStdString();
    if (raw.size() <= maxBytes)
        return raw;
    return raw.substr (0, maxBytes);
}

std::array<std::uint8_t, 4> ipv4NetToBytes (std::uint32_t netOrder) noexcept
{
    std::array<std::uint8_t, 4> b {};
    std::memcpy (b.data(), &netOrder, 4);
    return b;
}

std::uint32_t bytesToIpv4Net (const std::array<std::uint8_t, 4>& b) noexcept
{
    std::uint32_t v = 0;
    std::memcpy (&v, b.data(), 4);
    return v;
}

std::uint16_t readBe16Raw (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t> ((static_cast<std::uint16_t> (p[0]) << 8)
                                       | static_cast<std::uint16_t> (p[1]));
}

std::uint32_t readBe32Raw (const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t> (p[0]) << 24)
           | (static_cast<std::uint32_t> (p[1]) << 16)
           | (static_cast<std::uint32_t> (p[2]) << 8)
           | static_cast<std::uint32_t> (p[3]);
}

void writeBe32Raw (std::uint8_t* p, std::uint32_t v) noexcept
{
    p[0] = static_cast<std::uint8_t> ((v >> 24) & 0xffu);
    p[1] = static_cast<std::uint8_t> ((v >> 16) & 0xffu);
    p[2] = static_cast<std::uint8_t> ((v >> 8) & 0xffu);
    p[3] = static_cast<std::uint8_t> (v & 0xffu);
}

void writeBe16Raw (std::uint8_t* p, std::uint16_t v) noexcept
{
    p[0] = static_cast<std::uint8_t> ((v >> 8) & 0xffu);
    p[1] = static_cast<std::uint8_t> (v & 0xffu);
}

std::string formatDeviceIdHex (const std::array<std::uint8_t, 8>& id)
{
    char buf[17] {};
    std::snprintf (buf, sizeof (buf),
                   "%02x%02x%02x%02x%02x%02x%02x%02x",
                   id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7]);
    return std::string (buf);
}

std::uint16_t currentProcessId16() noexcept
{
#if defined (_WIN32)
    return static_cast<std::uint16_t> (_getpid() & 0xffff);
#else
    return static_cast<std::uint16_t> (getpid() & 0xffff);
#endif
}

std::string makeFactoryChannelName (int index0)
{
    char buf[16] {};
    std::snprintf (buf, sizeof (buf), "%02d", index0 + 1);
    return std::string (buf);
}

dante::FlowHandle encodeFlowHandle (std::uint32_t slot, std::uint16_t cookie) noexcept
{
    dante::FlowHandle h {};
    writeBe32Raw (h.data(), slot);
    writeBe16Raw (h.data() + 4, cookie);
    return h;
}

void decodeFlowHandle (const dante::FlowHandle& h, std::uint32_t& slotOut, std::uint16_t& cookieOut) noexcept
{
    slotOut = readBe32Raw (h.data());
    cookieOut = readBe16Raw (h.data() + 4);
}

void updateAtomicMax (std::atomic<float>& target, float value) noexcept
{
    float cur = target.load (std::memory_order_relaxed);
    while (value > cur && ! target.compare_exchange_weak (cur, value, std::memory_order_relaxed))
    {
    }
}

std::array<std::uint8_t, 4> pickRandomMulticastIp (int salt)
{
    static thread_local std::mt19937 rng { static_cast<std::uint32_t> (
        std::chrono::steady_clock::now().time_since_epoch().count()) };
    std::uniform_int_distribution<int> dist (1, 254);
    const auto b2 = static_cast<std::uint8_t> (dist (rng));
    const auto b3 = static_cast<std::uint8_t> (((dist (rng) + salt) % 253) + 1);
    return { 239, 255, b2, b3 };
}

} // namespace

// =============================================================================
// Construction / Destruction
// =============================================================================

DanteTransport::DanteTransport()
    : txRing_ (std::make_unique<std::array<std::array<float, kRingCapacity>, kMaxChannels>>()),
      rxChannelRings_ (std::make_unique<std::array<SpscFloatRing, kMaxChannels>>())
{
    for (auto& chBuf : *txRing_)
        chBuf.fill (0.0f);
}

DanteTransport::~DanteTransport()
{
    stopDante();
}

// =============================================================================
// Time / Utility helpers
// =============================================================================

std::int64_t DanteTransport::steadyNowMs() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds> (
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::int64_t DanteTransport::steadyNowNs() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds> (
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::uint8_t DanteTransport::peakToDanteByte (float peak) noexcept
{
    if (! std::isfinite (peak) || peak <= 1.0e-12f)
        return 255u;
    const double db = -20.0 * std::log10 (static_cast<double> (peak));
    const int clamped = std::clamp (static_cast<int> (std::llround (db)), 0, 255);
    return static_cast<std::uint8_t> (clamped);
}

void DanteTransport::setLastError (const juce::String& err)
{
    const std::lock_guard<std::mutex> lock (stateMutex_);
    lastError_ = err;
}

// =============================================================================
// Port binding
// =============================================================================

bool DanteTransport::bindControlPorts (const DanteConfig& config, const juce::String& bindIp)
{
    auto tryBindSet = [this, &bindIp] (std::uint16_t pArc,
                                       std::uint16_t pCmc,
                                       std::uint16_t pFlows,
                                       std::uint16_t pInfo,
                                       bool allowReuse) -> bool
    {
        closeControlPorts();

        arcSock_ = net::createUdpSocket();
        cmcSock_ = net::createUdpSocket();
        flowsCtrlSock_ = net::createUdpSocket();
        infoReqSock_ = net::createUdpSocket();

        if (arcSock_ == net::kInvalidSocket || cmcSock_ == net::kInvalidSocket
            || flowsCtrlSock_ == net::kInvalidSocket || infoReqSock_ == net::kInvalidSocket)
        {
            closeControlPorts();
            return false;
        }

        const net::SocketHandle all[4] { arcSock_, cmcSock_, flowsCtrlSock_, infoReqSock_ };
        const std::uint16_t wanted[4] { pArc, pCmc, pFlows, pInfo };
        std::uint16_t actual[4] {};

        for (int i = 0; i < 4; ++i)
        {
            if (allowReuse)
                net::setReuseAddrPort (all[i]);
            net::setNonBlocking (all[i]);
            net::setRecvBufferSize (all[i], 256 * 1024);

            if (! net::bindUdp (all[i], bindIp, wanted[i], &actual[i]))
            {
                closeControlPorts();
                return false;
            }
        }

        identity_.arcPort = actual[0];
        identity_.cmcPort = actual[1];
        identity_.flowsControlPort = actual[2];
        identity_.infoRequestPort = actual[3];
        net::setMulticastTtlLoopIf (infoReqSock_, 1, true, bindIp);
        return true;
    };

    if (config.customArcPort > 0)
    {
        const auto base = config.customArcPort;
        return tryBindSet (base,
                           static_cast<std::uint16_t> (base + 1),
                           static_cast<std::uint16_t> (base + 2),
                           static_cast<std::uint16_t> (base + 3),
                           false);
    }

    // Bind unicast control ports exclusively (allowReuse=false) so co-located Dante Controller /
    // DVS / ConMon services never share and steal packets on 4440/8800/4455/8700; if any standard
    // port is occupied, cleanly fall back to kAltPortBase (14440..14443) and advertise via mDNS.
    if (! config.useAltPorts)
    {
        if (tryBindSet (dante::kArcPort,
                        dante::kCmcPort,
                        dante::kFlowsControlPort,
                        dante::kInfoRequestPort,
                        false))
        {
            return true;
        }
    }

    // Fallback to alternate Dante port block (coexistence with DVS / Dante Controller)
    if (tryBindSet (dante::kAltPortBase,
                    static_cast<std::uint16_t> (dante::kAltPortBase + 1),
                    static_cast<std::uint16_t> (dante::kAltPortBase + 2),
                    static_cast<std::uint16_t> (dante::kAltPortBase + 3),
                    false))
    {
        return true;
    }

    // Final fallback: ephemeral ports discovered via getsockname & advertised over mDNS
    return tryBindSet (0, 0, 0, 0, false);
}

void DanteTransport::closeControlPorts() noexcept
{
    net::closeSocket (arcSock_);
    arcSock_ = net::kInvalidSocket;
    net::closeSocket (cmcSock_);
    cmcSock_ = net::kInvalidSocket;
    net::closeSocket (flowsCtrlSock_);
    flowsCtrlSock_ = net::kInvalidSocket;
    net::closeSocket (infoReqSock_);
    infoReqSock_ = net::kInvalidSocket;
    net::closeSocket (conMonTxSock_);
    conMonTxSock_ = net::kInvalidSocket;
}

void DanteTransport::closeAllFlowSockets() noexcept
{
    const std::lock_guard<std::mutex> lock (stateMutex_);
    for (auto& f : txFlows_)
    {
        if (f.sock != net::kInvalidSocket)
        {
            net::closeSocket (f.sock);
            f.sock = net::kInvalidSocket;
        }
        f.active = false;
    }
    for (auto& f : rxFlows_)
    {
        if (f.sock != net::kInvalidSocket)
        {
            if (f.isMulticast && ! f.mcastIp.empty())
                net::leaveMulticastGroup (f.sock, juce::String (f.mcastIp), boundIp_);
            net::closeSocket (f.sock);
            f.sock = net::kInvalidSocket;
        }
        f.active = false;
    }
    for (const auto s : retiredTxSockets_)
        net::closeSocket (s);
    retiredTxSockets_.clear();
    for (const auto& entry : retiredRxSockets_)
    {
        if (! entry.second.empty())
            net::leaveMulticastGroup (entry.first, juce::String (entry.second), boundIp_);
        net::closeSocket (entry.first);
    }
    retiredRxSockets_.clear();
}

// =============================================================================
// Lifecycle
// =============================================================================

bool DanteTransport::startDante (const DanteConfig& config)
{
    stopDante();

    if (! net::ensureSocketsInitialized())
    {
        setLastError ("Failed to initialize sockets");
        return false;
    }

    config_ = config;
    sampleRate_ = (config.sampleRate == 96000) ? 96000 : 48000;
    txChannelCountVal_ = std::clamp (config.txChannels, 1, kMaxChannels);
    rxChannelCountVal_ = std::clamp (config.rxChannels, 1, kMaxChannels);
    const int rxLatMs = std::clamp (config.rxLatencyMs, 1, 20);
    const int txLatMs = std::clamp (config.txLatencyMs, 1, 20);
    rxLatencySamples_ = static_cast<std::uint32_t> ((sampleRate_ * rxLatMs) / 1000);
    txLatencySamples_ = static_cast<std::uint32_t> ((sampleRate_ * txLatMs) / 1000);

    // Resolve interface / IP
    juce::String bindIp = config.bindInterfaceIp.trim();
    std::optional<net::NetworkInterfaceInfo> ifaceInfo;
    if (bindIp.isEmpty())
    {
        ifaceInfo = net::pickDefaultNonLoopbackInterface();
        bindIp = ifaceInfo.has_value() ? ifaceInfo->ipv4 : juce::String ("127.0.0.1");
    }
    else
    {
        ifaceInfo = net::findInterfaceByIp (bindIp);
    }

    bool ipOk = false;
    const std::uint32_t ipNetOrder = net::parseIpv4NetOrder (bindIp, &ipOk);
    if (! ipOk)
    {
        setLastError ("Invalid bind interface IP: " + bindIp);
        return false;
    }
    boundIp_ = bindIp;

    // Build device identity (reset BEFORE bindControlPorts so bound ports are preserved)
    identity_ = dante::DanteDeviceIdentity {};

    // Bind ARC / CMC / FlowsControl / InfoRequest sockets
    if (! bindControlPorts (config, boundIp_))
    {
        setLastError ("Failed to bind Dante control ports on " + boundIp_
                      + " (err=" + juce::String (net::lastSocketError()) + ")");
        return false;
    }

    // Create ConMon multicast transmit socket when enabled
    if (config.enableConMon)
    {
        conMonTxSock_ = net::createUdpSocket();
        if (conMonTxSock_ != net::kInvalidSocket)
        {
            net::setNonBlocking (conMonTxSock_);
            net::bindUdp (conMonTxSock_, boundIp_, 0);
            net::setMulticastTtlLoopIf (conMonTxSock_, 1, true, boundIp_);
        }
    }

    // Populate remaining device identity fields
    identity_.ip = ipv4NetToBytes (ipNetOrder);
    if (ifaceInfo.has_value())
    {
        identity_.netmask = ipv4NetToBytes (net::parseIpv4NetOrder (ifaceInfo->netmask));
        identity_.gateway = ipv4NetToBytes (net::parseIpv4NetOrder (ifaceInfo->gateway));
        identity_.mac = ifaceInfo->mac;
        identity_.linkSpeedMbps = ifaceInfo->linkSpeedMbps > 0 ? ifaceInfo->linkSpeedMbps : 1000;
    }
    else
    {
        identity_.netmask = { 255, 255, 255, 0 };
        identity_.gateway = { 0, 0, 0, 0 };
        identity_.mac = { 0x02, 0xee, identity_.ip[0], identity_.ip[1], identity_.ip[2], identity_.ip[3] };
        identity_.linkSpeedMbps = 1000;
    }

    std::uint16_t pid = currentProcessId16();
    if (config.customArcPort > 0)
        pid = static_cast<std::uint16_t> (pid ^ config.customArcPort);
    identity_.processId = pid;
    identity_.factoryDeviceId = {
        0x00, 0x00,
        identity_.ip[0], identity_.ip[1], identity_.ip[2], identity_.ip[3],
        static_cast<std::uint8_t> ((pid >> 8) & 0xffu),
        static_cast<std::uint8_t> (pid & 0xffu)
    };

    const juce::String devName = config.deviceName.trim().isNotEmpty()
                                     ? config.deviceName.trim()
                                     : juce::String ("EasyEQ-Assistant");
    identity_.friendlyHostname = clampUtf8 (devName, dante::kMaxHostnameLength);
    char factoryBuf[32] {};
    std::snprintf (factoryBuf, sizeof (factoryBuf), "EasyEQ-%04X", static_cast<unsigned> (pid));
    identity_.factoryHostname = factoryBuf;

    identity_.sampleRate = static_cast<std::uint32_t> (sampleRate_);
    identity_.bitsPerSample = 24;
    identity_.pcmType = 0x0e;
    identity_.rxLatencyNs = static_cast<std::uint32_t> (rxLatMs) * 1'000'000u;
    identity_.txLatencyNs = static_cast<std::uint32_t> (txLatMs) * 1'000'000u;
    identity_.aes67Supported = config.aes67InteropEnabled && sampleRate_ == 48000;

    // Reset rings, peaks, stats, and channel descriptors
    txWritePos_.store (0, std::memory_order_release);
    txLastBlockFrames_.store (0, std::memory_order_relaxed);
    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        (*txRing_)[static_cast<std::size_t> (ch)].fill (0.0f);
        (*rxChannelRings_)[static_cast<std::size_t> (ch)].reset();
        txPeaks_[static_cast<std::size_t> (ch)].store (0.0f, std::memory_order_relaxed);
        rxPeaks_[static_cast<std::size_t> (ch)].store (0.0f, std::memory_order_relaxed);
    }
    txPacketsSent_.store (0, std::memory_order_relaxed);
    txUnderruns_.store (0, std::memory_order_relaxed);
    rxPacketsReceived_.store (0, std::memory_order_relaxed);
    rxUnderruns_.store (0, std::memory_order_relaxed);
    rxOverruns_.store (0, std::memory_order_relaxed);
    rxPrebuffered_.store (false, std::memory_order_relaxed);
    activeRxChannelMask_.store (0, std::memory_order_relaxed);
    txChannelCount_.store (txChannelCountVal_, std::memory_order_release);
    rxChannelCount_.store (rxChannelCountVal_, std::memory_order_release);

    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        txChannels_.clear();
        txChannels_.reserve (static_cast<std::size_t> (txChannelCountVal_));
        for (int i = 0; i < txChannelCountVal_; ++i)
        {
            dante::ChannelDesc desc;
            desc.factoryName = makeFactoryChannelName (i);
            desc.friendlyName = "TX " + std::to_string (i + 1);
            txChannels_.push_back (std::move (desc));
        }

        rxChannels_.clear();
        rxChannels_.reserve (static_cast<std::size_t> (rxChannelCountVal_));
        rxSubs_.assign (static_cast<std::size_t> (rxChannelCountVal_), RxSubState {});
        for (int i = 0; i < rxChannelCountVal_; ++i)
        {
            dante::ChannelDesc desc;
            desc.factoryName = makeFactoryChannelName (i);
            desc.friendlyName = "RX " + std::to_string (i + 1);
            rxChannels_.push_back (std::move (desc));
        }

        for (auto& f : txFlows_)
            f = TxFlowRuntime {};
        for (auto& f : rxFlows_)
            f = RxFlowRuntime {};
        lastError_.clear();
    }

    // Start PTP clock (optional)
    if (config.enablePtp)
        ptpClock_.start (boundIp_, 0, true, true);

    // Start mDNS responder/client (optional)
    if (config.enableMdns)
    {
        MdnsServiceConfig mdnsCfg;
        mdnsCfg.friendlyHostname = juce::String (identity_.friendlyHostname);
        mdnsCfg.ipv4 = boundIp_;
        mdnsCfg.boardName = juce::String (identity_.boardName);
        mdnsCfg.manufacturer = juce::String (identity_.manufacturer);
        mdnsCfg.modelNumber = juce::String (identity_.modelNumber);
        mdnsCfg.deviceIdHex = juce::String (formatDeviceIdHex (identity_.factoryDeviceId));
        mdnsCfg.processId = identity_.processId;
        mdnsCfg.arcPort = identity_.arcPort;
        mdnsCfg.cmcPort = identity_.cmcPort;
        mdnsCfg.flowsControlPort = identity_.flowsControlPort;
        mdnsCfg.sampleRate = identity_.sampleRate;
        mdnsCfg.bitsPerSample = identity_.bitsPerSample;
        mdnsCfg.pcmType = identity_.pcmType;
        mdnsCfg.latencyNs = identity_.txLatencyNs;
        mdnsCfg.fppMin = dante::kFppMin;
        mdnsCfg.fppMaxAdvertised = dante::kFppMaxAdvertised;
        mdnsCfg.maxChannelsInFlow = dante::kMaxChannelsInFlow;

        const std::lock_guard<std::mutex> lock (stateMutex_);
        for (const auto& ch : txChannels_)
        {
            mdnsCfg.txFactoryNames.emplace_back (ch.factoryName);
            mdnsCfg.txFriendlyNames.emplace_back (ch.friendlyName);
        }
        mdns_.start (mdnsCfg);
    }

    // Optional co-located AES67 interop mode (48 kHz only)
    const bool interop = config.aes67InteropEnabled && sampleRate_ == 48000;
    aes67InteropActive_.store (interop, std::memory_order_release);
    if (interop)
    {
        aes67_.setExternalPtpClock (&ptpClock_);
        if (config.aes67Tx.enabled)
        {
            if (aes67_.startTx (config.aes67Tx))
                aes67TxRunning_.store (true, std::memory_order_release);
        }
        if (config.aes67Rx.enabled)
        {
            if (aes67_.startRx (config.aes67Rx))
                aes67RxRunning_.store (true, std::memory_order_release);
        }
        if (config.aes67SapDiscoveryEnabled)
        {
            aes67_.startSapDiscovery (boundIp_);
        }
    }

    stopRequested_.store (false, std::memory_order_release);
    running_.store (true, std::memory_order_release);

    controlThread_ = std::thread (&DanteTransport::controlThreadLoop, this);
    rxMediaThread_ = std::thread (&DanteTransport::rxMediaThreadLoop, this);
    txMediaThread_ = std::thread (&DanteTransport::txMediaThreadLoop, this);

    return true;
}

void DanteTransport::stopDante()
{
    if (! running_.load (std::memory_order_acquire)
        && ! controlThread_.joinable()
        && ! rxMediaThread_.joinable()
        && ! txMediaThread_.joinable())
    {
        closeControlPorts();
        return;
    }

    stopRequested_.store (true, std::memory_order_release);

    // Send 0x0101 stop_flow for all active unicast RX flows before tearing down sockets
    std::vector<std::pair<std::string, std::pair<std::uint16_t, dante::FlowHandle>>> stops;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        for (const auto& f : rxFlows_)
        {
            if (f.active && f.sendKeepalives && ! f.ctrlIp.empty() && f.ctrlPort > 0)
                stops.push_back ({ f.ctrlIp, { f.ctrlPort, f.handle } });
        }
    }
    for (const auto& s : stops)
        sendFlowStopBestEffort (s.first, s.second.first, s.second.second);

    // Join media threads before closing sockets
    if (txMediaThread_.joinable())
        txMediaThread_.join();
    if (rxMediaThread_.joinable())
        rxMediaThread_.join();
    if (controlThread_.joinable())
        controlThread_.join();

    // Stop co-located AES67 transport
    aes67_.stopTx();
    aes67_.stopRx();
    aes67_.stopSapDiscovery();
    aes67_.setExternalPtpClock (nullptr);
    aes67TxRunning_.store (false, std::memory_order_release);
    aes67RxRunning_.store (false, std::memory_order_release);
    aes67InteropActive_.store (false, std::memory_order_release);

    // Stop mDNS (sends TTL=0 goodbye) and PTP
    mdns_.stop();
    ptpClock_.stop();

    closeAllFlowSockets();
    closeControlPorts();

    activeRxChannelMask_.store (0, std::memory_order_relaxed);
    rxPrebuffered_.store (false, std::memory_order_relaxed);
    userTxActive_.store (false, std::memory_order_relaxed);
    userRxActive_.store (false, std::memory_order_relaxed);
    running_.store (false, std::memory_order_release);
}

bool DanteTransport::isRunning() const noexcept
{
    return running_.load (std::memory_order_acquire);
}

// =============================================================================
// AoipTransport interface
// =============================================================================

juce::String DanteTransport::backendName() const
{
    if (aes67InteropActive_.load (std::memory_order_relaxed) || config_.aes67InteropEnabled)
        return juce::String::fromUTF8 (u8"Native Dante + AES67 互換");
    return juce::String::fromUTF8 (u8"Native Dante (inferno互換)");
}

bool DanteTransport::startTx (const AoipTxConfig& config)
{
    if (! isRunning())
    {
        DanteConfig dcfg;
        dcfg.bindInterfaceIp = config.bindInterfaceIp;
        dcfg.sampleRate = (config.sampleRate == 96000) ? 96000 : 48000;
        dcfg.txChannels = std::clamp (config.numChannels, 1, kMaxChannels);
        dcfg.rxChannels = std::clamp (config.numChannels, 1, kMaxChannels);
        dcfg.aes67InteropEnabled = false;
        if (! startDante (dcfg))
            return false;
    }

    userTxActive_.store (true, std::memory_order_release);

    if (aes67InteropActive_.load (std::memory_order_relaxed))
    {
        aes67_.setExternalPtpClock (&ptpClock_);
        if (! aes67_.startTx (config))
        {
            setLastError (aes67_.getStats().lastError);
            return false;
        }
        aes67TxRunning_.store (true, std::memory_order_release);
    }

    return true;
}

void DanteTransport::stopTx()
{
    userTxActive_.store (false, std::memory_order_release);
    if (aes67TxRunning_.load (std::memory_order_relaxed))
    {
        aes67_.stopTx();
        aes67TxRunning_.store (false, std::memory_order_release);
    }
}

bool DanteTransport::startRx (const AoipRxConfig& config)
{
    if (! isRunning())
    {
        DanteConfig dcfg;
        dcfg.bindInterfaceIp = config.bindInterfaceIp;
        dcfg.sampleRate = (config.sampleRate == 96000) ? 96000 : 48000;
        dcfg.txChannels = std::clamp (config.numChannels, 1, kMaxChannels);
        dcfg.rxChannels = std::clamp (config.numChannels, 1, kMaxChannels);
        dcfg.rxLatencyMs = std::clamp (config.jitterBufferMs, 1, 20);
        dcfg.aes67InteropEnabled = false;
        if (! startDante (dcfg))
            return false;
    }

    userRxActive_.store (true, std::memory_order_release);

    if (aes67InteropActive_.load (std::memory_order_relaxed))
    {
        aes67_.setExternalPtpClock (&ptpClock_);
        if (! aes67_.startRx (config))
        {
            setLastError (aes67_.getStats().lastError);
            return false;
        }
        aes67RxRunning_.store (true, std::memory_order_release);
    }

    return true;
}

void DanteTransport::stopRx()
{
    userRxActive_.store (false, std::memory_order_release);
    if (aes67RxRunning_.load (std::memory_order_relaxed))
    {
        aes67_.stopRx();
        aes67RxRunning_.store (false, std::memory_order_release);
    }
}

bool DanteTransport::startSapDiscovery (const juce::String& bindInterfaceIp,
                                        const juce::String& sapAddress,
                                        int sapPort)
{
    if (aes67InteropActive_.load (std::memory_order_relaxed))
        return aes67_.startSapDiscovery (bindInterfaceIp.isNotEmpty() ? bindInterfaceIp : boundIp_,
                                         sapAddress,
                                         sapPort);

    refreshDiscovery();
    return isRunning();
}

void DanteTransport::stopSapDiscovery()
{
    if (aes67InteropActive_.load (std::memory_order_relaxed))
        aes67_.stopSapDiscovery();
}

// =============================================================================
// Realtime audio path (LOCK-FREE, ALLOCATION-FREE)
// =============================================================================

int DanteTransport::pushTxInterleaved (const float* interleavedSamples, int numFrames) noexcept
{
    if (interleavedSamples == nullptr || numFrames <= 0)
        return 0;

    if (! running_.load (std::memory_order_acquire))
        return 0;

    const int numCh = txChannelCount_.load (std::memory_order_relaxed);
    if (numCh <= 0 || numCh > kMaxChannels)
        return 0;

    const std::uint64_t writePos = txWritePos_.load (std::memory_order_relaxed);
    std::array<float, kMaxChannels> blockPeaks {};

    for (int f = 0; f < numFrames; ++f)
    {
        const std::size_t slot = static_cast<std::size_t> ((writePos + static_cast<std::uint64_t> (f))
                                                           & (kRingCapacity - 1));
        const float* framePtr = interleavedSamples + static_cast<std::size_t> (f) * static_cast<std::size_t> (numCh);
        for (int ch = 0; ch < numCh; ++ch)
        {
            const float s = framePtr[ch];
            (*txRing_)[static_cast<std::size_t> (ch)][slot] = s;
            const float a = std::fabs (s);
            if (a > blockPeaks[static_cast<std::size_t> (ch)])
                blockPeaks[static_cast<std::size_t> (ch)] = a;
        }
    }

    // Publish the block-size metadata BEFORE the release store of txWritePos_ so a TX reader that
    // acquires the new write position observes the block size that produced it.
    txLastBlockFrames_.store (static_cast<std::uint32_t> (numFrames), std::memory_order_relaxed);
    txWritePos_.store (writePos + static_cast<std::uint64_t> (numFrames), std::memory_order_release);

    for (int ch = 0; ch < numCh; ++ch)
    {
        const float p = blockPeaks[static_cast<std::size_t> (ch)];
        if (p > 0.0f)
            updateAtomicMax (txPeaks_[static_cast<std::size_t> (ch)], p);
    }

    if (aes67TxRunning_.load (std::memory_order_acquire))
        aes67_.pushTxInterleaved (interleavedSamples, numFrames);

    return numFrames;
}

int DanteTransport::popRxInterleaved (float* interleavedOut, int numFrames) noexcept
{
    if (interleavedOut == nullptr || numFrames <= 0)
        return 0;

    if (! running_.load (std::memory_order_acquire))
        return 0;

    const std::uint8_t activeMask = activeRxChannelMask_.load (std::memory_order_acquire);
    if (activeMask == 0)
    {
        if (aes67RxRunning_.load (std::memory_order_acquire))
            return aes67_.popRxInterleaved (interleavedOut, numFrames);
        return 0;
    }

    const int numCh = rxChannelCount_.load (std::memory_order_relaxed);
    if (numCh <= 0 || numCh > kMaxChannels)
        return 0;

    std::size_t minAvail = kRingCapacity;
    for (int ch = 0; ch < numCh; ++ch)
    {
        if ((activeMask & static_cast<std::uint8_t> (1u << ch)) != 0)
        {
            const std::size_t a = (*rxChannelRings_)[static_cast<std::size_t> (ch)].availableToRead();
            if (a < minAvail)
                minAvail = a;
        }
    }

    if (! rxPrebuffered_.load (std::memory_order_acquire))
    {
        if (minAvail < static_cast<std::size_t> (rxLatencySamples_))
            return 0;
        rxPrebuffered_.store (true, std::memory_order_release);
    }

    if (minAvail == 0)
    {
        rxUnderruns_.fetch_add (1, std::memory_order_relaxed);
        return 0;
    }

    const int toRead = static_cast<int> (std::min<std::size_t> (static_cast<std::size_t> (numFrames), minAvail));

    constexpr int kChunk = 256;
    std::array<float, kChunk> monoScratch {};
    int remaining = toRead;
    int offset = 0;

    while (remaining > 0)
    {
        const int chunk = std::min (remaining, kChunk);

        // Zero destination slice first so unsubscribed channels stay silent
        std::memset (interleavedOut + static_cast<std::size_t> (offset) * static_cast<std::size_t> (numCh),
                     0,
                     static_cast<std::size_t> (chunk) * static_cast<std::size_t> (numCh) * sizeof (float));

        for (int ch = 0; ch < numCh; ++ch)
        {
            if ((activeMask & static_cast<std::uint8_t> (1u << ch)) == 0)
                continue;

            const std::size_t got = (*rxChannelRings_)[static_cast<std::size_t> (ch)].read (
                monoScratch.data(), static_cast<std::size_t> (chunk));
            for (std::size_t i = 0; i < got; ++i)
            {
                const std::size_t dstIdx = (static_cast<std::size_t> (offset) + i) * static_cast<std::size_t> (numCh)
                                           + static_cast<std::size_t> (ch);
                interleavedOut[dstIdx] = monoScratch[i];
            }
        }

        offset += chunk;
        remaining -= chunk;
    }

    return toRead;
}

// =============================================================================
// Discovery & Stats
// =============================================================================

std::vector<AoipStreamInfo> DanteTransport::getDiscoveredStreams() const
{
    std::vector<AoipStreamInfo> out;

    const auto devices = mdns_.getDiscoveredDevices();
    out.reserve (devices.size());
    for (const auto& d : devices)
    {
        AoipStreamInfo info;
        info.id = "dante:" + d.hostname + "@" + d.ip;
        info.name = d.hostname + (d.txChannels.empty() ? juce::String() : (" [" + juce::String (static_cast<int> (d.txChannels.size())) + "ch]"));
        info.multicastAddress = d.ip;
        info.port = static_cast<int> (d.arcPort);
        info.sampleRate = sampleRate_;
        info.numChannels = std::max (1, static_cast<int> (d.txChannels.size()));
        info.format = AoipSampleFormat::pcm24Be;
        info.lastSeenMs = d.lastSeenMs;
        out.push_back (std::move (info));
    }

    if (aes67InteropActive_.load (std::memory_order_relaxed))
    {
        auto aesStreams = aes67_.getDiscoveredStreams();
        out.insert (out.end(), aesStreams.begin(), aesStreams.end());
    }

    return out;
}

AoipStats DanteTransport::getStats() const
{
    AoipStats stats;
    stats.txPacketsSent = txPacketsSent_.load (std::memory_order_relaxed);
    stats.txUnderruns = txUnderruns_.load (std::memory_order_relaxed);
    stats.rxPacketsReceived = rxPacketsReceived_.load (std::memory_order_relaxed);
    stats.rxUnderruns = rxUnderruns_.load (std::memory_order_relaxed);
    stats.rxOverruns = rxOverruns_.load (std::memory_order_relaxed);

    const std::uint8_t activeMask = activeRxChannelMask_.load (std::memory_order_relaxed);
    if (activeMask != 0)
    {
        std::size_t minFill = kRingCapacity;
        for (int ch = 0; ch < rxChannelCountVal_; ++ch)
        {
            if ((activeMask & static_cast<std::uint8_t> (1u << ch)) != 0)
                minFill = std::min (minFill, (*rxChannelRings_)[static_cast<std::size_t> (ch)].availableToRead());
        }
        stats.jitterFillSamples = (minFill == kRingCapacity) ? 0 : static_cast<int> (minFill);
    }

    const PtpStatus ptp = ptpClock_.getStatus();
    stats.ptpLocked = ptp.locked;
    stats.ptpVersion = ptp.ptpVersion;
    stats.ptpFreqOffsetPpb = ptp.freqOffsetPpb;
    stats.ptpMasterId = ptp.masterClockIdText;

    const bool running = isRunning();
    stats.txRunning = running && (userTxActive_.load (std::memory_order_relaxed) || stats.txPacketsSent > 0);
    stats.rxRunning = running && (userRxActive_.load (std::memory_order_relaxed) || activeMask != 0);
    stats.sapListening = mdns_.isRunning();

    if (aes67InteropActive_.load (std::memory_order_relaxed))
    {
        const AoipStats aStats = aes67_.getStats();
        stats.txPacketsSent += aStats.txPacketsSent;
        stats.txUnderruns += aStats.txUnderruns;
        stats.rxPacketsReceived += aStats.rxPacketsReceived;
        stats.rxPacketsLost += aStats.rxPacketsLost;
        stats.rxOutOfOrder += aStats.rxOutOfOrder;
        stats.rxUnderruns += aStats.rxUnderruns;
        stats.rxOverruns += aStats.rxOverruns;
        stats.txRunning = stats.txRunning || aStats.txRunning;
        stats.rxRunning = stats.rxRunning || aStats.rxRunning;
        stats.sapListening = stats.sapListening || aStats.sapListening;
    }

    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        stats.lastError = lastError_;
    }

    return stats;
}

// =============================================================================
// Dante-specific controls
// =============================================================================

bool DanteTransport::subscribeRxChannel (int localChannelIndex,
                                         const juce::String& remoteHostname,
                                         const juce::String& remoteChannelName)
{
    if (! isRunning())
        return false;

    const juce::String host = remoteHostname.trim();
    const juce::String ch = remoteChannelName.trim();
    if (host.isEmpty() || ch.isEmpty())
        return false;

    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        if (localChannelIndex < 0 || localChannelIndex >= static_cast<int> (rxSubs_.size()))
            return false;

        auto& sub = rxSubs_[static_cast<std::size_t> (localChannelIndex)];
        sub.subscribed = true;
        sub.pendingResolve = true;
        sub.isDirect = false;
        sub.remoteHostname = host.toStdString();
        sub.remoteChannelName = ch.toStdString();
        sub.directIp.clear();
        sub.directCtrlPort = 0;
        sub.directTxChannelId1Based = 0;
        sub.status = dante::SubscriptionStatus::Unresolved;
    }

    resolveNow_.store (true, std::memory_order_release);
    return true;
}

bool DanteTransport::subscribeRxChannelDirectForTest (int localChannelIndex,
                                                      const juce::String& remoteIp,
                                                      std::uint16_t remoteFlowsControlPort,
                                                      std::uint16_t remoteTxChannelId1Based,
                                                      const juce::String& remoteHostname,
                                                      const juce::String& remoteChannelName,
                                                      std::uint16_t fpp)
{
    if (! isRunning())
        return false;

    if (remoteIp.trim().isEmpty() || remoteFlowsControlPort == 0 || remoteTxChannelId1Based == 0)
        return false;

    const std::uint16_t clampedFpp = std::clamp<std::uint16_t> (fpp, dante::kFppMin, dante::kFppMax);

    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        if (localChannelIndex < 0 || localChannelIndex >= static_cast<int> (rxSubs_.size()))
            return false;

        auto& sub = rxSubs_[static_cast<std::size_t> (localChannelIndex)];
        sub.subscribed = true;
        sub.pendingResolve = true;
        sub.isDirect = true;
        sub.remoteHostname = remoteHostname.toStdString();
        sub.remoteChannelName = remoteChannelName.toStdString();
        sub.directIp = remoteIp.trim().toStdString();
        sub.directCtrlPort = remoteFlowsControlPort;
        sub.directTxChannelId1Based = remoteTxChannelId1Based;
        sub.directFpp = clampedFpp;
        sub.status = dante::SubscriptionStatus::Unresolved;
    }

    resolveNow_.store (true, std::memory_order_release);
    return true;
}

void DanteTransport::unsubscribeRxChannel (int localChannelIndex)
{
    std::vector<std::pair<std::string, std::pair<std::uint16_t, dante::FlowHandle>>> stops;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        if (localChannelIndex < 0 || localChannelIndex >= static_cast<int> (rxSubs_.size()))
            return;

        teardownRxChannelBindingLocked (localChannelIndex, stops);
        rxSubs_[static_cast<std::size_t> (localChannelIndex)] = RxSubState {};
        updateActiveRxChannelMaskLocked();
    }

    for (const auto& s : stops)
        sendFlowStopBestEffort (s.first, s.second.first, s.second.second);
}

void DanteTransport::refreshDiscovery()
{
    if (mdns_.isRunning())
        mdns_.sendDiscoveryBrowse();
}

DanteStatus DanteTransport::getDanteStatus() const
{
    DanteStatus st;
    st.running = isRunning();
    st.boundIp = boundIp_;
    st.ptp = ptpClock_.getStatus();
    st.discoveredDevices = mdns_.getDiscoveredDevices();

    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        st.deviceName = juce::String (identity_.friendlyHostname);
        st.arcPort = identity_.arcPort;
        st.cmcPort = identity_.cmcPort;
        st.flowsControlPort = identity_.flowsControlPort;
        st.infoRequestPort = identity_.infoRequestPort;
        st.lastError = lastError_;

        for (const auto& f : txFlows_)
            if (f.active)
                ++st.activeTxFlows;
        for (const auto& f : rxFlows_)
            if (f.active)
                ++st.activeRxFlows;

        st.rxSubscriptions.reserve (rxSubs_.size());
        for (std::size_t i = 0; i < rxSubs_.size(); ++i)
        {
            DanteRxChannelStatus cs;
            cs.localChannel = static_cast<int> (i);
            if (i < rxChannels_.size())
                cs.localName = juce::String (rxChannels_[i].friendlyName);
            cs.remoteHostname = juce::String (rxSubs_[i].remoteHostname);
            cs.remoteChannelName = juce::String (rxSubs_[i].remoteChannelName);
            cs.status = rxSubs_[i].status;
            cs.subscribed = rxSubs_[i].subscribed;
            st.rxSubscriptions.push_back (std::move (cs));
        }
    }

    return st;
}

const PtpClock& DanteTransport::getPtpClock() const noexcept
{
    return ptpClock_;
}

void DanteTransport::setTxChannelName (int index, const juce::String& name)
{
    const std::string clamped = clampUtf8 (name.trim(), 31);
    if (clamped.empty())
        return;

    bool changed = false;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        if (index >= 0 && index < static_cast<int> (txChannels_.size()))
        {
            txChannels_[static_cast<std::size_t> (index)].friendlyName = clamped;
            changed = true;
        }
    }

    if (changed)
    {
        if (mdns_.isRunning())
            mdns_.updateTxChannelName (index, juce::String (clamped));
        if (config_.enableConMon)
            sendConMonChannelChange ({ static_cast<std::size_t> (index) });
    }
}

void DanteTransport::setRxChannelName (int index, const juce::String& name)
{
    const std::string clamped = clampUtf8 (name.trim(), 31);
    if (clamped.empty())
        return;

    const std::lock_guard<std::mutex> lock (stateMutex_);
    if (index >= 0 && index < static_cast<int> (rxChannels_.size()))
        rxChannels_[static_cast<std::size_t> (index)].friendlyName = clamped;
}

void DanteTransport::setOnDeviceNameChanged (std::function<void (const juce::String&)> callback)
{
    const std::lock_guard<std::mutex> lock (stateMutex_);
    onDeviceNameChanged_ = std::move (callback);
}

// =============================================================================
// Internal helpers
// =============================================================================

void DanteTransport::updateActiveRxChannelMaskLocked()
{
    std::uint8_t mask = 0;
    for (const auto& f : rxFlows_)
    {
        if (! f.active)
            continue;
        for (const auto& ch : f.localChannelIndices)
        {
            if (ch.has_value() && *ch >= 0 && *ch < kMaxChannels)
                mask |= static_cast<std::uint8_t> (1u << *ch);
        }
    }
    const std::uint8_t prev = activeRxChannelMask_.exchange (mask, std::memory_order_release);
    if (prev == 0 && mask != 0)
        rxPrebuffered_.store (false, std::memory_order_release);
    if (mask == 0)
        rxPrebuffered_.store (false, std::memory_order_release);
}

void DanteTransport::teardownRxChannelBindingLocked (
    int localCh,
    std::vector<std::pair<std::string, std::pair<std::uint16_t, dante::FlowHandle>>>& stopsToSend)
{
    if (localCh < 0 || localCh >= static_cast<int> (rxSubs_.size()))
        return;

    auto& sub = rxSubs_[static_cast<std::size_t> (localCh)];
    const int slot = sub.boundFlowSlot;
    sub.boundFlowSlot = -1;
    if (slot < 0 || slot >= kMaxFlows)
        return;

    auto& flow = rxFlows_[static_cast<std::size_t> (slot)];
    if (! flow.active)
        return;

    bool anyRemaining = false;
    for (std::size_t i = 0; i < flow.localChannelIndices.size(); ++i)
    {
        if (flow.localChannelIndices[i].has_value() && *flow.localChannelIndices[i] == localCh)
            flow.localChannelIndices[i].reset();
        if (flow.localChannelIndices[i].has_value())
            anyRemaining = true;
    }

    if (! anyRemaining)
    {
        if (flow.sendKeepalives && ! flow.ctrlIp.empty() && flow.ctrlPort > 0)
            stopsToSend.push_back ({ flow.ctrlIp, { flow.ctrlPort, flow.handle } });

        if (flow.sock != net::kInvalidSocket)
        {
            retiredRxSockets_.push_back ({ flow.sock, flow.isMulticast ? flow.mcastIp : std::string {} });
            flow.sock = net::kInvalidSocket;
        }
        flow = RxFlowRuntime {};
    }
}

void DanteTransport::sendFlowStopBestEffort (const std::string& ctrlIp,
                                             std::uint16_t ctrlPort,
                                             const dante::FlowHandle& handle)
{
    const net::SocketHandle s = net::createUdpSocket();
    if (s == net::kInvalidSocket)
        return;

    net::bindUdp (s, boundIp_, 0);
    std::uint16_t seq = 1;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        seq = controlSeqnum_++;
    }
    const auto pkt = dante::buildFlowStop0101 (seq, handle);
    net::sendTo (s, pkt.data(), pkt.size(), juce::String (ctrlIp), ctrlPort);
    net::closeSocket (s);
}

bool DanteTransport::sendFlowControlRpc (const std::string& dstIp,
                                         std::uint16_t dstPort,
                                         const std::vector<std::uint8_t>& request,
                                         std::uint16_t expectedOpcode,
                                         std::vector<std::uint8_t>& responsePayloadOut,
                                         int timeoutMs)
{
    responsePayloadOut.clear();
    const net::SocketHandle s = net::createUdpSocket();
    if (s == net::kInvalidSocket)
        return false;

    net::setNonBlocking (s);
    if (! net::bindUdp (s, boundIp_, 0))
    {
        net::closeSocket (s);
        return false;
    }

    if (net::sendTo (s, request.data(), request.size(), juce::String (dstIp), dstPort) < 0)
    {
        net::closeSocket (s);
        return false;
    }

    const std::int64_t deadlineMs = steadyNowMs() + timeoutMs;
    std::array<std::uint8_t, kUdpMaxBuf> buf {};
    bool ok = false;

    while (! stopRequested_.load (std::memory_order_acquire))
    {
        const std::int64_t remain = deadlineMs - steadyNowMs();
        if (remain <= 0)
            break;

        if (! net::waitReadable (s, static_cast<int> (std::min<std::int64_t> (remain, 50))))
            continue;

        const std::ptrdiff_t n = net::recvFrom (s, buf.data(), buf.size());
        if (n < static_cast<std::ptrdiff_t> (dante::kReqRespHeaderSize))
            continue;

        dante::ReqRespPacket pkt;
        if (! dante::parseReqRespPacket (buf.data(), static_cast<std::size_t> (n), pkt))
            continue;

        if (pkt.opcode1 == expectedOpcode && pkt.opcode2 == dante::kCodeOk)
        {
            if (pkt.content != nullptr && pkt.contentLen > 0)
                responsePayloadOut.assign (pkt.content, pkt.content + pkt.contentLen);
            ok = true;
            break;
        }
        if (pkt.opcode1 == expectedOpcode)
            break;
    }

    net::closeSocket (s);
    return ok;
}

// =============================================================================
// ConMon multicast helpers
// =============================================================================

void DanteTransport::sendMcastConMon (const std::vector<std::uint8_t>& pkt, const char* ip, std::uint16_t port)
{
    if (! config_.enableConMon || pkt.empty())
        return;
    const net::SocketHandle txSock = (infoReqSock_ != net::kInvalidSocket) ? infoReqSock_ : conMonTxSock_;
    if (txSock == net::kInvalidSocket)
        return;
    net::sendTo (txSock, pkt.data(), pkt.size(), juce::String (ip), port);
}

void DanteTransport::sendConMonStartupPackets()
{
    if (! config_.enableConMon)
        return;

    std::uint16_t s1 = 0, s2 = 0, s3 = 0;
    dante::DanteDeviceIdentity idCopy;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        idCopy = identity_;
        s1 = conMonSeqnum_++;
        s2 = conMonSeqnum_++;
        s3 = conMonSeqnum_++;
    }

    sendMcastConMon (dante::buildBoardInfoPacket (s1, idCopy), dante::kDeviceInfoMulticastIp, dante::kDeviceInfoPort);
    sendMcastConMon (dante::buildProductInfoPacket (s2, idCopy), dante::kDeviceInfoMulticastIp, dante::kDeviceInfoPort);
    sendMcastConMon (dante::buildNetworkInfoPacket (s3, idCopy), dante::kDeviceInfoMulticastIp, dante::kDeviceInfoPort);
}

void DanteTransport::sendConMonHeartbeat()
{
    if (! config_.enableConMon)
        return;

    const PtpStatus ptp = ptpClock_.getStatus();
    const std::optional<std::int32_t> freqOffset = ptp.locked
                                                       ? std::optional<std::int32_t> (ptp.freqOffsetPpb)
                                                       : std::nullopt;

    std::vector<std::uint8_t> txPeaksBytes (static_cast<std::size_t> (txChannelCountVal_), 255u);
    std::vector<std::uint8_t> rxPeaksBytes (static_cast<std::size_t> (rxChannelCountVal_), 255u);
    for (int i = 0; i < txChannelCountVal_; ++i)
        txPeaksBytes[static_cast<std::size_t> (i)] = peakToDanteByte (
            txPeaks_[static_cast<std::size_t> (i)].exchange (0.0f, std::memory_order_relaxed));
    for (int i = 0; i < rxChannelCountVal_; ++i)
        rxPeaksBytes[static_cast<std::size_t> (i)] = peakToDanteByte (
            rxPeaks_[static_cast<std::size_t> (i)].exchange (0.0f, std::memory_order_relaxed));

    std::vector<std::uint32_t> rxLatencies;
    std::uint16_t seq = 0;
    dante::DanteDeviceIdentity idCopy;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        idCopy = identity_;
        seq = conMonSeqnum_++;
        for (const auto& f : rxFlows_)
        {
            if (f.active)
                rxLatencies.push_back (f.latencySamples);
        }
    }

    sendMcastConMon (dante::buildHeartbeatPacket (seq, idCopy, freqOffset, rxPeaksBytes, txPeaksBytes, rxLatencies),
                     dante::kHeartbeatMulticastIp,
                     dante::kHeartbeatPort);
}

void DanteTransport::sendConMonChannelChange (const std::vector<std::size_t>& channelIndices)
{
    if (! config_.enableConMon || channelIndices.empty())
        return;

    std::uint16_t seq = 0;
    dante::DanteDeviceIdentity idCopy;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        idCopy = identity_;
        seq = conMonSeqnum_++;
    }
    sendMcastConMon (dante::buildChannelChangeNotification (seq, idCopy, channelIndices),
                     dante::kDeviceInfoMulticastIp,
                     dante::kDeviceInfoPort);
}

// =============================================================================
// Control thread & protocol dispatch
// =============================================================================

void DanteTransport::controlThreadLoop()
{
    sendConMonStartupPackets();

    std::int64_t nextHeartbeatMs = steadyNowMs() + kConMonIntervalMs;
    std::int64_t nextResolveMs = steadyNowMs();
    std::int64_t nextWatchdogMs = steadyNowMs() + 1000;

    std::array<std::uint8_t, kUdpMaxBuf> buf {};

    while (! stopRequested_.load (std::memory_order_acquire))
    {
        const net::SocketHandle socks[4] { arcSock_, cmcSock_, flowsCtrlSock_, infoReqSock_ };
        bool readable[4] { false, false, false, false };

        net::waitReadableMulti (socks, 4, readable, 20);

        if (stopRequested_.load (std::memory_order_acquire))
            break;

        const auto drainSocket = [&] (int idx, auto&& handler)
        {
            if (! readable[idx] || socks[idx] == net::kInvalidSocket)
                return;
            for (int iter = 0; iter < 32; ++iter)
            {
                juce::String srcIp;
                std::uint16_t srcPort = 0;
                const std::ptrdiff_t n = net::recvFrom (socks[idx], buf.data(), buf.size(), &srcIp, &srcPort);
                if (n <= 0)
                    break;
                handler (buf.data(), static_cast<std::size_t> (n), srcIp, srcPort);
            }
        };

        drainSocket (0, [this] (const std::uint8_t* d, std::size_t l, const juce::String& ip, std::uint16_t p)
        {
            handleArcPacket (d, l, ip, p);
        });
        drainSocket (1, [this] (const std::uint8_t* d, std::size_t l, const juce::String& ip, std::uint16_t p)
        {
            handleCmcPacket (d, l, ip, p);
        });
        drainSocket (2, [this] (const std::uint8_t* d, std::size_t l, const juce::String& ip, std::uint16_t p)
        {
            handleFlowsControlPacket (d, l, ip, p);
        });
        drainSocket (3, [this] (const std::uint8_t* d, std::size_t l, const juce::String& ip, std::uint16_t p)
        {
            handleInfoRequestPacket (d, l, ip, p);
        });

        const std::int64_t nowMs = steadyNowMs();

        if (resolveNow_.exchange (false, std::memory_order_acquire) || nowMs >= nextResolveMs)
        {
            processPendingSubscriptions();
            nextResolveMs = nowMs + kResolveRetryMs;
        }

        if (config_.enableConMon && nowMs >= nextHeartbeatMs)
        {
            sendConMonHeartbeat();
            nextHeartbeatMs = nowMs + kConMonIntervalMs;
        }

        if (nowMs >= nextWatchdogMs)
        {
            std::vector<std::pair<std::string, std::pair<std::uint16_t, dante::FlowHandle>>> stops;
            {
                const std::lock_guard<std::mutex> lock (stateMutex_);
                for (int slot = 0; slot < kMaxFlows; ++slot)
                {
                    auto& f = rxFlows_[static_cast<std::size_t> (slot)];
                    if (! f.active)
                        continue;
                    if (f.lastPacketTimeMs > 0 && (nowMs - f.lastPacketTimeMs) > kRxFlowWatchdogMs)
                    {
                        std::vector<int> affected;
                        for (const auto& ch : f.localChannelIndices)
                            if (ch.has_value())
                                affected.push_back (*ch);
                        for (const int lch : affected)
                        {
                            if (lch >= 0 && lch < static_cast<int> (rxSubs_.size()))
                            {
                                auto& sub = rxSubs_[static_cast<std::size_t> (lch)];
                                sub.status = dante::SubscriptionStatus::Unresolved;
                                sub.pendingResolve = sub.subscribed;
                                sub.boundFlowSlot = -1;
                            }
                        }
                        if (f.sendKeepalives && ! f.ctrlIp.empty() && f.ctrlPort > 0)
                            stops.push_back ({ f.ctrlIp, { f.ctrlPort, f.handle } });
                        if (f.sock != net::kInvalidSocket)
                        {
                            retiredRxSockets_.push_back ({ f.sock, f.isMulticast ? f.mcastIp : std::string {} });
                            f.sock = net::kInvalidSocket;
                        }
                        f = RxFlowRuntime {};
                    }
                }
                updateActiveRxChannelMaskLocked();
            }
            for (const auto& s : stops)
                sendFlowStopBestEffort (s.first, s.second.first, s.second.second);
            nextWatchdogMs = nowMs + 1000;
        }
    }
}

void DanteTransport::handleArcPacket (const std::uint8_t* data,
                                      std::size_t len,
                                      const juce::String& srcIp,
                                      std::uint16_t srcPort)
{
    dante::ReqRespPacket req;
    if (! dante::parseReqRespPacket (data, len, req))
        return;

    std::uint16_t respCode = dante::kCodeOk;
    std::vector<std::uint8_t> respPayload;
    bool shouldReply = false;
    std::vector<std::pair<int, std::string>> mdnsTxRenames;
    std::vector<std::size_t> changedTxIndices;
    std::vector<std::pair<std::string, std::pair<std::uint16_t, dante::FlowHandle>>> stopsToSend;

    struct McastBundleAdd
    {
        int bundleId = 0;
        std::vector<std::optional<int>> channels;
        std::string ip;
        std::uint16_t port = dante::kMulticastMediaPort;
    };
    std::vector<McastBundleAdd> bundlesToAdd;
    std::vector<int> bundlesToRemove;

    {
        const std::lock_guard<std::mutex> lock (stateMutex_);

        switch (req.opcode1)
        {
            case 0x1000:
                respPayload = dante::buildArcChannelsAndFlowsCountResponse (
                    identity_,
                    static_cast<std::uint16_t> (txChannels_.size()),
                    static_cast<std::uint16_t> (rxChannels_.size()));
                shouldReply = true;
                break;

            case 0x1002:
                respPayload = dante::buildArcGetDeviceNameResponse (identity_);
                shouldReply = true;
                break;

            case 0x1003:
                respPayload = dante::buildArcGetDeviceNamesResponse (identity_);
                shouldReply = true;
                break;

            case 0x3000:
            {
                std::vector<dante::RxChannelSubInfo> subInfos;
                subInfos.reserve (rxSubs_.size());
                for (const auto& s : rxSubs_)
                {
                    dante::RxChannelSubInfo info;
                    info.hasSubscription = s.subscribed;
                    info.txHostname = s.remoteHostname;
                    info.txChannelName = s.remoteChannelName;
                    info.status = s.status;
                    subInfos.push_back (std::move (info));
                }
                auto [code, payload] = dante::buildArcReceiveChannelsResponse (
                    identity_, req.content, req.contentLen, rxChannels_, subInfos);
                respCode = code;
                respPayload = std::move (payload);
                shouldReply = true;
                break;
            }

            case 0x2000:
            {
                auto [code, payload] = dante::buildArcTransmitChannelsResponse (
                    identity_, req.content, req.contentLen, txChannels_);
                respCode = code;
                respPayload = std::move (payload);
                shouldReply = true;
                break;
            }

            case 0x2010:
            {
                auto [code, payload] = dante::buildArcTransmitFriendlyNamesResponse (
                    req.content, req.contentLen, txChannels_);
                respCode = code;
                respPayload = std::move (payload);
                shouldReply = true;
                break;
            }

            case 0x2013:
            {
                const auto renames = dante::parseArcRenameTxChannelsRequest (req.content, req.contentLen);
                for (const auto& r : renames)
                {
                    const int idx = static_cast<int> (r.channelId) - 1;
                    if (idx >= 0 && idx < static_cast<int> (txChannels_.size()))
                    {
                        txChannels_[static_cast<std::size_t> (idx)].friendlyName = r.newName;
                        mdnsTxRenames.emplace_back (idx, r.newName);
                        changedTxIndices.push_back (static_cast<std::size_t> (idx));
                    }
                }
                shouldReply = true;
                break;
            }

            case 0x3001:
            {
                const auto renames = dante::parseArcRenameRxChannelsRequest (req.content, req.contentLen);
                for (const auto& r : renames)
                {
                    const int idx = static_cast<int> (r.channelId) - 1;
                    if (idx >= 0 && idx < static_cast<int> (rxChannels_.size()))
                        rxChannels_[static_cast<std::size_t> (idx)].friendlyName = r.newName;
                }
                shouldReply = true;
                break;
            }

            case 0x2200:
            {
                std::vector<dante::TxFlowDesc> descs;
                for (const auto& f : txFlows_)
                {
                    if (! f.active)
                        continue;
                    dante::TxFlowDesc d;
                    d.flowId = f.flowId;
                    d.rxHostname = f.rxHostname;
                    d.rxFlowName = f.rxFlowName;
                    d.dstIp = f.dstIp;
                    d.dstPort = f.dstPort;
                    d.localChannelIndices = f.localChannelIndices;
                    d.latencyNs = f.latencyNs;
                    descs.push_back (std::move (d));
                }
                auto [code, payload] = dante::buildArcQueryTxFlowsResponse (
                    identity_, req.content, req.contentLen, descs);
                respCode = code;
                respPayload = std::move (payload);
                shouldReply = true;
                break;
            }

            case 0x2201:
            {
                const auto mcastReqs = dante::parseArcCreateMulticastTxFlowRequest (req.content, req.contentLen);
                for (const auto& mr : mcastReqs)
                {
                    const int slot = static_cast<int> (mr.flowId) - 1;
                    if (slot < 0 || slot >= kMaxFlows)
                        continue;

                    auto& f = txFlows_[static_cast<std::size_t> (slot)];
                    if (f.active && f.sock != net::kInvalidSocket)
                        retiredTxSockets_.push_back (f.sock);

                    const net::SocketHandle s = net::createUdpSocket();
                    if (s == net::kInvalidSocket)
                        continue;
                    net::setNonBlocking (s);
                    net::bindUdp (s, boundIp_, 0);
                    net::setMulticastTtlLoopIf (s, 32, true, boundIp_);
                    net::setDscpTos (s, 46);

                    const auto dstIpBytes = pickRandomMulticastIp (slot + 1);
                    f = TxFlowRuntime {};
                    f.active = true;
                    f.isMulticast = true;
                    f.needsKeepalives = false;
                    f.flowId = mr.flowId;
                    f.cookie = 0;
                    f.dstIp = dstIpBytes;
                    f.dstIpNetOrder = bytesToIpv4Net (dstIpBytes);
                    f.dstPort = dante::kMulticastMediaPort;
                    f.fpp = dante::kFppMaxAdvertised;
                    f.latencyNs = identity_.txLatencyNs;
                    f.localChannelIndices = mr.channelIndices;
                    f.sock = s;
                    f.lastKeepaliveMs = steadyNowMs();
                    f.nextReadPos = txWritePos_.load (std::memory_order_acquire);
                    f.mcastBundleId = mr.flowId;

                    McastBundleAdd add;
                    add.bundleId = mr.flowId;
                    add.ip = net::formatIpv4NetOrder (f.dstIpNetOrder).toStdString();
                    add.port = f.dstPort;
                    for (const auto& ch : mr.channelIndices)
                    {
                        if (ch.has_value())
                            add.channels.emplace_back (static_cast<int> (*ch));
                        else
                            add.channels.emplace_back (std::nullopt);
                    }
                    bundlesToAdd.push_back (std::move (add));
                }
                shouldReply = true;
                break;
            }

            case 0x2202:
            {
                const auto ids = dante::parseArcDeleteMulticastTxFlowRequest (req.content, req.contentLen);
                for (const std::uint16_t flowId : ids)
                {
                    const int slot = static_cast<int> (flowId) - 1;
                    if (slot < 0 || slot >= kMaxFlows)
                        continue;
                    auto& f = txFlows_[static_cast<std::size_t> (slot)];
                    if (f.active && f.isMulticast)
                    {
                        bundlesToRemove.push_back (f.mcastBundleId);
                        if (f.sock != net::kInvalidSocket)
                            retiredTxSockets_.push_back (f.sock);
                        f = TxFlowRuntime {};
                    }
                }
                shouldReply = true;
                break;
            }

            case 0x2320:
                respCode = dante::kArcOpcode2320ResponseCode;
                shouldReply = true;
                break;

            case 0x3200:
            {
                std::vector<dante::RxFlowDesc> descs;
                for (const auto& f : rxFlows_)
                {
                    if (! f.active)
                        continue;
                    dante::RxFlowDesc d;
                    d.flowId = f.flowId;
                    d.rxPort = f.localPort;
                    d.latencySamples = f.latencySamples;
                    d.channelsMap.reserve (f.localChannelIndices.size());
                    for (const auto& lch : f.localChannelIndices)
                    {
                        std::vector<bool> mask (rxChannels_.size(), false);
                        if (lch.has_value() && *lch >= 0 && *lch < static_cast<int> (mask.size()))
                            mask[static_cast<std::size_t> (*lch)] = true;
                        d.channelsMap.push_back (std::move (mask));
                    }
                    descs.push_back (std::move (d));
                }
                auto [code, payload] = dante::buildArcQueryRxFlowsResponse (
                    identity_, req.content, req.contentLen, descs);
                respCode = code;
                respPayload = std::move (payload);
                shouldReply = true;
                break;
            }

            case 0x1100:
                respPayload = dante::buildArcOpcode1100Response();
                shouldReply = true;
                break;

            case 0x1102:
                respPayload = dante::buildArcOpcode1102Response();
                shouldReply = true;
                break;

            case 0x3300:
                respPayload = dante::buildArcClockDomain3300Response();
                shouldReply = true;
                break;

            case 0x3010:
            {
                const auto subReqs = dante::parseArcSetSubscriptionsRequest (req.content, req.contentLen);
                for (const auto& sr : subReqs)
                {
                    const int localCh = static_cast<int> (sr.localChannelId) - 1;
                    if (localCh < 0 || localCh >= static_cast<int> (rxSubs_.size()))
                        continue;

                    if (sr.txChannelName.empty() || sr.txHostname.empty())
                    {
                        teardownRxChannelBindingLocked (localCh, stopsToSend);
                        rxSubs_[static_cast<std::size_t> (localCh)] = RxSubState {};
                    }
                    else
                    {
                        teardownRxChannelBindingLocked (localCh, stopsToSend);
                        auto& sub = rxSubs_[static_cast<std::size_t> (localCh)];
                        sub.subscribed = true;
                        sub.pendingResolve = true;
                        sub.isDirect = false;
                        sub.remoteHostname = sr.txHostname;
                        sub.remoteChannelName = sr.txChannelName;
                        sub.status = dante::SubscriptionStatus::Unresolved;
                        resolveNow_.store (true, std::memory_order_release);
                    }
                }
                updateActiveRxChannelMaskLocked();
                shouldReply = true;
                break;
            }

            case 0x3014:
            {
                if (const auto chId = dante::parseArcRemoveSubscription3014 (req.content, req.contentLen))
                {
                    const int localCh = static_cast<int> (*chId) - 1;
                    if (localCh >= 0 && localCh < static_cast<int> (rxSubs_.size()))
                    {
                        teardownRxChannelBindingLocked (localCh, stopsToSend);
                        rxSubs_[static_cast<std::size_t> (localCh)] = RxSubState {};
                        updateActiveRxChannelMaskLocked();
                    }
                }
                shouldReply = true;
                break;
            }

            default:
                break;
        }
    }

    if (shouldReply)
    {
        const auto pkt = dante::buildReqRespPacket (
            req.startCode, req.seqnum, req.opcode1, respCode,
            respPayload.empty() ? nullptr : respPayload.data(), respPayload.size());
        net::sendTo (arcSock_, pkt.data(), pkt.size(), srcIp, srcPort);
    }

    for (const auto& r : mdnsTxRenames)
        if (mdns_.isRunning())
            mdns_.updateTxChannelName (r.first, juce::String (r.second));
    if (! changedTxIndices.empty() && config_.enableConMon)
        sendConMonChannelChange (changedTxIndices);

    for (const auto& b : bundlesToAdd)
        if (mdns_.isRunning())
            mdns_.setMulticastBundle (b.bundleId, b.channels, dante::kFppMaxAdvertised, juce::String (b.ip), b.port);
    for (const int id : bundlesToRemove)
        if (mdns_.isRunning())
            mdns_.removeMulticastBundle (id);

    for (const auto& s : stopsToSend)
        sendFlowStopBestEffort (s.first, s.second.first, s.second.second);
}

void DanteTransport::handleCmcPacket (const std::uint8_t* data,
                                      std::size_t len,
                                      const juce::String& srcIp,
                                      std::uint16_t srcPort)
{
    dante::ReqRespPacket req;
    if (! dante::parseReqRespPacket (data, len, req))
        return;

    if (req.opcode1 != 0x1001)
        return;

    std::vector<std::uint8_t> payload;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        payload = dante::buildCmcDeviceAdvertisementResponse (identity_);
    }

    const auto pkt = dante::buildReqRespPacket (
        req.startCode, req.seqnum, req.opcode1, dante::kCodeOk, payload.data(), payload.size());
    net::sendTo (cmcSock_, pkt.data(), pkt.size(), srcIp, srcPort);
}

void DanteTransport::handleFlowsControlPacket (const std::uint8_t* data,
                                               std::size_t len,
                                               const juce::String& srcIp,
                                               std::uint16_t srcPort)
{
    dante::ReqRespPacket req;
    if (! dante::parseReqRespPacket (data, len, req))
        return;

    std::uint16_t respCode = dante::kFlowErrInvalidRequest;
    std::vector<std::uint8_t> respPayload;

    if (req.opcode1 == 0x0100)
    {
        dante::FlowRequest0100 freq;
        if (dante::parseFlowRequest0100 (data, len, freq))
        {
            const std::lock_guard<std::mutex> lock (stateMutex_);
            const bool validSr = (freq.sampleRate == identity_.sampleRate);
            const bool validFpp = (freq.fpp >= dante::kFppMin && freq.fpp <= dante::kFppMax);
            const int reqBytesPerSample = (freq.bitsPerSample == 16u) ? 2
                                        : (freq.bitsPerSample == 32u) ? 4
                                        : (freq.bitsPerSample == 24u) ? 3
                                        : 0;
            const bool validChCount = (! freq.txChannelIndices.empty()
                                       && freq.txChannelIndices.size() <= dante::kMaxChannelsInFlow);
            bool validChIds = true;
            for (const auto& ch : freq.txChannelIndices)
            {
                if (ch.has_value() && *ch >= txChannels_.size())
                {
                    validChIds = false;
                    break;
                }
            }

            if (! validSr)
            {
                respCode = dante::kFlowErrSampleRateMismatch;
            }
            else if (! validFpp || reqBytesPerSample == 0 || ! validChCount || ! validChIds || freq.rxPort == 0)
            {
                respCode = dante::kFlowErrInvalidRequest;
            }
            else
            {
                const std::uint32_t reqDstIpNet = bytesToIpv4Net (freq.rxIp);

                // Match inferno flows_tx::add_flow: if a unicast flow to the exact same dstIp:dstPort
                // already exists, update its channels/metadata and return the existing handle rather
                // than spawning a duplicate competing stream.
                int existingSlot = -1;
                for (int i = 0; i < kMaxFlows; ++i)
                {
                    const auto& f = txFlows_[static_cast<std::size_t> (i)];
                    if (f.active && ! f.isMulticast && f.dstIpNetOrder == reqDstIpNet && f.dstPort == freq.rxPort)
                    {
                        existingSlot = i;
                        break;
                    }
                }

                if (existingSlot >= 0)
                {
                    auto& f = txFlows_[static_cast<std::size_t> (existingSlot)];
                    if (f.fpp != freq.fpp)
                    {
                        f.nextTxTsSamples = 0;
                        ++f.scheduleGeneration;
                    }
                    f.rxHostname = freq.rxHostname;
                    f.rxFlowName = freq.rxFlowName;
                    f.fpp = freq.fpp;
                    f.bytesPerSample = reqBytesPerSample;
                    f.localChannelIndices = freq.txChannelIndices;
                    f.lastKeepaliveMs = steadyNowMs();

                    const auto handle = encodeFlowHandle (static_cast<std::uint32_t> (existingSlot), f.cookie);
                    respPayload.assign (handle.begin(), handle.end());
                    respCode = dante::kCodeOk;
                }
                else
                {
                    int slot = -1;
                    for (int i = 0; i < kMaxFlows; ++i)
                    {
                        if (! txFlows_[static_cast<std::size_t> (i)].active)
                        {
                            slot = i;
                            break;
                        }
                    }

                    if (slot < 0)
                    {
                        respCode = dante::kFlowErrTooManyTxFlows;
                    }
                    else
                    {
                        const net::SocketHandle s = net::createUdpSocket();
                        if (s != net::kInvalidSocket)
                        {
                            net::setNonBlocking (s);
                            if (net::bindUdp (s, boundIp_, 0))
                            {
                                net::setDscpTos (s, 46);
                                const std::uint16_t cookie = (flowCookieCounter_ == 0) ? (flowCookieCounter_ = 1) : flowCookieCounter_++;
                                const std::int64_t nowMs = steadyNowMs();
                                auto& f = txFlows_[static_cast<std::size_t> (slot)];
                                f = TxFlowRuntime {};
                                f.active = true;
                                f.isMulticast = false;
                                f.needsKeepalives = true;
                                f.flowId = static_cast<std::uint16_t> (slot + 1);
                                f.cookie = cookie;
                                f.rxHostname = freq.rxHostname;
                                f.rxFlowName = freq.rxFlowName;
                                f.dstIp = freq.rxIp;
                                f.dstIpNetOrder = reqDstIpNet;
                                f.dstPort = freq.rxPort;
                                f.fpp = freq.fpp;
                                f.bytesPerSample = reqBytesPerSample;
                                f.latencyNs = identity_.txLatencyNs;
                                f.localChannelIndices = freq.txChannelIndices;
                                f.sock = s;
                                f.lastKeepaliveMs = nowMs;
                                f.lastKeepalivePollMs = nowMs;
                                f.nextReadPos = txWritePos_.load (std::memory_order_acquire);
                                f.prebuffered = false;

                                const auto handle = encodeFlowHandle (static_cast<std::uint32_t> (slot), cookie);
                                respPayload.assign (handle.begin(), handle.end());
                                respCode = dante::kCodeOk;
                            }
                            else
                            {
                                net::closeSocket (s);
                            }
                        }
                    }
                }
            }
        }
    }
    else if (req.opcode1 == 0x0101)
    {
        respCode = dante::kFlowErrNotFound;
        dante::FlowHandle handle {};
        if (dante::parseFlowStop0101 (req.content, req.contentLen, handle))
        {
            std::uint32_t slot = 0;
            std::uint16_t cookie = 0;
            decodeFlowHandle (handle, slot, cookie);

            const std::lock_guard<std::mutex> lock (stateMutex_);
            if (slot < static_cast<std::uint32_t> (kMaxFlows))
            {
                auto& f = txFlows_[static_cast<std::size_t> (slot)];
                if (f.active && ! f.isMulticast && f.cookie == cookie)
                {
                    if (f.sock != net::kInvalidSocket)
                        retiredTxSockets_.push_back (f.sock);
                    f = TxFlowRuntime {};
                    respCode = dante::kCodeOk;
                }
            }
        }
    }
    else if (req.opcode1 == 0x0102)
    {
        respCode = dante::kFlowErrNotFound;
        dante::FlowHandle handle {};
        std::vector<std::optional<std::uint16_t>> indices;
        if (dante::parseFlowUpdate0102 (req.content, req.contentLen, handle, indices))
        {
            std::uint32_t slot = 0;
            std::uint16_t cookie = 0;
            decodeFlowHandle (handle, slot, cookie);

            const std::lock_guard<std::mutex> lock (stateMutex_);
            if (slot < static_cast<std::uint32_t> (kMaxFlows))
            {
                auto& f = txFlows_[static_cast<std::size_t> (slot)];
                bool validIds = (! indices.empty() && indices.size() <= dante::kMaxChannelsInFlow);
                for (const auto& ch : indices)
                    if (ch.has_value() && *ch >= txChannels_.size())
                        validIds = false;

                if (f.active && ! f.isMulticast && f.cookie == cookie && validIds)
                {
                    f.localChannelIndices = std::move (indices);
                    f.lastKeepaliveMs = steadyNowMs();
                    respCode = dante::kCodeOk;
                }
            }
        }
    }
    else
    {
        return;
    }

    const auto pkt = dante::buildReqRespPacket (
        req.startCode, req.seqnum, req.opcode1, respCode,
        respPayload.empty() ? nullptr : respPayload.data(), respPayload.size());
    net::sendTo (flowsCtrlSock_, pkt.data(), pkt.size(), srcIp, srcPort);
}

void DanteTransport::handleInfoRequestPacket (const std::uint8_t* data,
                                              std::size_t len,
                                              const juce::String& srcIp,
                                              std::uint16_t srcPort)
{
    juce::ignoreUnused (srcIp, srcPort);
    if (len < dante::kMcastHeaderSize)
        return;

    const std::uint16_t subOpcode = readBe16Raw (data + 26);

    dante::DanteDeviceIdentity idCopy;
    std::uint16_t seq = 0;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        idCopy = identity_;
        seq = conMonSeqnum_++;
    }

    switch (subOpcode)
    {
        case 0x0061:
            sendMcastConMon (dante::buildBoardInfoPacket (seq, idCopy),
                             dante::kDeviceInfoMulticastIp, dante::kDeviceInfoPort);
            break;

        case 0x00c1:
            sendMcastConMon (dante::buildProductInfoPacket (seq, idCopy),
                             dante::kDeviceInfoMulticastIp, dante::kDeviceInfoPort);
            break;

        case 0x0021:
        {
            const PtpStatus ptp = ptpClock_.getStatus();
            if (ptp.locked)
            {
                sendMcastConMon (dante::buildClockStatsPacket (seq, idCopy, ptp.freqOffsetPpb, ptp.masterClockId, true),
                                 dante::kDeviceInfoMulticastIp, dante::kDeviceInfoPort);
            }
            break;
        }

        case 0x0013:
            sendMcastConMon (dante::buildNetworkInfoPacket (seq, idCopy),
                             dante::kDeviceInfoMulticastIp, dante::kDeviceInfoPort);
            break;

        case 0x0077:
        {
            // Match inferno info_mcast_server.rs response to opcode 0x0077
            static constexpr std::array<std::uint8_t, 8> kAckOp { 0x07, 0x2a, 0x00, 0x78, 0, 0, 0, 0 };
            static constexpr std::array<std::uint8_t, 8> kAckPayload { 0, 0, 0, 3, 0, 0, 0, 0 };
            sendMcastConMon (dante::buildMcastPacket (0xffff, seq, idCopy, kAckOp,
                                                      kAckPayload.data(), kAckPayload.size()),
                             dante::kDeviceInfoMulticastIp, dante::kDeviceInfoPort);
            break;
        }

        default:
            break;
    }
}

// =============================================================================
// Subscription resolver
// =============================================================================

void DanteTransport::processPendingSubscriptions()
{
    struct DirectGroupKey
    {
        std::string ip;
        std::uint16_t port = 0;
        std::uint16_t fpp = 32;
        std::string hostname;
        bool operator== (const DirectGroupKey& o) const
        {
            return ip == o.ip && port == o.port && fpp == o.fpp;
        }
    };

    std::vector<std::pair<DirectGroupKey, std::vector<int>>> directGroups;
    std::vector<int> mdnsChannels;

    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        for (int i = 0; i < static_cast<int> (rxSubs_.size()); ++i)
        {
            const auto& s = rxSubs_[static_cast<std::size_t> (i)];
            if (! s.subscribed || ! s.pendingResolve)
                continue;

            if (s.isDirect)
            {
                DirectGroupKey key { s.directIp, s.directCtrlPort, s.directFpp, s.remoteHostname };
                auto it = std::find_if (directGroups.begin(), directGroups.end(),
                                        [&key] (const auto& pair) { return pair.first == key; });
                if (it == directGroups.end())
                    directGroups.push_back ({ key, { i } });
                else
                    it->second.push_back (i);
            }
            else
            {
                mdnsChannels.push_back (i);
            }
        }
    }

    for (const auto& g : directGroups)
    {
        resolveDirectSubscriptionGroup (g.first.ip, g.first.port, g.first.fpp, g.first.hostname, g.second);
    }

    for (const int ch : mdnsChannels)
    {
        resolveMdnsSubscription (ch);
    }
}

void DanteTransport::resolveDirectSubscriptionGroup (const std::string& remoteIp,
                                                     std::uint16_t remoteCtrlPort,
                                                     std::uint16_t fpp,
                                                     const std::string& remoteHostname,
                                                     const std::vector<int>& localChannels)
{
    if (localChannels.empty())
        return;

    // Collect target remote TX channel IDs and check if a matching unicast RX flow already exists
    std::vector<std::optional<std::uint16_t>> newTxIds;
    std::vector<std::optional<int>> newLocalChs;
    int existingSlot = -1;
    dante::FlowHandle existingHandle {};
    std::uint16_t seq = 1;
    std::string myHostname;
    std::array<std::uint8_t, 4> myIp {};
    std::uint32_t sr = 48000;

    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        seq = controlSeqnum_++;
        myHostname = identity_.friendlyHostname;
        myIp = identity_.ip;
        sr = identity_.sampleRate;

        // Try reusing an existing unicast RX flow to the same remote endpoint
        for (int slot = 0; slot < kMaxFlows; ++slot)
        {
            const auto& f = rxFlows_[static_cast<std::size_t> (slot)];
            if (f.active && ! f.isMulticast && f.ctrlIp == remoteIp && f.ctrlPort == remoteCtrlPort
                && f.fpp == fpp
                && f.txChannelIds1Based.size() + localChannels.size() <= dante::kMaxChannelsInFlow)
            {
                existingSlot = slot;
                existingHandle = f.handle;
                newTxIds = f.txChannelIds1Based;
                newLocalChs = f.localChannelIndices;
                break;
            }
        }

        for (const int lch : localChannels)
        {
            if (lch < 0 || lch >= static_cast<int> (rxSubs_.size()))
                continue;
            const auto& sub = rxSubs_[static_cast<std::size_t> (lch)];
            if (! sub.subscribed || ! sub.pendingResolve)
                continue;
            newTxIds.emplace_back (sub.directTxChannelId1Based);
            newLocalChs.emplace_back (lch);
        }
    }

    if (newTxIds.empty())
        return;

    if (existingSlot >= 0)
    {
        const auto req = dante::buildFlowUpdate0102 (seq, existingHandle, newTxIds);
        std::vector<std::uint8_t> resp;
        if (sendFlowControlRpc (remoteIp, remoteCtrlPort, req, 0x0102, resp, 500))
        {
            const std::lock_guard<std::mutex> lock (stateMutex_);
            auto& f = rxFlows_[static_cast<std::size_t> (existingSlot)];
            if (f.active)
            {
                f.txChannelIds1Based = newTxIds;
                f.localChannelIndices = newLocalChs;
                for (const int lch : localChannels)
                {
                    if (lch >= 0 && lch < static_cast<int> (rxSubs_.size()))
                    {
                        auto& sub = rxSubs_[static_cast<std::size_t> (lch)];
                        sub.pendingResolve = false;
                        sub.boundFlowSlot = existingSlot;
                        sub.status = f.hasReceivedPacket
                                         ? dante::SubscriptionStatus::ReceivingUnicast
                                         : dante::SubscriptionStatus::InProgress;
                    }
                }
                updateActiveRxChannelMaskLocked();
            }
        }
        return;
    }

    // Create a brand new unicast RX flow socket and send 0x0100
    const net::SocketHandle rxSock = net::createUdpSocket();
    if (rxSock == net::kInvalidSocket)
        return;
    net::setNonBlocking (rxSock);
    net::setRecvBufferSize (rxSock, 512 * 1024);
    std::uint16_t localRxPort = 0;
    if (! net::bindUdp (rxSock, boundIp_, 0, &localRxPort))
    {
        net::closeSocket (rxSock);
        return;
    }

    std::string flowName;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        flowName = std::to_string (rxFlowNameCounter_++) + "_" + std::to_string (identity_.processId);
    }

    const auto req = dante::buildFlowRequest0100 (
        seq, myHostname, flowName, myIp, localRxPort, sr, 24, fpp, newTxIds);

    std::vector<std::uint8_t> resp;
    if (! sendFlowControlRpc (remoteIp, remoteCtrlPort, req, 0x0100, resp, 500) || resp.size() < 6)
    {
        net::closeSocket (rxSock);
        return;
    }

    dante::FlowHandle handle {};
    std::memcpy (handle.data(), resp.data(), handle.size());

    const std::lock_guard<std::mutex> lock (stateMutex_);
    int freeSlot = -1;
    for (int i = 0; i < kMaxFlows; ++i)
    {
        if (! rxFlows_[static_cast<std::size_t> (i)].active)
        {
            freeSlot = i;
            break;
        }
    }
    if (freeSlot < 0)
    {
        net::closeSocket (rxSock);
        return;
    }

    auto& f = rxFlows_[static_cast<std::size_t> (freeSlot)];
    f = RxFlowRuntime {};
    f.active = true;
    f.isMulticast = false;
    f.sendKeepalives = true;
    f.flowId = static_cast<std::uint16_t> (freeSlot + 1);
    f.handle = handle;
    f.ctrlIp = remoteIp;
    f.ctrlIpNetOrder = net::parseIpv4NetOrder (juce::String (remoteIp));
    f.ctrlPort = remoteCtrlPort;
    f.remoteHostname = remoteHostname;
    f.rxFlowName = flowName;
    f.localPort = localRxPort;
    f.fpp = fpp;
    f.latencySamples = rxLatencySamples_;
    f.txChannelIds1Based = newTxIds;
    f.localChannelIndices = newLocalChs;
    f.sock = rxSock;
    f.lastPacketTimeMs = steadyNowMs();

    for (const auto& lchOpt : newLocalChs)
    {
        if (lchOpt.has_value() && *lchOpt >= 0 && *lchOpt < static_cast<int> (rxSubs_.size()))
        {
            auto& sub = rxSubs_[static_cast<std::size_t> (*lchOpt)];
            sub.pendingResolve = false;
            sub.boundFlowSlot = freeSlot;
            sub.status = dante::SubscriptionStatus::InProgress;
        }
    }
    updateActiveRxChannelMaskLocked();
}

void DanteTransport::resolveMdnsSubscription (int localCh)
{
    if (! mdns_.isRunning())
        return;

    std::string remoteHost;
    std::string remoteCh;
    {
        const std::lock_guard<std::mutex> lock (stateMutex_);
        if (localCh < 0 || localCh >= static_cast<int> (rxSubs_.size()))
            return;
        const auto& s = rxSubs_[static_cast<std::size_t> (localCh)];
        if (! s.subscribed || ! s.pendingResolve || s.isDirect)
            return;
        remoteHost = s.remoteHostname;
        remoteCh = s.remoteChannelName;
    }

    const auto adv = mdns_.queryChannel (juce::String (remoteHost), juce::String (remoteCh), 400);
    if (! adv.has_value())
        return;

    if (adv->hasMulticast)
    {
        const juce::String bundleName = "bundle" + juce::String (adv->bundleId) + "." + juce::String (remoteHost);
        const auto bundle = mdns_.queryBundle (bundleName, 400);
        if (! bundle.has_value())
            return;

        const net::SocketHandle rxSock = net::createUdpSocket();
        if (rxSock == net::kInvalidSocket)
            return;

        net::setReuseAddrPort (rxSock);
        net::setNonBlocking (rxSock);
        net::setRecvBufferSize (rxSock, 512 * 1024);
        if (! net::bindUdp (rxSock, boundIp_, bundle->mediaPort)
            || ! net::joinMulticastGroup (rxSock, bundle->mediaIp, boundIp_))
        {
            net::closeSocket (rxSock);
            return;
        }

        const std::lock_guard<std::mutex> lock (stateMutex_);
        int freeSlot = -1;
        for (int i = 0; i < kMaxFlows; ++i)
        {
            if (! rxFlows_[static_cast<std::size_t> (i)].active)
            {
                freeSlot = i;
                break;
            }
        }
        if (freeSlot < 0)
        {
            net::leaveMulticastGroup (rxSock, bundle->mediaIp, boundIp_);
            net::closeSocket (rxSock);
            return;
        }

        auto& f = rxFlows_[static_cast<std::size_t> (freeSlot)];
        f = RxFlowRuntime {};
        f.active = true;
        f.isMulticast = true;
        f.sendKeepalives = false;
        f.flowId = static_cast<std::uint16_t> (freeSlot + 1);
        f.remoteHostname = remoteHost;
        f.mcastIp = bundle->mediaIp.toStdString();
        f.localPort = bundle->mediaPort;
        f.fpp = bundle->fpp;
        f.latencySamples = rxLatencySamples_;
        f.localChannelIndices.assign (static_cast<std::size_t> (std::max (1, bundle->channelsPerFlow)), std::nullopt);
        const int chInBundle = std::clamp (adv->channelInBundle, 0, static_cast<int> (f.localChannelIndices.size()) - 1);
        f.localChannelIndices[static_cast<std::size_t> (chInBundle)] = localCh;
        f.sock = rxSock;
        f.lastPacketTimeMs = steadyNowMs();

        auto& sub = rxSubs_[static_cast<std::size_t> (localCh)];
        sub.pendingResolve = false;
        sub.boundFlowSlot = freeSlot;
        sub.status = dante::SubscriptionStatus::InProgress;
        updateActiveRxChannelMaskLocked();
        return;
    }

    // Unicast via mDNS-discovered port
    const std::uint16_t fpp = std::clamp<std::uint16_t> (
        std::min<std::uint16_t> (adv->fppMax, dante::kFppMaxAdvertised),
        dante::kFppMin,
        dante::kFppMax);
    resolveDirectSubscriptionGroup (adv->ip.toStdString(), adv->port, fpp, remoteHost, { localCh });
}

// =============================================================================
// RX Media Thread
// =============================================================================

void DanteTransport::rxMediaThreadLoop()
{
    net::setRealtimeAudioThreadPriority();

    std::array<std::uint8_t, kUdpMaxBuf> pktBuf {};
    std::vector<float> interleaved;
    std::vector<float> monoScratch;
    interleaved.reserve (dante::kFppMax * kMaxChannels);
    monoScratch.reserve (dante::kFppMax);

    while (! stopRequested_.load (std::memory_order_acquire))
    {
        net::SocketHandle socks[kMaxFlows] {};
        int slotMap[kMaxFlows] {};
        std::size_t count = 0;
        std::vector<std::pair<net::SocketHandle, std::string>> toClose;

        {
            const std::lock_guard<std::mutex> lock (stateMutex_);
            if (! retiredRxSockets_.empty())
            {
                toClose.swap (retiredRxSockets_);
            }
            for (int slot = 0; slot < kMaxFlows; ++slot)
            {
                const auto& f = rxFlows_[static_cast<std::size_t> (slot)];
                if (f.active && f.sock != net::kInvalidSocket)
                {
                    socks[count] = f.sock;
                    slotMap[count] = slot;
                    ++count;
                }
            }
        }

        for (const auto& entry : toClose)
        {
            if (! entry.second.empty())
                net::leaveMulticastGroup (entry.first, juce::String (entry.second), boundIp_);
            net::closeSocket (entry.first);
        }

        if (count == 0)
        {
            std::this_thread::sleep_for (std::chrono::milliseconds (5));
            continue;
        }

        bool readable[kMaxFlows] {};
        net::waitReadableMulti (socks, count, readable, 10);

        const std::int64_t nowMs = steadyNowMs();

        for (std::size_t i = 0; i < count; ++i)
        {
            const int slot = slotMap[i];
            if (readable[i])
            {
                for (int iter = 0; iter < 64; ++iter)
                {
                    juce::String srcIp;
                    std::uint16_t srcPort = 0;
                    const std::ptrdiff_t n = net::recvFrom (socks[i], pktBuf.data(), pktBuf.size(), &srcIp, &srcPort);
                    if (n <= 0)
                        break;

                    std::array<int, kMaxChannels> localChIds;
                    localChIds.fill (-1);
                    int numFlowCh = 0;
                    std::uint16_t expectedFpp = 0;
                    bool isMcast = false;
                    {
                        const std::lock_guard<std::mutex> lock (stateMutex_);
                        auto& f = rxFlows_[static_cast<std::size_t> (slot)];
                        if (! f.active || f.sock != socks[i])
                            break;
                        numFlowCh = std::min<int> (static_cast<int> (f.localChannelIndices.size()), kMaxChannels);
                        for (int c = 0; c < numFlowCh; ++c)
                        {
                            if (f.localChannelIndices[static_cast<std::size_t> (c)].has_value())
                                localChIds[static_cast<std::size_t> (c)] = *f.localChannelIndices[static_cast<std::size_t> (c)];
                        }
                        expectedFpp = f.fpp;
                        isMcast = f.isMulticast;
                        f.lastPacketTimeMs = nowMs;
                        f.lastSrcIpNetOrder = net::parseIpv4NetOrder (srcIp);
                        f.lastSrcPort = srcPort;
                        if (! f.hasReceivedPacket)
                        {
                            f.hasReceivedPacket = true;
                            for (const auto& lchOpt : f.localChannelIndices)
                            {
                                if (lchOpt.has_value() && *lchOpt >= 0 && *lchOpt < static_cast<int> (rxSubs_.size()))
                                {
                                    rxSubs_[static_cast<std::size_t> (*lchOpt)].status =
                                        isMcast ? dante::SubscriptionStatus::ReceivingMulticast
                                                : dante::SubscriptionStatus::ReceivingUnicast;
                                }
                            }
                        }
                    }

                    if (numFlowCh <= 0 || numFlowCh > kMaxChannels)
                        continue;

                    std::uint64_t pktTs = 0;
                    if (! dante::decodeDanteAudioPacket (pktBuf.data(),
                                                         static_cast<std::size_t> (n),
                                                         static_cast<std::uint32_t> (sampleRate_),
                                                         kAudioBytesPerSample,
                                                         numFlowCh,
                                                         pktTs,
                                                         interleaved))
                    {
                        continue;
                    }

                    const int numFrames = static_cast<int> (interleaved.size() / static_cast<std::size_t> (numFlowCh));
                    if (numFrames <= 0 || (expectedFpp > 0 && numFrames != static_cast<int> (expectedFpp)))
                        continue;

                    rxPacketsReceived_.fetch_add (1, std::memory_order_relaxed);
                    monoScratch.resize (static_cast<std::size_t> (numFrames));
                    const std::size_t maxFill = static_cast<std::size_t> (rxLatencySamples_) * 4u
                                                + static_cast<std::size_t> (sampleRate_ / 20);

                    for (int c = 0; c < numFlowCh; ++c)
                    {
                        const int lch = localChIds[static_cast<std::size_t> (c)];
                        if (lch < 0 || lch >= kMaxChannels)
                            continue;

                        float peak = 0.0f;
                        for (int frame = 0; frame < numFrames; ++frame)
                        {
                            const float s = interleaved[static_cast<std::size_t> (frame) * static_cast<std::size_t> (numFlowCh)
                                                        + static_cast<std::size_t> (c)];
                            monoScratch[static_cast<std::size_t> (frame)] = s;
                            const float a = std::fabs (s);
                            if (a > peak)
                                peak = a;
                        }

                        if (peak > 0.0f)
                            updateAtomicMax (rxPeaks_[static_cast<std::size_t> (lch)], peak);

                        auto& ring = (*rxChannelRings_)[static_cast<std::size_t> (lch)];
                        if (ring.availableToRead() > maxFill
                            || ring.availableToWrite() < static_cast<std::size_t> (numFrames))
                        {
                            rxOverruns_.fetch_add (1, std::memory_order_relaxed);
                            continue;
                        }
                        ring.write (monoScratch.data(), static_cast<std::size_t> (numFrames));
                    }
                }
            }

            // Periodic [0x13, 0x37] keepalive for unicast RX flows
            bool sendKa = false;
            std::uint32_t dstIpNet = 0;
            std::uint16_t dstPort = 0;
            {
                const std::lock_guard<std::mutex> lock (stateMutex_);
                auto& f = rxFlows_[static_cast<std::size_t> (slot)];
                if (f.active && f.sendKeepalives && f.sock == socks[i]
                    && f.lastSrcIpNetOrder != 0 && f.lastSrcPort != 0
                    && (nowMs - f.lastKeepaliveSentMs) >= kKeepaliveIntervalMs)
                {
                    sendKa = true;
                    dstIpNet = f.lastSrcIpNetOrder;
                    dstPort = f.lastSrcPort;
                    f.lastKeepaliveSentMs = nowMs;
                }
            }
            if (sendKa)
            {
                net::sendToRaw (socks[i],
                                dante::kKeepaliveBytes.data(),
                                dante::kKeepaliveBytes.size(),
                                dstIpNet,
                                dstPort);
            }
        }
    }
}

// =============================================================================
// TX Media Thread
// =============================================================================

void DanteTransport::txMediaThreadLoop()
{
    net::HighResTimerGuard timerGuard;
    net::setRealtimeAudioThreadPriority();

    std::vector<float> interleaved;
    std::vector<std::uint8_t> pktBuf;
    interleaved.reserve (dante::kFppMax * kMaxChannels);
    pktBuf.reserve (dante::kAudioHeaderSize + dante::kFppMax * kMaxChannels * 4);
    std::array<std::uint8_t, 64> kaBuf {};

    const auto srU32 = static_cast<std::uint32_t> (sampleRate_);
    const std::int64_t offsetSamples = (dante::kTxClockOffsetNs * static_cast<std::int64_t> (sampleRate_))
                                       / 1'000'000'000LL;

    while (! stopRequested_.load (std::memory_order_acquire))
    {
        std::vector<net::SocketHandle> toClose;
        {
            const std::lock_guard<std::mutex> lock (stateMutex_);
            if (! retiredTxSockets_.empty())
                toClose.swap (retiredTxSockets_);
        }
        for (const auto s : toClose)
            net::closeSocket (s);

        const std::int64_t nowMs = steadyNowMs();
        std::int64_t minWaitNs = 5'000'000; // 5 ms max idle sleep
        bool anyActive = false;

        for (int slot = 0; slot < kMaxFlows; ++slot)
        {
            net::SocketHandle sock = net::kInvalidSocket;
            std::uint32_t dstIpNet = 0;
            std::uint16_t dstPort = 0;
            std::uint16_t fpp = 0;
            int bps = kAudioBytesPerSample;
            bool needsKa = false;
            bool pollKa = false;
            std::int64_t lastKaMs = 0;
            std::uint64_t readPos = 0;
            std::uint64_t nextTxTs = 0;
            bool prebuffered = false;
            bool hasSentAudio = false;
            std::uint32_t scheduleGen = 0;
            std::vector<std::optional<std::uint16_t>> chIndices;

            {
                const std::lock_guard<std::mutex> lock (stateMutex_);
                const auto& f = txFlows_[static_cast<std::size_t> (slot)];
                if (! f.active || f.sock == net::kInvalidSocket)
                    continue;

                anyActive = true;
                sock = f.sock;
                dstIpNet = f.dstIpNetOrder;
                dstPort = f.dstPort;
                fpp = f.fpp;
                bps = (f.bytesPerSample == 2 || f.bytesPerSample == 4) ? f.bytesPerSample : 3;
                needsKa = f.needsKeepalives;
                lastKaMs = f.lastKeepaliveMs;
                pollKa = needsKa && ((nowMs - f.lastKeepalivePollMs) >= kKeepalivePollIntervalMs);
                readPos = f.nextReadPos;
                nextTxTs = f.nextTxTsSamples;
                prebuffered = f.prebuffered;
                hasSentAudio = f.hasSentAudio;
                scheduleGen = f.scheduleGeneration;
                chIndices = f.localChannelIndices;
            }

            // Poll incoming keepalives outside stateMutex_ (sockets are only closed by this thread)
            bool kaReceived = false;
            if (pollKa)
            {
                while (net::recvFrom (sock, kaBuf.data(), kaBuf.size()) > 0)
                    kaReceived = true;
                if (kaReceived)
                    lastKaMs = nowMs;
            }

            if (needsKa && (nowMs - lastKaMs) > kTxFlowTimeoutMs)
            {
                const std::lock_guard<std::mutex> lock (stateMutex_);
                auto& f = txFlows_[static_cast<std::size_t> (slot)];
                if (f.active && f.sock == sock)
                {
                    // Re-check in case a 0x0100/0x0102 refreshed keepalive concurrently
                    if ((nowMs - f.lastKeepaliveMs) > kTxFlowTimeoutMs)
                    {
                        retiredTxSockets_.push_back (f.sock);
                        f = TxFlowRuntime {};
                        continue;
                    }
                }
            }

            if (fpp == 0 || chIndices.empty())
                continue;

            std::uint64_t nowSamples = ptpClock_.nowInSampleRate (srU32);
            const std::int64_t maxLagSamples = std::max<std::int64_t> (
                static_cast<std::int64_t> (txLatencySamples_),
                static_cast<std::int64_t> (fpp) * 8);
            const std::int64_t maxFutureSamples = static_cast<std::int64_t> (sampleRate_ / 4);

            // Match inferno flows_tx::bootstrap_next_ts: align packet schedule to fpp boundary
            // and re-anchor immediately if severely stalled or if PTP stepped.
            bool stateDirty = pollKa;
            const std::int64_t initialLag = static_cast<std::int64_t> (nowSamples - nextTxTs);
            if (nextTxTs == 0 || initialLag > maxLagSamples || initialLag < -maxFutureSamples)
            {
                const std::uint64_t rem = nowSamples % static_cast<std::uint64_t> (fpp);
                nextTxTs = (rem == 0) ? nowSamples : (nowSamples + (static_cast<std::uint64_t> (fpp) - rem));
                stateDirty = true;
            }

            const int numFlowCh = static_cast<int> (chIndices.size());
            const int numTxCh = txChannelCount_.load (std::memory_order_relaxed);

            int sentThisTick = 0;
            while (static_cast<std::int64_t> (nowSamples - nextTxTs) >= 0 && sentThisTick < 8)
            {
                const std::uint64_t writePos = txWritePos_.load (std::memory_order_acquire);
                // Read the block size AFTER acquiring the matching write position (pushTxInterleaved
                // publishes it before its release store), so the prebuffer reflects the observed write.
                const std::uint64_t producerBlock = static_cast<std::uint64_t> (
                    std::min<std::uint32_t> (txLastBlockFrames_.load (std::memory_order_relaxed), 4096u));
                // Prebuffer at least max(8 ms, 8*fpp, producerBlock + jitter margin) so audio-callback
                // bursts and OS scheduling jitter (macOS CI, loaded systems) never underrun. The jitter
                // margin is at least 10 ms worth of samples (or 4*fpp, whichever is larger).
                const std::uint64_t jitterMargin = std::max<std::uint64_t> (
                    static_cast<std::uint64_t> (fpp) * 4u,
                    static_cast<std::uint64_t> (sampleRate_ / 100));
                const std::uint64_t minPrebuf = std::max<std::uint64_t> ({
                    static_cast<std::uint64_t> (fpp) * 8u,
                    static_cast<std::uint64_t> (sampleRate_ / 125),
                    producerBlock + jitterMargin
                });
                const std::uint64_t maxRingLag = std::max<std::uint64_t> (minPrebuf * 4u, 2048u);

                if (writePos < readPos)
                {
                    readPos = writePos;
                    prebuffered = false;
                }

                const std::uint64_t avail = writePos - readPos;
                if (! prebuffered)
                {
                    if (avail >= minPrebuf)
                    {
                        if (avail > maxRingLag)
                            readPos = writePos - minPrebuf;
                        prebuffered = true;
                    }
                }
                else if (avail > maxRingLag)
                {
                    readPos = writePos - minPrebuf;
                }

                const bool haveFrames = prebuffered && (writePos >= readPos + fpp);
                interleaved.assign (static_cast<std::size_t> (fpp) * static_cast<std::size_t> (numFlowCh), 0.0f);

                if (haveFrames)
                {
                    for (std::uint16_t frame = 0; frame < fpp; ++frame)
                    {
                        const std::size_t ringSlot = static_cast<std::size_t> (
                            (readPos + frame) & (kRingCapacity - 1));
                        for (int c = 0; c < numFlowCh; ++c)
                        {
                            const auto localCh = chIndices[static_cast<std::size_t> (c)];
                            if (localCh.has_value() && *localCh < static_cast<std::uint16_t> (numTxCh))
                            {
                                interleaved[static_cast<std::size_t> (frame) * static_cast<std::size_t> (numFlowCh)
                                            + static_cast<std::size_t> (c)] = (*txRing_)[*localCh][ringSlot];
                            }
                        }
                    }

                    // Re-verify producer didn't overwrite while reading
                    const std::uint64_t writePosAfter = txWritePos_.load (std::memory_order_acquire);
                    if (writePosAfter - readPos > (kRingCapacity - fpp))
                    {
                        std::fill (interleaved.begin(), interleaved.end(), 0.0f);
                        readPos = writePosAfter;
                        prebuffered = false;
                    }
                    else
                    {
                        readPos += fpp;
                        hasSentAudio = true;
                    }
                }
                else if (prebuffered)
                {
                    // Re-enter prebuffer mode after an underrun so we don't oscillate on the 0-sample edge
                    prebuffered = false;
                    if (hasSentAudio)
                        txUnderruns_.fetch_add (1, std::memory_order_relaxed);
                }

                const std::uint64_t pktTs = static_cast<std::uint64_t> (
                    static_cast<std::int64_t> (nextTxTs) + offsetSamples);

                dante::encodeDanteAudioPacket (pktTs,
                                               srU32,
                                               bps,
                                               numFlowCh,
                                               static_cast<int> (fpp),
                                               interleaved.data(),
                                               pktBuf);

                if (! pktBuf.empty())
                {
                    net::sendToRaw (sock, pktBuf.data(), pktBuf.size(), dstIpNet, dstPort);
                    txPacketsSent_.fetch_add (1, std::memory_order_relaxed);
                }

                nextTxTs += fpp;
                stateDirty = true;
                ++sentThisTick;
                nowSamples = ptpClock_.nowInSampleRate (srU32);
            }

            const std::int64_t waitToNextNs = ptpClock_.systemNsUntilSample (nextTxTs, srU32);
            if (waitToNextNs < minWaitNs)
                minWaitNs = waitToNextNs;

            if (stateDirty)
            {
                const std::lock_guard<std::mutex> lock (stateMutex_);
                auto& f = txFlows_[static_cast<std::size_t> (slot)];
                if (f.active && f.sock == sock)
                {
                    // Read progress is still valid even if the flow configuration changed mid-flight.
                    f.nextReadPos = readPos;
                    f.prebuffered = prebuffered;
                    f.hasSentAudio = hasSentAudio;
                    // Do not overwrite a schedule reset (nextTxTsSamples = 0, new FPP alignment) made
                    // by an accepted 0x0100 update while this iteration was in flight.
                    if (f.scheduleGeneration == scheduleGen)
                        f.nextTxTsSamples = nextTxTs;
                    if (pollKa)
                    {
                        f.lastKeepalivePollMs = nowMs;
                        if (kaReceived)
                            f.lastKeepaliveMs = nowMs;
                    }
                }
            }
        }

        if (! anyActive)
        {
            std::this_thread::sleep_for (std::chrono::milliseconds (5));
            continue;
        }

        if (minWaitNs > 0)
        {
            const std::int64_t sleepNs = std::min<std::int64_t> (minWaitNs, 5'000'000);
            net::sleepPreciseUntil (std::chrono::steady_clock::now() + std::chrono::nanoseconds (sleepNs));
        }
    }
}

} // namespace eeq::audio
