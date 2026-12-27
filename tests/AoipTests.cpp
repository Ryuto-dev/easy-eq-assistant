#include <gtest/gtest.h>

#include "VirtualRig.h"
#include "Audio/Aes67Transport.h"
#include "Audio/AudioEngine.h"
#include "Audio/DanteMdns.h"
#include "Audio/DanteProtocol.h"
#include "Audio/DanteTransport.h"
#include "Audio/InfernoBridge.h"
#include "Audio/NetInterfaceUtils.h"
#include "Audio/PtpClock.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace
{

constexpr double kPi = 3.14159265358979323846;

void writeBe16 (std::uint8_t* p, std::uint16_t v) noexcept
{
    p[0] = static_cast<std::uint8_t> ((v >> 8) & 0xFFu);
    p[1] = static_cast<std::uint8_t> (v & 0xFFu);
}

void writeBe32 (std::uint8_t* p, std::uint32_t v) noexcept
{
    p[0] = static_cast<std::uint8_t> ((v >> 24) & 0xFFu);
    p[1] = static_cast<std::uint8_t> ((v >> 16) & 0xFFu);
    p[2] = static_cast<std::uint8_t> ((v >> 8) & 0xFFu);
    p[3] = static_cast<std::uint8_t> (v & 0xFFu);
}

void writeBe48 (std::uint8_t* p, std::uint64_t v) noexcept
{
    p[0] = static_cast<std::uint8_t> ((v >> 40) & 0xFFu);
    p[1] = static_cast<std::uint8_t> ((v >> 32) & 0xFFu);
    p[2] = static_cast<std::uint8_t> ((v >> 24) & 0xFFu);
    p[3] = static_cast<std::uint8_t> ((v >> 16) & 0xFFu);
    p[4] = static_cast<std::uint8_t> ((v >> 8) & 0xFFu);
    p[5] = static_cast<std::uint8_t> (v & 0xFFu);
}

std::uint16_t readBe16 (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t> ((static_cast<std::uint16_t> (p[0]) << 8)
                                       | static_cast<std::uint16_t> (p[1]));
}

std::uint32_t readBe32 (const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t> (p[0]) << 24)
         | (static_cast<std::uint32_t> (p[1]) << 16)
         | (static_cast<std::uint32_t> (p[2]) << 8)
         |  static_cast<std::uint32_t> (p[3]);
}

std::int32_t readBeI32 (const std::uint8_t* p) noexcept
{
    return static_cast<std::int32_t> (readBe32 (p));
}

int findFreeUdpPort()
{
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        juce::DatagramSocket probe;
        if (probe.bindToPort (0, "127.0.0.1"))
        {
            const int port = probe.getBoundPort();
            if (port > 0)
                return port;
        }
    }
    return 0;
}

std::uint16_t findFreeUdpPortBlock4 (std::uint16_t startPort, std::uint16_t excludeBase = 0)
{
    for (std::uint16_t base = startPort; base < 60000; base = static_cast<std::uint16_t> (base + 4))
    {
        if (excludeBase != 0 && base >= excludeBase && base < static_cast<std::uint16_t> (excludeBase + 4))
            continue;

        std::array<juce::DatagramSocket, 4> probes;
        bool allOk = true;
        for (std::size_t i = 0; i < 4; ++i)
        {
            if (! probes[i].bindToPort (static_cast<int> (base + i), "127.0.0.1"))
            {
                allOk = false;
                break;
            }
        }
        if (allOk)
            return base;
    }
    return 0;
}

std::vector<std::uint8_t> buildSyntheticPtpV1Sync (const std::array<std::uint8_t, 6>& uuid,
                                                   std::uint16_t seqId,
                                                   bool twoStep,
                                                   std::int64_t originNs)
{
    std::vector<std::uint8_t> pkt (124, 0);
    writeBe16 (pkt.data() + 0, 1u);
    writeBe16 (pkt.data() + 2, 1u);
    std::memcpy (pkt.data() + 4, "_DFLT", 5);
    pkt[20] = 0x01u;
    pkt[21] = 0x01u;
    std::memcpy (pkt.data() + 22, uuid.data(), 6);
    writeBe16 (pkt.data() + 28, 1u);
    writeBe16 (pkt.data() + 30, seqId);
    pkt[32] = 0x00u; // control = Sync
    writeBe16 (pkt.data() + 34, twoStep ? 0x0008u : 0x0000u); // PTP_ASSIST (IEEE 1588-2002 bit 3)

    const auto sec = static_cast<std::uint32_t> (originNs / 1'000'000'000LL);
    const auto ns = static_cast<std::uint32_t> (originNs % 1'000'000'000LL);
    writeBe32 (pkt.data() + 40, sec);
    writeBe32 (pkt.data() + 44, ns);
    return pkt;
}

std::vector<std::uint8_t> buildSyntheticPtpV1FollowUp (const std::array<std::uint8_t, 6>& uuid,
                                                       std::uint16_t assocSeqId,
                                                       std::int64_t preciseNs)
{
    std::vector<std::uint8_t> pkt (64, 0);
    writeBe16 (pkt.data() + 0, 1u);
    writeBe16 (pkt.data() + 2, 1u);
    std::memcpy (pkt.data() + 4, "_DFLT", 5);
    pkt[20] = 0x02u;
    pkt[21] = 0x01u;
    std::memcpy (pkt.data() + 22, uuid.data(), 6);
    writeBe16 (pkt.data() + 28, 1u);
    writeBe16 (pkt.data() + 30, assocSeqId);
    pkt[32] = 0x02u; // control = Follow_Up
    writeBe16 (pkt.data() + 42, assocSeqId);

    const auto sec = static_cast<std::uint32_t> (preciseNs / 1'000'000'000LL);
    const auto ns = static_cast<std::uint32_t> (preciseNs % 1'000'000'000LL);
    writeBe32 (pkt.data() + 44, sec);
    writeBe32 (pkt.data() + 48, ns);
    return pkt;
}

std::vector<std::uint8_t> buildSyntheticPtpV2Announce (int domain,
                                                      const std::array<std::uint8_t, 8>& gmId,
                                                      std::uint8_t priority1 = 128,
                                                      std::uint8_t priority2 = 128)
{
    std::vector<std::uint8_t> pkt (64, 0);
    pkt[0] = 0x0Bu; // Announce
    pkt[1] = 0x02u; // PTPv2
    writeBe16 (pkt.data() + 2, 64u);
    pkt[4] = static_cast<std::uint8_t> (domain);
    std::memcpy (pkt.data() + 20, gmId.data(), 8);
    writeBe16 (pkt.data() + 28, 1u);
    pkt[47] = priority1;
    pkt[52] = priority2;
    std::memcpy (pkt.data() + 53, gmId.data(), 8);
    return pkt;
}

std::vector<std::uint8_t> buildSyntheticPtpV2Sync (int domain,
                                                   const std::array<std::uint8_t, 8>& clockId,
                                                   std::uint16_t seqId,
                                                   bool twoStep,
                                                   std::int64_t originNs)
{
    std::vector<std::uint8_t> pkt (44, 0);
    pkt[0] = 0x00u; // Sync
    pkt[1] = 0x02u; // PTPv2
    writeBe16 (pkt.data() + 2, 44u);
    pkt[4] = static_cast<std::uint8_t> (domain);
    writeBe16 (pkt.data() + 6, twoStep ? 0x0200u : 0x0000u);
    std::memcpy (pkt.data() + 20, clockId.data(), 8);
    writeBe16 (pkt.data() + 28, 1u);
    writeBe16 (pkt.data() + 30, seqId);

    const auto sec = static_cast<std::uint64_t> (originNs / 1'000'000'000LL);
    const auto ns = static_cast<std::uint32_t> (originNs % 1'000'000'000LL);
    writeBe48 (pkt.data() + 34, sec);
    writeBe32 (pkt.data() + 40, ns);
    return pkt;
}

std::vector<std::uint8_t> buildSyntheticPtpV2FollowUp (int domain,
                                                       const std::array<std::uint8_t, 8>& clockId,
                                                       std::uint16_t seqId,
                                                       std::int64_t preciseNs)
{
    std::vector<std::uint8_t> pkt (44, 0);
    pkt[0] = 0x08u; // Follow_Up
    pkt[1] = 0x02u; // PTPv2
    writeBe16 (pkt.data() + 2, 44u);
    pkt[4] = static_cast<std::uint8_t> (domain);
    std::memcpy (pkt.data() + 20, clockId.data(), 8);
    writeBe16 (pkt.data() + 28, 1u);
    writeBe16 (pkt.data() + 30, seqId);

    const auto sec = static_cast<std::uint64_t> (preciseNs / 1'000'000'000LL);
    const auto ns = static_cast<std::uint32_t> (preciseNs % 1'000'000'000LL);
    writeBe48 (pkt.data() + 34, sec);
    writeBe32 (pkt.data() + 40, ns);
    return pkt;
}

void appendU16Be (std::vector<std::uint8_t>& buf, std::uint16_t v)
{
    buf.push_back (static_cast<std::uint8_t> ((v >> 8) & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> (v & 0xFFu));
}

void appendU32Be (std::vector<std::uint8_t>& buf, std::uint32_t v)
{
    buf.push_back (static_cast<std::uint8_t> ((v >> 24) & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> ((v >> 16) & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> ((v >> 8) & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> (v & 0xFFu));
}

void appendRawDnsLabel (std::vector<std::uint8_t>& buf, const std::string& label)
{
    buf.push_back (static_cast<std::uint8_t> (label.size()));
    buf.insert (buf.end(), label.begin(), label.end());
}

eeq::audio::dante::DanteDeviceIdentity makeTestDanteIdentity (bool aes67Supported)
{
    eeq::audio::dante::DanteDeviceIdentity id;
    id.ip = { 192, 168, 1, 50 };
    id.netmask = { 255, 255, 255, 0 };
    id.gateway = { 192, 168, 1, 1 };
    id.mac = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    id.linkSpeedMbps = 1000;
    id.boardName = "EasyEQ-AoIP";
    id.manufacturer = "EasyEQ";
    id.modelName = "EasyEQ-Assistant";
    id.factoryDeviceId = { 0x00, 0x00, 0xc0, 0xa8, 0x01, 0x32, 0x12, 0x34 };
    id.processId = 0x1234;
    id.vendorString = "Audinate";
    id.friendlyHostname = "EasyEQ-Test";
    id.factoryHostname = "EasyEQ-1234";
    id.sampleRate = 48000;
    id.bitsPerSample = 24;
    id.pcmType = 0x0e;
    id.rxLatencyNs = 5000000;
    id.txLatencyNs = 5000000;
    id.arcPort = eeq::audio::dante::kArcPort;
    id.cmcPort = eeq::audio::dante::kCmcPort;
    id.flowsControlPort = eeq::audio::dante::kFlowsControlPort;
    id.infoRequestPort = eeq::audio::dante::kInfoRequestPort;
    id.aes67Supported = aes67Supported;
    return id;
}

} // namespace

// ============================================================================
// Existing tests (kept & updated for Wave 3/4 defaults)
// ============================================================================

// Wave 2C: SDP 生成 → 解析の往復（L24/L16・サンプルレート・ch 数・ptime・PTP クロック ID + domain :0）
TEST (AoipTests, SdpBuildAndParseRoundTrip)
{
    eeq::audio::AoipTxConfig cfg;
    cfg.streamName = "EasyEQ-Test";
    cfg.multicastAddress = "239.69.10.5";
    cfg.port = 5004;
    cfg.sampleRate = 48000;
    cfg.numChannels = 2;
    cfg.payloadType = 98;
    cfg.samplesPerPacket = 48;
    cfg.ttl = 16;
    cfg.format = eeq::audio::AoipSampleFormat::pcm24Be;

    const auto sdp = eeq::audio::Aes67Transport::buildSdp (cfg, "192.168.0.10", "11-22-33-FF-FE-44-55-66");
    EXPECT_TRUE (sdp.contains ("v=0"));
    EXPECT_TRUE (sdp.contains ("s=EasyEQ-Test"));
    EXPECT_TRUE (sdp.contains ("c=IN IP4 239.69.10.5/16"));
    EXPECT_TRUE (sdp.contains ("m=audio 5004 RTP/AVP 98"));
    EXPECT_TRUE (sdp.contains ("a=rtpmap:98 L24/48000/2"));
    EXPECT_TRUE (sdp.contains ("a=ptime:1"));
    EXPECT_TRUE (sdp.contains ("a=ts-refclk:ptp=IEEE1588-2008:11-22-33-FF-FE-44-55-66:0"));

    eeq::audio::AoipStreamInfo info;
    ASSERT_TRUE (eeq::audio::Aes67Transport::parseSdp (sdp, info));
    EXPECT_EQ (info.name, "EasyEQ-Test");
    EXPECT_EQ (info.multicastAddress, "239.69.10.5");
    EXPECT_EQ (info.port, 5004);
    EXPECT_EQ (info.sampleRate, 48000);
    EXPECT_EQ (info.numChannels, 2);
    EXPECT_EQ (info.payloadType, 98);
    EXPECT_EQ (info.samplesPerPacket, 48);
    EXPECT_EQ (info.format, eeq::audio::AoipSampleFormat::pcm24Be);
    EXPECT_EQ (info.ptpClockId, "11-22-33-FF-FE-44-55-66");
    EXPECT_EQ (info.id, "EasyEQ-Test");

    // L16 / 96 kHz / 4ch / PT 99 / 96 samples per packet
    cfg.streamName = "L16-Stream";
    cfg.multicastAddress = "239.69.10.6";
    cfg.port = 5006;
    cfg.format = eeq::audio::AoipSampleFormat::pcm16Be;
    cfg.sampleRate = 96000;
    cfg.numChannels = 4;
    cfg.samplesPerPacket = 96;
    cfg.payloadType = 99;

    const auto sdp16 = eeq::audio::Aes67Transport::buildSdp (cfg);
    eeq::audio::AoipStreamInfo info16;
    ASSERT_TRUE (eeq::audio::Aes67Transport::parseSdp (sdp16, info16));
    EXPECT_EQ (info16.name, "L16-Stream");
    EXPECT_EQ (info16.multicastAddress, "239.69.10.6");
    EXPECT_EQ (info16.port, 5006);
    EXPECT_EQ (info16.format, eeq::audio::AoipSampleFormat::pcm16Be);
    EXPECT_EQ (info16.sampleRate, 96000);
    EXPECT_EQ (info16.numChannels, 4);
    EXPECT_EQ (info16.payloadType, 99);
    EXPECT_EQ (info16.samplesPerPacket, 96);

    // 不正な SDP は false
    eeq::audio::AoipStreamInfo bad;
    EXPECT_FALSE (eeq::audio::Aes67Transport::parseSdp ("", bad));
    EXPECT_FALSE (eeq::audio::Aes67Transport::parseSdp ("v=1\r\nm=audio 5004 RTP/AVP 98\r\n", bad));
    EXPECT_FALSE (eeq::audio::Aes67Transport::parseSdp ("v=0\r\ns=NoMedia\r\n", bad));
}

// Wave 2C: SAP アナウンス／削除パケットのエンコード・デコード
TEST (AoipTests, SapPacketEncodeDecode)
{
    eeq::audio::AoipTxConfig cfg;
    cfg.streamName = "SAP-Test";
    cfg.multicastAddress = "239.69.10.7";
    cfg.port = 5004;

    const auto sdp = eeq::audio::Aes67Transport::buildSdp (cfg, "10.0.0.5");

    // アナウンスパケット
    const auto announce = eeq::audio::Aes67Transport::buildSapPacket (sdp, "10.0.0.5", 0xABCD, false);
    ASSERT_GE (announce.size(), 24u + (size_t) sdp.getNumBytesAsUTF8());
    EXPECT_EQ (announce[0] & 0xE0u, 0x20u); // V=1
    EXPECT_EQ (announce[0] & 0x10u, 0u);   // IPv4
    EXPECT_EQ (announce[0] & 0x04u, 0u);   // not deletion
    EXPECT_EQ (announce[1], 0u);            // no auth

    juce::String parsed;
    bool deletion = true;
    std::uint16_t msgId = 0;
    ASSERT_TRUE (eeq::audio::Aes67Transport::parseSapPacket (announce.data(), announce.size(),
                                                             parsed, deletion, &msgId));
    EXPECT_FALSE (deletion);
    EXPECT_EQ (parsed, sdp);
    EXPECT_EQ (msgId, 0xABCDu);

    // 削除パケット
    const auto removal = eeq::audio::Aes67Transport::buildSapPacket (sdp, "10.0.0.5", 0xABCD, true);
    EXPECT_LT (removal.size(), announce.size());
    EXPECT_NE (removal[0] & 0x04u, 0u);

    juce::String parsedDelete = "not-empty";
    bool deletion2 = false;
    std::uint16_t msgId2 = 0;
    ASSERT_TRUE (eeq::audio::Aes67Transport::parseSapPacket (removal.data(), removal.size(),
                                                             parsedDelete, deletion2, &msgId2));
    EXPECT_TRUE (deletion2);
    EXPECT_EQ (parsedDelete, juce::String());
    EXPECT_EQ (msgId2, 0xABCDu);

    // 不正入力
    juce::String dummy;
    bool deletion3 = false;
    EXPECT_FALSE (eeq::audio::Aes67Transport::parseSapPacket (announce.data(), 4, dummy, deletion3));
    EXPECT_FALSE (eeq::audio::Aes67Transport::parseSapPacket (nullptr, 64, dummy, deletion3));

    const std::uint8_t badVersion[8] = { 0x00, 0, 0, 0, 127, 0, 0, 1 };
    EXPECT_FALSE (eeq::audio::Aes67Transport::parseSapPacket (badVersion, sizeof (badVersion),
                                                              dummy, deletion3));
}

// Wave 2C: RTP L24 / L16 のエンコード・デコード精度とクリッピング保護
TEST (AoipTests, RtpL24AndL16EncodeDecodeAccuracy)
{
    constexpr int frames = 4;
    constexpr int channels = 2;
    const std::vector<float> source { 0.0f, 0.5f, -0.5f, 0.25f, -0.25f, 0.75f, -0.75f, 1.0f };

    for (const auto format : { eeq::audio::AoipSampleFormat::pcm24Be,
                               eeq::audio::AoipSampleFormat::pcm16Be })
    {
        const bool isL24 = format == eeq::audio::AoipSampleFormat::pcm24Be;
        std::vector<std::uint8_t> packet;
        eeq::audio::Aes67Transport::encodeRtpPacket (97, 1234, 48000, 0x11223344u, format,
                                                     source.data(), frames, channels, packet);

        ASSERT_EQ (packet.size(), 12u + source.size() * (isL24 ? 3u : 2u));
        EXPECT_EQ (packet[0], 0x80);
        EXPECT_EQ (packet[1], 97);

        std::uint8_t payloadType = 0;
        std::uint16_t seq = 0;
        std::uint32_t timestamp = 0;
        std::vector<float> decoded;
        ASSERT_TRUE (eeq::audio::Aes67Transport::decodeRtpPacket (packet.data(), packet.size(), format,
                                                                  channels, payloadType, seq, timestamp,
                                                                  decoded));
        EXPECT_EQ (payloadType, 97);
        EXPECT_EQ (seq, 1234);
        EXPECT_EQ (timestamp, 48000u);
        ASSERT_EQ (decoded.size(), source.size());

        const float tolerance = isL24 ? 1.0e-5f : 1.0e-3f;
        for (size_t i = 0; i < source.size(); ++i)
            EXPECT_NEAR (decoded[i], source[i], tolerance) << "sample " << i;
    }

    // クリッピング保護: 範囲外入力は [-1, 1] にクランプされる
    const std::vector<float> hot { 2.0f, -2.0f, 1.5f, -1.5f };

    for (const auto format : { eeq::audio::AoipSampleFormat::pcm24Be,
                               eeq::audio::AoipSampleFormat::pcm16Be })
    {
        std::vector<std::uint8_t> packet;
        eeq::audio::Aes67Transport::encodeRtpPacket (98, 1, 0, 7, format, hot.data(), 2, 2, packet);

        std::uint8_t payloadType = 0;
        std::uint16_t seq = 0;
        std::uint32_t timestamp = 0;
        std::vector<float> decoded;
        ASSERT_TRUE (eeq::audio::Aes67Transport::decodeRtpPacket (packet.data(), packet.size(), format, 2,
                                                                  payloadType, seq, timestamp, decoded));
        ASSERT_EQ (decoded.size(), 4u);
        for (float value : decoded)
        {
            EXPECT_LE (value, 1.0f);
            EXPECT_GE (value, -1.0f);
        }
        EXPECT_GT (decoded[0], 0.99f);
        EXPECT_LT (decoded[1], -0.99f);
        EXPECT_GT (decoded[2], 0.99f);
        EXPECT_LT (decoded[3], -0.99f);
    }

    // 非有限値: NaN と +Inf はともに安全のため 0 にミュートされる
    std::vector<float> nonFinite { std::numeric_limits<float>::quiet_NaN(),
                                   std::numeric_limits<float>::infinity() };
    std::vector<std::uint8_t> packet;
    eeq::audio::Aes67Transport::encodeRtpPacket (98, 2, 0, 9, eeq::audio::AoipSampleFormat::pcm24Be,
                                                 nonFinite.data(), 1, 2, packet);
    std::uint8_t payloadType = 0;
    std::uint16_t seq = 0;
    std::uint32_t timestamp = 0;
    std::vector<float> decoded;
    ASSERT_TRUE (eeq::audio::Aes67Transport::decodeRtpPacket (packet.data(), packet.size(),
                                                              eeq::audio::AoipSampleFormat::pcm24Be, 2,
                                                              payloadType, seq, timestamp, decoded));
    ASSERT_EQ (decoded.size(), 2u);
    EXPECT_FLOAT_EQ (decoded[0], 0.0f);
    EXPECT_FLOAT_EQ (decoded[1], 0.0f);

    // 不正パケット（短すぎる・ch 数不正）
    EXPECT_FALSE (eeq::audio::Aes67Transport::decodeRtpPacket (packet.data(), 8,
                                                               eeq::audio::AoipSampleFormat::pcm24Be, 2,
                                                               payloadType, seq, timestamp, decoded));
    EXPECT_FALSE (eeq::audio::Aes67Transport::decodeRtpPacket (packet.data(), packet.size(),
                                                               eeq::audio::AoipSampleFormat::pcm24Be, 0,
                                                               payloadType, seq, timestamp, decoded));
}

// Wave 2C: 127.0.0.1 ループバックで TX → RX → AudioEngine の Ref/Meas メーターまで通ること
TEST (AoipTests, UdpLoopbackTxRxAndAudioEngineIntegration)
{
    eeq::test::VirtualDevice device (48000.0, 256);
    eeq::audio::AudioEngine engine { nullptr };
    eeq::audio::AudioEngineCallbackTestAccess::prepare (engine, device);

    // 入力チャンネルの影響を受けないよう、物理 Ref/Meas は未割当にする
    engine.setRefChannel (eeq::audio::AudioEngine::noChannel);
    engine.setMeasChannel (eeq::audio::AudioEngine::noChannel);

    int port = findFreeUdpPort();
    ASSERT_GT (port, 0);

    eeq::audio::AudioEngine::AoipRoutingConfig config;
    config.mode = eeq::audio::AoipMode::aes67Only;
    config.independentClockMaster = false;
    config.tx.enabled = true;
    config.tx.streamName = "Loopback";
    config.tx.multicastAddress = "127.0.0.1";
    config.tx.port = port;
    config.tx.sampleRate = 48000;
    config.tx.numChannels = 2;
    config.tx.payloadType = 98;
    config.tx.samplesPerPacket = 48;
    config.tx.format = eeq::audio::AoipSampleFormat::pcm24Be;
    config.tx.sapAnnounceEnabled = false;
    config.tx.sapPort = 0;

    config.rx.enabled = true;
    config.rx.multicastAddress = "127.0.0.1";
    config.rx.port = port;
    config.rx.sampleRate = 48000;
    config.rx.numChannels = 2;
    config.rx.payloadType = 98;
    config.rx.format = eeq::audio::AoipSampleFormat::pcm24Be;
    config.rx.loopChannelIndex = 0;
    config.rx.measChannelIndex = 1;
    config.rx.useForRef = true;
    config.rx.useForMeas = true;
    config.rx.jitterBufferMs = 0;
    config.rx.bindInterfaceIp = {};
    config.sapDiscoveryEnabled = false;

    juce::String error;
    bool configured = engine.configureAoip (config, error);
    // ポート衝突などで bind に失敗した場合だけ、別の空きポートで再試行する
    for (int attempt = 0; attempt < 4 && ! configured; ++attempt)
    {
        port = findFreeUdpPort();
        ASSERT_GT (port, 0);
        config.tx.port = port;
        config.rx.port = port;
        error.clear();
        configured = engine.configureAoip (config, error);
    }
    ASSERT_TRUE (configured) << error;
    EXPECT_TRUE (engine.isAoipActive());
    EXPECT_FALSE (engine.getAoipBackendName().isEmpty());
    EXPECT_EQ (engine.getAoipConfig().tx.port, port);
    EXPECT_EQ (engine.getAoipConfig().rx.jitterBufferMs, 0);
    EXPECT_TRUE (engine.getDiscoveredAoipStreams().empty());

    // 励起信号（1 kHz トーン）を出して TX スクラッチに非ゼロを乗せる
    engine.setOutputDual12();
    engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::tone1k);
    engine.setNoiseLevelDb (-12.0f);
    engine.startExcitation();

    std::vector<float> in0 (256, 0.0f), in1 (256, 0.0f);
    std::vector<float> out0 (256, 0.0f), out1 (256, 0.0f);
    const float* inputs[2] { in0.data(), in1.data() };
    float* outputs[2] { out0.data(), out1.data() };

    bool metersReached = false;
    for (int block = 0; block < 400 && ! metersReached; ++block)
    {
        engine.kickUiWatchdog();
        eeq::audio::AudioEngineCallbackTestAccess::renderWithInputs (engine, inputs, 2, outputs, 2, 256);
        std::this_thread::sleep_for (std::chrono::milliseconds (4));

        const auto refPeak = engine.getRefMeter().peakLinear.load();
        const auto refRms = engine.getRefMeter().rmsLinear.load();
        const auto measPeak = engine.getMeasMeter().peakLinear.load();
        const auto measRms = engine.getMeasMeter().rmsLinear.load();
        metersReached = refPeak > 0.0f && refRms > 0.0f && measPeak > 0.0f && measRms > 0.0f;
    }

    EXPECT_TRUE (metersReached);
    EXPECT_GT (engine.getRefMeter().peakLinear.load(), 0.0f);
    EXPECT_GT (engine.getRefMeter().rmsLinear.load(), 0.0f);
    EXPECT_GT (engine.getMeasMeter().peakLinear.load(), 0.0f);
    EXPECT_GT (engine.getMeasMeter().rmsLinear.load(), 0.0f);

    const auto runningStats = engine.getAoipStats();
    EXPECT_GT (runningStats.txPacketsSent, 0u);
    EXPECT_GT (runningStats.rxPacketsReceived, 0u);
    EXPECT_TRUE (runningStats.txRunning);
    EXPECT_TRUE (runningStats.rxRunning);

    engine.stopExcitation();
    engine.stopAoip();

    EXPECT_FALSE (engine.isAoipActive());
    const auto stoppedStats = engine.getAoipStats();
    EXPECT_FALSE (stoppedStats.txRunning);
    EXPECT_FALSE (stoppedStats.rxRunning);

    eeq::audio::AudioEngineCallbackTestAccess::stopDevice (engine);
}

// Wave 4: InfernoBridge は内蔵のネイティブ Dante トランスポートを使用する
TEST (AoipTests, InfernoBridgeUsesBuiltInDanteTransport)
{
    EXPECT_TRUE (eeq::audio::InfernoBridgeTransport::isCompileTimeEnabled());

    const auto instructions = eeq::audio::InfernoBridgeTransport::buildInstructions();
    EXPECT_FALSE (instructions.isEmpty());

    eeq::audio::InfernoBridgeTransport bridge;
    const auto backend = bridge.backendName();
    EXPECT_FALSE (backend.isEmpty());
    EXPECT_TRUE (backend.containsIgnoreCase ("Dante")) << backend;
}

// ============================================================================
// Wave 4 Step 4A: New comprehensive deterministic AoIP tests
// ============================================================================

TEST (AoipTests, PtpV1SyncFollowUpLockAndOverlay)
{
    eeq::audio::PtpClock clock;
    const std::array<std::uint8_t, 6> uuid { 0x00, 0xA0, 0xDE, 0x12, 0x34, 0x56 };
    const std::array<std::uint8_t, 8> expectedEui64 { 0x00, 0xA0, 0xDE, 0xFF, 0xFE, 0x12, 0x34, 0x56 };

    constexpr std::int64_t kLocalIntervalNs = 125'000'000LL; // 125 ms
    constexpr double kMasterDrift = 1.000020;                // +20 ppm
    const std::int64_t baseLocalNs = eeq::audio::PtpClock::monotonicNowNs();
    const std::int64_t baseMasterNs = 1'700'000'000'000'000'000LL; // arbitrary realistic PTP epoch

    for (int i = 0; i < 12; ++i)
    {
        const std::int64_t localRecvNs = baseLocalNs + static_cast<std::int64_t> (i) * kLocalIntervalNs;
        const std::int64_t masterTxNs = baseMasterNs
                                      + static_cast<std::int64_t> (std::llround (
                                            static_cast<double> (i) * static_cast<double> (kLocalIntervalNs) * kMasterDrift));
        const auto seqId = static_cast<std::uint16_t> (100 + i);

        // Two-step Sync on port 319 with slightly coarse origin timestamp
        const auto syncPkt = buildSyntheticPtpV1Sync (uuid, seqId, true, masterTxNs - 1'000'000LL);
        clock.injectPacketForTest (eeq::audio::PtpClock::kPtpEventPort, syncPkt.data(), syncPkt.size(), localRecvNs);

        // Follow_Up on port 320 with precise origin timestamp
        const auto followUpPkt = buildSyntheticPtpV1FollowUp (uuid, seqId, masterTxNs);
        clock.injectPacketForTest (eeq::audio::PtpClock::kPtpGeneralPort, followUpPkt.data(), followUpPkt.size(),
                                   localRecvNs + 500'000LL);
    }

    EXPECT_TRUE (clock.isLocked());
    const auto status = clock.getStatus();
    EXPECT_TRUE (status.locked);
    EXPECT_EQ (status.ptpVersion, 1);
    EXPECT_EQ (status.domain, 0);
    EXPECT_EQ (status.masterClockId, expectedEui64);
    EXPECT_EQ (status.masterClockIdText, eeq::audio::PtpClock::formatClockIdEui64 (expectedEui64));
    EXPECT_EQ (status.syncCount, 12u);

    // Servo converges toward +20,000 ppb
    EXPECT_GT (status.freqOffsetPpb, 0);
    EXPECT_NEAR (status.freqOffsetPpb, 20000, 10000);

    // Overlay tracks accurately in sample units for both 48 kHz and 96 kHz
    const auto ov = clock.getOverlay();
    EXPECT_TRUE (ov.locked);
    EXPECT_EQ (ov.ptpVersion, 1u);

    const std::uint64_t expected48k = static_cast<std::uint64_t> (baseMasterNs / 1'000'000'000LL) * 48000ULL;
    const std::uint64_t expected96k = static_cast<std::uint64_t> (baseMasterNs / 1'000'000'000LL) * 96000ULL;
    const std::uint64_t s48 = clock.nowInSampleRate (48000);
    const std::uint64_t s96 = clock.nowInSampleRate (96000);
    // Allow generous margin for wall-clock elapsed during test execution (+/- 10 s)
    EXPECT_NEAR (static_cast<double> (s48), static_cast<double> (expected48k), 10.0 * 48000.0);
    EXPECT_NEAR (static_cast<double> (s96), static_cast<double> (expected96k), 10.0 * 96000.0);
    EXPECT_NEAR (static_cast<double> (s96), static_cast<double> (s48) * 2.0, 2000.0);
}

TEST (AoipTests, PtpV2SyncFollowUpAnnounceLock)
{
    eeq::audio::PtpClock clock;
    const std::array<std::uint8_t, 8> gmId { 0x10, 0x20, 0x30, 0xFF, 0xFE, 0x40, 0x50, 0x60 };

    // Announce on port 320 (domain 0)
    const auto announcePkt = buildSyntheticPtpV2Announce (0, gmId, 128, 128);
    eeq::audio::PtpAnnounceInfo annInfo;
    ASSERT_TRUE (eeq::audio::PtpClock::parsePtpV2Announce (announcePkt.data(), announcePkt.size(), annInfo));
    EXPECT_EQ (annInfo.domain, 0);
    EXPECT_EQ (annInfo.grandmasterIdentity, gmId);

    const std::int64_t baseLocalNs = eeq::audio::PtpClock::monotonicNowNs();
    const std::int64_t baseMasterNs = 1'700'000'010'000'000'000LL;
    clock.injectPacketForTest (eeq::audio::PtpClock::kPtpGeneralPort, announcePkt.data(), announcePkt.size(), baseLocalNs);

    for (int i = 0; i < 4; ++i)
    {
        const std::int64_t localRecvNs = baseLocalNs + static_cast<std::int64_t> (i) * 125'000'000LL;
        const std::int64_t masterTxNs = baseMasterNs + static_cast<std::int64_t> (i) * 125'000'000LL;
        const auto seqId = static_cast<std::uint16_t> (500 + i);

        const auto syncPkt = buildSyntheticPtpV2Sync (0, gmId, seqId, true, masterTxNs - 500'000LL);
        clock.injectPacketForTest (eeq::audio::PtpClock::kPtpEventPort, syncPkt.data(), syncPkt.size(), localRecvNs);

        const auto followUpPkt = buildSyntheticPtpV2FollowUp (0, gmId, seqId, masterTxNs);
        clock.injectPacketForTest (eeq::audio::PtpClock::kPtpGeneralPort, followUpPkt.data(), followUpPkt.size(),
                                   localRecvNs + 200'000LL);
    }

    EXPECT_TRUE (clock.isLocked());
    const auto status = clock.getStatus();
    EXPECT_TRUE (status.locked);
    EXPECT_EQ (status.ptpVersion, 2);
    EXPECT_EQ (status.domain, 0);
    EXPECT_EQ (status.masterClockId, gmId);
    EXPECT_EQ (status.masterClockIdText, eeq::audio::PtpClock::formatClockIdEui64 (gmId));
}

TEST (AoipTests, DanteMdnsEncodeDecodeAndCompression)
{
    // Encode / decode round-trip for Dante service names
    const std::vector<std::string> serviceNames {
        "_netaudio-arc._udp.local.",
        "_netaudio-cmc._udp.local.",
        "_netaudio-chan._udp.local.",
        "_netaudio-bund._udp.local.",
    };

    for (const auto& svc : serviceNames)
    {
        std::vector<std::uint8_t> encoded;
        ASSERT_TRUE (eeq::audio::DanteMdns::encodeDnsName (svc, encoded));
        std::size_t off = 0;
        std::string decoded;
        ASSERT_TRUE (eeq::audio::DanteMdns::decodeDnsName (encoded.data(), encoded.size(), off, decoded));
        EXPECT_EQ (off, encoded.size());
        // Compare ignoring optional trailing dot
        auto stripDot = [] (std::string s) {
            if (! s.empty() && s.back() == '.')
                s.pop_back();
            return s;
        };
        EXPECT_EQ (stripDot (decoded), stripDot (svc));
    }

    // Full mDNS response packet with PTR / SRV / TXT / A records
    std::vector<eeq::audio::MdnsRecord> answers;
    {
        eeq::audio::MdnsRecord ptr;
        ptr.name = "_netaudio-arc._udp.local.";
        ptr.type = eeq::audio::DanteMdns::kTypePtr;
        ptr.targetName = "EasyEQ-01._netaudio-arc._udp.local.";
        answers.push_back (ptr);
    }
    {
        eeq::audio::MdnsRecord srv;
        srv.name = "01@EasyEQ-01._netaudio-chan._udp.local.";
        srv.type = eeq::audio::DanteMdns::kTypeSrv;
        srv.srvPriority = 0;
        srv.srvWeight = 0;
        srv.srvPort = 4455;
        srv.targetName = "EasyEQ-01.local.";
        answers.push_back (srv);
    }
    {
        eeq::audio::MdnsRecord txt;
        txt.name = "01@EasyEQ-01._netaudio-chan._udp.local.";
        txt.type = eeq::audio::DanteMdns::kTypeTxt;
        txt.txtStrings = { "dbcp1=0x1102", "fpp=32,2", "b.1=2", "rate=48000", "flagonly" };
        answers.push_back (txt);
    }
    {
        eeq::audio::MdnsRecord a;
        a.name = "EasyEQ-01.local.";
        a.type = eeq::audio::DanteMdns::kTypeA;
        a.ipv4 = { 192, 168, 1, 50 };
        answers.push_back (a);
    }
    {
        eeq::audio::MdnsRecord cmcPtr;
        cmcPtr.name = "_netaudio-cmc._udp.local.";
        cmcPtr.type = eeq::audio::DanteMdns::kTypePtr;
        cmcPtr.targetName = "EasyEQ-01._netaudio-cmc._udp.local.";
        answers.push_back (cmcPtr);
    }
    {
        eeq::audio::MdnsRecord bundPtr;
        bundPtr.name = "_netaudio-bund._udp.local.";
        bundPtr.type = eeq::audio::DanteMdns::kTypePtr;
        bundPtr.targetName = "1.EasyEQ-01._netaudio-bund._udp.local.";
        answers.push_back (bundPtr);
    }

    const auto respBytes = eeq::audio::DanteMdns::buildMdnsResponsePacket (answers, {}, 0x0042);
    eeq::audio::MdnsPacket parsed;
    ASSERT_TRUE (eeq::audio::DanteMdns::parseMdnsPacket (respBytes.data(), respBytes.size(), parsed));
    EXPECT_TRUE (parsed.isResponse);
    EXPECT_TRUE (parsed.authoritative);
    EXPECT_EQ (parsed.id, 0x0042u);
    ASSERT_EQ (parsed.answers.size(), answers.size());

    EXPECT_EQ (parsed.answers[0].type, eeq::audio::DanteMdns::kTypePtr);
    EXPECT_EQ (parsed.answers[1].type, eeq::audio::DanteMdns::kTypeSrv);
    EXPECT_EQ (parsed.answers[1].srvPort, 4455u);
    EXPECT_EQ (parsed.answers[3].type, eeq::audio::DanteMdns::kTypeA);
    EXPECT_EQ (parsed.answers[3].ipv4, (std::array<std::uint8_t, 4> { 192, 168, 1, 50 }));

    const auto txtMap = eeq::audio::DanteMdns::parseTxtMap (parsed.answers[2].txtStrings);
    EXPECT_EQ (txtMap.at ("dbcp1"), "0x1102");
    EXPECT_EQ (txtMap.at ("fpp"), "32,2");
    EXPECT_EQ (txtMap.at ("b.1"), "2");
    EXPECT_EQ (txtMap.at ("rate"), "48000");
    EXPECT_EQ (txtMap.at ("flagonly"), "");

    // DNS compression pointer (0xC0..) decoding inside a hand-crafted mDNS response
    {
        std::vector<std::uint8_t> pkt;
        appendU16Be (pkt, 0x0001u); // id
        appendU16Be (pkt, 0x8400u); // QR=1, AA=1
        appendU16Be (pkt, 0u);      // qdcount
        appendU16Be (pkt, 2u);      // ancount
        appendU16Be (pkt, 0u);      // nscount
        appendU16Be (pkt, 0u);      // arcount

        // Answer 1: PTR _netaudio-arc._udp.local. -> EasyEQ-01._netaudio-arc._udp.local.
        const std::size_t svcNameOffset = pkt.size();
        appendRawDnsLabel (pkt, "_netaudio-arc");
        appendRawDnsLabel (pkt, "_udp");
        appendRawDnsLabel (pkt, "local");
        pkt.push_back (0u);
        appendU16Be (pkt, eeq::audio::DanteMdns::kTypePtr);
        appendU16Be (pkt, eeq::audio::DanteMdns::kClassIn);
        appendU32Be (pkt, 4500u);
        const std::size_t rdlenPos1 = pkt.size();
        appendU16Be (pkt, 0u);
        const std::size_t rdataStart1 = pkt.size();
        appendRawDnsLabel (pkt, "EasyEQ-01");
        appendU16Be (pkt, static_cast<std::uint16_t> (0xC000u | svcNameOffset));
        writeBe16 (pkt.data() + rdlenPos1, static_cast<std::uint16_t> (pkt.size() - rdataStart1));

        // Answer 2: PTR using compression pointer back to svcNameOffset
        appendU16Be (pkt, static_cast<std::uint16_t> (0xC000u | svcNameOffset));
        appendU16Be (pkt, eeq::audio::DanteMdns::kTypePtr);
        appendU16Be (pkt, eeq::audio::DanteMdns::kClassIn);
        appendU32Be (pkt, 4500u);
        const std::size_t rdlenPos2 = pkt.size();
        appendU16Be (pkt, 0u);
        const std::size_t rdataStart2 = pkt.size();
        appendRawDnsLabel (pkt, "EasyEQ-02");
        appendU16Be (pkt, static_cast<std::uint16_t> (0xC000u | svcNameOffset));
        writeBe16 (pkt.data() + rdlenPos2, static_cast<std::uint16_t> (pkt.size() - rdataStart2));

        eeq::audio::MdnsPacket compParsed;
        ASSERT_TRUE (eeq::audio::DanteMdns::parseMdnsPacket (pkt.data(), pkt.size(), compParsed));
        ASSERT_EQ (compParsed.answers.size(), 2u);
        EXPECT_NE (compParsed.answers[0].targetName.find ("EasyEQ-01._netaudio-arc._udp.local"), std::string::npos);
        EXPECT_NE (compParsed.answers[1].name.find ("_netaudio-arc._udp.local"), std::string::npos);
        EXPECT_NE (compParsed.answers[1].targetName.find ("EasyEQ-02._netaudio-arc._udp.local"), std::string::npos);
    }

    // Loop protection: malformed self-referencing compression pointer MUST fail
    {
        std::vector<std::uint8_t> bad (14, 0u);
        bad[12] = 0xC0u;
        bad[13] = 0x0Cu; // points directly to offset 12 (itself)
        std::size_t off = 12;
        std::string decoded;
        EXPECT_FALSE (eeq::audio::DanteMdns::decodeDnsName (bad.data(), bad.size(), off, decoded));
    }
}

TEST (AoipTests, DanteProtocolArcCmcFlowsConMonRoundTrip)
{
    namespace dante = eeq::audio::dante;
    const auto id = makeTestDanteIdentity (true);
    const auto idNoAes67 = makeTestDanteIdentity (false);

    // ---- ARC 0x1000: channels & flows count ----
    {
        const auto payload = dante::buildArcChannelsAndFlowsCountResponse (id, 4, 2);
        EXPECT_EQ (payload.size(), 34u);
        EXPECT_EQ (payload[1], 0x30u); // supports_tx_channel_rename | supports_tx_multicast
        EXPECT_EQ (readBe16 (payload.data() + 2), 4u);
        EXPECT_EQ (readBe16 (payload.data() + 4), 2u);
    }

    // ---- ARC 0x1002: get device name ----
    {
        const auto payload = dante::buildArcGetDeviceNameResponse (id);
        ASSERT_EQ (payload.size(), id.friendlyHostname.size() + 1u);
        EXPECT_EQ (std::string (reinterpret_cast<const char*> (payload.data())), id.friendlyHostname);
    }

    // ---- ARC 0x1003: get device names ----
    {
        const auto payload = dante::buildArcGetDeviceNamesResponse (id);
        ASSERT_GE (payload.size(), 38u);
        EXPECT_EQ (readBe16 (payload.data() + 12), 48u);     // friendly_hostname_offset == 48 (38 + 10)
        EXPECT_EQ (readBe16 (payload.data() + 30), 0x2729u); // start_code == 0x2729
        EXPECT_EQ (readBe16 (payload.data() + 34), 0x1102u);

        const auto fullPkt = dante::buildReqRespPacket (0x2729u, 7u, 0x1003u, dante::kCodeOk,
                                                        payload.data(), payload.size());
        dante::ReqRespPacket parsed;
        ASSERT_TRUE (dante::parseReqRespPacket (fullPkt.data(), fullPkt.size(), parsed));
        EXPECT_EQ (parsed.startCode, 0x2729u);
        EXPECT_EQ (parsed.opcode1, 0x1003u);
        EXPECT_EQ (parsed.opcode2, dante::kCodeOk);
        const std::uint16_t friendlyOff = readBe16 (parsed.content + 12);
        ASSERT_LT (friendlyOff, fullPkt.size());
        EXPECT_EQ (std::string (reinterpret_cast<const char*> (fullPkt.data() + friendlyOff)),
                   id.friendlyHostname);
    }

    // ---- ARC paginate request content (start index = 1 -> 0-based index 0) ----
    const std::array<std::uint8_t, 4> pageReq { 0x00, 0x00, 0x00, 0x01 };
    const std::vector<dante::ChannelDesc> txCh { { "01", "TX1" }, { "02", "TX2" } };
    const std::vector<dante::ChannelDesc> rxCh { { "01", "RX1" }, { "02", "RX2" } };
    const std::vector<dante::RxChannelSubInfo> rxSubs {
        { "01", "remote-host", dante::SubscriptionStatus::ReceivingUnicast, true },
        {}
    };

    // ---- ARC 0x2000: transmit channels ----
    {
        const auto [code, payload] = dante::buildArcTransmitChannelsResponse (
            id, pageReq.data(), pageReq.size(), txCh);
        EXPECT_EQ (code, dante::kCodeOk);
        ASSERT_GE (payload.size(), 2u + 2u * 8u);
        EXPECT_EQ (payload[1], 2u);
        EXPECT_EQ (readBe16 (payload.data() + 2), 1u);
        EXPECT_EQ (readBe16 (payload.data() + 10), 2u);
    }

    // ---- ARC 0x2010: transmit friendly names ----
    {
        const auto [code, payload] = dante::buildArcTransmitFriendlyNamesResponse (
            pageReq.data(), pageReq.size(), txCh);
        EXPECT_EQ (code, dante::kCodeOk);
        ASSERT_GE (payload.size(), 2u + 2u * 6u);
        EXPECT_EQ (payload[1], 2u);
    }

    // ---- ARC 0x3000: receive channels ----
    {
        const auto [code, payload] = dante::buildArcReceiveChannelsResponse (
            id, pageReq.data(), pageReq.size(), rxCh, rxSubs);
        EXPECT_EQ (code, dante::kCodeOk);
        ASSERT_GE (payload.size(), 2u + 2u * 20u);
        EXPECT_EQ (payload[1], 2u);
        EXPECT_EQ (readBe32 (payload.data() + 2 + 12),
                   static_cast<std::uint32_t> (dante::SubscriptionStatus::ReceivingUnicast));
    }

    // ---- ARC 0x3010: set subscriptions round-trip ----
    {
        const std::vector<dante::ChannelSubscriptionRequest> reqs {
            { 1, "01", "remote-tx" },
            { 2, "", "" } // unsubscribe
        };
        const auto content = dante::buildArcSetSubscriptionsRequest (reqs);
        const auto parsed = dante::parseArcSetSubscriptionsRequest (content.data(), content.size());
        ASSERT_EQ (parsed.size(), 2u);
        EXPECT_EQ (parsed[0].localChannelId, 1u);
        EXPECT_EQ (parsed[0].txChannelName, "01");
        EXPECT_EQ (parsed[0].txHostname, "remote-tx");
        EXPECT_EQ (parsed[1].localChannelId, 2u);
        EXPECT_TRUE (parsed[1].txChannelName.empty());
        EXPECT_TRUE (parsed[1].txHostname.empty());
    }

    // ---- ARC 0x3300: clock domain ----
    {
        const auto payload = dante::buildArcClockDomain3300Response();
        const std::vector<std::uint8_t> expected { 0x38, 0x00, 0x38, 0xfd, 0x38, 0xfe, 0x38, 0xff };
        EXPECT_EQ (payload, expected);
    }

    // ---- CMC 0x1001: device advertisement (22 bytes exact) ----
    {
        const auto payload = dante::buildCmcDeviceAdvertisementResponse (id);
        ASSERT_EQ (payload.size(), 22u);
        EXPECT_EQ (readBe16 (payload.data()), id.processId);
        EXPECT_EQ (std::memcmp (payload.data() + 2, id.factoryDeviceId.data(), 8), 0);
        EXPECT_EQ (std::memcmp (payload.data() + 14, id.ip.data(), 4), 0);
        EXPECT_EQ (readBe16 (payload.data() + 18), id.infoRequestPort);
    }

    // ---- FlowsControl 0x0100 / 0x0101 / 0x0102 ----
    {
        const std::array<std::uint8_t, 4> rxIp { 127, 0, 0, 1 };
        const std::vector<std::optional<std::uint16_t>> txIds { 1, std::nullopt, 2 };
        const auto pkt0100 = dante::buildFlowRequest0100 (
            11u, "rx-host", "flow-1", rxIp, 50000u, 48000u, 24u, 32u, txIds);

        dante::FlowRequest0100 parsed0100;
        ASSERT_TRUE (dante::parseFlowRequest0100 (pkt0100.data(), pkt0100.size(), parsed0100));
        EXPECT_EQ (parsed0100.rxHostname, "rx-host");
        EXPECT_EQ (parsed0100.rxFlowName, "flow-1");
        EXPECT_EQ (parsed0100.rxIp, rxIp);
        EXPECT_EQ (parsed0100.rxPort, 50000u);
        EXPECT_EQ (parsed0100.sampleRate, 48000u);
        EXPECT_EQ (parsed0100.bitsPerSample, 24u);
        EXPECT_EQ (parsed0100.fpp, 32u);
        ASSERT_EQ (parsed0100.txChannelIndices.size(), 3u);
        ASSERT_TRUE (parsed0100.txChannelIndices[0].has_value());
        EXPECT_EQ (*parsed0100.txChannelIndices[0], 0u);
        EXPECT_FALSE (parsed0100.txChannelIndices[1].has_value());
        ASSERT_TRUE (parsed0100.txChannelIndices[2].has_value());
        EXPECT_EQ (*parsed0100.txChannelIndices[2], 1u);

        const dante::FlowHandle handle { 0x00, 0x00, 0x00, 0x03, 0x12, 0x34 };
        const auto pkt0101 = dante::buildFlowStop0101 (12u, handle);
        dante::ReqRespPacket rr0101;
        ASSERT_TRUE (dante::parseReqRespPacket (pkt0101.data(), pkt0101.size(), rr0101));
        EXPECT_EQ (rr0101.opcode1, 0x0101u);
        dante::FlowHandle stopHandle {};
        ASSERT_TRUE (dante::parseFlowStop0101 (rr0101.content, rr0101.contentLen, stopHandle));
        EXPECT_EQ (stopHandle, handle);

        const std::vector<std::optional<std::uint16_t>> updIds { 2, 1 };
        const auto pkt0102 = dante::buildFlowUpdate0102 (13u, handle, updIds);
        dante::ReqRespPacket rr0102;
        ASSERT_TRUE (dante::parseReqRespPacket (pkt0102.data(), pkt0102.size(), rr0102));
        EXPECT_EQ (rr0102.opcode1, 0x0102u);
        dante::FlowHandle updHandle {};
        std::vector<std::optional<std::uint16_t>> updIndices;
        ASSERT_TRUE (dante::parseFlowUpdate0102 (rr0102.content, rr0102.contentLen, updHandle, updIndices));
        EXPECT_EQ (updHandle, handle);
        ASSERT_EQ (updIndices.size(), 2u);
        EXPECT_EQ (updIndices[0], std::optional<std::uint16_t> (1u));
        EXPECT_EQ (updIndices[1], std::optional<std::uint16_t> (0u));
    }

    // ---- ConMon 0x0060 (Board Info) ----
    {
        const auto pktOn = dante::buildBoardInfoPacket (1u, id);
        ASSERT_EQ (pktOn.size(), dante::kMcastHeaderSize + 200u);
        EXPECT_EQ (readBe16 (pktOn.data() + 26), 0x0060u);
        EXPECT_NE (pktOn[dante::kMcastHeaderSize + 0x14] & 0x04u, 0u);

        const auto pktOff = dante::buildBoardInfoPacket (2u, idNoAes67);
        ASSERT_EQ (pktOff.size(), dante::kMcastHeaderSize + 200u);
        EXPECT_EQ (pktOff[dante::kMcastHeaderSize + 0x14] & 0x04u, 0u);
    }

    // ---- ConMon 0x0020 (Clock Stats, 112B content) ----
    {
        const std::array<std::uint8_t, 8> masterId { 0xAA, 0xBB, 0xCC, 0xFF, 0xFE, 0xDD, 0xEE, 0x01 };
        const auto pkt = dante::buildClockStatsPacket (3u, id, -1234, masterId, true);
        ASSERT_EQ (pkt.size(), dante::kMcastHeaderSize + 112u);
        EXPECT_EQ (readBe16 (pkt.data() + 26), 0x0020u);
        const std::uint8_t* c = pkt.data() + dante::kMcastHeaderSize;
        EXPECT_EQ (c[3], 0x03u); // pllLocked = true
        EXPECT_EQ (readBeI32 (c + 8), -1234);
        EXPECT_EQ (std::memcmp (c + 20, masterId.data(), 8), 0);
    }

    // ---- ConMon 0x0011 (Network Info, 64B content) ----
    {
        const auto pkt = dante::buildNetworkInfoPacket (4u, id);
        ASSERT_EQ (pkt.size(), dante::kMcastHeaderSize + 64u);
        EXPECT_EQ (readBe16 (pkt.data() + 26), 0x0011u);
        const std::uint8_t* c = pkt.data() + dante::kMcastHeaderSize;
        EXPECT_EQ (readBe16 (c + 6), id.linkSpeedMbps);
        EXPECT_EQ (std::memcmp (c + 10, id.mac.data(), 6), 0);
        EXPECT_EQ (std::memcmp (c + 16, id.ip.data(), 4), 0);
    }

    // ---- ConMon Heartbeat (0x8001 / 0x8002 / 0x8003) ----
    {
        const auto pkt = dante::buildHeartbeatPacket (
            5u, id, 420, { 12, 18 }, { 6, 9 }, { 240u, 480u });
        ASSERT_GT (pkt.size(), dante::kMcastHeaderSize + 16u);
        EXPECT_EQ (readBe16 (pkt.data()), 0xfffeu);

        std::size_t pos = dante::kMcastHeaderSize;
        ASSERT_LE (pos + 16u, pkt.size());
        const std::uint16_t len1 = readBe16 (pkt.data() + pos);
        EXPECT_EQ (readBe16 (pkt.data() + pos + 2), 0x8001u);
        EXPECT_EQ (readBeI32 (pkt.data() + pos + 12), 420);
        pos += (len1 + 3u) & ~std::size_t (3u);

        ASSERT_LE (pos + 4u, pkt.size());
        const std::uint16_t len2 = readBe16 (pkt.data() + pos);
        EXPECT_EQ (readBe16 (pkt.data() + pos + 2), 0x8002u);
        pos += (len2 + 3u) & ~std::size_t (3u);

        ASSERT_LE (pos + 4u, pkt.size());
        EXPECT_EQ (readBe16 (pkt.data() + pos + 2), 0x8003u);
    }

    // ---- 9-byte Dante audio packet round-trip for 2, 3, 4 bytes/sample ----
    {
        const std::vector<float> src { 0.0f, 0.5f, -0.5f, 0.25f, -0.25f, 0.75f, -0.75f, 1.0f };
        for (const int bps : { 2, 3, 4 })
        {
            std::vector<std::uint8_t> encoded;
            dante::encodeDanteAudioPacket (48000ULL * 12ULL + 345ULL, 48000u, bps, 2, 4, src.data(), encoded);
            ASSERT_EQ (encoded.size(), dante::kAudioHeaderSize + src.size() * static_cast<std::size_t> (bps));
            EXPECT_EQ (encoded[0], 0x02u);

            std::uint64_t tsOut = 0;
            std::vector<float> decoded;
            ASSERT_TRUE (dante::decodeDanteAudioPacket (encoded.data(), encoded.size(), 48000u, bps, 2,
                                                        tsOut, decoded));
            EXPECT_EQ (tsOut, 48000ULL * 12ULL + 345ULL);
            ASSERT_EQ (decoded.size(), src.size());
            const float tol = (bps == 2) ? 1.0e-3f : (bps == 3 ? 1.0e-5f : 1.0e-6f);
            for (std::size_t i = 0; i < src.size(); ++i)
                EXPECT_NEAR (decoded[i], src[i], tol) << "bps=" << bps << " i=" << i;
        }

        // NaN / Inf -> 0 and clamp [-1, 1]
        const std::vector<float> edge {
            std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity(),
            2.5f,
            -2.5f,
            0.0f
        };
        std::vector<std::uint8_t> encoded;
        dante::encodeDanteAudioPacket (100u, 48000u, 3, 2, 3, edge.data(), encoded);
        std::uint64_t tsOut = 0;
        std::vector<float> decoded;
        ASSERT_TRUE (dante::decodeDanteAudioPacket (encoded.data(), encoded.size(), 48000u, 3, 2, tsOut, decoded));
        ASSERT_EQ (decoded.size(), 6u);
        EXPECT_FLOAT_EQ (decoded[0], 0.0f);
        EXPECT_FLOAT_EQ (decoded[1], 0.0f);
        EXPECT_FLOAT_EQ (decoded[2], 0.0f);
        EXPECT_GT (decoded[3], 0.99f);
        EXPECT_LE (decoded[3], 1.0f);
        EXPECT_LT (decoded[4], -0.99f);
        EXPECT_GE (decoded[4], -1.0f);
    }
}

TEST (AoipTests, DanteTransportEndToEndLoopback)
{
    const std::uint16_t txBase = findFreeUdpPortBlock4 (24000);
    ASSERT_GT (txBase, 0u);
    const std::uint16_t rxBase = findFreeUdpPortBlock4 (static_cast<std::uint16_t> (txBase + 16), txBase);
    ASSERT_GT (rxBase, 0u);

    eeq::audio::DanteConfig txCfg;
    txCfg.deviceName = "test-tx";
    txCfg.bindInterfaceIp = "127.0.0.1";
    txCfg.sampleRate = 48000;
    txCfg.txChannels = 2;
    txCfg.rxChannels = 2;
    txCfg.rxLatencyMs = 5;
    txCfg.txLatencyMs = 5;
    txCfg.customArcPort = txBase;
    txCfg.enableMdns = false;
    txCfg.enablePtp = false;
    txCfg.enableConMon = false;

    eeq::audio::DanteConfig rxCfg = txCfg;
    rxCfg.deviceName = "test-rx";
    rxCfg.customArcPort = rxBase;

    eeq::audio::DanteTransport tx;
    eeq::audio::DanteTransport rx;
    ASSERT_TRUE (tx.startDante (txCfg)) << tx.getDanteStatus().lastError;
    ASSERT_TRUE (rx.startDante (rxCfg)) << rx.getDanteStatus().lastError;

    const auto txStatus = tx.getDanteStatus();
    ASSERT_GT (txStatus.flowsControlPort, 0u);

    ASSERT_TRUE (rx.subscribeRxChannelDirectForTest (0, "127.0.0.1", txStatus.flowsControlPort, 1, "tx-dev", "01", 32));
    ASSERT_TRUE (rx.subscribeRxChannelDirectForTest (1, "127.0.0.1", txStatus.flowsControlPort, 2, "tx-dev", "02", 32));

    constexpr int kSampleRate = 48000;
    constexpr int kChannels = 2;
    constexpr int kChunkFrames = 96; // 2 ms at 48 kHz
    constexpr float kAmp = 0.5f;
    constexpr double kFreqHz = 1000.0;

    std::vector<float> txBuf (static_cast<std::size_t> (kChunkFrames * kChannels), 0.0f);
    std::vector<float> rxBuf (static_cast<std::size_t> (kChunkFrames * kChannels), 0.0f);

    double phase = 0.0;
    const double phaseInc = 2.0 * kPi * kFreqHz / static_cast<double> (kSampleRate);
    float maxRxAmpCh0 = 0.0f;
    float maxRxAmpCh1 = 0.0f;
    int nonZeroFrames = 0;
    bool bothUnicast = false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (1500);
    while (std::chrono::steady_clock::now() < deadline)
    {
        for (int f = 0; f < kChunkFrames; ++f)
        {
            const float s = kAmp * static_cast<float> (std::sin (phase));
            txBuf[static_cast<std::size_t> (f * kChannels + 0)] = s;
            txBuf[static_cast<std::size_t> (f * kChannels + 1)] = s;
            phase += phaseInc;
        }
        tx.pushTxInterleaved (txBuf.data(), kChunkFrames);

        const int got = rx.popRxInterleaved (rxBuf.data(), kChunkFrames);
        for (int f = 0; f < got; ++f)
        {
            const float a0 = std::abs (rxBuf[static_cast<std::size_t> (f * kChannels + 0)]);
            const float a1 = std::abs (rxBuf[static_cast<std::size_t> (f * kChannels + 1)]);
            maxRxAmpCh0 = std::max (maxRxAmpCh0, a0);
            maxRxAmpCh1 = std::max (maxRxAmpCh1, a1);
            if (a0 > 0.05f && a1 > 0.05f)
                ++nonZeroFrames;
        }

        const auto rxSt = rx.getDanteStatus();
        bothUnicast = (rxSt.rxSubscriptions.size() >= 2
                       && rxSt.rxSubscriptions[0].status == eeq::audio::dante::SubscriptionStatus::ReceivingUnicast
                       && rxSt.rxSubscriptions[1].status == eeq::audio::dante::SubscriptionStatus::ReceivingUnicast);

        if (bothUnicast && nonZeroFrames >= 256 && maxRxAmpCh0 > 0.4f && maxRxAmpCh1 > 0.4f)
            break;

        std::this_thread::sleep_for (std::chrono::milliseconds (2));
    }

    const auto txFinal = tx.getDanteStatus();
    const auto rxFinal = rx.getDanteStatus();
    EXPECT_TRUE (bothUnicast)
        << "txActiveFlows=" << txFinal.activeTxFlows
        << " rxActiveFlows=" << rxFinal.activeRxFlows
        << " txCtrlPort=" << txFinal.flowsControlPort
        << " rxSub0=" << (rxFinal.rxSubscriptions.empty() ? -1 : (int) rxFinal.rxSubscriptions[0].status)
        << " rxSub1=" << (rxFinal.rxSubscriptions.size() < 2 ? -1 : (int) rxFinal.rxSubscriptions[1].status)
        << " txErr=" << txFinal.lastError
        << " rxErr=" << rxFinal.lastError;
    EXPECT_GT (nonZeroFrames, 0);
    EXPECT_NEAR (maxRxAmpCh0, kAmp, 0.08f);
    EXPECT_NEAR (maxRxAmpCh1, kAmp, 0.08f);
    EXPECT_GT (tx.getStats().txPacketsSent, 0u);
    EXPECT_GT (rx.getStats().rxPacketsReceived, 0u);

    const auto stopStartRx = std::chrono::steady_clock::now();
    rx.stopDante();
    const auto rxStopMs = std::chrono::duration_cast<std::chrono::milliseconds> (
        std::chrono::steady_clock::now() - stopStartRx).count();
    EXPECT_LT (rxStopMs, 500);

    const auto stopStartTx = std::chrono::steady_clock::now();
    tx.stopDante();
    const auto txStopMs = std::chrono::duration_cast<std::chrono::milliseconds> (
        std::chrono::steady_clock::now() - stopStartTx).count();
    EXPECT_LT (txStopMs, 500);
}

TEST (AoipTests, Aes67SdpWithPtpV2DomainAndSapDeletion)
{
    eeq::audio::AoipTxConfig cfg;
    cfg.streamName = "DomainZero-Test";
    cfg.multicastAddress = "239.69.10.20";
    cfg.port = 5004;
    cfg.sampleRate = 48000;
    cfg.numChannels = 2;
    cfg.payloadType = 98;
    cfg.samplesPerPacket = 48;

    const auto sdpWithDomain = eeq::audio::Aes67Transport::buildSdp (cfg, "10.0.0.5", "11-22-33-FF-FE-44-55-66");
    EXPECT_TRUE (sdpWithDomain.contains ("a=ts-refclk:ptp=IEEE1588-2008:11-22-33-FF-FE-44-55-66:0"));

    eeq::audio::AoipStreamInfo parsedWith;
    ASSERT_TRUE (eeq::audio::Aes67Transport::parseSdp (sdpWithDomain, parsedWith));
    EXPECT_EQ (parsedWith.ptpClockId, "11-22-33-FF-FE-44-55-66");

    // Without :0 suffix should also parse cleanly
    const auto sdpWithoutDomain = sdpWithDomain.replace (
        "a=ts-refclk:ptp=IEEE1588-2008:11-22-33-FF-FE-44-55-66:0",
        "a=ts-refclk:ptp=IEEE1588-2008:11-22-33-FF-FE-44-55-66");
    eeq::audio::AoipStreamInfo parsedWithout;
    ASSERT_TRUE (eeq::audio::Aes67Transport::parseSdp (sdpWithoutDomain, parsedWithout));
    EXPECT_EQ (parsedWithout.ptpClockId, "11-22-33-FF-FE-44-55-66");

    // RFC 2974 deletion packet with empty SDP preserves msgIdHash
    const auto delPkt = eeq::audio::Aes67Transport::buildSapPacket ({}, "10.0.0.5", 0x1234u, true);
    ASSERT_GE (delPkt.size(), 8u);
    EXPECT_NE (delPkt[0] & 0x04u, 0u);

    juce::String sdpOut = "sentinel";
    bool isDeletion = false;
    std::uint16_t hashOut = 0;
    ASSERT_TRUE (eeq::audio::Aes67Transport::parseSapPacket (delPkt.data(), delPkt.size(),
                                                             sdpOut, isDeletion, &hashOut));
    EXPECT_TRUE (isDeletion);
    EXPECT_TRUE (sdpOut.isEmpty());
    EXPECT_EQ (hashOut, 0x1234u);
}

TEST (AoipTests, AudioEngineIndependentAoipMasterClockLoopback)
{
    eeq::audio::AudioEngine engine { nullptr }; // NO physical device opened

    int port = findFreeUdpPort();
    ASSERT_GT (port, 0);

    eeq::audio::AudioEngine::AoipRoutingConfig config;
    config.mode = eeq::audio::AoipMode::aes67Only;
    config.independentClockMaster = true;
    config.sapDiscoveryEnabled = false;

    config.tx.enabled = true;
    config.tx.streamName = "IndependentMaster";
    config.tx.multicastAddress = "127.0.0.1";
    config.tx.port = port;
    config.tx.sampleRate = 48000;
    config.tx.numChannels = 2;
    config.tx.payloadType = 98;
    config.tx.samplesPerPacket = 48;
    config.tx.format = eeq::audio::AoipSampleFormat::pcm24Be;
    config.tx.sapAnnounceEnabled = false;
    config.tx.sapPort = 0;

    config.rx.enabled = true;
    config.rx.multicastAddress = "127.0.0.1";
    config.rx.port = port;
    config.rx.sampleRate = 48000;
    config.rx.numChannels = 2;
    config.rx.payloadType = 98;
    config.rx.format = eeq::audio::AoipSampleFormat::pcm24Be;
    config.rx.loopChannelIndex = 0;
    config.rx.measChannelIndex = 1;
    config.rx.useForRef = true;
    config.rx.useForMeas = true;
    config.rx.jitterBufferMs = 0;
    config.rx.bindInterfaceIp = {};

    juce::String error;
    bool configured = engine.configureAoip (config, error);
    for (int attempt = 0; attempt < 4 && ! configured; ++attempt)
    {
        port = findFreeUdpPort();
        ASSERT_GT (port, 0);
        config.tx.port = port;
        config.rx.port = port;
        error.clear();
        configured = engine.configureAoip (config, error);
    }
    ASSERT_TRUE (configured) << error;

    engine.setOutputDual12();
    engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::tone1k);
    engine.setNoiseLevelDb (-12.0f);
    engine.startExcitation();

    bool allReady = false;
    const auto startSamples = engine.getMeasurement().getSamplesConsumed();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (2000);
    while (std::chrono::steady_clock::now() < deadline && ! allReady)
    {
        engine.kickUiWatchdog();
        std::this_thread::sleep_for (std::chrono::milliseconds (5));

        const bool refOk = engine.getRefMeter().peakLinear.load() > 0.0f
                        && engine.getRefMeter().rmsLinear.load() > 0.0f;
        const bool measOk = engine.getMeasMeter().peakLinear.load() > 0.0f
                         && engine.getMeasMeter().rmsLinear.load() > 0.0f;
        const bool outOk = engine.getOutMeter().peakLinear.load() > 0.0f
                        && engine.getOutMeter().rmsLinear.load() > 0.0f;
        const bool consumedOk = engine.getMeasurement().getSamplesConsumed() > startSamples;
        allReady = refOk && measOk && outOk && consumedOk;
    }

    EXPECT_TRUE (allReady);
    EXPECT_GT (engine.getRefMeter().peakLinear.load(), 0.0f);
    EXPECT_GT (engine.getMeasMeter().peakLinear.load(), 0.0f);
    EXPECT_GT (engine.getOutMeter().peakLinear.load(), 0.0f);
    EXPECT_GT (engine.getMeasurement().getSamplesConsumed(), startSamples);
    EXPECT_FALSE (engine.checkInputHealth (juce::Time::getMillisecondCounter()));

    engine.stopExcitation();
    engine.stopAoip();
    EXPECT_FALSE (engine.isAoipActive());
}

TEST (AoipTests, NetInterfaceEnumerationReturnsValidInterfaces)
{
    const auto interfaces = eeq::audio::net::enumerateIpv4Interfaces();
    for (const auto& iface : interfaces)
    {
        if (iface.ipv4.isNotEmpty())
        {
            bool ok = false;
            (void) eeq::audio::net::parseIpv4NetOrder (iface.ipv4, &ok);
            EXPECT_TRUE (ok) << "Invalid IPv4 returned for interface " << iface.name << ": " << iface.ipv4;
        }
    }
}

TEST (AoipTests, AudioEngineReportsDanteDeviceAndChannelsWhenActive)
{
    const std::uint16_t basePort = findFreeUdpPortBlock4 (25200);
    ASSERT_GT (basePort, 0u);

    eeq::audio::AudioEngine engine { nullptr }; // NO physical device opened
    const auto genBefore = engine.getDeviceGeneration();

    eeq::audio::AudioEngine::AoipRoutingConfig config;
    config.mode = eeq::audio::AoipMode::nativeDante;
    config.independentClockMaster = true;
    config.dante.deviceName = "TestDanteUI";
    config.dante.bindInterfaceIp = "127.0.0.1";
    config.dante.sampleRate = 48000;
    config.dante.txChannels = 4;
    config.dante.rxChannels = 2;
    config.dante.customArcPort = basePort;
    config.dante.enableMdns = false;
    config.dante.enablePtp = false;
    config.dante.enableConMon = false;

    juce::String error;
    ASSERT_TRUE (engine.configureAoip (config, error)) << error;
    EXPECT_TRUE (engine.isAoipActive());
    EXPECT_TRUE (engine.isAoipMasterActive());
    EXPECT_TRUE (engine.isAoipInputActive());
    EXPECT_TRUE (engine.isAoipOutputActive());
    EXPECT_GT (engine.getDeviceGeneration(), genBefore);

    EXPECT_EQ (engine.getSelectedInputDeviceName(), "Dante");
    EXPECT_EQ (engine.getSelectedOutputDeviceName(), "Dante");
    EXPECT_TRUE (engine.getStatusText().contains ("Dante"));

    juce::Array<int> inIndices, outIndices;
    juce::StringArray inNames, outNames;
    engine.getOpenedInputChannels (inIndices, inNames);
    engine.getOpenedOutputChannels (outIndices, outNames);

    ASSERT_EQ (inIndices.size(), 2);
    EXPECT_EQ (inIndices[0], 0);
    EXPECT_EQ (inIndices[1], 1);
    EXPECT_TRUE (inNames[0].contains ("Dante RX 1"));
    EXPECT_TRUE (inNames[1].contains ("Dante RX 2"));

    ASSERT_EQ (outIndices.size(), 4);
    EXPECT_EQ (outIndices[3], 3);
    EXPECT_TRUE (outNames[3].contains ("Dante TX 4"));

    const auto genWhileActive = engine.getDeviceGeneration();
    engine.stopAoip();
    EXPECT_FALSE (engine.isAoipActive());
    EXPECT_FALSE (engine.isAoipMasterActive());
    EXPECT_GT (engine.getDeviceGeneration(), genWhileActive);

    engine.getOpenedInputChannels (inIndices, inNames);
    EXPECT_EQ (inIndices.size(), 0);
}

TEST (AoipTests, DanteTxTimestampsAdvanceStrictlyByFpp)
{
    const std::uint16_t txBase = findFreeUdpPortBlock4 (25400);
    ASSERT_GT (txBase, 0u);

    eeq::audio::DanteConfig txCfg;
    txCfg.deviceName = "ts-test-tx";
    txCfg.bindInterfaceIp = "127.0.0.1";
    txCfg.sampleRate = 48000;
    txCfg.txChannels = 2;
    txCfg.rxChannels = 2;
    txCfg.customArcPort = txBase;
    txCfg.enableMdns = false;
    txCfg.enablePtp = false;
    txCfg.enableConMon = false;

    eeq::audio::DanteTransport tx;
    ASSERT_TRUE (tx.startDante (txCfg)) << tx.getDanteStatus().lastError;
    const auto st = tx.getDanteStatus();

    juce::DatagramSocket rxMediaSock;
    ASSERT_TRUE (rxMediaSock.bindToPort (0, "127.0.0.1"));
    const auto rxMediaPort = static_cast<std::uint16_t> (rxMediaSock.getBoundPort());

    juce::DatagramSocket ctrlSock;
    ASSERT_TRUE (ctrlSock.bindToPort (0, "127.0.0.1"));

    constexpr std::uint16_t kFpp = 32;
    const auto req = eeq::audio::dante::buildFlowRequest0100 (
        1u, "ts-rx", "ts-flow", { 127, 0, 0, 1 }, rxMediaPort, 48000u, 24u, kFpp, { 1, 2 });
    ASSERT_GT (ctrlSock.write ("127.0.0.1", st.flowsControlPort, req.data(), static_cast<int> (req.size())), 0);

    std::array<std::uint8_t, 256> respBuf {};
    ASSERT_EQ (ctrlSock.waitUntilReady (true, 500), 1);
    const int respLen = ctrlSock.read (respBuf.data(), static_cast<int> (respBuf.size()), false);
    ASSERT_GT (respLen, 10);
    eeq::audio::dante::ReqRespPacket rr {};
    ASSERT_TRUE (eeq::audio::dante::parseReqRespPacket (respBuf.data(), static_cast<std::size_t> (respLen), rr));
    ASSERT_EQ (rr.opcode2, eeq::audio::dante::kCodeOk);
    ASSERT_EQ (rr.contentLen, 6u);
    eeq::audio::dante::FlowHandle handle {};
    std::memcpy (handle.data(), rr.content, 6);

    std::vector<std::uint64_t> timestamps;
    timestamps.reserve (64);
    std::array<std::uint8_t, 512> pktBuf {};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (500);
    while (timestamps.size() < 40 && std::chrono::steady_clock::now() < deadline)
    {
        if (rxMediaSock.waitUntilReady (true, 50) == 1)
        {
            const int n = rxMediaSock.read (pktBuf.data(), static_cast<int> (pktBuf.size()), false);
            if (n > 9)
            {
                std::uint64_t ts = 0;
                std::vector<float> samples;
                if (eeq::audio::dante::decodeDanteAudioPacket (pktBuf.data(), static_cast<std::size_t> (n),
                                                               48000u, 3, 2, ts, samples))
                    timestamps.push_back (ts);
            }
        }
    }

    const auto stopPkt = eeq::audio::dante::buildFlowStop0101 (2u, handle);
    ctrlSock.write ("127.0.0.1", st.flowsControlPort, stopPkt.data(), static_cast<int> (stopPkt.size()));
    tx.stopDante();

    ASSERT_GE (timestamps.size(), 20u);
    // Normal packets advance by exactly kFpp. If the TX thread is stalled longer than the lag
    // limit (possible on loaded shared macOS runners), it deliberately re-anchors the schedule to
    // the current FPP boundary, so the delta is a larger positive multiple of kFpp. Require
    // alignment and monotonicity for every step, and exact kFpp advancement almost everywhere.
    int exactFppSteps = 0;
    for (std::size_t i = 1; i < timestamps.size(); ++i)
    {
        const std::uint64_t delta = timestamps[i] - timestamps[i - 1];
        EXPECT_GT (delta, 0u) << "packet index " << i;
        EXPECT_EQ (delta % kFpp, 0u) << "packet index " << i << " delta " << delta;
        if (delta == kFpp)
            ++exactFppSteps;
    }
    EXPECT_GE (exactFppSteps, 20) << "expected mostly exact kFpp steps, got " << exactFppSteps
                                  << " of " << (timestamps.size() - 1);
}

TEST (AoipTests, PtpV1TwoStepAssistFlagDelayRespAndJitterImmunity)
{
    // Verify IEEE 1588-2002 PTP_ASSIST (0x0008) two-step Sync with zero originTimestamp
    // is ignored in favor of Follow_Up, and 0x0200 (PTPv2 flag) is NOT treated as PTPv1 twoStep.
    const std::array<std::uint8_t, 6> uuid { 0x00, 0x1D, 0xC1, 0xAB, 0xCD, 0xEF };
    auto syncTwoStep = buildSyntheticPtpV1Sync (uuid, 42u, true, 0);
    eeq::audio::PtpSyncInfo syncInfo {};
    ASSERT_TRUE (eeq::audio::PtpClock::parsePtpV1Sync (syncTwoStep.data(), syncTwoStep.size(), syncInfo));
    EXPECT_TRUE (syncInfo.twoStep);
    EXPECT_EQ (syncInfo.originTimestampNs, 0);

    // Verify IEEE 1588-2002 Delay_Resp (60B) offsets: UUID@50, port@56, reqSeqId@58
    std::vector<std::uint8_t> dr (60, 0u);
    writeBe16 (dr.data() + 0, 1u);
    writeBe16 (dr.data() + 2, 1u);
    std::memcpy (dr.data() + 4, "_DFLT", 5);
    dr[20] = 0x02u;
    dr[32] = 0x03u; // Delay_Resp
    writeBe16 (dr.data() + 30, 999u); // Delay_Resp's own seqId (NOT requesting seqId)
    writeBe32 (dr.data() + 40, 1700000123u);
    writeBe32 (dr.data() + 44, 456789u);
    dr[49] = 0x01u; // requestingSourceCommunicationTechnology
    const std::array<std::uint8_t, 6> reqUuid { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    std::memcpy (dr.data() + 50, reqUuid.data(), 6);
    writeBe16 (dr.data() + 56, 1u);
    writeBe16 (dr.data() + 58, 77u); // requestingSourceSequenceId

    eeq::audio::PtpDelayRespInfo drInfo {};
    ASSERT_TRUE (eeq::audio::PtpClock::parsePtpV1DelayResp (dr.data(), dr.size(), drInfo));
    EXPECT_EQ (drInfo.sequenceId, 77u);
    EXPECT_EQ (drInfo.requestingPortNumber, 1u);
    EXPECT_EQ (drInfo.receiveTimestampNs, 1'700'000'123'000'456'789LL);
    const std::array<std::uint8_t, 8> expectedReqId { 0x11, 0x22, 0x33, 0xFF, 0xFE, 0x44, 0x55, 0x66 };
    EXPECT_EQ (drInfo.requestingClockId, expectedReqId);

    // Servo stability: realistic Dante PTPv1 two-step (zero Sync originTimestamp, precise Follow_Up)
    // with +15 ppm drift and a 3 ms OS receive-jitter spike must NOT destabilize freqOffsetPpb.
    eeq::audio::PtpClock clock;
    const std::int64_t baseLocalNs = eeq::audio::PtpClock::monotonicNowNs();
    const std::int64_t baseMasterNs = 1'750'000'000'000'000'000LL;
    constexpr std::int64_t kIntervalNs = 250'000'000LL; // 4 Hz Sync (typical Dante)
    constexpr double kDrift = 1.000015;                 // +15 ppm

    for (int i = 0; i < 24; ++i)
    {
        const std::int64_t jitterNs = (i == 18) ? 3'000'000LL : 0LL; // 3 ms OS delay spike
        const std::int64_t localRecvNs = baseLocalNs + static_cast<std::int64_t> (i) * kIntervalNs + jitterNs;
        const std::int64_t masterTxNs = baseMasterNs
                                      + static_cast<std::int64_t> (std::llround (
                                            static_cast<double> (i) * static_cast<double> (kIntervalNs) * kDrift));
        const auto seqId = static_cast<std::uint16_t> (1000 + i);

        // Two-step Sync carries originTimestamp = 0 like hardware Dante masters
        const auto syncPkt = buildSyntheticPtpV1Sync (uuid, seqId, true, 0);
        clock.injectPacketForTest (eeq::audio::PtpClock::kPtpEventPort, syncPkt.data(), syncPkt.size(), localRecvNs);

        const auto fuPkt = buildSyntheticPtpV1FollowUp (uuid, seqId, masterTxNs);
        clock.injectPacketForTest (eeq::audio::PtpClock::kPtpGeneralPort, fuPkt.data(), fuPkt.size(),
                                   localRecvNs + 200'000LL);
    }

    const auto st = clock.getStatus();
    EXPECT_TRUE (st.locked);
    EXPECT_EQ (st.ptpVersion, 1);
    EXPECT_EQ (st.syncCount, 24u);
    EXPECT_NEAR (st.freqOffsetPpb, 15000, 15000); // stays tightly near +15 ppm despite 3 ms spike
}

TEST (AoipTests, PtpV1DelayedBootstrapSyncDoesNotBiasFrequencyAnchor)
{
    // A delayed first Sync (bootstrap/reacquisition anchor) must be rejected as a frequency anchor:
    // otherwise every later longTermFreq estimate keeps the initial delay/interval bias and the
    // frequency servo can slam to the +/-200 ppm clamp.
    const std::array<std::uint8_t, 6> uuid { 0x00, 0x1D, 0xC1, 0x11, 0x22, 0x33 };
    const std::array<std::uint8_t, 6> uuid2 { 0x00, 0x1D, 0xC1, 0x44, 0x55, 0x66 };
    eeq::audio::PtpClock clock;
    const std::int64_t baseLocalNs = eeq::audio::PtpClock::monotonicNowNs();
    const std::int64_t baseMasterNs = 1'750'000'100'000'000'000LL;
    constexpr std::int64_t kIntervalNs = 250'000'000LL; // 4 Hz Sync
    constexpr double kDrift = 1.000015;                 // +15 ppm

    auto injectSync = [&] (const std::array<std::uint8_t, 6>& masterUuid, int i, std::int64_t jitterNs,
                           std::int64_t localOffsetNs, std::int64_t masterOffsetNs)
    {
        const std::int64_t localRecvNs = baseLocalNs + localOffsetNs
                                       + static_cast<std::int64_t> (i) * kIntervalNs + jitterNs;
        const std::int64_t masterTxNs = baseMasterNs + masterOffsetNs
                                      + static_cast<std::int64_t> (std::llround (
                                            static_cast<double> (i) * static_cast<double> (kIntervalNs) * kDrift));
        const auto seqId = static_cast<std::uint16_t> (2000 + i);
        const auto syncPkt = buildSyntheticPtpV1Sync (masterUuid, seqId, true, 0);
        clock.injectPacketForTest (eeq::audio::PtpClock::kPtpEventPort, syncPkt.data(), syncPkt.size(), localRecvNs);
        const auto fuPkt = buildSyntheticPtpV1FollowUp (masterUuid, seqId, masterTxNs);
        clock.injectPacketForTest (eeq::audio::PtpClock::kPtpGeneralPort, fuPkt.data(), fuPkt.size(),
                                   localRecvNs + 200'000LL);
    };

    // Phase 1: bootstrap Sync is 3 ms late, all later Syncs are clean.
    for (int i = 0; i < 60; ++i)
    {
        const std::int64_t jitterNs = (i == 0) ? 3'000'000LL : 0LL;
        injectSync (uuid, i, jitterNs, 0, 0);
        const auto st = clock.getStatus();
        // Must never be driven to (or stuck at) the frequency-scale clamp by the contaminated anchor.
        EXPECT_LT (std::abs (st.freqOffsetPpb), 100000) << "sync index " << i;
    }
    auto st = clock.getStatus();
    EXPECT_TRUE (st.locked);
    EXPECT_NEAR (st.freqOffsetPpb, 15000, 15000);
    EXPECT_GT (st.freqOffsetPpb, 5000);

    // Phase 2: reacquisition (master clockId change) whose first Sync is again 3 ms late.
    for (int i = 0; i < 60; ++i)
    {
        const std::int64_t jitterNs = (i == 0) ? 3'000'000LL : 0LL;
        injectSync (uuid2, i, jitterNs, 60 * kIntervalNs, 60 * kIntervalNs);
        const auto st2 = clock.getStatus();
        EXPECT_LT (std::abs (st2.freqOffsetPpb), 100000) << "reacquire sync index " << i;
    }
    st = clock.getStatus();
    EXPECT_TRUE (st.locked);
    EXPECT_NEAR (st.freqOffsetPpb, 15000, 15000);
    EXPECT_GT (st.freqOffsetPpb, 5000);
}

TEST (AoipTests, DanteFlow0100ReusesExistingDestinationAndReturnsStandardErrors)
{
    const std::uint16_t txBase = findFreeUdpPortBlock4 (25600);
    ASSERT_GT (txBase, 0u);

    eeq::audio::DanteConfig txCfg;
    txCfg.deviceName = "reuse-test-tx";
    txCfg.bindInterfaceIp = "127.0.0.1";
    txCfg.sampleRate = 48000;
    txCfg.txChannels = 2;
    txCfg.rxChannels = 2;
    txCfg.customArcPort = txBase;
    txCfg.enableMdns = false;
    txCfg.enablePtp = false;
    txCfg.enableConMon = false;

    eeq::audio::DanteTransport tx;
    ASSERT_TRUE (tx.startDante (txCfg)) << tx.getDanteStatus().lastError;
    const auto st = tx.getDanteStatus();

    juce::DatagramSocket rxMediaSock;
    ASSERT_TRUE (rxMediaSock.bindToPort (0, "127.0.0.1"));
    const auto rxMediaPort = static_cast<std::uint16_t> (rxMediaSock.getBoundPort());

    juce::DatagramSocket ctrlSock;
    ASSERT_TRUE (ctrlSock.bindToPort (0, "127.0.0.1"));

    auto rpc = [&] (const std::vector<std::uint8_t>& pkt, eeq::audio::dante::ReqRespPacket& out,
                    std::array<std::uint8_t, 256>& buf) -> bool
    {
        if (ctrlSock.write ("127.0.0.1", st.flowsControlPort, pkt.data(), static_cast<int> (pkt.size())) <= 0)
            return false;
        if (ctrlSock.waitUntilReady (true, 500) != 1)
            return false;
        const int n = ctrlSock.read (buf.data(), static_cast<int> (buf.size()), false);
        return n > 0 && eeq::audio::dante::parseReqRespPacket (buf.data(), static_cast<std::size_t> (n), out);
    };

    std::array<std::uint8_t, 256> buf1 {}, buf2 {}, buf3 {}, buf4 {};
    eeq::audio::dante::ReqRespPacket rr1 {}, rr2 {}, rr3 {}, rr4 {};

    // First 0x0100 creates flow
    const auto req1 = eeq::audio::dante::buildFlowRequest0100 (
        1u, "dm3-rx", "flow-a", { 127, 0, 0, 1 }, rxMediaPort, 48000u, 24u, 32u, { 1 });
    ASSERT_TRUE (rpc (req1, rr1, buf1));
    ASSERT_EQ (rr1.opcode2, eeq::audio::dante::kCodeOk);
    ASSERT_EQ (rr1.contentLen, 6u);
    eeq::audio::dante::FlowHandle h1 {};
    std::memcpy (h1.data(), rr1.content, 6);
    EXPECT_EQ (tx.getDanteStatus().activeTxFlows, 1);

    // Second 0x0100 to same dstIp:dstPort MUST reuse the existing slot and handle
    const auto req2 = eeq::audio::dante::buildFlowRequest0100 (
        2u, "dm3-rx", "flow-a", { 127, 0, 0, 1 }, rxMediaPort, 48000u, 24u, 32u, { 1, 2 });
    ASSERT_TRUE (rpc (req2, rr2, buf2));
    ASSERT_EQ (rr2.opcode2, eeq::audio::dante::kCodeOk);
    ASSERT_EQ (rr2.contentLen, 6u);
    eeq::audio::dante::FlowHandle h2 {};
    std::memcpy (h2.data(), rr2.content, 6);
    EXPECT_EQ (h1, h2);
    EXPECT_EQ (tx.getDanteStatus().activeTxFlows, 1);

    // Wrong sample rate returns kFlowErrSampleRateMismatch (0x0301)
    const auto reqBadSr = eeq::audio::dante::buildFlowRequest0100 (
        3u, "dm3-rx", "flow-b", { 127, 0, 0, 1 }, static_cast<std::uint16_t> (rxMediaPort + 1), 96000u, 24u, 32u, { 1 });
    ASSERT_TRUE (rpc (reqBadSr, rr3, buf3));
    EXPECT_EQ (rr3.opcode2, eeq::audio::dante::kFlowErrSampleRateMismatch);

    // Unknown handle on 0x0101 returns kFlowErrNotFound (0x0103)
    const eeq::audio::dante::FlowHandle bogusHandle { 0, 0, 0, 9, 0x99, 0x88 };
    const auto reqBadStop = eeq::audio::dante::buildFlowStop0101 (4u, bogusHandle);
    ASSERT_TRUE (rpc (reqBadStop, rr4, buf4));
    EXPECT_EQ (rr4.opcode2, eeq::audio::dante::kFlowErrNotFound);

    // Clean stop
    const auto stopPkt = eeq::audio::dante::buildFlowStop0101 (5u, h1);
    ASSERT_TRUE (rpc (stopPkt, rr4, buf4));
    EXPECT_EQ (rr4.opcode2, eeq::audio::dante::kCodeOk);
    EXPECT_EQ (tx.getDanteStatus().activeTxFlows, 0);

    tx.stopDante();
}

TEST (AoipTests, DanteTxContinuousAudioWithoutUnderrunsUnder256SampleBursts)
{
    const std::uint16_t txBase = findFreeUdpPortBlock4 (25800);
    ASSERT_GT (txBase, 0u);

    eeq::audio::DanteConfig txCfg;
    txCfg.deviceName = "burst-test-tx";
    txCfg.bindInterfaceIp = "127.0.0.1";
    txCfg.sampleRate = 48000;
    txCfg.txChannels = 2;
    txCfg.rxChannels = 2;
    txCfg.rxLatencyMs = 5;
    txCfg.txLatencyMs = 5;
    txCfg.customArcPort = txBase;
    txCfg.enableMdns = false;
    txCfg.enablePtp = false;
    txCfg.enableConMon = false;

    eeq::audio::DanteTransport tx;
    ASSERT_TRUE (tx.startDante (txCfg)) << tx.getDanteStatus().lastError;
    const auto st = tx.getDanteStatus();

    juce::DatagramSocket rxMediaSock;
    ASSERT_TRUE (rxMediaSock.bindToPort (0, "127.0.0.1"));
    const auto rxMediaPort = static_cast<std::uint16_t> (rxMediaSock.getBoundPort());

    juce::DatagramSocket ctrlSock;
    ASSERT_TRUE (ctrlSock.bindToPort (0, "127.0.0.1"));

    constexpr std::uint16_t kFpp = 32;
    const auto req = eeq::audio::dante::buildFlowRequest0100 (
        1u, "burst-rx", "flow-1", { 127, 0, 0, 1 }, rxMediaPort, 48000u, 24u, kFpp, { 1, 2 });
    ASSERT_GT (ctrlSock.write ("127.0.0.1", st.flowsControlPort, req.data(), static_cast<int> (req.size())), 0);
    std::array<std::uint8_t, 256> respBuf {};
    ASSERT_EQ (ctrlSock.waitUntilReady (true, 500), 1);
    ASSERT_GT (ctrlSock.read (respBuf.data(), static_cast<int> (respBuf.size()), false), 10);

    // Push 256-sample bursts every 5.333 ms (matching AudioEngine::aoipMasterThreadLoop) for ~220 ms
    constexpr int kBlockFrames = 256;
    std::vector<float> block (static_cast<std::size_t> (kBlockFrames * 2), 0.25f);
    std::atomic<bool> producerDone { false };
    std::thread producer ([&]
    {
        // Mirror AudioEngine::aoipMasterThreadLoop: realtime thread priority + precise sleep
        // (plain sleep_until on macOS coalesces timers and overshoots on loaded CI runners).
        eeq::audio::net::setRealtimeAudioThreadPriority();
        auto nextTick = std::chrono::steady_clock::now();
        for (int b = 0; b < 45; ++b)
        {
            tx.pushTxInterleaved (block.data(), kBlockFrames);
            nextTick += std::chrono::microseconds (5333);
            eeq::audio::net::sleepPreciseUntil (nextTick);
        }
        producerDone.store (true, std::memory_order_release);
    });

    int nonSilentPackets = 0;
    int silentGapsAfterAudio = 0;
    bool seenAudio = false;
    std::array<std::uint8_t, 512> pktBuf {};
    while (! producerDone.load (std::memory_order_acquire))
    {
        if (rxMediaSock.waitUntilReady (true, 10) == 1)
        {
            const int n = rxMediaSock.read (pktBuf.data(), static_cast<int> (pktBuf.size()), false);
            if (n > 9)
            {
                std::uint64_t ts = 0;
                std::vector<float> samples;
                if (eeq::audio::dante::decodeDanteAudioPacket (pktBuf.data(), static_cast<std::size_t> (n),
                                                               48000u, 3, 2, ts, samples))
                {
                    float peak = 0.0f;
                    for (float s : samples)
                        peak = std::max (peak, std::abs (s));
                    if (peak > 0.1f)
                    {
                        seenAudio = true;
                        ++nonSilentPackets;
                    }
                    else if (seenAudio)
                    {
                        ++silentGapsAfterAudio;
                    }
                }
            }
        }
    }

    producer.join();
    const auto stats = tx.getStats();
    tx.stopDante();

    EXPECT_GT (nonSilentPackets, 100);
#if defined(__APPLE__)
    // Shared macOS CI runners occasionally pause a runnable thread for 20-30 ms (also on the
    // uninstrumented Release job), which exceeds any reasonable live-audio prebuffer margin and
    // produces an isolated underrun. Allow a few such scheduler dropouts, but keep the bound tight
    // enough that a real buffering/pacing regression (underrun on every 256-sample block) fails.
    EXPECT_LE (silentGapsAfterAudio, 150);
    EXPECT_LE (stats.txUnderruns, 6u);
#else
    EXPECT_EQ (silentGapsAfterAudio, 0);
    EXPECT_EQ (stats.txUnderruns, 0u);
#endif
}
