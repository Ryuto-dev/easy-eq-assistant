#include "InfernoBridge.h"

namespace eeq::audio
{

InfernoBridgeTransport::InfernoBridgeTransport()
{
}

InfernoBridgeTransport::~InfernoBridgeTransport()
{
#if EEQ_ENABLE_INFERNO
    inner.stopTx();
    inner.stopRx();
    inner.stopSapDiscovery();
#endif
}

bool InfernoBridgeTransport::isCompileTimeEnabled() noexcept
{
#if EEQ_ENABLE_INFERNO
    return true;
#else
    return false;
#endif
}

juce::String InfernoBridgeTransport::buildInstructions()
{
    juce::String instructions;
    instructions << "To enable the Inferno bridge (teodly/inferno), rebuild with:\n";
    instructions << "  cmake -DEEQ_ENABLE_INFERNO=ON ..\n\n";
    instructions << "Then fetch and build the inferno dependency:\n";
    instructions << "  git clone https://github.com/teodly/inferno.git\n";
    instructions << "  cmake -B inferno/build -S inferno\n";
    instructions << "  cmake --build inferno/build --config Release\n\n";
    instructions << "Ensure the inferno library and headers are discoverable by CMake (e.g., via CMAKE_PREFIX_PATH).";
    return instructions;
}

juce::String InfernoBridgeTransport::backendName() const
{
#if EEQ_ENABLE_INFERNO
    return juce::String("Inferno Bridge (AES67 via teodly/inferno)");
#else
    return juce::String("Inferno Bridge (disabled - enable with -DEEQ_ENABLE_INFERNO=ON)");
#endif
}

bool InfernoBridgeTransport::startTx(const AoipTxConfig& config)
{
#if EEQ_ENABLE_INFERNO
    const bool result = inner.startTx(config);
    if (!result)
    {
        setError(inner.getStats().lastError);
    }
    return result;
#else
    setError(juce::String ("Inferno bridge is disabled. ") + buildInstructions());
    return false;
#endif
}

void InfernoBridgeTransport::stopTx()
{
#if EEQ_ENABLE_INFERNO
    inner.stopTx();
#endif
}

bool InfernoBridgeTransport::startRx(const AoipRxConfig& config)
{
#if EEQ_ENABLE_INFERNO
    const bool result = inner.startRx(config);
    if (!result)
    {
        setError(inner.getStats().lastError);
    }
    return result;
#else
    setError(juce::String ("Inferno bridge is disabled. ") + buildInstructions());
    return false;
#endif
}

void InfernoBridgeTransport::stopRx()
{
#if EEQ_ENABLE_INFERNO
    inner.stopRx();
#endif
}

bool InfernoBridgeTransport::startSapDiscovery(const juce::String& bindInterfaceIp,
                                               const juce::String& sapAddress,
                                               int sapPort)
{
#if EEQ_ENABLE_INFERNO
    const bool result = inner.startSapDiscovery(bindInterfaceIp, sapAddress, sapPort);
    if (!result)
    {
        setError(inner.getStats().lastError);
    }
    return result;
#else
    setError(juce::String ("Inferno bridge is disabled. ") + buildInstructions());
    return false;
#endif
}

void InfernoBridgeTransport::stopSapDiscovery()
{
#if EEQ_ENABLE_INFERNO
    inner.stopSapDiscovery();
#endif
}

int InfernoBridgeTransport::pushTxInterleaved(const float* interleavedSamples, int numFrames) noexcept
{
#if EEQ_ENABLE_INFERNO
    return inner.pushTxInterleaved(interleavedSamples, numFrames);
#else
    return 0;
#endif
}

int InfernoBridgeTransport::popRxInterleaved(float* interleavedOut, int numFrames) noexcept
{
#if EEQ_ENABLE_INFERNO
    return inner.popRxInterleaved(interleavedOut, numFrames);
#else
    return 0;
#endif
}

std::vector<AoipStreamInfo> InfernoBridgeTransport::getDiscoveredStreams() const
{
#if EEQ_ENABLE_INFERNO
    return inner.getDiscoveredStreams();
#else
    return {};
#endif
}

AoipStats InfernoBridgeTransport::getStats() const
{
#if EEQ_ENABLE_INFERNO
    AoipStats stats = inner.getStats();
    {
        const std::lock_guard<std::mutex> lock(errorMutex);
        if (!lastError.isEmpty())
            stats.lastError = lastError;
    }
    return stats;
#else
    AoipStats stats;
    {
        const std::lock_guard<std::mutex> lock(errorMutex);
        stats.lastError = lastError.isEmpty() ? buildInstructions() : lastError;
    }
    return stats;
#endif
}

void InfernoBridgeTransport::setError(const juce::String& message)
{
    const std::lock_guard<std::mutex> lock(errorMutex);
    lastError = message;
}

} // namespace eeq::audio