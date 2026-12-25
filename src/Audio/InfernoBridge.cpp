#include "InfernoBridge.h"

namespace eeq::audio
{

InfernoBridgeTransport::InfernoBridgeTransport() = default;

InfernoBridgeTransport::~InfernoBridgeTransport()
{
    inner.stopDante();
}

bool InfernoBridgeTransport::isCompileTimeEnabled() noexcept
{
    return true;
}

juce::String InfernoBridgeTransport::buildInstructions()
{
    return juce::String::fromUTF8 (
        u8"Native Dante (teodly/inferno 互換 C++20 プロトコル) は標準で内蔵されています。追加のビルド手順や外部依存は不要です。");
}

juce::String InfernoBridgeTransport::backendName() const
{
    return inner.backendName();
}

bool InfernoBridgeTransport::startTx (const AoipTxConfig& config)
{
    return inner.startTx (config);
}

void InfernoBridgeTransport::stopTx()
{
    inner.stopTx();
}

bool InfernoBridgeTransport::startRx (const AoipRxConfig& config)
{
    return inner.startRx (config);
}

void InfernoBridgeTransport::stopRx()
{
    inner.stopRx();
}

bool InfernoBridgeTransport::startSapDiscovery (const juce::String& bindInterfaceIp,
                                                const juce::String& sapAddress,
                                                int sapPort)
{
    return inner.startSapDiscovery (bindInterfaceIp, sapAddress, sapPort);
}

void InfernoBridgeTransport::stopSapDiscovery()
{
    inner.stopSapDiscovery();
}

int InfernoBridgeTransport::pushTxInterleaved (const float* interleavedSamples, int numFrames) noexcept
{
    return inner.pushTxInterleaved (interleavedSamples, numFrames);
}

int InfernoBridgeTransport::popRxInterleaved (float* interleavedOut, int numFrames) noexcept
{
    return inner.popRxInterleaved (interleavedOut, numFrames);
}

std::vector<AoipStreamInfo> InfernoBridgeTransport::getDiscoveredStreams() const
{
    return inner.getDiscoveredStreams();
}

AoipStats InfernoBridgeTransport::getStats() const
{
    return inner.getStats();
}

} // namespace eeq::audio
