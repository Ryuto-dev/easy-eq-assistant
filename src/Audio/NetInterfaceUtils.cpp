// Windows では winsock2.h / ws2tcpip.h / iphlpapi.h / mmsystem.h を
// Core/JuceModules.h より先頭で include する（windows.h との衝突回避）。
#if defined (_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
 #include <iphlpapi.h>
 #include <mmsystem.h>
 #if defined (_MSC_VER)
  #pragma comment (lib, "ws2_32.lib")
  #pragma comment (lib, "iphlpapi.lib")
  #pragma comment (lib, "winmm.lib")
 #endif
#else
 #include <arpa/inet.h>
 #include <cerrno>
 #include <fcntl.h>
 #include <ifaddrs.h>
 #include <net/if.h>
 #include <netinet/in.h>
 #include <poll.h>
 #include <sys/socket.h>
 #include <sys/types.h>
 #include <unistd.h>
 #if defined (__APPLE__)
  #include <net/if_dl.h>
  #include <pthread.h>
  #include <pthread/qos.h>
 #elif defined (__linux__)
  #include <netpacket/packet.h>
  #include <pthread.h>
 #endif
#endif

#include "NetInterfaceUtils.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <thread>

namespace eeq::audio::net
{

namespace
{

#if defined (_WIN32)
static_assert (sizeof (SocketHandle) == sizeof (SOCKET), "SocketHandle must match SOCKET size");
static_assert (kInvalidSocket == static_cast<SocketHandle> (INVALID_SOCKET), "kInvalidSocket must match INVALID_SOCKET");

constexpr SOCKET toNativeSocket (SocketHandle s) noexcept
{
    return static_cast<SOCKET> (s);
}

constexpr SocketHandle fromNativeSocket (SOCKET s) noexcept
{
    return static_cast<SocketHandle> (s);
}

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

    WsaSession (const WsaSession&) = delete;
    WsaSession& operator= (const WsaSession&) = delete;

    bool ok = false;
};

int setSockOptRaw (SocketHandle s, int level, int optName, const void* value, int len) noexcept
{
    return ::setsockopt (toNativeSocket (s), level, optName, reinterpret_cast<const char*> (value), len);
}

std::uint32_t prefixLengthToNetmaskNetOrder (ULONG prefixLength) noexcept
{
    if (prefixLength == 0)
        return 0u;
    if (prefixLength >= 32)
        return 0xFFFFFFFFu;
    const std::uint32_t hostMask = (0xFFFFFFFFu << (32u - static_cast<std::uint32_t> (prefixLength)));
    return htonl (hostMask);
}

 #ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
  #define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
 #endif

struct WaitableTimerHolder
{
    HANDLE handle = nullptr;

    WaitableTimerHolder() noexcept
    {
        handle = ::CreateWaitableTimerExW (nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (handle == nullptr)
            handle = ::CreateWaitableTimerW (nullptr, FALSE, nullptr);
    }

    ~WaitableTimerHolder() noexcept
    {
        if (handle != nullptr)
            ::CloseHandle (handle);
    }

    WaitableTimerHolder (const WaitableTimerHolder&) = delete;
    WaitableTimerHolder& operator= (const WaitableTimerHolder&) = delete;
};

#else
constexpr int toNativeSocket (SocketHandle s) noexcept
{
    return s;
}

constexpr SocketHandle fromNativeSocket (int s) noexcept
{
    return s;
}

int setSockOptRaw (SocketHandle s, int level, int optName, const void* value, int len) noexcept
{
    return ::setsockopt (toNativeSocket (s), level, optName, value, static_cast<socklen_t> (len));
}
#endif

bool parseIpv4InAddr (const juce::String& ip, in_addr& out) noexcept
{
    const auto trimmed = ip.trim();
    if (trimmed.isEmpty())
        return false;

    in_addr parsed {};
#if defined (_WIN32)
    if (::InetPtonA (AF_INET, trimmed.toRawUTF8(), &parsed) != 1)
        return false;
#else
    if (::inet_pton (AF_INET, trimmed.toRawUTF8(), &parsed) != 1)
        return false;
#endif
    out = parsed;
    return true;
}

juce::String formatInAddr (const in_addr& addr)
{
    char buf[INET_ADDRSTRLEN] {};
#if defined (_WIN32)
    if (::InetNtopA (AF_INET, &addr, buf, sizeof (buf)) == nullptr)
        return {};
#else
    if (::inet_ntop (AF_INET, &addr, buf, sizeof (buf)) == nullptr)
        return {};
#endif
    return juce::String (buf);
}

bool isApipaIpv4 (const juce::String& ip) noexcept
{
    return ip.startsWith ("169.254.");
}

} // namespace

// -----------------------------------------------------------------------------
// Network interface discovery
// -----------------------------------------------------------------------------
std::vector<NetworkInterfaceInfo> enumerateIpv4Interfaces()
{
    std::vector<NetworkInterfaceInfo> result;

#if defined (_WIN32)
    ensureSocketsInitialized();

    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS;
    ULONG bufSize = 16384;
    std::vector<std::uint8_t> buffer;
    ULONG ret = ERROR_BUFFER_OVERFLOW;

    for (int attempt = 0; attempt < 4 && ret == ERROR_BUFFER_OVERFLOW; ++attempt)
    {
        buffer.resize (bufSize);
        auto* addresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES> (buffer.data());
        ret = ::GetAdaptersAddresses (AF_INET, flags, nullptr, addresses, &bufSize);
    }

    if (ret != NO_ERROR || buffer.empty())
        return result;

    for (auto* adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES> (buffer.data());
         adapter != nullptr;
         adapter = adapter->Next)
    {
        const bool isLoopback = (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK);
        const bool isUp = (adapter->OperStatus == IfOperStatusUp);

        std::array<std::uint8_t, 6> mac {};
        if (adapter->PhysicalAddressLength >= 6)
            std::memcpy (mac.data(), adapter->PhysicalAddress, 6);

        std::uint16_t speedMbps = 1000;
        if (adapter->TransmitLinkSpeed > 0 && adapter->TransmitLinkSpeed != ~0ULL)
        {
            const auto mbps = adapter->TransmitLinkSpeed / 1'000'000ULL;
            speedMbps = static_cast<std::uint16_t> (std::clamp<std::uint64_t> (mbps, 1ULL, 65535ULL));
        }

        juce::String gateway;
        for (auto* gw = adapter->FirstGatewayAddress; gw != nullptr; gw = gw->Next)
        {
            if (gw->Address.lpSockaddr != nullptr && gw->Address.lpSockaddr->sa_family == AF_INET)
            {
                const auto* sin = reinterpret_cast<const sockaddr_in*> (gw->Address.lpSockaddr);
                gateway = formatInAddr (sin->sin_addr);
                break;
            }
        }

        const juce::String name (adapter->AdapterName != nullptr ? adapter->AdapterName : "");
        const juce::String displayName (adapter->FriendlyName != nullptr ? adapter->FriendlyName : L"");

        for (auto* ua = adapter->FirstUnicastAddress; ua != nullptr; ua = ua->Next)
        {
            if (ua->Address.lpSockaddr == nullptr || ua->Address.lpSockaddr->sa_family != AF_INET)
                continue;

            const auto* sin = reinterpret_cast<const sockaddr_in*> (ua->Address.lpSockaddr);
            NetworkInterfaceInfo info;
            info.name = name;
            info.displayName = displayName.isNotEmpty() ? displayName : name;
            info.ipv4 = formatInAddr (sin->sin_addr);

            in_addr maskAddr {};
            maskAddr.s_addr = prefixLengthToNetmaskNetOrder (ua->OnLinkPrefixLength);
            info.netmask = formatInAddr (maskAddr);

            info.gateway = gateway;
            info.mac = mac;
            info.linkSpeedMbps = speedMbps;
            info.isLoopback = isLoopback;
            info.isUp = isUp;

            if (info.ipv4.isNotEmpty())
                result.push_back (std::move (info));
        }
    }
#else
    struct ifaddrs* ifaddr = nullptr;
    if (::getifaddrs (&ifaddr) != 0 || ifaddr == nullptr)
        return result;

    std::map<std::string, std::array<std::uint8_t, 6>> macByName;
    for (auto* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next)
    {
        if (ifa->ifa_name == nullptr || ifa->ifa_addr == nullptr)
            continue;

 #if defined (__APPLE__)
        if (ifa->ifa_addr->sa_family == AF_LINK)
        {
            const auto* sdl = reinterpret_cast<const sockaddr_dl*> (ifa->ifa_addr);
            if (sdl->sdl_alen >= 6)
            {
                std::array<std::uint8_t, 6> mac {};
                std::memcpy (mac.data(), LLADDR (sdl), 6);
                macByName[ifa->ifa_name] = mac;
            }
        }
 #elif defined (__linux__)
        if (ifa->ifa_addr->sa_family == AF_PACKET)
        {
            const auto* sll = reinterpret_cast<const sockaddr_ll*> (ifa->ifa_addr);
            if (sll->sll_halen >= 6)
            {
                std::array<std::uint8_t, 6> mac {};
                std::memcpy (mac.data(), sll->sll_addr, 6);
                macByName[ifa->ifa_name] = mac;
            }
        }
 #endif
    }

    for (auto* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next)
    {
        if (ifa->ifa_name == nullptr || ifa->ifa_addr == nullptr || ifa->ifa_addr->sa_family != AF_INET)
            continue;

        const auto* sin = reinterpret_cast<const sockaddr_in*> (ifa->ifa_addr);
        NetworkInterfaceInfo info;
        info.name = juce::String (ifa->ifa_name);
        info.displayName = info.name;
        info.ipv4 = formatInAddr (sin->sin_addr);

        if (ifa->ifa_netmask != nullptr && ifa->ifa_netmask->sa_family == AF_INET)
        {
            const auto* maskSin = reinterpret_cast<const sockaddr_in*> (ifa->ifa_netmask);
            info.netmask = formatInAddr (maskSin->sin_addr);
        }

        if (const auto it = macByName.find (ifa->ifa_name); it != macByName.end())
            info.mac = it->second;

        info.linkSpeedMbps = 1000;
        info.isUp = (ifa->ifa_flags & IFF_UP) != 0;
        info.isLoopback = (ifa->ifa_flags & IFF_LOOPBACK) != 0;

        if (info.ipv4.isNotEmpty())
            result.push_back (std::move (info));
    }

    ::freeifaddrs (ifaddr);
#endif

    return result;
}

std::optional<NetworkInterfaceInfo> findInterfaceByIp (const juce::String& ip)
{
    const auto trimmed = ip.trim();
    if (trimmed.isEmpty())
        return std::nullopt;

    const auto interfaces = enumerateIpv4Interfaces();
    for (const auto& info : interfaces)
    {
        if (info.ipv4 == trimmed)
            return info;
    }

    return std::nullopt;
}

std::optional<NetworkInterfaceInfo> pickDefaultNonLoopbackInterface()
{
    const auto interfaces = enumerateIpv4Interfaces();
    std::optional<NetworkInterfaceInfo> bestNonApipa;
    std::optional<NetworkInterfaceInfo> bestApipa;

    for (const auto& info : interfaces)
    {
        if (! info.isUp || info.isLoopback || info.ipv4.isEmpty())
            continue;

        if (! isApipaIpv4 (info.ipv4))
        {
            if (! bestNonApipa.has_value() || info.linkSpeedMbps > bestNonApipa->linkSpeedMbps)
                bestNonApipa = info;
        }
        else
        {
            if (! bestApipa.has_value() || info.linkSpeedMbps > bestApipa->linkSpeedMbps)
                bestApipa = info;
        }
    }

    return bestNonApipa.has_value() ? bestNonApipa : bestApipa;
}

// -----------------------------------------------------------------------------
// Cross-platform UDP socket helpers
// -----------------------------------------------------------------------------
bool ensureSocketsInitialized() noexcept
{
#if defined (_WIN32)
    static WsaSession session;
    return session.ok;
#else
    return true;
#endif
}

SocketHandle createUdpSocket() noexcept
{
    if (! ensureSocketsInitialized())
        return kInvalidSocket;

    const auto s = ::socket (AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#if defined (_WIN32)
    if (s == INVALID_SOCKET)
        return kInvalidSocket;
#else
    if (s < 0)
        return kInvalidSocket;
#endif
    return fromNativeSocket (s);
}

void closeSocket (SocketHandle s) noexcept
{
    if (s == kInvalidSocket)
        return;

#if defined (_WIN32)
    ::closesocket (toNativeSocket (s));
#else
    ::close (toNativeSocket (s));
#endif
}

int lastSocketError() noexcept
{
#if defined (_WIN32)
    return static_cast<int> (::WSAGetLastError());
#else
    return errno;
#endif
}

std::uint32_t parseIpv4NetOrder (const juce::String& ip, bool* ok) noexcept
{
    in_addr addr {};
    const bool valid = parseIpv4InAddr (ip, addr);
    if (ok != nullptr)
        *ok = valid;
    return valid ? static_cast<std::uint32_t> (addr.s_addr) : 0u;
}

std::uint32_t parseIpv4HostOrder (const juce::String& ip, bool* ok) noexcept
{
    bool valid = false;
    const auto netOrder = parseIpv4NetOrder (ip, &valid);
    if (ok != nullptr)
        *ok = valid;
    return valid ? ntohl (netOrder) : 0u;
}

juce::String formatIpv4NetOrder (std::uint32_t addrNetOrder)
{
    in_addr addr {};
    addr.s_addr = addrNetOrder;
    return formatInAddr (addr);
}

bool isMulticastIpv4HostOrder (std::uint32_t addrHostOrder) noexcept
{
    // 224.0.0.0/4 -> top 4 bits == 1110 (0xE0000000..0xEFFFFFFF)
    return (addrHostOrder & 0xF0000000u) == 0xE0000000u;
}

bool isMulticastIpv4Text (const juce::String& ip) noexcept
{
    bool ok = false;
    const auto hostOrder = parseIpv4HostOrder (ip, &ok);
    return ok && isMulticastIpv4HostOrder (hostOrder);
}

bool setNonBlocking (SocketHandle s) noexcept
{
    if (s == kInvalidSocket)
        return false;

#if defined (_WIN32)
    u_long mode = 1;
    return ::ioctlsocket (toNativeSocket (s), FIONBIO, &mode) == 0;
#else
    const int flags = ::fcntl (toNativeSocket (s), F_GETFL, 0);
    if (flags < 0)
        return false;
    return ::fcntl (toNativeSocket (s), F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

bool setReuseAddrPort (SocketHandle s) noexcept
{
    if (s == kInvalidSocket)
        return false;

    const int yes = 1;
    const bool okAddr = (setSockOptRaw (s, SOL_SOCKET, SO_REUSEADDR, &yes, static_cast<int> (sizeof (yes))) == 0);

#if defined (SO_REUSEPORT)
    const int yesPort = 1;
    (void) setSockOptRaw (s, SOL_SOCKET, SO_REUSEPORT, &yesPort, static_cast<int> (sizeof (yesPort)));
#endif

    return okAddr;
}

bool setMulticastTtlLoopIf (SocketHandle s, int ttl, bool loop, const juce::String& ifaceIp) noexcept
{
    if (s == kInvalidSocket)
        return false;

    const int clampedTtl = std::clamp (ttl, 1, 255);
    bool ok = true;

#if defined (_WIN32)
    const DWORD ttlVal = static_cast<DWORD> (clampedTtl);
    const DWORD loopVal = loop ? 1u : 0u;
    ok = ok && (setSockOptRaw (s, IPPROTO_IP, IP_MULTICAST_TTL, &ttlVal, static_cast<int> (sizeof (ttlVal))) == 0);
    ok = ok && (setSockOptRaw (s, IPPROTO_IP, IP_MULTICAST_LOOP, &loopVal, static_cast<int> (sizeof (loopVal))) == 0);
#else
    const unsigned char ttlVal = static_cast<unsigned char> (clampedTtl);
    const unsigned char loopVal = loop ? 1u : 0u;
    ok = ok && (setSockOptRaw (s, IPPROTO_IP, IP_MULTICAST_TTL, &ttlVal, static_cast<int> (sizeof (ttlVal))) == 0);
    ok = ok && (setSockOptRaw (s, IPPROTO_IP, IP_MULTICAST_LOOP, &loopVal, static_cast<int> (sizeof (loopVal))) == 0);
#endif

    const auto trimmedIf = ifaceIp.trim();
    if (trimmedIf.isNotEmpty() && trimmedIf != "0.0.0.0")
    {
        in_addr ifAddr {};
        if (! parseIpv4InAddr (trimmedIf, ifAddr))
            return false;
        ok = ok && (setSockOptRaw (s, IPPROTO_IP, IP_MULTICAST_IF, &ifAddr, static_cast<int> (sizeof (ifAddr))) == 0);
    }

    return ok;
}

bool joinMulticastGroup (SocketHandle s, const juce::String& groupIp, const juce::String& ifaceIp) noexcept
{
    if (s == kInvalidSocket)
        return false;

    in_addr groupAddr {};
    if (! parseIpv4InAddr (groupIp, groupAddr))
        return false;

    if (! isMulticastIpv4HostOrder (ntohl (groupAddr.s_addr)))
        return false;

    ip_mreq mreq {};
    mreq.imr_multiaddr = groupAddr;

    const auto trimmedIf = ifaceIp.trim();
    if (trimmedIf.isEmpty() || trimmedIf == "0.0.0.0")
    {
        mreq.imr_interface.s_addr = htonl (INADDR_ANY);
    }
    else if (! parseIpv4InAddr (trimmedIf, mreq.imr_interface))
    {
        return false;
    }

    return setSockOptRaw (s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, static_cast<int> (sizeof (mreq))) == 0;
}

bool leaveMulticastGroup (SocketHandle s, const juce::String& groupIp, const juce::String& ifaceIp) noexcept
{
    if (s == kInvalidSocket)
        return false;

    in_addr groupAddr {};
    if (! parseIpv4InAddr (groupIp, groupAddr))
        return false;

    ip_mreq mreq {};
    mreq.imr_multiaddr = groupAddr;

    const auto trimmedIf = ifaceIp.trim();
    if (trimmedIf.isEmpty() || trimmedIf == "0.0.0.0")
    {
        mreq.imr_interface.s_addr = htonl (INADDR_ANY);
    }
    else if (! parseIpv4InAddr (trimmedIf, mreq.imr_interface))
    {
        return false;
    }

    return setSockOptRaw (s, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mreq, static_cast<int> (sizeof (mreq))) == 0;
}

bool setDscpTos (SocketHandle s, int dscp) noexcept
{
    if (s == kInvalidSocket)
        return false;

    const int clamped = std::clamp (dscp, 0, 63);
#if defined (_WIN32)
    const DWORD tos = static_cast<DWORD> (clamped << 2);
#else
    const int tos = clamped << 2;
#endif
    return setSockOptRaw (s, IPPROTO_IP, IP_TOS, &tos, static_cast<int> (sizeof (tos))) == 0;
}

bool setRecvBufferSize (SocketHandle s, int bytes) noexcept
{
    if (s == kInvalidSocket || bytes <= 0)
        return false;

    const int size = bytes;
    return setSockOptRaw (s, SOL_SOCKET, SO_RCVBUF, &size, static_cast<int> (sizeof (size))) == 0;
}

bool bindUdp (SocketHandle s, const juce::String& bindIp, std::uint16_t port, std::uint16_t* boundPortOut) noexcept
{
    if (s == kInvalidSocket)
        return false;

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons (port);

    const auto trimmed = bindIp.trim();
    if (trimmed.isEmpty() || trimmed == "0.0.0.0")
    {
        addr.sin_addr.s_addr = htonl (INADDR_ANY);
    }
    else if (! parseIpv4InAddr (trimmed, addr.sin_addr))
    {
        return false;
    }

    if (::bind (toNativeSocket (s), reinterpret_cast<const sockaddr*> (&addr), static_cast<socklen_t> (sizeof (addr))) != 0)
        return false;

    if (boundPortOut != nullptr)
    {
        sockaddr_in localAddr {};
        socklen_t addrLen = static_cast<socklen_t> (sizeof (localAddr));
        if (::getsockname (toNativeSocket (s), reinterpret_cast<sockaddr*> (&localAddr), &addrLen) == 0)
            *boundPortOut = ntohs (localAddr.sin_port);
        else
            *boundPortOut = port;
    }

    return true;
}

int sendToRaw (SocketHandle s, const void* data, std::size_t len, std::uint32_t dstIpNetOrder, std::uint16_t dstPortHostOrder) noexcept
{
    if (s == kInvalidSocket || data == nullptr || len == 0 || len > static_cast<std::size_t> (std::numeric_limits<int>::max()))
        return -1;

    sockaddr_in dst {};
    dst.sin_family = AF_INET;
    dst.sin_port = htons (dstPortHostOrder);
    dst.sin_addr.s_addr = dstIpNetOrder;

#if defined (_WIN32)
    return ::sendto (toNativeSocket (s), reinterpret_cast<const char*> (data), static_cast<int> (len), 0,
                     reinterpret_cast<const sockaddr*> (&dst), static_cast<int> (sizeof (dst)));
#else
    return static_cast<int> (::sendto (toNativeSocket (s), data, len, 0,
                                       reinterpret_cast<const sockaddr*> (&dst), static_cast<socklen_t> (sizeof (dst))));
#endif
}

int sendTo (SocketHandle s, const void* data, std::size_t len, const juce::String& dstIp, std::uint16_t dstPort) noexcept
{
    bool ok = false;
    const auto dstNetOrder = parseIpv4NetOrder (dstIp, &ok);
    if (! ok)
        return -1;

    return sendToRaw (s, data, len, dstNetOrder, dstPort);
}

std::ptrdiff_t recvFrom (SocketHandle s, void* buffer, std::size_t maxLen, juce::String* srcIpOut, std::uint16_t* srcPortOut) noexcept
{
    if (s == kInvalidSocket || buffer == nullptr || maxLen == 0)
        return -1;

    sockaddr_in src {};
    socklen_t srcLen = static_cast<socklen_t> (sizeof (src));

#if defined (_WIN32)
    const int capped = static_cast<int> (std::min<std::size_t> (maxLen, static_cast<std::size_t> (std::numeric_limits<int>::max())));
    const auto received = static_cast<std::ptrdiff_t> (::recvfrom (toNativeSocket (s), reinterpret_cast<char*> (buffer), capped, 0,
                                                                   reinterpret_cast<sockaddr*> (&src), &srcLen));
#else
    const auto received = static_cast<std::ptrdiff_t> (::recvfrom (toNativeSocket (s), buffer, maxLen, 0,
                                                                   reinterpret_cast<sockaddr*> (&src), &srcLen));
#endif

    if (received >= 0)
    {
        if (srcIpOut != nullptr)
            *srcIpOut = formatInAddr (src.sin_addr);
        if (srcPortOut != nullptr)
            *srcPortOut = ntohs (src.sin_port);
    }

    return received;
}

bool waitReadable (SocketHandle s, int timeoutMs) noexcept
{
    if (s == kInvalidSocket)
        return false;

    bool readable = false;
    return waitReadableMulti (&s, 1, &readable, timeoutMs) > 0 && readable;
}

std::size_t waitReadableMulti (const SocketHandle* sockets, std::size_t count, bool* readableOut, int timeoutMs) noexcept
{
    if (sockets == nullptr || count == 0)
        return 0;

    if (readableOut != nullptr)
    {
        for (std::size_t i = 0; i < count; ++i)
            readableOut[i] = false;
    }

    const int pollTimeout = (timeoutMs < 0) ? -1 : timeoutMs;

#if defined (_WIN32)
    std::vector<WSAPOLLFD> fds (count);
    for (std::size_t i = 0; i < count; ++i)
    {
        fds[i].fd = (sockets[i] == kInvalidSocket) ? INVALID_SOCKET : toNativeSocket (sockets[i]);
        fds[i].events = (sockets[i] == kInvalidSocket) ? 0 : POLLRDNORM;
        fds[i].revents = 0;
    }

    const int ready = ::WSAPoll (fds.data(), static_cast<ULONG> (count), pollTimeout);
    if (ready <= 0)
        return 0;

    std::size_t readableCount = 0;
    for (std::size_t i = 0; i < count; ++i)
    {
        const bool isReadable = (fds[i].revents & (POLLRDNORM | POLLIN | POLLERR | POLLHUP)) != 0;
        if (readableOut != nullptr)
            readableOut[i] = isReadable;
        if (isReadable)
            ++readableCount;
    }
    return readableCount;
#else
    std::vector<pollfd> fds (count);
    for (std::size_t i = 0; i < count; ++i)
    {
        fds[i].fd = (sockets[i] == kInvalidSocket) ? -1 : toNativeSocket (sockets[i]);
        fds[i].events = (sockets[i] == kInvalidSocket) ? 0 : POLLIN;
        fds[i].revents = 0;
    }

    const int ready = ::poll (fds.data(), static_cast<nfds_t> (count), pollTimeout);
    if (ready <= 0)
        return 0;

    std::size_t readableCount = 0;
    for (std::size_t i = 0; i < count; ++i)
    {
        const bool isReadable = (fds[i].revents & (POLLIN | POLLERR | POLLHUP)) != 0;
        if (readableOut != nullptr)
            readableOut[i] = isReadable;
        if (isReadable)
            ++readableCount;
    }
    return readableCount;
#endif
}

// -----------------------------------------------------------------------------
// Precision timing & realtime thread helpers
// -----------------------------------------------------------------------------
HighResTimerGuard::HighResTimerGuard() noexcept
{
#if defined (_WIN32)
    active_ = (::timeBeginPeriod (1) == TIMERR_NOERROR);
#else
    active_ = false;
#endif
}

HighResTimerGuard::~HighResTimerGuard() noexcept
{
#if defined (_WIN32)
    if (active_)
        ::timeEndPeriod (1);
#endif
}

void sleepPreciseUntil (std::chrono::steady_clock::time_point target) noexcept
{
    using namespace std::chrono;

#if defined (_WIN32)
    constexpr auto kSpinGuard = microseconds (300);
    thread_local WaitableTimerHolder timer;

    for (;;)
    {
        const auto now = steady_clock::now();
        if (now >= target)
            return;

        const auto remaining = target - now;
        if (remaining <= kSpinGuard)
            break;

        const auto waitDur = remaining - kSpinGuard;
        if (timer.handle != nullptr)
        {
            const auto waitNs = duration_cast<nanoseconds> (waitDur).count();
            const LONGLONG wait100ns = std::max<LONGLONG> (1, waitNs / 100);
            LARGE_INTEGER due {};
            due.QuadPart = -wait100ns;
            if (::SetWaitableTimer (timer.handle, &due, 0, nullptr, nullptr, FALSE))
                ::WaitForSingleObject (timer.handle, INFINITE);
            else
                std::this_thread::sleep_for (waitDur);
        }
        else
        {
            std::this_thread::sleep_for (waitDur);
        }
    }
#else
    constexpr auto kSpinGuard = microseconds (250);
    const auto now = steady_clock::now();
    if (now >= target)
        return;

    const auto remaining = target - now;
    if (remaining > kSpinGuard)
        std::this_thread::sleep_for (remaining - kSpinGuard);
#endif

    while (steady_clock::now() < target)
        std::this_thread::yield();
}

void setRealtimeAudioThreadPriority() noexcept
{
#if defined (_WIN32)
    (void) ::SetThreadPriority (::GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#elif defined (__APPLE__)
    (void) ::pthread_set_qos_class_self_np (QOS_CLASS_USER_INTERACTIVE, 0);
#elif defined (__linux__)
    sched_param param {};
    param.sched_priority = 50;
    (void) ::pthread_setschedparam (::pthread_self(), SCHED_FIFO, &param);
#endif
}

} // namespace eeq::audio::net
