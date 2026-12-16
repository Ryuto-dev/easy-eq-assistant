#include <gtest/gtest.h>

#include "VirtualRig.h"
#include "Audio/Aes67Transport.h"
#include "Audio/AudioEngine.h"
#include "Audio/InfernoBridge.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <thread>
#include <vector>

namespace
{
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
} // namespace

// Wave 2C: SDP 生成 → 解析の往復（L24/L16・サンプルレート・ch 数・ptime・PTP クロック ID）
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
    EXPECT_TRUE (sdp.contains ("11-22-33-FF-FE-44-55-66"));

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

// Wave 2C: Inferno ブリッジは既定（EEQ_ENABLE_INFERNO=OFF）で無効として案内を返す
TEST (AoipTests, InfernoBridgeDefaultDisabledState)
{
    EXPECT_FALSE (eeq::audio::InfernoBridgeTransport::isCompileTimeEnabled());

    const auto instructions = eeq::audio::InfernoBridgeTransport::buildInstructions();
    EXPECT_FALSE (instructions.isEmpty());

    eeq::audio::InfernoBridgeTransport bridge;
    EXPECT_FALSE (bridge.backendName().isEmpty());
    EXPECT_TRUE (bridge.getDiscoveredStreams().empty());

    eeq::audio::AoipTxConfig txConfig;
    txConfig.enabled = true;
    txConfig.samplesPerPacket = 48;
    EXPECT_FALSE (bridge.startTx (txConfig));
    const auto txError = bridge.getStats().lastError;
    EXPECT_FALSE (txError.isEmpty());
    EXPECT_TRUE (txError.containsIgnoreCase ("inferno"));

    eeq::audio::AoipRxConfig rxConfig;
    rxConfig.enabled = true;
    EXPECT_FALSE (bridge.startRx (rxConfig));
    const auto rxError = bridge.getStats().lastError;
    EXPECT_FALSE (rxError.isEmpty());
    EXPECT_TRUE (rxError.containsIgnoreCase ("inferno"));
}
