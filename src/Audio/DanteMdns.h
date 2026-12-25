#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Core/JuceModules.h"

namespace eeq::audio
{

/** Dante mDNS レスポンダー／クライアントの設定（他モジュールと疎結合な軽量構造体）。 */
struct MdnsServiceConfig
{
    juce::String friendlyHostname;   // <= 31 bytes
    juce::String ipv4;               // e.g. "192.168.1.50"
    juce::String boardName = "EasyEQ-AoIP";
    juce::String manufacturer = "EasyEQ";
    juce::String modelNumber = "_000000000000000b";
    juce::String deviceIdHex;        // 16 hex chars (8 bytes)
    std::uint16_t processId = 0;
    std::uint16_t arcPort = 4440;
    std::uint16_t cmcPort = 8800;
    std::uint16_t flowsControlPort = 4455;
    std::uint32_t sampleRate = 48000;
    std::uint8_t bitsPerSample = 24;
    std::uint8_t pcmType = 0x0e;
    std::uint32_t latencyNs = 5000000;
    std::uint16_t fppMin = 2;
    std::uint16_t fppMaxAdvertised = 32;
    std::uint16_t maxChannelsInFlow = 8;
    std::vector<juce::String> txFactoryNames;
    std::vector<juce::String> txFriendlyNames;
};

struct MdnsQuestion
{
    std::string name;
    std::uint16_t qtype = 0;
    std::uint16_t qclass = 1;
    bool unicastResponse = false;
};

struct MdnsRecord
{
    std::string name;
    std::uint16_t type = 0;
    std::uint16_t rrclass = 1;
    bool cacheFlush = false;
    std::uint32_t ttl = 4500;
    std::array<std::uint8_t, 4> ipv4 {};
    std::string targetName;
    std::uint16_t srvPriority = 0;
    std::uint16_t srvWeight = 0;
    std::uint16_t srvPort = 0;
    std::vector<std::string> txtStrings;
};

struct MdnsPacket
{
    std::uint16_t id = 0;
    bool isResponse = false;
    bool authoritative = false;
    std::vector<MdnsQuestion> questions;
    std::vector<MdnsRecord> answers;
    std::vector<MdnsRecord> additionals;
};

struct DanteAdvertisedChannel
{
    juce::String ip;
    std::uint16_t port = 0;
    juce::String txHostname;
    juce::String txChannelName;
    std::uint16_t txChannelId = 0;
    int channelsPerFlow = 8;
    int bitsPerSample = 24;
    int sampleRate = 48000;
    std::uint16_t dbcp1 = 0x1102;
    std::uint16_t fppMin = 2;
    std::uint16_t fppMax = 32;
    std::uint32_t minRxLatencyNs = 5000000;
    bool hasMulticast = false;
    int bundleId = 0;
    int channelInBundle = 0;
};

struct DanteAdvertisedBundle
{
    juce::String bundleFullName;
    int channelsPerFlow = 8;
    int bundleId = 0;
    int bitsPerSample = 24;
    int sampleRate = 48000;
    std::uint16_t fpp = 32;
    std::uint32_t minRxLatencyNs = 5000000;
    juce::String mediaIp;
    std::uint16_t mediaPort = 4321;
};

struct DanteDiscoveredDevice
{
    juce::String hostname;
    juce::String ip;
    std::uint16_t arcPort = 4440;
    juce::String manufacturer;
    juce::String model;
    std::vector<juce::String> txChannels;
    std::int64_t lastSeenMs = 0;
};

/** Dante ネイティブ mDNS レスポンダーおよびディスカバリクライアント。
    ワイヤーフォーマットの静的ヘルパはソケット不要で単体テスト可能。 */
class DanteMdns
{
public:
    static constexpr const char* kMdnsMulticastIp = "224.0.0.251";
    static constexpr std::uint16_t kMdnsPort = 5353;

    static constexpr std::uint16_t kTypeA = 1;
    static constexpr std::uint16_t kTypePtr = 12;
    static constexpr std::uint16_t kTypeTxt = 16;
    static constexpr std::uint16_t kTypeSrv = 33;

    static constexpr std::uint16_t kClassIn = 1;
    static constexpr std::uint16_t kClassCacheFlush = 0x8001;
    static constexpr std::uint16_t kClassQu = 0x8001;

    // ---- 純粋な DNS/mDNS ワイヤーフォーマットコーデック ----

    /** ドット区切りドメイン名を RFC 1035 ラベル列へエンコードする。
        各ラベル長 <= 63、全体ワイヤー長 <= 255 を検証し、末尾に 0x00 を書く。
        失敗時は out を変更せず false を返す。 */
    static bool encodeDnsName (const std::string& name, std::vector<std::uint8_t>& out);

    /** RFC 1035 ドメイン名をデコードする（圧縮ポインタ 0xC0.. とループ防止ガード対応）。 */
    static bool decodeDnsName (const std::uint8_t* data,
                               std::size_t len,
                               std::size_t& offsetInOut,
                               std::string& nameOut);

    /** mDNS クエリパケットを構築する。 */
    static std::vector<std::uint8_t> buildMdnsQueryPacket (const std::vector<MdnsQuestion>& questions);

    /** mDNS レスポンスパケットを構築する（QR=1, AA=1）。 */
    static std::vector<std::uint8_t> buildMdnsResponsePacket (const std::vector<MdnsRecord>& answers,
                                                              const std::vector<MdnsRecord>& additionals = {},
                                                              std::uint16_t id = 0);

    /** mDNS パケットを解析する（A / PTR / TXT / SRV に対応。authority 等は安全にスキップ）。 */
    static bool parseMdnsPacket (const std::uint8_t* data, std::size_t len, MdnsPacket& out);

    /** TXT レコード文字列配列を key -> value マップへ変換する（'=' 無しは value=""）。 */
    static std::map<std::string, std::string> parseTxtMap (const std::vector<std::string>& txtStrings);

    // ---- ライフサイクル・サービス広告・ディスカバリ ----

    DanteMdns();
    ~DanteMdns();

    DanteMdns (const DanteMdns&) = delete;
    DanteMdns& operator= (const DanteMdns&) = delete;
    DanteMdns (DanteMdns&&) = delete;
    DanteMdns& operator= (DanteMdns&&) = delete;

    bool start (const MdnsServiceConfig& config);
    void stop();
    bool isRunning() const noexcept;

    void updateTxChannelName (int index, const juce::String& friendlyName);

    void setMulticastBundle (int bundleId,
                             const std::vector<std::optional<int>>& channelIndices,
                             int fpp,
                             const juce::String& mcastIp,
                             std::uint16_t mcastPort);

    void removeMulticastBundle (int bundleId);

    std::optional<DanteAdvertisedChannel> queryChannel (const juce::String& txHostname,
                                                        const juce::String& txChannelName,
                                                        int timeoutMs = 1500);

    std::optional<DanteAdvertisedBundle> queryBundle (const juce::String& bundleFullName,
                                                      int timeoutMs = 1500);

    void sendDiscoveryBrowse();

    std::vector<DanteDiscoveredDevice> getDiscoveredDevices() const;

    juce::String getLastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace eeq::audio
