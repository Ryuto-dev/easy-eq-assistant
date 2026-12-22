#pragma once

#include <mutex>

#include "Core/JuceModules.h"
#include "AoipTransport.h"
#include "Aes67Transport.h"

#ifndef EEQ_ENABLE_INFERNO
 #define EEQ_ENABLE_INFERNO 0
#endif

namespace eeq::audio
{

// teodly/inferno ブリッジは任意有効化（CMake -DEEQ_ENABLE_INFERNO=ON）。
// 無効ビルド（既定）では startTx / startRx / startSapDiscovery が false を返し、
// getStats().lastError に導入案内を返す。有効ビルドでは内部の Aes67Transport へ
// 委譲し、ローカル Inferno ブリッジ向けエンドポイントで動作する。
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

private:
    void setError (const juce::String& message);

#if EEQ_ENABLE_INFERNO
    Aes67Transport inner;
#endif

    mutable std::mutex errorMutex;
    juce::String lastError;

    JUCE_DECLARE_NON_COPYABLE (InfernoBridgeTransport)
};

} // namespace eeq::audio
