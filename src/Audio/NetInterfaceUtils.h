#pragma once

#include "Core/JuceModules.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace eeq::audio::net
{

#if defined (_WIN32)
using SocketHandle = std::uintptr_t;
inline constexpr SocketHandle kInvalidSocket = ~static_cast<std::uintptr_t> (0);
#else
using SocketHandle = int;
inline constexpr SocketHandle kInvalidSocket = -1;
#endif

struct NetworkInterfaceInfo
{
    juce::String name;
    juce::String displayName;
    juce::String ipv4;
    juce::String netmask;
    juce::String gateway;
    std::array<std::uint8_t, 6> mac {};
    std::uint16_t linkSpeedMbps = 1000;
    bool isLoopback = false;
    bool isUp = false;
};

// -----------------------------------------------------------------------------
// Network interface discovery
// -----------------------------------------------------------------------------
std::vector<NetworkInterfaceInfo> enumerateIpv4Interfaces();
std::optional<NetworkInterfaceInfo> findInterfaceByIp (const juce::String& ip);
std::optional<NetworkInterfaceInfo> pickDefaultNonLoopbackInterface();

// -----------------------------------------------------------------------------
// Cross-platform UDP socket helpers
// -----------------------------------------------------------------------------
bool ensureSocketsInitialized() noexcept;
SocketHandle createUdpSocket() noexcept;
void closeSocket (SocketHandle s) noexcept;
int lastSocketError() noexcept;

std::uint32_t parseIpv4HostOrder (const juce::String& ip, bool* ok = nullptr) noexcept;
std::uint32_t parseIpv4NetOrder (const juce::String& ip, bool* ok = nullptr) noexcept;
juce::String formatIpv4NetOrder (std::uint32_t addrNetOrder);
bool isMulticastIpv4HostOrder (std::uint32_t addrHostOrder) noexcept;
bool isMulticastIpv4Text (const juce::String& ip) noexcept;

bool setNonBlocking (SocketHandle s) noexcept;
bool setReuseAddrPort (SocketHandle s) noexcept;
bool setMulticastTtlLoopIf (SocketHandle s, int ttl, bool loop, const juce::String& ifaceIp) noexcept;
bool joinMulticastGroup (SocketHandle s, const juce::String& groupIp, const juce::String& ifaceIp) noexcept;
bool leaveMulticastGroup (SocketHandle s, const juce::String& groupIp, const juce::String& ifaceIp) noexcept;
bool setDscpTos (SocketHandle s, int dscp) noexcept;
bool setRecvBufferSize (SocketHandle s, int bytes) noexcept;

bool bindUdp (SocketHandle s, const juce::String& bindIp, std::uint16_t port, std::uint16_t* boundPortOut = nullptr) noexcept;

int sendTo (SocketHandle s, const void* data, std::size_t len, const juce::String& dstIp, std::uint16_t dstPort) noexcept;
int sendToRaw (SocketHandle s, const void* data, std::size_t len, std::uint32_t dstIpNetOrder, std::uint16_t dstPortHostOrder) noexcept;

std::ptrdiff_t recvFrom (SocketHandle s, void* buffer, std::size_t maxLen, juce::String* srcIpOut = nullptr, std::uint16_t* srcPortOut = nullptr) noexcept;

bool waitReadable (SocketHandle s, int timeoutMs) noexcept;
std::size_t waitReadableMulti (const SocketHandle* sockets, std::size_t count, bool* readableOut, int timeoutMs) noexcept;

// -----------------------------------------------------------------------------
// Precision timing & realtime thread helpers
// -----------------------------------------------------------------------------
class HighResTimerGuard
{
public:
    HighResTimerGuard() noexcept;
    ~HighResTimerGuard() noexcept;

    HighResTimerGuard (const HighResTimerGuard&) = delete;
    HighResTimerGuard& operator= (const HighResTimerGuard&) = delete;
    HighResTimerGuard (HighResTimerGuard&&) = delete;
    HighResTimerGuard& operator= (HighResTimerGuard&&) = delete;

private:
    bool active_ = false;
};

void sleepPreciseUntil (std::chrono::steady_clock::time_point target) noexcept;
void setRealtimeAudioThreadPriority() noexcept;

} // namespace eeq::audio::net
