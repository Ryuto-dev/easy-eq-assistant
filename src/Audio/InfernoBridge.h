#pragma once

#include "Core/JuceModules.h"
#include "AoipTransport.h"
#include "DanteTransport.h"

#ifndef EEQ_ENABLE_INFERNO
 #define EEQ_ENABLE_INFERNO 1
#endif

namespace eeq::audio
{

/** teodly/inferno 互換ネイティブ Dante トランスポートへのアダプタ。
    既定ビルドで常に有効（C++20 ネイティブ実装）。 */
class InfernoBridgeTransport final : public AoipTransport
{
public:
    InfernoBridgeTransport();
    ~InfernoBridgeTransport() override;

    static bool isCompileTimeEnabled() noexcept;
    static juce::String buildInstructions();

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

    DanteTransport& getDanteTransport() noexcept { return inner; }
    const DanteTransport& getDanteTransport() const noexcept { return inner; }

private:
    DanteTransport inner;

    JUCE_DECLARE_NON_COPYABLE (InfernoBridgeTransport)
};

} // namespace eeq::audio
