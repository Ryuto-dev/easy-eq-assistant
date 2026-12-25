#include "AudioEngine.h"

#include "../Core/Log.h"
#include "../DSP/MultiChannelSplMonitor.h"
#include "../DSP/MultiMeasurementManager.h"
#include "Aes67Transport.h"
#include "DanteTransport.h"
#include "NetInterfaceUtils.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace eeq::audio
{
namespace
{
void measureChannel (const float* const* data, int numChannels, int numSamples, int index, MeterState& meter,
                     float clipThreshold)
{
    if (index < 0 || index >= numChannels || data[index] == nullptr)
    {
        meter.peakLinear.store (0.0f, std::memory_order_relaxed);
        meter.rmsLinear.store (0.0f, std::memory_order_relaxed);
        return;
    }

    float peak = 0.0f;
    double sumSquares = 0.0;
    const auto* channel = data[index];

    for (int i = 0; i < numSamples; ++i)
    {
        const auto magnitude = std::abs (channel[i]);
        peak = juce::jmax (peak, magnitude);
        sumSquares += (double) magnitude * (double) magnitude;
    }

    meter.peakLinear.store (peak, std::memory_order_relaxed);
    meter.rmsLinear.store ((float) std::sqrt (sumSquares / (double) numSamples), std::memory_order_relaxed);

    if (peak >= clipThreshold)
    {
        meter.clipEvents.fetch_add (1, std::memory_order_relaxed);
        meter.clip.store (true, std::memory_order_relaxed);
    }
}

juce::String channelDisplayName (int index, const juce::String& name, bool input)
{
    auto label = name;

    if (label.isEmpty())
        label = input ? juce::String (u8"入力") : juce::String (u8"出力");

    return juce::String (index + 1) + ": " + label;
}

struct SuppressListEventsGuard
{
    std::atomic<bool>& flag;
    bool previous;
    explicit SuppressListEventsGuard (std::atomic<bool>& f) noexcept
        : flag (f), previous (f.exchange (true, std::memory_order_acq_rel)) {}
    ~SuppressListEventsGuard() { flag.store (previous, std::memory_order_release); }
};

class VirtualAoipDevice final : public juce::AudioIODevice
{
public:
    VirtualAoipDevice (const juce::String& deviceName,
                       double rate,
                       int bufferSizeSamples,
                       int numInputChannels,
                       int numOutputChannels,
                       int inLatencySamples = 0,
                       int outLatencySamples = 0)
        : juce::AudioIODevice (deviceName, "AoIP"),
          sampleRate (rate > 0.0 ? rate : 48000.0),
          bufferSize (juce::jmax (16, bufferSizeSamples)),
          inputLatency (juce::jmax (0, inLatencySamples)),
          outputLatency (juce::jmax (0, outLatencySamples))
    {
        for (int i = 0; i < numInputChannels; ++i)
        {
            inputChannelNames.add ("AoIP In " + juce::String (i + 1));
            activeInputs.setBit (i);
        }
        for (int i = 0; i < numOutputChannels; ++i)
        {
            outputChannelNames.add ("AoIP Out " + juce::String (i + 1));
            activeOutputs.setBit (i);
        }
    }

    juce::StringArray getOutputChannelNames() override { return outputChannelNames; }
    juce::StringArray getInputChannelNames() override { return inputChannelNames; }
    juce::Array<double> getAvailableSampleRates() override { return { 48000.0, 96000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 64, 128, 256, 512, 1024 }; }
    int getDefaultBufferSize() override { return bufferSize; }

    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double rate, int bufSize) override
    {
        if (rate > 0.0)
            sampleRate = rate;
        if (bufSize > 0)
            bufferSize = bufSize;
        openState = true;
        return {};
    }

    void close() override { openState = false; playingState = false; }
    bool isOpen() override { return openState; }
    void start (juce::AudioIODeviceCallback*) override { playingState = true; }
    void stop() override { playingState = false; }
    bool isPlaying() override { return playingState; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return bufferSize; }
    double getCurrentSampleRate() override { return sampleRate; }
    int getCurrentBitDepth() override { return 24; }
    juce::BigInteger getActiveOutputChannels() const override { return activeOutputs; }
    juce::BigInteger getActiveInputChannels() const override { return activeInputs; }
    int getOutputLatencyInSamples() override { return outputLatency; }
    int getInputLatencyInSamples() override { return inputLatency; }

private:
    double sampleRate = 48000.0;
    int bufferSize = 256;
    juce::StringArray inputChannelNames;
    juce::StringArray outputChannelNames;
    juce::BigInteger activeInputs;
    juce::BigInteger activeOutputs;
    int inputLatency = 0;
    int outputLatency = 0;
    bool openState = true;
    bool playingState = true;
};
} // namespace

AudioEngine::AudioEngine (juce::PropertiesFile* settingsToUse)
    : settings (settingsToUse),
      measurementRing (1 << 18),
      measurement (measurementRing)
{
    for (int ch = 0; ch < maxOutputTrimChannels; ++ch)
    {
        outputChannelTrimDb[(size_t) ch].store (0.0f, std::memory_order_relaxed);
        outputChannelTrimLinear[(size_t) ch].store (1.0f, std::memory_order_relaxed);
    }
    formatManager.registerBasicFormats();
    measurement.setSplAnalyzer (&splAnalyzer);
    // AoIP の送受信スクラッチはオーディオコールバックで確保しないようここで事前確保する
    aoipTxScratch.assign ((size_t) maxAoipFrames * (size_t) maxAoipScratchChannels, 0.0f);
    aoipRxScratch.assign ((size_t) maxAoipFrames * (size_t) maxAoipScratchChannels, 0.0f);
    deviceManager.addAudioCallback (this);
    // デバイスは開かない。マイク許可の確定後に MainComponent が openInitialDevice() を呼ぶ
}

AudioEngine::~AudioEngine()
{
    shuttingDown.store (true, std::memory_order_release);
    aliveFlag->store (false, std::memory_order_release);
    if (listenedDeviceType != nullptr && listenedDeviceType == deviceManager.getCurrentDeviceTypeObject())
        listenedDeviceType->removeListener (this);
    listenedDeviceType = nullptr;
    builtInSpeakerKeepAlive.stop();
    deviceManager.removeAudioCallback (this);
    // オーディオコールバックを外してから、Wave 2B-2 フックを解除し AoIP スレッドを止める
    multiSplMonitorPtr.store (nullptr, std::memory_order_release);
    multiMeasurementMgrPtr.store (nullptr, std::memory_order_release);
    stopAoip();
    deviceManager.closeAudioDevice();
}

//==============================================================================
// デバイス（入力と出力は別々に選べる）

juce::StringArray AudioEngine::getAvailableDeviceNames (bool wantInputNames) const
{
    if (auto* type = deviceManager.getCurrentDeviceTypeObject())
    {
        juce::StringArray names;

        for (const auto& n : type->getDeviceNames (wantInputNames))
            if (! AggregateDevicePair::isAggregateName (n)) // 内部で作る集約デバイスは見せない
                names.add (n);

        return names;
    }

    return {};
}

bool AudioEngine::isVirtualSilentDeviceName (const juce::String& deviceName)
{
    // 仮想ケーブル系は実機が無くても一覧に現れ、選ぶと無音になる。
    // 大文字小文字の違いと表記ゆれ（空白・ハイフン）を吸収して判定する
    const auto lower = deviceName.toLowerCase();

    static const char* const patterns[] = {
        "vb-cable", "vb cable", "vb_cable",
        "blackhole", "loopback audio", "eshareaudio", "soundflower"
    };

    for (const auto* pattern : patterns)
        if (lower.contains (pattern))
            return true;

    return false;
}

juce::String AudioEngine::selectFallbackDeviceName (const juce::StringArray& rawNames,
                                                    int defaultIndex,
                                                    const juce::StringArray& physicalNames)
{
    if (physicalNames.isEmpty())
        return {};

    // 除外前リストに対する既定インデックスを、そのままフィルタ済みリストの添字にしない。
    // まず名前へ解決してから、フィルタ済みリストに含まれるかを照合する（W6-4 / A-12）
    const auto defaultName = (defaultIndex >= 0 && defaultIndex < rawNames.size())
                                 ? rawNames[defaultIndex]
                                 : juce::String();

    // システム既定が物理デバイスならそのまま使う（集約デバイスは physicalNames に無い）
    if (defaultName.isNotEmpty()
        && physicalNames.contains (defaultName)
        && ! isVirtualSilentDeviceName (defaultName))
        return defaultName;

    // 既定が仮想無音ケーブル／欠落しているなら、他に物理デバイスがあればそちらを優先する
    for (const auto& name : physicalNames)
        if (! isVirtualSilentDeviceName (name))
            return name;

    // すべて仮想デバイスしか無い環境では、システム既定（あれば）→ 先頭の順で妥協する
    if (defaultName.isNotEmpty() && physicalNames.contains (defaultName))
        return defaultName;

    return physicalNames[0];
}

juce::String AudioEngine::getSelectedInputDeviceName() const
{
    if (isAoipInputActive())
        return getAoipDeviceDisplayName();

    return logicalSetup().inputDeviceName;
}

juce::String AudioEngine::getSelectedOutputDeviceName() const
{
    if (isAoipOutputActive())
        return getAoipDeviceDisplayName();

    return logicalSetup().outputDeviceName;
}

juce::AudioDeviceManager::AudioDeviceSetup AudioEngine::logicalSetup() const
{
    auto setup = deviceManager.getAudioDeviceSetup();

    if (const auto* pair = aggregates.find (setup.inputDeviceName))
    {
        setup.inputDeviceName = pair->inputName;
        setup.outputDeviceName = pair->outputName;
    }

    return setup;
}

juce::AudioDeviceManager::AudioDeviceSetup AudioEngine::toPhysicalSetup (juce::AudioDeviceManager::AudioDeviceSetup setup)
{
    setup.useDefaultInputChannels = false;
    setup.useDefaultOutputChannels = false;
    setup.inputChannels.clear();
    setup.outputChannels.clear();

    const bool separateDevices = setup.inputDeviceName.isNotEmpty() && setup.outputDeviceName.isNotEmpty()
                              && setup.inputDeviceName != setup.outputDeviceName;

    if (AggregateDevicePair::isSupported() && separateDevices)
    {
        juce::String error;

        if (const auto* pair = aggregates.prepare (setup.inputDeviceName, setup.outputDeviceName, error))
        {
            if (auto* type = deviceManager.getCurrentDeviceTypeObject())
                type->scanForDevices(); // 作った集約デバイスを JUCE の一覧に載せる

            setup.inputDeviceName = pair->aggregateName;
            setup.outputDeviceName = pair->aggregateName;
            setup.inputChannels.setRange (0, juce::jmin (64, pair->inputChannels), true);
            setup.outputChannels.setRange (pair->outputOffset, juce::jmin (64, pair->outputChannels), true);
            return setup;
        }

        eeq::log::write ("aggregate device unavailable (" + error + "); opening the devices separately");
    }

    setup.inputChannels.setRange (0, 64, true);
    setup.outputChannels.setRange (0, 64, true);
    return setup;
}

void AudioEngine::releaseUnusedAggregates()
{
    const auto current = deviceManager.getCurrentAudioDevice() != nullptr
                           ? deviceManager.getAudioDeviceSetup().inputDeviceName
                           : juce::String();
    aggregates.destroyAllExcept (AggregateDevicePair::isAggregateName (current) ? current : juce::String());
}

juce::String AudioEngine::selectInputDevice (const juce::String& deviceName)
{
    const SuppressListEventsGuard guard (suppressListChangeEvents);
    auto setup = logicalSetup();
    setup.inputDeviceName = deviceName;

    auto error = deviceManager.setAudioDeviceSetup (toPhysicalSetup (setup), true);
    releaseUnusedAggregates();
    eeq::log::write (error.isEmpty() ? "input device changed to \"" + deviceName + "\""
                                     : "input device change to \"" + deviceName + "\" FAILED: " + error);

    if (error.isEmpty())
    {
        preferredInputDeviceName = deviceName;
        usingFallbackDevice = false;
        saveSettings();
    }

    return error;
}

juce::String AudioEngine::selectOutputDevice (const juce::String& deviceName)
{
    const SuppressListEventsGuard guard (suppressListChangeEvents);
    auto setup = logicalSetup();
    setup.outputDeviceName = deviceName;

    auto error = deviceManager.setAudioDeviceSetup (toPhysicalSetup (setup), true);
    releaseUnusedAggregates();
    eeq::log::write (error.isEmpty() ? "output device changed to \"" + deviceName + "\""
                                     : "output device change to \"" + deviceName + "\" FAILED: " + error);

    if (error.isEmpty())
    {
        preferredOutputDeviceName = deviceName;
        usingFallbackDevice = false;
        saveSettings();
    }

    return error;
}

void AudioEngine::reopenDevices()
{
    auto setup = deviceManager.getAudioDeviceSetup();
    deviceManager.closeAudioDevice();

    // 閉じた直後は currentAudioDevice が無いので、同一セットアップでも再オープンされる
    const auto error = deviceManager.setAudioDeviceSetup (setup, false);

    eeq::log::write (error.isEmpty() ? "devices reopened" : "device reopen FAILED: " + error);
}

juce::String AudioEngine::applyRateAndBuffer (double sampleRate, int bufferSize)
{
    auto setup = deviceManager.getAudioDeviceSetup();

    if (sampleRate > 0.0)
        setup.sampleRate = sampleRate;
    if (bufferSize > 0)
        setup.bufferSize = bufferSize;

    return deviceManager.setAudioDeviceSetup (setup, true);
}

juce::Array<double> AudioEngine::getAvailableSampleRates() const
{
    if (isAoipMasterActive())
    {
        const double activeRate = currentSampleRate.load (std::memory_order_relaxed);
        return { activeRate > 0.0 ? activeRate : 48000.0 };
    }

    if (auto* device = deviceManager.getCurrentAudioDevice())
        return device->getAvailableSampleRates();

    return {};
}

juce::Array<int> AudioEngine::getAvailableBufferSizes() const
{
    if (isAoipMasterActive())
    {
        const int activeSize = currentBufferSize.load (std::memory_order_relaxed);
        return { activeSize > 0 ? activeSize : defaultAoipMasterBufferSize };
    }

    if (auto* device = deviceManager.getCurrentAudioDevice())
        return device->getAvailableBufferSizes();

    return {};
}

void AudioEngine::getOpenedInputChannels (juce::Array<int>& indicesOut, juce::StringArray& namesOut) const
{
    indicesOut.clearQuick();
    namesOut.clearQuick();

    if (isAoipInputActive())
    {
        const int rxCh = juce::jlimit (0, maxAoipScratchChannels, aoipRxChannels.load (std::memory_order_acquire));
        const auto prefix = getAoipDeviceDisplayName() + " RX ";
        for (int i = 0; i < rxCh; ++i)
        {
            indicesOut.add (i);
            namesOut.add (channelDisplayName (i, prefix + juce::String (i + 1), true));
        }
        return;
    }

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto active = device->getActiveInputChannels();
        const auto names = device->getInputChannelNames();

        // コールバックには有効chだけが詰めて渡されるので、インデックスはその詰めた番号
        //（集約デバイスでは出力が途中のchから有効になり、生の番号とずれる）
        for (int i = 0, compact = 0; i < names.size(); ++i)
        {
            if (! active[i])
                continue;
            indicesOut.add (compact);
            namesOut.add (channelDisplayName (compact, names[i], true));
            ++compact;
        }
    }
}

void AudioEngine::getOpenedOutputChannels (juce::Array<int>& indicesOut, juce::StringArray& namesOut) const
{
    indicesOut.clearQuick();
    namesOut.clearQuick();

    if (isAoipOutputActive())
    {
        const int txCh = juce::jlimit (0, maxAoipScratchChannels, aoipTxChannels.load (std::memory_order_acquire));
        const auto prefix = getAoipDeviceDisplayName() + " TX ";
        for (int i = 0; i < txCh; ++i)
        {
            indicesOut.add (i);
            namesOut.add (channelDisplayName (i, prefix + juce::String (i + 1), false));
        }
        return;
    }

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto active = device->getActiveOutputChannels();
        const auto names = device->getOutputChannelNames();

        // コールバックには有効chだけが詰めて渡されるので、インデックスはその詰めた番号
        //（集約デバイスでは出力が途中のchから有効になり、生の番号とずれる）
        for (int i = 0, compact = 0; i < names.size(); ++i)
        {
            if (! active[i])
                continue;
            indicesOut.add (compact);
            namesOut.add (channelDisplayName (compact, names[i], false));
            ++compact;
        }
    }
}

juce::String AudioEngine::getStatusText() const
{
    if (isAoipMasterActive())
    {
        const auto inputName = getSelectedInputDeviceName();
        const auto outputName = getSelectedOutputDeviceName();
        const auto rate = currentSampleRate.load (std::memory_order_relaxed);
        const auto buf = currentBufferSize.load (std::memory_order_relaxed);
        return juce::String (u8"入力: ") + (inputName.isNotEmpty() ? inputName : juce::String (u8"(なし)"))
             + "   /   " + juce::String (u8"出力: ") + (outputName.isNotEmpty() ? outputName : juce::String (u8"(なし)"))
             + "   /   " + juce::String (juce::roundToInt (rate > 0.0 ? rate : 48000.0)) + " Hz   /   "
             + juce::String (buf > 0 ? buf : defaultAoipMasterBufferSize) + " samples";
    }

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto selectedIn = getSelectedInputDeviceName();
        const auto selectedOut = getSelectedOutputDeviceName();
        const auto inputName = selectedIn.isNotEmpty()
                                 ? selectedIn
                                 : juce::String (u8"(既定)");
        const auto outputName = selectedOut.isNotEmpty()
                                  ? selectedOut
                                  : juce::String (u8"(既定)");

        auto text = juce::String (u8"入力: ") + inputName + "   /   " + juce::String (u8"出力: ") + outputName
                  + "   /   " + juce::String (juce::roundToInt (device->getCurrentSampleRate())) + " Hz   /   "
                  + juce::String (device->getCurrentBufferSizeSamples()) + " samples";

        // 入出力のクロック差を補正しているときは表示する（別デバイスの入出力: ClockDriftCompensator）
        if (const auto ppm = measurement.getCompensatedDriftPpm(); ppm != 0.0f)
            text << juce::String (u8"   /   クロック差 ") << (ppm > 0.0f ? "+" : "") << juce::String (juce::roundToInt (ppm))
                 << juce::String (u8" ppm 補正中");

        return text;
    }

    return {};
}

//==============================================================================
// メーター・クリップ

void AudioEngine::clearClipLatches() noexcept
{
    refMeter.clip.store (false, std::memory_order_relaxed);
    measMeter.clip.store (false, std::memory_order_relaxed);
    outMeter.clip.store (false, std::memory_order_relaxed);
}

void AudioEngine::updateClipHold (std::uint32_t nowMs) noexcept
{
    for (auto* meter : { &refMeter, &measMeter, &outMeter })
    {
        const auto events = meter->clipEvents.load (std::memory_order_relaxed);

        if (events != meter->lastSeenClipEvents)
        {
            // 新しいクリップ: ここから保持時間を数え直す（解除ボタン直後に来たクリップも表示し直す）
            meter->lastSeenClipEvents = events;
            meter->lastClipMs = nowMs;
            meter->clip.store (true, std::memory_order_relaxed);
        }
        else if (meter->clip.load (std::memory_order_relaxed) && nowMs - meter->lastClipMs >= clipHoldMs)
        {
            meter->clip.store (false, std::memory_order_relaxed);
        }
    }
}

//==============================================================================
// 励起信号（ピンクノイズ / スイープ / WAV / 外部入力）

void AudioEngine::startExcitation() noexcept
{
    // ログは呼び出し側（UI）が取る（issue #57: エンジンの public メソッドを RT 安全に保つ）
    uiWatchdogStopPending.store (false, std::memory_order_relaxed);
    const auto deadline = audioSampleCounter.load (std::memory_order_relaxed)
                        + uiWatchdogTimeoutSamples.load (std::memory_order_relaxed);
    excitationRequest.store ((deadline << 1) | pendingStartBit, std::memory_order_release);
}

void AudioEngine::stopExcitation() noexcept
{
    excitationRequest.store (0, std::memory_order_release);
}

void AudioEngine::kickUiWatchdog() noexcept
{
    auto request = excitationRequest.load (std::memory_order_acquire);

    while (request != 0)
    {
        const auto deadline = audioSampleCounter.load (std::memory_order_relaxed)
                            + uiWatchdogTimeoutSamples.load (std::memory_order_relaxed);
        const auto updated = (deadline << 1) | (request & pendingStartBit);

        if (excitationRequest.compare_exchange_weak (request, updated, std::memory_order_acq_rel))
            return;
    }
}

void AudioEngine::emergencyStop() noexcept
{
    // RT 最優先（S-4）: ログ・ロック・確保をここで行わない。停止要求と短フェード長を
    // atomic で発行するだけにして、実際のフェードはオーディオスレッドに任せる。
    // ログ記録は呼び出し側（MainComponent）で停止実行後に行う。
    const auto rate = currentSampleRate.load (std::memory_order_relaxed);
    const auto fadeSamples = (int) juce::jmax (1.0, emergencyFadeOutSeconds * (rate > 0.0 ? rate : 48000.0));
    fadeOutLengthOverride.store (fadeSamples, std::memory_order_relaxed);
    stopExcitation();
    measurement.stopMeasurement();
}

bool AudioEngine::isExcitationAudible() const noexcept
{
    const auto state = noiseState.load (std::memory_order_relaxed);
    return state == NoiseState::fadeIn || state == NoiseState::running;
}

void AudioEngine::publishExcitationBuffer (ExcitationBufferSlot& slot, std::vector<float> samples)
{
    // 旧バッファの寿命（issue #33 / #54 / #94）:
    //  - 直近3世代（現行＋旧2世代）を常に保持する。オーディオスレッドがブロック先頭で
    //    activeBufferPtr を読んだ直後に差し替わっても、読んだ世代が生きている
    //  - さらに、オーディオスレッドが「実際に鳴らしている」世代（adoptedBufferPtr）は、
    //    3世代より古くなっても解放しない。構成切替（issue #104）では鳴っている間は
    //    新しいバッファへ移らないため、その間に何度差し替えても古い世代を読み続けられる
    if (slot.ownedBuffers[2] != nullptr)
        slot.retiredBuffers.push_back (std::move (slot.ownedBuffers[2]));

    slot.ownedBuffers[2] = std::move (slot.ownedBuffers[1]);
    slot.ownedBuffers[1] = std::move (slot.ownedBuffers[0]);
    slot.ownedBuffers[0] = std::make_shared<const std::vector<float>> (std::move (samples));
    slot.activeBufferPtr.store (slot.ownedBuffers[0].get(), std::memory_order_release);

    const auto* adopted = slot.adoptedBufferPtr.load (std::memory_order_acquire);
    slot.retiredBuffers.erase (std::remove_if (slot.retiredBuffers.begin(), slot.retiredBuffers.end(),
                                               [adopted] (const auto& buffer) { return buffer.get() != adopted; }),
                               slot.retiredBuffers.end());
}

void AudioEngine::setSweep (std::vector<float> sweepSamples)
{
    stopExcitation();

    const auto logLength = (double) sweepSamples.size() / std::max (1.0, currentSampleRate.load());
    eeq::log::write ("excitation: sweep set (" + juce::String (sweepSamples.size()) + " samples, "
                     + juce::String (logLength, 2) + " s)");

    publishExcitationBuffer (sweepBufferSlot, std::move (sweepSamples));
    excitationSource.store (ExcitationSource::sweep, std::memory_order_relaxed);
}

bool AudioEngine::decodeWavExcitation (const juce::File& file, double deviceRate, std::vector<float>& out,
                                       juce::String& errorOut, juce::String& summaryOut)
{
    // スレッド安全（メッセージスレッド以外から呼んでよい）: 自前の AudioFormatManager を使う。
    // 2026-11: iCloud 上の長い曲をメッセージスレッドで読んで UI が数十秒固まっていたため、
    // 読み込みはバックグラウンドで行い、公開（publishWavExcitation）だけをメッセージスレッドで行う
    juce::AudioFormatManager localFormats;
    localFormats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (localFormats.createReaderFor (file));

    if (reader == nullptr)
    {
        errorOut = juce::String (u8"読み込める音源ファイルがありません: ") + file.getFullPathName();
        eeq::log::write ("excitation: WAV load FAILED: " + errorOut);
        return false;
    }

    const auto fileRate = reader->sampleRate > 0.0 ? reader->sampleRate : 48000.0;
    if (! (deviceRate > 0.0))
        deviceRate = 48000.0;

    // メモリ保護（issue #105）: 10 分まで、かつ読み込みバッファ（全ch）を 64M サンプル（256 MB）以内にする。
    const auto channels = juce::jmax (1, (int) reader->numChannels);
    const auto maxByDuration = (juce::int64) (10.0 * 60.0 * fileRate);
    const auto maxByMemory = (juce::int64) (64 * 1024 * 1024) / channels;
    const auto length = juce::jmin (reader->lengthInSamples, maxByDuration, maxByMemory);

    if (length <= 0)
    {
        errorOut = juce::String (u8"空のファイルです: ") + file.getFullPathName();
        return false;
    }

    std::vector<float> mono;

    try
    {
        juce::AudioBuffer<float> buffer (channels, (int) length);
        reader->read (&buffer, 0, (int) length, 0, true, true);

        // 励起信号はモノラルで十分（系統の1chに出す）。ステレオは平均する。非有限値は 0 にする
        std::vector<float> fileMono ((size_t) length, 0.0f);

        for (int i = 0; i < (int) length; ++i)
        {
            float sum = 0.0f;

            for (int ch = 0; ch < channels; ++ch)
                sum += buffer.getSample (ch, i);

            const auto value = sum / (float) channels;
            fileMono[(size_t) i] = std::isfinite (value) ? value : 0.0f;
        }

        // デバイスのサンプルレートへ変換する（issue #105）
        if (std::abs (fileRate - deviceRate) > 0.5)
        {
            const auto ratio = fileRate / deviceRate; // 入力サンプル / 出力サンプル
            const auto outLength = (int) std::floor ((double) length / ratio);
            mono.assign ((size_t) juce::jmax (0, outLength), 0.0f);
            juce::WindowedSincInterpolator interpolator;
            interpolator.process (ratio, fileMono.data(), mono.data(), (int) mono.size(),
                                  (int) fileMono.size(), 0);
        }
        else
        {
            mono = std::move (fileMono);
        }
    }
    catch (const std::bad_alloc&)
    {
        errorOut = juce::String (u8"ファイルが大きすぎて読み込めません: ") + file.getFullPathName();
        eeq::log::write ("excitation: WAV load FAILED (out of memory): " + file.getFullPathName());
        return false;
    }

    // WAVはピーク1.0へ正規化して保持する（issue #29）
    float peak = 0.0f;

    for (const auto value : mono)
        peak = juce::jmax (peak, std::abs (value));

    if (peak > 1.0e-9f)
        for (auto& value : mono)
            value /= peak;

    summaryOut = "\"" + file.getFullPathName() + "\" ("
                 + juce::String ((double) length / fileRate, 2) + " s, " + juce::String (juce::roundToInt (fileRate)) + " Hz -> "
                 + juce::String (juce::roundToInt (deviceRate)) + " Hz"
                 + (length < reader->lengthInSamples ? ", truncated to 10 min / memory limit" : "") + ")";
    out = std::move (mono);
    return true;
}

void AudioEngine::publishWavExcitation (std::vector<float> samples, const juce::String& summary)
{
    const auto wasAudible = isExcitationAudible();
    eeq::log::write ("excitation: WAV loaded " + summary);
    publishExcitationBuffer (wavBufferSlot, std::move (samples));
    excitationSource.store (ExcitationSource::wavFile, std::memory_order_relaxed);

    // 鳴らしている最中に曲を選び直したら、そのまま新しい曲で鳴らし続ける（構成切替のフェードで切り替わる）
    if (! wasAudible)
        stopExcitation();
}

bool AudioEngine::loadWavExcitation (const juce::File& file, juce::String& errorOut)
{
    std::vector<float> mono;
    juce::String summary;

    if (! decodeWavExcitation (file, currentSampleRate.load(), mono, errorOut, summary))
        return false;

    publishWavExcitation (std::move (mono), summary);
    return true;
}

double AudioEngine::getExcitationProgress() const noexcept
{
    if (const auto source = excitationSource.load (std::memory_order_relaxed);
        source == ExcitationSource::sweep || source == ExcitationSource::wavFile)
    {
        // ロックフリー読み（issue #33）。ポインタは publishExcitationBuffer が公開する
        if (const auto* buffer = activeBufferFor (source);
            buffer != nullptr && ! buffer->empty())
            return juce::jlimit (0.0, 1.0, (double) playbackPosition.load (std::memory_order_relaxed)
                                            / (double) buffer->size());
    }

    return 0.0;
}

void AudioEngine::startCalibrationSignal (CalibrationSignal signal)
{
    switch (signal)
    {
        case CalibrationSignal::tone1k:
            excitationSource.store (ExcitationSource::tone1k, std::memory_order_relaxed);
            break;

        case CalibrationSignal::bandNoise1k:
            excitationSource.store (ExcitationSource::bandNoise1k, std::memory_order_relaxed);
            break;

        case CalibrationSignal::pinkBroadband:
        default:
            excitationSource.store (ExcitationSource::pinkNoise, std::memory_order_relaxed);
            break;
    }

    // 校正信号は現在の出力レベル設定（既定 −20 dBFS）で出す
    startExcitation();
    eeq::log::write ("calibration signal: started");
}

//==============================================================================
// デバイスエラー

bool AudioEngine::consumeFallbackNotice (juce::String& messageOut)
{
    if (! hasFallbackNotice.exchange (false, std::memory_order_acq_rel))
        return false;

    const juce::ScopedLock lock (errorMutex);
    messageOut = fallbackNotice;
    return true;
}

bool AudioEngine::consumeDeviceError (juce::String& messageOut)
{
    // M-1（メッセージスレッド専用）: デバイスが無い、または停止しているのに noiseState が
    // fadeIn/running のまま残ると、UI に「発振中」が残留する（実際には音は出ていない）。
    // audioDeviceError() からは直接書かず、メッセージスレッド単一のこの関数から安全側（idle）へ倒す。
    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        if (! device->isPlaying())
            noiseState.store (NoiseState::idle, std::memory_order_relaxed);
    }
    else
    {
        noiseState.store (NoiseState::idle, std::memory_order_relaxed);
    }

    if (! hasPendingError.exchange (false, std::memory_order_relaxed))
        return false;

    const juce::ScopedLock lock (errorMutex);
    messageOut = pendingErrorMessage;
    return true;
}

//==============================================================================
// 設定

void AudioEngine::saveSettings()
{
    if (settings == nullptr)
        return;

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto setup = logicalSetup();
        settings->setValue ("inputDeviceName", setup.inputDeviceName);
        settings->setValue ("outputDeviceName", setup.outputDeviceName);
        settings->setValue ("sampleRate", device->getCurrentSampleRate());
        settings->setValue ("bufferSize", device->getCurrentBufferSizeSamples());
    }

    settings->setValue ("refChannel", refChannel.load (std::memory_order_relaxed));
    settings->setValue ("measChannel", measChannel.load (std::memory_order_relaxed));
    settings->setValue ("outputChannel", outputChannel.load (std::memory_order_relaxed));
    settings->setValue ("outputMask", juce::String ((juce::int64) outputMask.load (std::memory_order_relaxed)));
    settings->setValue ("noiseLevelDb", (double) noiseLevelDb.load (std::memory_order_relaxed));
    // M-3 / P0-4: 必ずベースラインの天井だけを保存する。テスト中の一時天井
    // （temporaryOutputCeilingDb）は保存しない（テスト終了時に不正な値が残らないように）
    settings->setValue ("outputCeilingDb", (double) outputCeilingDb.load (std::memory_order_acquire));
    settings->saveIfNeeded();
}

//==============================================================================
// AoIP / Dante / AES67（Wave 2C / Wave 3）と Wave 2B-2 連携

bool AudioEngine::configureAoip (const AoipRoutingConfig& config, juce::String& errorOut)
{
    errorOut.clear();
    stopAoip();

    AoipRoutingConfig normalized = config;
    normalized.tx.numChannels = juce::jlimit (1, maxAoipScratchChannels,
                                               normalized.tx.numChannels > 0 ? normalized.tx.numChannels : 1);
    normalized.rx.numChannels = juce::jlimit (1, maxAoipScratchChannels,
                                               normalized.rx.numChannels > 0 ? normalized.rx.numChannels : 1);
    normalized.rx.loopChannelIndex = juce::jmax (0, normalized.rx.loopChannelIndex);
    normalized.rx.measChannelIndex = juce::jmax (0, normalized.rx.measChannelIndex);
    if (normalized.tx.sampleRate <= 0)
        normalized.tx.sampleRate = 48000;
    if (normalized.rx.sampleRate <= 0)
        normalized.rx.sampleRate = 48000;

    if (normalized.mode == AoipMode::aes67Only || normalized.mode == AoipMode::nativeDanteWithAes67)
    {
        normalized.tx.sampleRate = 48000;
        normalized.rx.sampleRate = 48000;
    }

    if (! usingCustomAoipTransport)
    {
        if (normalized.mode == AoipMode::aes67Only)
        {
            if (danteTransportPtr != nullptr || aoipTransport == nullptr)
            {
                danteTransportPtr = nullptr;
                aoipTransport = std::make_unique<Aes67Transport>();
            }
        }
        else
        {
            if (danteTransportPtr == nullptr)
            {
                auto dante = std::make_unique<DanteTransport>();
                danteTransportPtr = dante.get();
                aoipTransport = std::move (dante);
            }
        }
    }
    else if (aoipTransport == nullptr)
    {
        aoipTransport = std::make_unique<Aes67Transport>();
        danteTransportPtr = nullptr;
        usingCustomAoipTransport = false;
    }

    const auto lastTransportError = [this] () -> juce::String
    {
        const auto stats = aoipTransport != nullptr ? aoipTransport->getStats() : AoipStats {};
        return stats.lastError;
    };
    const auto fail = [this, &errorOut] (const juce::String& fallbackMessage)
    {
        errorOut = fallbackMessage;
        stopAoip();
        return false;
    };

    bool txActive = false;
    bool rxActive = false;
    int txChCount = normalized.tx.numChannels;
    int rxChCount = normalized.rx.numChannels;
    int masterSampleRate = normalized.tx.sampleRate;
    int inLatencySamples = 0;
    int outLatencySamples = 0;

    if (! usingCustomAoipTransport && normalized.mode != AoipMode::aes67Only && danteTransportPtr != nullptr)
    {
        DanteConfig danteCfg = normalized.dante;
        danteCfg.sampleRate = (normalized.mode == AoipMode::nativeDanteWithAes67)
                                  ? 48000
                                  : (danteCfg.sampleRate == 96000 ? 96000 : 48000);
        danteCfg.txChannels = juce::jlimit (1, maxAoipScratchChannels, danteCfg.txChannels);
        danteCfg.rxChannels = juce::jlimit (1, maxAoipScratchChannels, danteCfg.rxChannels);
        danteCfg.rxLatencyMs = juce::jlimit (1, 20, danteCfg.rxLatencyMs);
        danteCfg.txLatencyMs = juce::jlimit (1, 20, danteCfg.txLatencyMs);
        danteCfg.aes67InteropEnabled = (normalized.mode == AoipMode::nativeDanteWithAes67);
        danteCfg.aes67Tx = normalized.tx;
        danteCfg.aes67Rx = normalized.rx;
        danteCfg.aes67SapDiscoveryEnabled = normalized.sapDiscoveryEnabled;

        normalized.dante = danteCfg;
        normalized.tx.numChannels = danteCfg.txChannels;
        normalized.rx.numChannels = danteCfg.rxChannels;
        normalized.tx.sampleRate = danteCfg.sampleRate;
        normalized.rx.sampleRate = danteCfg.sampleRate;

        if (! danteTransportPtr->startDante (danteCfg))
        {
            const auto detail = danteTransportPtr->getDanteStatus().lastError;
            return fail (detail.isNotEmpty() ? detail : juce::String (u8"Dante を開始できませんでした"));
        }

        txActive = true;
        rxActive = true;
        txChCount = danteCfg.txChannels;
        rxChCount = danteCfg.rxChannels;
        masterSampleRate = danteCfg.sampleRate;
        inLatencySamples = (masterSampleRate * danteCfg.rxLatencyMs) / 1000;
        outLatencySamples = (masterSampleRate * danteCfg.txLatencyMs) / 1000;
    }
    else
    {
        if (normalized.tx.enabled)
        {
            if (! aoipTransport->startTx (normalized.tx))
            {
                const auto detail = lastTransportError();
                return fail (detail.isNotEmpty() ? detail : juce::String (u8"AoIP TX を開始できませんでした"));
            }
            txActive = true;
        }

        if (normalized.rx.enabled)
        {
            if (! aoipTransport->startRx (normalized.rx))
            {
                const auto detail = lastTransportError();
                return fail (detail.isNotEmpty() ? detail : juce::String (u8"AoIP RX を開始できませんでした"));
            }
            rxActive = true;
            inLatencySamples = (normalized.rx.sampleRate * juce::jmax (0, normalized.rx.jitterBufferMs)) / 1000;
        }

        if (normalized.sapDiscoveryEnabled)
        {
            const auto sapBind = normalized.rx.bindInterfaceIp.isNotEmpty() ? normalized.rx.bindInterfaceIp
                                                                             : normalized.tx.bindInterfaceIp;
            const auto sapAddress = normalized.tx.sapAddress.isNotEmpty() ? normalized.tx.sapAddress
                                                                           : juce::String ("239.255.255.255");
            const int sapPort = normalized.tx.sapPort > 0 ? normalized.tx.sapPort : 9875;

            if (! aoipTransport->startSapDiscovery (sapBind, sapAddress, sapPort))
            {
                const auto detail = lastTransportError();
                return fail (detail.isNotEmpty() ? detail : juce::String (u8"SAP 監視を開始できませんでした"));
            }
        }

        masterSampleRate = txActive ? normalized.tx.sampleRate : normalized.rx.sampleRate;
    }

    {
        const std::lock_guard<std::mutex> lock (aoipConfigMutex);
        aoipConfig = normalized;
    }

    aoipTxChannels.store (txChCount, std::memory_order_release);
    aoipRxChannels.store (rxChCount, std::memory_order_release);
    aoipLoopChannel.store (normalized.rx.loopChannelIndex, std::memory_order_release);
    aoipMeasChannel.store (normalized.rx.measChannelIndex, std::memory_order_release);
    aoipUseForRef.store (normalized.rx.useForRef, std::memory_order_release);
    aoipUseForMeas.store (normalized.rx.useForMeas, std::memory_order_release);
    aoipMutePhysicalOutputs.store (normalized.mutePhysicalOutputs, std::memory_order_release);
    aoipTxActive.store (txActive, std::memory_order_release);
    aoipRxActive.store (rxActive, std::memory_order_release);

    if (txActive || rxActive || normalized.sapDiscoveryEnabled)
        aoipActiveTransport.store (aoipTransport.get(), std::memory_order_release);

    const bool startMaster = normalized.independentClockMaster
                             && ! usingCustomAoipTransport
                             && (txActive || rxActive);
    if (startMaster)
    {
        deviceManager.removeAudioCallback (this);

        aoipMasterSampleRate = masterSampleRate > 0 ? masterSampleRate : 48000;
        aoipMasterBufferSize = defaultAoipMasterBufferSize;
        aoipMasterInChannels = rxActive ? rxChCount : 0;
        aoipMasterOutChannels = txActive ? txChCount : 0;

        aoipMasterInBuffers.assign ((size_t) aoipMasterInChannels,
                                    std::vector<float> ((size_t) aoipMasterBufferSize, 0.0f));
        aoipMasterOutBuffers.assign ((size_t) aoipMasterOutChannels,
                                     std::vector<float> ((size_t) aoipMasterBufferSize, 0.0f));
        aoipMasterInPtrs.resize ((size_t) aoipMasterInChannels);
        for (int c = 0; c < aoipMasterInChannels; ++c)
            aoipMasterInPtrs[(size_t) c] = aoipMasterInBuffers[(size_t) c].data();
        aoipMasterOutPtrs.resize ((size_t) aoipMasterOutChannels);
        for (int c = 0; c < aoipMasterOutChannels; ++c)
            aoipMasterOutPtrs[(size_t) c] = aoipMasterOutBuffers[(size_t) c].data();
        aoipMasterOutInterleaved.assign ((size_t) aoipMasterBufferSize * (size_t) juce::jmax (1, aoipMasterOutChannels), 0.0f);

        VirtualAoipDevice virtualAoipDevice (getAoipBackendName(),
                                             (double) aoipMasterSampleRate,
                                             aoipMasterBufferSize,
                                             aoipMasterInChannels,
                                             aoipMasterOutChannels,
                                             inLatencySamples,
                                             outLatencySamples);
        audioDeviceAboutToStart (&virtualAoipDevice);

        if (aoipMasterInChannels > 0)
        {
            if (normalized.rx.useForRef)
                refChannel.store (juce::jlimit (0, aoipMasterInChannels - 1, normalized.rx.loopChannelIndex),
                                  std::memory_order_release);
            if (normalized.rx.useForMeas)
                measChannel.store (juce::jlimit (0, aoipMasterInChannels - 1, normalized.rx.measChannelIndex),
                                   std::memory_order_release);
        }

        aoipMasterStop.store (false, std::memory_order_release);
        aoipMasterActive.store (true, std::memory_order_release);
        aoipMasterThread = std::thread (&AudioEngine::aoipMasterThreadLoop, this);
    }

    deviceGeneration.fetch_add (1, std::memory_order_relaxed);
    return true;
}

void AudioEngine::aoipMasterThreadLoop()
{
    net::setRealtimeAudioThreadPriority();
    net::HighResTimerGuard timerGuard;

    const int blockSize = juce::jmax (16, aoipMasterBufferSize);
    const int sr = aoipMasterSampleRate > 0 ? aoipMasterSampleRate : 48000;
    const auto srU32 = static_cast<std::uint32_t> (juce::jmax (8000, sr));
    const auto blockNs = static_cast<std::int64_t> (std::llround (static_cast<double> (blockSize) * 1.0e9 / static_cast<double> (sr)));
    const int inCh = aoipMasterInChannels;
    const int outCh = aoipMasterOutChannels;
    const PtpClock* ptp = (danteTransportPtr != nullptr) ? &danteTransportPtr->getPtpClock() : nullptr;

    std::uint64_t nextSample = (ptp != nullptr)
                                   ? (ptp->nowInSampleRate (srU32) + static_cast<std::uint64_t> (blockSize))
                                   : 0;
    auto nextWake = std::chrono::steady_clock::now() + std::chrono::nanoseconds (blockNs);

    while (! aoipMasterStop.load (std::memory_order_acquire))
    {
        if (ptp != nullptr)
        {
            while (! aoipMasterStop.load (std::memory_order_acquire))
            {
                std::int64_t waitNs = ptp->systemNsUntilSample (nextSample, srU32);
                if (waitNs < -blockNs * 4 || waitNs > blockNs * 4)
                {
                    nextSample = ptp->nowInSampleRate (srU32) + static_cast<std::uint64_t> (blockSize);
                    waitNs = blockNs;
                }
                if (waitNs <= 0)
                    break;
                const auto chunkNs = std::min<std::int64_t> (waitNs, 5000000);
                net::sleepPreciseUntil (std::chrono::steady_clock::now() + std::chrono::nanoseconds (chunkNs));
            }
            nextSample += static_cast<std::uint64_t> (blockSize);
        }
        else
        {
            while (! aoipMasterStop.load (std::memory_order_acquire))
            {
                const auto now = std::chrono::steady_clock::now();
                const auto remainingNs = std::chrono::duration_cast<std::chrono::nanoseconds> (nextWake - now).count();
                if (remainingNs < -blockNs * 4)
                {
                    nextWake = now + std::chrono::nanoseconds (blockNs);
                    break;
                }
                if (remainingNs <= 0)
                    break;
                const auto chunkNs = std::min<std::int64_t> (remainingNs, 5000000);
                net::sleepPreciseUntil (now + std::chrono::nanoseconds (chunkNs));
            }
            nextWake += std::chrono::nanoseconds (blockNs);
        }

        if (aoipMasterStop.load (std::memory_order_acquire))
            break;

        for (int c = 0; c < inCh; ++c)
            std::fill (aoipMasterInBuffers[(size_t) c].begin(), aoipMasterInBuffers[(size_t) c].end(), 0.0f);
        for (int c = 0; c < outCh; ++c)
            std::fill (aoipMasterOutBuffers[(size_t) c].begin(), aoipMasterOutBuffers[(size_t) c].end(), 0.0f);

        auto* aoip = aoipActiveTransport.load (std::memory_order_acquire);
        if (aoip != nullptr && inCh > 0 && aoipRxActive.load (std::memory_order_acquire))
        {
            const int rxCh = juce::jlimit (1, maxAoipScratchChannels, aoipRxChannels.load (std::memory_order_relaxed));
            const int maxFrames = juce::jmin (blockSize, maxAoipFrames);
            const int popped = aoip->popRxInterleaved (aoipRxScratch.data(), maxFrames);
            const int copyCh = juce::jmin (inCh, rxCh);
            for (int i = 0; i < popped; ++i)
            {
                const float* frame = aoipRxScratch.data() + (size_t) i * (size_t) rxCh;
                for (int c = 0; c < copyCh; ++c)
                    aoipMasterInBuffers[(size_t) c][(size_t) i] = frame[c];
            }
        }

        audioDeviceIOCallbackWithContext (inCh > 0 ? aoipMasterInPtrs.data() : nullptr,
                                          inCh,
                                          outCh > 0 ? aoipMasterOutPtrs.data() : nullptr,
                                          outCh,
                                          blockSize,
                                          {});

        if (aoip != nullptr && outCh > 0 && aoipTxActive.load (std::memory_order_acquire))
        {
            const int txCh = juce::jlimit (1, maxAoipScratchChannels, aoipTxChannels.load (std::memory_order_relaxed));
            const int copyCh = juce::jmin (outCh, txCh);
            std::fill (aoipMasterOutInterleaved.begin(),
                       aoipMasterOutInterleaved.begin() + (size_t) blockSize * (size_t) txCh,
                       0.0f);
            for (int i = 0; i < blockSize; ++i)
            {
                float* frame = aoipMasterOutInterleaved.data() + (size_t) i * (size_t) txCh;
                for (int c = 0; c < copyCh; ++c)
                    frame[c] = aoipMasterOutBuffers[(size_t) c][(size_t) i];
            }
            aoip->pushTxInterleaved (aoipMasterOutInterleaved.data(), blockSize);
        }
    }
}

void AudioEngine::stopAoip()
{
    const bool wasMaster = aoipMasterActive.load (std::memory_order_acquire);
    aoipMasterStop.store (true, std::memory_order_release);
    if (aoipMasterThread.joinable())
        aoipMasterThread.join();
    aoipMasterActive.store (false, std::memory_order_release);

    aoipActiveTransport.store (nullptr, std::memory_order_release);
    aoipTxActive.store (false, std::memory_order_release);
    aoipRxActive.store (false, std::memory_order_release);
    aoipUseForRef.store (false, std::memory_order_release);
    aoipUseForMeas.store (false, std::memory_order_release);
    aoipTxChannels.store (0, std::memory_order_release);
    aoipRxChannels.store (0, std::memory_order_release);

    if (wasMaster)
        audioDeviceStopped();

    if (danteTransportPtr != nullptr)
    {
        danteTransportPtr->stopDante();
    }
    else if (aoipTransport != nullptr)
    {
        aoipTransport->stopTx();
        aoipTransport->stopRx();
        aoipTransport->stopSapDiscovery();
    }

    if (wasMaster && ! shuttingDown.load (std::memory_order_acquire))
        deviceManager.addAudioCallback (this);

    deviceGeneration.fetch_add (1, std::memory_order_relaxed);
}

AudioEngine::AoipRoutingConfig AudioEngine::getAoipConfig() const
{
    const std::lock_guard<std::mutex> lock (aoipConfigMutex);
    return aoipConfig;
}

AoipStats AudioEngine::getAoipStats() const
{
    if (aoipTransport != nullptr)
        return aoipTransport->getStats();
    return {};
}

std::vector<AoipStreamInfo> AudioEngine::getDiscoveredAoipStreams() const
{
    if (aoipTransport != nullptr)
        return aoipTransport->getDiscoveredStreams();
    return {};
}

bool AudioEngine::isAoipActive() const noexcept
{
    return aoipActiveTransport.load (std::memory_order_acquire) != nullptr;
}

bool AudioEngine::isAoipInputActive() const noexcept
{
    if (aoipActiveTransport.load (std::memory_order_acquire) == nullptr
        || ! aoipRxActive.load (std::memory_order_acquire))
        return false;

    return aoipMasterActive.load (std::memory_order_acquire)
        || aoipUseForRef.load (std::memory_order_acquire)
        || aoipUseForMeas.load (std::memory_order_acquire);
}

bool AudioEngine::isAoipOutputActive() const noexcept
{
    if (aoipActiveTransport.load (std::memory_order_acquire) == nullptr
        || ! aoipTxActive.load (std::memory_order_acquire))
        return false;

    return aoipMasterActive.load (std::memory_order_acquire)
        || aoipMutePhysicalOutputs.load (std::memory_order_acquire);
}

juce::String AudioEngine::getAoipDeviceDisplayName() const
{
    const std::lock_guard<std::mutex> lock (aoipConfigMutex);
    switch (aoipConfig.mode)
    {
        case AoipMode::nativeDanteWithAes67: return juce::String ("Dante / AES67");
        case AoipMode::aes67Only:            return juce::String ("AES67");
        case AoipMode::nativeDante:
        default:                             return juce::String ("Dante");
    }
}

juce::String AudioEngine::getAoipBackendName() const
{
    if (aoipTransport != nullptr)
        return aoipTransport->backendName();
    return juce::String ("AES67 (built-in RTP/SAP)");
}

DanteStatus AudioEngine::getDanteStatus() const
{
    if (danteTransportPtr != nullptr)
        return danteTransportPtr->getDanteStatus();
    return {};
}

std::vector<net::NetworkInterfaceInfo> AudioEngine::getAvailableNetworkInterfaces() const
{
    return net::enumerateIpv4Interfaces();
}

bool AudioEngine::subscribeDanteRxChannel (int localCh, const juce::String& remoteHost, const juce::String& remoteCh)
{
    if (danteTransportPtr != nullptr)
        return danteTransportPtr->subscribeRxChannel (localCh, remoteHost, remoteCh);
    return false;
}

void AudioEngine::unsubscribeDanteRxChannel (int localCh)
{
    if (danteTransportPtr != nullptr)
        danteTransportPtr->unsubscribeRxChannel (localCh);
}

void AudioEngine::refreshDanteDiscovery()
{
    if (danteTransportPtr != nullptr)
        danteTransportPtr->refreshDiscovery();
}

void AudioEngine::setAoipTransportForTesting (std::unique_ptr<AoipTransport> customTransport)
{
    stopAoip();
    danteTransportPtr = nullptr;
    usingCustomAoipTransport = (customTransport != nullptr);
    aoipTransport = std::move (customTransport);
}

void AudioEngine::setMultiChannelSplMonitor (eeq::dsp::MultiChannelSplMonitor* monitor) noexcept
{
    multiSplMonitorPtr.store (monitor, std::memory_order_release);
}

void AudioEngine::setMultiMeasurementManager (eeq::dsp::MultiMeasurementManager* manager) noexcept
{
    multiMeasurementMgrPtr.store (manager, std::memory_order_release);
}

//==============================================================================
// AudioIODeviceCallback

void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                                    float* const* outputChannelData, int numOutputChannels,
                                                    int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    // Compare with the start of the block being rendered. The UI sees the end
    // of the submitted block; counting that block again could expire a fresh heartbeat.
    const auto blockStart = audioSampleCounter.fetch_add ((std::uint64_t) juce::jmax (0, numSamples),
                                                          std::memory_order_relaxed);
    auto request = excitationRequest.load (std::memory_order_acquire);
    auto command = NoiseCommand::none;

    if (request == 0)
    {
        command = NoiseCommand::stop;
    }
    else if (blockStart >= (request >> 1))
    {
        // Only expire the request we examined, never a newly published start or heartbeat.
        if (excitationRequest.compare_exchange_strong (request, 0, std::memory_order_acq_rel))
        {
            uiWatchdogStopPending.store (true, std::memory_order_release);
            measurement.stopMeasurement();
            command = NoiseCommand::stop;
        }
    }
    else if ((request & pendingStartBit) != 0
             && excitationRequest.compare_exchange_strong (request, request & ~pendingStartBit,
                                                           std::memory_order_acq_rel))
    {
        command = NoiseCommand::start;
    }

    const auto refIndex = refChannel.load (std::memory_order_relaxed);
    const auto measIndex = measChannel.load (std::memory_order_relaxed);
    const auto refIsInternal = refIndex == internalRefChannel;

    {
        // 入力の健全性チェック用（全入力chの最大値とブロック数）
        float blockPeak = 0.0f;

        for (int ch = 0; ch < numInputChannels; ++ch)
            if (const auto* data = inputChannelData[ch])
                for (int i = 0; i < numSamples; ++i)
                    blockPeak = juce::jmax (blockPeak, std::abs (data[i]));

        if (blockPeak > diagInputPeak.load (std::memory_order_relaxed))
            diagInputPeak.store (blockPeak, std::memory_order_relaxed);

        diagBlocks.fetch_add (1, std::memory_order_relaxed);
    }

    measureChannel (inputChannelData, numInputChannels, numSamples, refIndex, refMeter, clipThresholdLinear);
    measureChannel (inputChannelData, numInputChannels, numSamples, measIndex, measMeter, clipThresholdLinear);

    const auto level = juce::Decibels::decibelsToGain (noiseLevelDb.load (std::memory_order_relaxed));
    auto state = noiseState.load (std::memory_order_relaxed);
    auto position = fadePosition.load (std::memory_order_relaxed);
    auto playPos = playbackPosition.load (std::memory_order_relaxed);

    // 校正信号（1kHz帯域制限ノイズ）のフィルタ係数。サンプルレートが変わったら作り直す
    //（オーディオスレッドだけが触る状態なのでロックは不要）
    if ((appliedSource == ExcitationSource::bandNoise1k
         || excitationSource.load (std::memory_order_relaxed) == ExcitationSource::bandNoise1k)
        && bandNoiseCoeffsRate != currentSampleRate.load())
    {
        const auto sr = currentSampleRate.load (std::memory_order_relaxed);
        const auto w0 = 2.0 * juce::MathConstants<double>::pi * 1000.0 / sr;
        const auto alpha = std::sin (w0) / (2.0 * 1.414); // Q = 1.414（2次バンドパス）
        const auto b0 = alpha;
        const auto b2 = -alpha;
        const auto a0 = 1.0 + alpha;
        const auto a1 = -2.0 * std::cos (w0);
        const auto a2 = 1.0 - alpha;

        bandNoiseCoeffs[0] = b0 / a0;
        bandNoiseCoeffs[1] = 0.0;
        bandNoiseCoeffs[2] = b2 / a0;
        bandNoiseCoeffs[3] = a1 / a0;
        bandNoiseCoeffs[4] = a2 / a0;
        bandNoiseCoeffsRate = sr;
    }

    // ---- 出力構成（ソース・ルーティング・スイープ/WAVバッファ）の切替（issue #104）----
    // 音が出ている間に要求が変わったら、今の構成のまま短くフェードアウトし、無音になってから
    // 新しい構成に切り替えて通常のフェードインで再開する（段差的に別の信号・別のchへ飛ばない）
    {
        const auto requestedSource = excitationSource.load (std::memory_order_relaxed);
        const auto requestedMask = outputMask.load (std::memory_order_relaxed);
        const auto* requestedBuffer = activeBufferFor (requestedSource);
        const bool changed = requestedSource != appliedSource || requestedMask != appliedMask
                          || requestedBuffer != appliedBuffer;

        if (state == NoiseState::idle)
        {
            appliedSource = requestedSource;
            appliedMask = requestedMask;
            appliedBuffer = requestedBuffer;
            sweepBufferSlot.adoptedBufferPtr.store (appliedSource == ExcitationSource::sweep ? appliedBuffer : nullptr,
                                                    std::memory_order_release);
            wavBufferSlot.adoptedBufferPtr.store (appliedSource == ExcitationSource::wavFile ? appliedBuffer : nullptr,
                                                  std::memory_order_release);
            switchPending = false;

            // 実際に鳴らすソースが確定した（フェード中の旧ソースと区別できるよう公開する。W6-3 / A-5）
            if (changed)
                appliedSourceAtomic.store (appliedSource, std::memory_order_release);

            // 構成切替のフェードアウトが終わった: まだ鳴らす要求があれば新しい構成でフェードインする
            if (pendingResumeAfterSwitch)
            {
                pendingResumeAfterSwitch = false;

                if (command != NoiseCommand::stop)
                {
                    fadeStartEnvelope.store (0.0f, std::memory_order_relaxed);
                    state = NoiseState::fadeIn;
                    position = 0;
                    playPos = 0;
                    playbackPosition.store (0, std::memory_order_relaxed);

                    // スイープを実際に鳴らし始めた世代だけを進める（W6-3 / A-5）
                    if (appliedSource == ExcitationSource::sweep)
                        sweepStartGeneration.fetch_add (1, std::memory_order_release);
                }
            }
        }
        else if (changed && ! switchPending && (state == NoiseState::fadeIn || state == NoiseState::running))
        {
            if (state == NoiseState::fadeIn)
            {
                const auto length = juce::jmax (1, fadeInLength.load (std::memory_order_relaxed));
                fadeStartEnvelope.store (fadeEnvelopeAt (1, position, length, fadeStartEnvelope.load (std::memory_order_relaxed)),
                                         std::memory_order_relaxed);
            }
            else
            {
                fadeStartEnvelope.store (1.0f, std::memory_order_relaxed);
            }

            state = NoiseState::fadeOut;
            position = 0;
            switchPending = true;
        }
    }

    const auto source = appliedSource;
    const auto rmsNormalise = rmsNormaliseFor (source); // issue #51: 全ソースで RMS を設定値に揃える
    const auto routingMask = appliedMask;
    const auto switchFadeLength = juce::jmax (1, (int) (switchFadeSeconds * currentSampleRate.load (std::memory_order_relaxed)));

    // オーディオスレッドで使う値はブロックの先頭で一度だけ読む（リアルタイム性）。
    // バッファは atomic な生ポインタを acquire 読みするだけで、ロックは行わない（issue #33）
    const auto* activeSweep = (source == ExcitationSource::sweep || source == ExcitationSource::wavFile)
                                ? appliedBuffer
                                : nullptr;

    // UIからの開始/停止コマンドをブロックの先頭で反映する（状態はオーディオスレッドが所有する）。
    // フェードは「開始時点の包絡」を引き継ぐ（issue #53: フェードイン中の停止で
    // 0.2 → 1.0 のようにフルレベルへ跳ねてからフェードアウトするのを防ぐ）
    switch (command)
    {
        case NoiseCommand::start:
            // 構成切替のフェードアウト中は、無音になったところで自動的に再開する
            if (! switchPending && (state == NoiseState::idle || state == NoiseState::fadeOut))
            {
                if (state == NoiseState::fadeOut)
                {
                    // フェードアウト途中からの再開: 現在の包絡からフェードインを続ける
                    const auto length = juce::jmax (1, fadeOutLength.load (std::memory_order_relaxed));
                    fadeStartEnvelope.store (
                        fadeEnvelopeAt (3, position, length, fadeStartEnvelope.load (std::memory_order_relaxed)),
                        std::memory_order_relaxed);
                }
                else
                {
                    fadeStartEnvelope.store (0.0f, std::memory_order_relaxed);
                }

                state = NoiseState::fadeIn;
                position = 0;
                playPos = 0;
                playbackPosition.store (0, std::memory_order_relaxed);

                // スイープを実際に鳴らし始めた世代だけを進める（W6-3 / A-5）。
                // setSweep() によるピンクノイズのフェードアウトではここに来ない
                if (source == ExcitationSource::sweep)
                    sweepStartGeneration.fetch_add (1, std::memory_order_release);
            }
            break;

        case NoiseCommand::stop:
        {
            // 緊急停止の短フェード指定があれば1度だけ消費する（S-4）
            const auto requestedFade = fadeOutLengthOverride.exchange (0, std::memory_order_relaxed);
            const auto normalFadeLength = juce::jmax (1, fadeOutLength.load (std::memory_order_relaxed));

            if (state == NoiseState::running || state == NoiseState::fadeIn)
            {
                if (state == NoiseState::fadeIn)
                {
                    const auto length = juce::jmax (1, fadeInLength.load (std::memory_order_relaxed));
                    fadeStartEnvelope.store (
                        fadeEnvelopeAt (1, position, length, fadeStartEnvelope.load (std::memory_order_relaxed)),
                        std::memory_order_relaxed);
                }
                else
                {
                    fadeStartEnvelope.store (1.0f, std::memory_order_relaxed);
                }

                state = NoiseState::fadeOut;
                position = 0;
                switchPending = false;
                currentFadeOutLength = requestedFade > 0 ? requestedFade : normalFadeLength;
            }
            else if (state == NoiseState::fadeOut)
            {
                // 構成切替フェード中や緊急停止では、現在の包絡からフェードを再基準化する。
                // そのまま通常長のフェードへ切り替えると包絡が上向きにジャンプするため（S-4）。
                if (switchPending || requestedFade > 0)
                {
                    const auto activeLength = switchPending
                        ? switchFadeLength
                        : (currentFadeOutLength > 0 ? currentFadeOutLength : normalFadeLength);
                    const auto currentEnvelope = fadeEnvelopeAt (
                        3, position, juce::jmax (1, activeLength),
                        fadeStartEnvelope.load (std::memory_order_relaxed));

                    fadeStartEnvelope.store (currentEnvelope, std::memory_order_relaxed);
                    position = 0;
                    switchPending = false;

                    if (requestedFade > 0)
                        currentFadeOutLength = requestedFade;
                    else if (currentFadeOutLength <= 0)
                        currentFadeOutLength = normalFadeLength;
                }
            }
            else
            {
                switchPending = false;
            }

            break;
        }

        case NoiseCommand::none:
            break;
    }

    // 天井ゲインは有限・正値だけを使う（S-8: NaN 天井で jlimit が無効化されるのを防ぐ）。
    // M-3: テスト中の一時天井が設定されていればそちらを優先する
    auto ceilingGain = juce::Decibels::decibelsToGain (getOutputCeilingDb());
    if (! std::isfinite (ceilingGain) || ceilingGain <= 0.0f)
        ceilingGain = 0.0f;

    const float* refIn = (refIndex >= 0 && refIndex < numInputChannels) ? inputChannelData[refIndex] : nullptr;
    const float* measIn = (measIndex >= 0 && measIndex < numInputChannels) ? inputChannelData[measIndex] : nullptr;
    const auto streamCount = juce::jmin (numSamples, (int) refStream.size());

    // ---- AoIP (Wave 2C / Wave 3): ブロック先頭で状態を読み、RT 安全にスクラッチへ読み出す ----
    const bool isAoipMaster = aoipMasterActive.load (std::memory_order_relaxed);
    auto* aoip = aoipActiveTransport.load (std::memory_order_acquire);
    const bool aoipTxEnabled = ! isAoipMaster && aoip != nullptr && aoipTxActive.load (std::memory_order_acquire);
    const bool aoipRxEnabled = ! isAoipMaster && aoip != nullptr && aoipRxActive.load (std::memory_order_acquire);
    const int aoipTxCh = aoipTxEnabled
        ? juce::jlimit (1, maxAoipScratchChannels, aoipTxChannels.load (std::memory_order_relaxed))
        : 0;
    const int aoipRxCh = aoipRxEnabled
        ? juce::jlimit (1, maxAoipScratchChannels, aoipRxChannels.load (std::memory_order_relaxed))
        : 0;
    const int aoipLoopCh = aoipLoopChannel.load (std::memory_order_relaxed);
    const int aoipMeasCh = aoipMeasChannel.load (std::memory_order_relaxed);
    const bool aoipUseForRefNow = aoipUseForRef.load (std::memory_order_relaxed);
    const bool aoipUseForMeasNow = aoipUseForMeas.load (std::memory_order_relaxed);
    const bool aoipMutePhys = aoipMutePhysicalOutputs.load (std::memory_order_relaxed);
    const int aoipTxFrames = aoipTxEnabled ? juce::jmin (numSamples, maxAoipFrames) : 0;
    int aoipRxFrames = 0;

    if (aoipRxEnabled && aoipRxCh > 0 && ! aoipRxScratch.empty())
        aoipRxFrames = aoip->popRxInterleaved (aoipRxScratch.data(),
                                               juce::jmin (numSamples, maxAoipFrames));

    float aoipRefPeak = 0.0f, aoipMeasPeak = 0.0f;
    double aoipRefSumSquares = 0.0, aoipMeasSumSquares = 0.0;

    float outPeak = 0.0f;
    double outSumSquares = 0.0;

    for (int i = 0; i < numSamples; ++i)
    {
        // フェード包絡（0..1）。レベル設定はブロック先頭の level、ソースごとの RMS 正規化は
        // ブロック先頭の rmsNormalise、最後に一括して掛ける（issue #29/#51: レベル定義の統一）
        float envelope = 0.0f;

        if (state == NoiseState::fadeIn)
        {
            const auto length = juce::jmax (1, fadeInLength.load (std::memory_order_relaxed));
            envelope = fadeEnvelopeAt (1, position, length, fadeStartEnvelope.load (std::memory_order_relaxed));

            if (++position >= length)
            {
                position = 0;
                state = NoiseState::running;
            }
        }
        else if (state == NoiseState::running)
        {
            envelope = 1.0f;
        }
        else if (state == NoiseState::fadeOut)
        {
            const auto length = switchPending
                ? switchFadeLength
                : juce::jmax (1, currentFadeOutLength > 0
                                     ? currentFadeOutLength
                                     : fadeOutLength.load (std::memory_order_relaxed));
            envelope = fadeEnvelopeAt (3, position, length, fadeStartEnvelope.load (std::memory_order_relaxed));

            if (++position >= length)
            {
                position = 0;
                currentFadeOutLength = 0;

                if (switchPending)
                {
                    // 無音になったので次のブロックから新しい構成で、0 からフェードインし直す
                    switchPending = false;
                    state = NoiseState::idle;
                    pendingResumeAfterSwitch = true;
                }
                else
                {
                    state = NoiseState::idle;
                    noiseReachedIdle.store (true, std::memory_order_relaxed);
                }
            }
        }

        // 励起信号ソースを選ぶ（仕様 3.2）。各 case は「素の波形」を出し、
        // RMS への正規化は最後の sample 計算で rmsNormalise として一括して掛ける
        float sourceSample = 0.0f;

        switch (source)
        {
            case ExcitationSource::pinkNoise:
                // 生成器が実効RMS≈1.0に正規化済み
                sourceSample = noise.nextSample();
                break;

            case ExcitationSource::sweep:
            case ExcitationSource::wavFile:
            {
                // スイープ: ピーク1.0で生成（実効RMS 0.7071）。WAV: ピーク1.0へ正規化済み。
                // RMS/ピーク基準の違いは rmsNormaliseFor が吸収する
                if (activeSweep != nullptr && source == ExcitationSource::wavFile
                    && playPos >= (int) activeSweep->size() && ! activeSweep->empty())
                    playPos = 0; // WAV（音楽など）はループ再生する。止めるまで鳴り続ける（スイープだけ1回で止まる）

                if (activeSweep != nullptr && playPos < (int) activeSweep->size())
                {
                    sourceSample = (*activeSweep)[(size_t) playPos];
                    ++playPos;
                }
                else if (state == NoiseState::running)
                {
                    // 最後まで再生したらフェードアウトしてUIへ通知する
                    state = NoiseState::fadeOut;
                    position = 0;
                    excitationFinished.store (true, std::memory_order_relaxed);
                }
                break;
            }

            case ExcitationSource::external:
                sourceSample = 0.0f; // アプリは出力せず取り込みだけ（仕様 3.2）
                break;

            case ExcitationSource::tone1k:
            {
                // SPL校正用の1kHzトーン（安定した読み取り用。仕様 3.4）
                tonePhase += 2.0 * juce::MathConstants<double>::pi * 1000.0 / std::max (8000.0, currentSampleRate.load());

                if (tonePhase > 2.0 * juce::MathConstants<double>::pi)
                    tonePhase -= 2.0 * juce::MathConstants<double>::pi;

                sourceSample = (float) std::sin (tonePhase);
                break;
            }

            case ExcitationSource::bandNoise1k:
            {
                // 比較校正の既定信号: 1kHz中心の帯域制限ピンクノイズ（仕様 3.4）。
                // 生の出力（実測 RMS≈0.314）を出し、RMS 揃えは rmsNormaliseFor が行う
                const auto pink = noise.nextSample();
                const auto b0 = bandNoiseCoeffs[0], b2 = bandNoiseCoeffs[2];
                const auto a1 = bandNoiseCoeffs[3], a2 = bandNoiseCoeffs[4];

                const auto out = b0 * pink + b2 * bandNoiseX2 - a1 * bandNoiseY1 - a2 * bandNoiseY2;

                bandNoiseX2 = bandNoiseX1;
                bandNoiseX1 = pink;
                bandNoiseY2 = bandNoiseY1;
                bandNoiseY1 = out;

                sourceSample = (float) out;
                break;
            }

            case ExcitationSource::mNoise:
                sourceSample = mNoise.nextSample();
                break;

            case ExcitationSource::iecProgramNoise:
                sourceSample = iecNoise.nextSample();
                break;
        }

        // 出力のハード上限（仕様 3.7 の安全設計）。包絡・RMS正規化・レベルを掛けた最終値に適用する
        // 非有限値（壊れた WAV など）は jlimit を素通りするので 0 にする（issue #105）
        const auto raw = sourceSample * rmsNormalise * envelope * level;
        const auto sample = std::isfinite (raw) ? juce::jlimit (-ceilingGain, ceilingGain, raw) : 0.0f;

        outPeak = juce::jmax (outPeak, std::abs (sample));
        outSumSquares += (double) sample * (double) sample;

        // 系統ルーティング（仕様 3.3.4）: マスクが立っている出力chへ同じ励起信号を出す（ch別トリム＋天井クランプ）。
        // 64ch 以上ではシフトを未定義動作にしない（S-8）
        for (int ch = 0; ch < numOutputChannels && ch < 64; ++ch)
            if (auto* out = outputChannelData[ch])
            {
                if (! isAoipMaster && aoipTxEnabled && aoipMutePhys)
                {
                    out[i] = 0.0f;
                }
                else if ((routingMask & ((uint64_t) 1 << ch)) != 0)
                {
                    const float chTrim = outputChannelTrimLinear[(size_t) ch].load (std::memory_order_relaxed);
                    const float chRaw = sample * chTrim;
                    out[i] = std::isfinite (chRaw) ? juce::jlimit (-ceilingGain, ceilingGain, chRaw) : 0.0f;
                }
                else
                {
                    out[i] = 0.0f;
                }
            }

        // 測定ストリーム（仕様 2. の (1)）: Ref/Meas のペアをリングバッファへ書く
        if (i < streamCount)
        {
            refStream[(size_t) i] = refIsInternal ? sample : (refIn != nullptr ? refIn[i] : 0.0f);
            measStream[(size_t) i] = (measIn != nullptr ? measIn[i] : 0.0f);
        }

        // AoIP TX: 安全天井クランプ後の sample を送信スクラッチへ格納する
        if (aoipTxEnabled && aoipTxCh > 0 && i < aoipTxFrames)
        {
            auto* dst = aoipTxScratch.data() + (size_t) i * (size_t) aoipTxCh;
            for (int c = 0; c < aoipTxCh; ++c)
                dst[c] = sample;
        }

        // AoIP RX: 受信サンプルで Ref / Meas ストリームを上書きする（アンダーラン時は物理入力へ漏らさず 0）
        if (aoipRxEnabled && i < streamCount)
        {
            if (i < aoipRxFrames)
            {
                const auto* frame = aoipRxScratch.data() + (size_t) i * (size_t) aoipRxCh;

                if (! refIsInternal && aoipUseForRefNow && aoipLoopCh >= 0 && aoipLoopCh < aoipRxCh)
                {
                    const float value = frame[aoipLoopCh];
                    refStream[(size_t) i] = value;
                    aoipRefPeak = juce::jmax (aoipRefPeak, std::abs (value));
                    aoipRefSumSquares += (double) value * (double) value;
                }

                if (aoipUseForMeasNow && aoipMeasCh >= 0 && aoipMeasCh < aoipRxCh)
                {
                    const float value = frame[aoipMeasCh];
                    measStream[(size_t) i] = value;
                    aoipMeasPeak = juce::jmax (aoipMeasPeak, std::abs (value));
                    aoipMeasSumSquares += (double) value * (double) value;
                }
            }
            else
            {
                if (! refIsInternal && aoipUseForRefNow && aoipLoopCh >= 0 && aoipLoopCh < aoipRxCh)
                    refStream[(size_t) i] = 0.0f;

                if (aoipUseForMeasNow && aoipMeasCh >= 0 && aoipMeasCh < aoipRxCh)
                    measStream[(size_t) i] = 0.0f;
            }
        }
    }

    playbackPosition.store (playPos, std::memory_order_relaxed);

    if (streamCount > 0)
        measurementRing.write (refStream.data(), measStream.data(), streamCount);

    fadePosition.store (position, std::memory_order_relaxed);
    noiseState.store (state, std::memory_order_relaxed);

    outMeter.peakLinear.store (outPeak, std::memory_order_relaxed);
    outMeter.rmsLinear.store ((float) std::sqrt (outSumSquares / (double) juce::jmax (1, numSamples)),
                              std::memory_order_relaxed);

    // 内部参照（仕様 3.1 (b)）: アプリが出力した信号そのものを基準信号として計上する
    if (refIsInternal)
    {
        refMeter.peakLinear.store (outPeak, std::memory_order_relaxed);
        refMeter.rmsLinear.store ((float) std::sqrt (outSumSquares / (double) juce::jmax (1, numSamples)),
                                  std::memory_order_relaxed);

        if (outPeak >= clipThresholdLinear)
        {
            refMeter.clipEvents.fetch_add (1, std::memory_order_relaxed);
            refMeter.clip.store (true, std::memory_order_relaxed);
        }
    }

    // ---- AoIP (Wave 2C / Wave 3): TX リングへ push し、RX のメーター・健全性・クリップを更新する ----
    if (! isAoipMaster && aoip != nullptr)
    {
        if (aoipTxEnabled && aoipTxCh > 0 && aoipTxFrames > 0)
            aoip->pushTxInterleaved (aoipTxScratch.data(), aoipTxFrames);

        if (aoipRxEnabled)
        {
            const auto frames = (double) juce::jmax (1, aoipRxFrames);
            const float aoipBlockPeak = juce::jmax (aoipRefPeak, aoipMeasPeak);
            if (aoipBlockPeak > diagInputPeak.load (std::memory_order_relaxed))
                diagInputPeak.store (aoipBlockPeak, std::memory_order_relaxed);

            if (! refIsInternal && aoipUseForRefNow && aoipLoopCh >= 0 && aoipLoopCh < aoipRxCh)
            {
                refMeter.peakLinear.store (aoipRefPeak, std::memory_order_relaxed);
                refMeter.rmsLinear.store (aoipRxFrames > 0 ? (float) std::sqrt (aoipRefSumSquares / frames) : 0.0f,
                                          std::memory_order_relaxed);
                if (aoipRefPeak >= clipThresholdLinear)
                {
                    refMeter.clipEvents.fetch_add (1, std::memory_order_relaxed);
                    refMeter.clip.store (true, std::memory_order_relaxed);
                }
            }

            if (aoipUseForMeasNow && aoipMeasCh >= 0 && aoipMeasCh < aoipRxCh)
            {
                measMeter.peakLinear.store (aoipMeasPeak, std::memory_order_relaxed);
                measMeter.rmsLinear.store (aoipRxFrames > 0 ? (float) std::sqrt (aoipMeasSumSquares / frames) : 0.0f,
                                           std::memory_order_relaxed);
                if (aoipMeasPeak >= clipThresholdLinear)
                {
                    measMeter.clipEvents.fetch_add (1, std::memory_order_relaxed);
                    measMeter.clip.store (true, std::memory_order_relaxed);
                }
            }
        }
    }

    // ---- Wave 2B-2 ロックフリー連携フック ----
    if (auto* splMon = multiSplMonitorPtr.load (std::memory_order_acquire))
        splMon->processBlock (inputChannelData, numInputChannels, numSamples);

    if (auto* multiMgr = multiMeasurementMgrPtr.load (std::memory_order_acquire))
        multiMgr->routeAudioBlock (inputChannelData, numInputChannels,
                                   streamCount > 0 ? refStream.data() : nullptr, streamCount);
}

void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    auto sampleRate = device->getCurrentSampleRate();

    if (sampleRate <= 0.0)
        sampleRate = 48000.0;

    // レート/バッファが変わったときだけログに残す
    if (std::abs (currentSampleRate.load() - sampleRate) > 0.5
        || currentBufferSize.load() != device->getCurrentBufferSizeSamples())
    {
        eeq::log::write ("device restarted: rate=" + juce::String (juce::roundToInt (sampleRate))
                         + " buffer=" + juce::String (device->getCurrentBufferSizeSamples()));
    }

    currentSampleRate.store (sampleRate, std::memory_order_relaxed);
    currentBufferSize.store (device->getCurrentBufferSizeSamples(), std::memory_order_relaxed);

    // OS が申告する入出力のレイテンシ（デバイス内部の遅延＋安全マージン＋バッファ）。
    // 内部参照で測った遅延にはこれが含まれる（空間の伝搬時間だけではない）
    reportedInputLatency.store (device->getInputLatencyInSamples(), std::memory_order_relaxed);
    reportedOutputLatency.store (device->getOutputLatencyInSamples(), std::memory_order_relaxed);
    eeq::log::write ("device latency (reported): input=" + juce::String (device->getInputLatencyInSamples())
                     + " output=" + juce::String (device->getOutputLatencyInSamples()) + " samples");

    // 測定ストリーム用のスクラッチ（ここはメッセージスレッドなので確保してよい）
    const auto needed = juce::jmax (8192, device->getCurrentBufferSizeSamples());

    if ((int) refStream.size() < needed)
    {
        refStream.resize ((size_t) needed);
        measStream.resize ((size_t) needed);
    }

    // AoIP スクラッチもここで確実に確保しておく（コールバック内では確保しない）
    const auto aoipScratchNeeded = (size_t) maxAoipFrames * (size_t) maxAoipScratchChannels;
    if (aoipTxScratch.size() < aoipScratchNeeded)
        aoipTxScratch.assign (aoipScratchNeeded, 0.0f);
    if (aoipRxScratch.size() < aoipScratchNeeded)
        aoipRxScratch.assign (aoipScratchNeeded, 0.0f);

    fadeInLength.store ((int) (fadeInSeconds * sampleRate), std::memory_order_relaxed);
    fadeOutLength.store ((int) (fadeOutSeconds * sampleRate), std::memory_order_relaxed);
    noise.prepare (sampleRate);
    mNoise.prepare (sampleRate);
    iecNoise.prepare (sampleRate);
    fadeOutLengthOverride.store (0, std::memory_order_relaxed);
    currentFadeOutLength = 0;
    uiWatchdogTimeoutSamples.store (uiWatchdogTimeoutSamplesFor (
                                        sampleRate, device->getCurrentBufferSizeSamples()),
                                    std::memory_order_release);
    deviceGeneration.fetch_add (1, std::memory_order_relaxed);

    // デバイスが変わると前のデバイスのチャンネル番号が範囲外になることがある。
    // 範囲外のままでは出力がどこにも届かず、メーターだけが動くので、ここで直す
    const auto numIn = device->getActiveInputChannels().countNumberOfSetBits();
    const auto numOut = device->getActiveOutputChannels().countNumberOfSetBits();

    auto fixChannel = [] (int channel, int availableChannels)
    {
        if (availableChannels <= 0)
            return -1;
        if (channel < 0)
            return -1;
        return juce::jlimit (0, availableChannels - 1, channel);
    };

    const auto currentRef = refChannel.load (std::memory_order_relaxed);

    if (currentRef != internalRefChannel)
    {
        // 入力が範囲外になったら、2ch以上なら末尾ch、1chなら内部参照へ
        const auto fixed = numIn == 0 ? internalRefChannel
                         : currentRef >= numIn ? (numIn > 1 ? numIn - 1 : internalRefChannel)
                         : currentRef;
        refChannel.store (fixed, std::memory_order_relaxed);
    }

    measChannel.store (fixChannel (measChannel.load (std::memory_order_relaxed), numIn), std::memory_order_relaxed);
    outputChannel.store (fixChannel (outputChannel.load (std::memory_order_relaxed), numOut), std::memory_order_relaxed);

    // Ref と Meas が同じ物理chになったら（ch 数の少ないデバイスへ切り替えたとき等）、
    // 伝達関数が 0 dB で平らになってしまうので Ref を内部参照へ落とす（issue #125）
    if (const auto r = refChannel.load (std::memory_order_relaxed);
        r != internalRefChannel && r >= 0 && r == measChannel.load (std::memory_order_relaxed))
        refChannel.store (internalRefChannel, std::memory_order_relaxed);

    // 系統ルーティングマスクを新しいデバイスの出力chに合わせる。存在しない ch のビットは落とし、
    // 1つも残らなければ固定したchへ張り直す（issue #126: 64ch でもシフトを未定義動作にしない）
    {
        const auto valid = channelMaskFor (numOut);
        const auto mask = outputMask.load (std::memory_order_relaxed) & valid;

        if (mask != 0)
            outputMask.store (mask, std::memory_order_relaxed);
        else if (const auto fixed = outputChannel.load (std::memory_order_relaxed); fixed >= 0 && fixed < 64)
            outputMask.store (1ull << fixed, std::memory_order_relaxed);
    }

    // デバイスが開き直されても励起は自動で再開しない（issue #102）。
    // audioDeviceStopped() で状態を idle に確定させているので、ここでは鳴り出さない。
    // 再開はユーザーが改めて開始する（抜線・ストール中に押した停止が無視されない）
    appliedSource = excitationSource.load (std::memory_order_relaxed);
    appliedMask = outputMask.load (std::memory_order_relaxed);
    appliedBuffer = activeBufferFor (appliedSource);
    sweepBufferSlot.adoptedBufferPtr.store (appliedSource == ExcitationSource::sweep ? appliedBuffer : nullptr,
                                            std::memory_order_release);
    wavBufferSlot.adoptedBufferPtr.store (appliedSource == ExcitationSource::wavFile ? appliedBuffer : nullptr,
                                          std::memory_order_release);
    appliedSourceAtomic.store (appliedSource, std::memory_order_release); // UI 公開値を同期（W6-3 / A-5）
    switchPending = false;
    pendingResumeAfterSwitch = false;
}

void AudioEngine::audioDeviceStopped()
{
    // デバイスが止まった時点で、励起の状態をメッセージスレッド側から確定させる（issue #102）。
    // コールバックは止まっている（AudioDeviceManager の callback lock 下）ので直接書いて安全。
    // running のまま残すと、再オープン時に古い状態から自動再開し、古い包絡から段差で鳴り出していた
    if (isExcitationAudible())
        stoppedByDeviceRestart.store (true, std::memory_order_relaxed);

    stopExcitation();
    noiseState.store (NoiseState::idle, std::memory_order_relaxed);
    fadePosition.store (0, std::memory_order_relaxed);
    fadeStartEnvelope.store (0.0f, std::memory_order_relaxed);
    fadeOutLengthOverride.store (0, std::memory_order_relaxed);
    currentFadeOutLength = 0;
    playbackPosition.store (0, std::memory_order_relaxed);
}

void AudioEngine::fadeOutAndWait (int timeoutMs)
{
    // 既に fadeOut 中でも早期リターンせず、idle まで待つ（S-4）。idle なら何もしない
    if (noiseState.load (std::memory_order_relaxed) == NoiseState::idle)
        return;

    stopExcitation();
    const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) juce::jmax (0, timeoutMs);

    while (noiseState.load (std::memory_order_relaxed) != NoiseState::idle)
    {
        if (juce::Time::getMillisecondCounter() > deadline || deviceManager.getCurrentAudioDevice() == nullptr)
            break;

        juce::Thread::sleep (5);
    }
}

void AudioEngine::audioDeviceError (const juce::String& errorMessage)
{
    // 任意のスレッド（オーディオ側含む）から呼ばれ得るため、ここではフラグを立てる
    // だけにする（issue #57: エラー処理でのファイルI/O・ロックを撤去）。
    // ログ出力と測定の停止は consumeDeviceError() を呼ぶメッセージスレッド側で行う
    stopExcitation();
    measurement.stopMeasurement(); // atomic フラグのみで RT 安全

    {
        // ロックを長時間持っているスレッドがある場合に備えて TryLock。
        // 取得できなければメッセージは欠落するが、音声スレッドを待たせないことを優先する
        const juce::ScopedTryLock lock (errorMutex);

        if (lock.isLocked())
            pendingErrorMessage = errorMessage;
    }
    hasPendingError.store (true, std::memory_order_release);
}

void AudioEngine::audioDeviceListChanged()
{
    if (suppressListChangeEvents.load (std::memory_order_acquire))
        return;

    if (rescanScheduled.exchange (true, std::memory_order_acq_rel))
        return;

    auto alive = aliveFlag;
    juce::MessageManager::callAsync ([this, alive]
    {
        if (! alive->load (std::memory_order_acquire))
            return;

        juce::Timer::callAfterDelay (250, [this, alive]
        {
            if (! alive->load (std::memory_order_acquire))
                return;

            rescanScheduled.store (false, std::memory_order_release);
            rescanDevices (false);
        });
    });
}

void AudioEngine::rescanDevices (bool forceNotify)
{
    const SuppressListEventsGuard guard (suppressListChangeEvents);
    auto* type = deviceManager.getCurrentDeviceTypeObject();
    if (type == nullptr)
        return;

    type->scanForDevices();
    // フォールバックは「除外前の一覧に対する既定インデックス」を、そのまま除外後の添字にしない。
    // 名前へ解決してから濾過済み一覧と照合する（W6-4 / A-12）
    const auto rawInputs = type->getDeviceNames (true);
    const auto rawOutputs = type->getDeviceNames (false);
    const auto inputs = getAvailableDeviceNames (true);
    const auto outputs = getAvailableDeviceNames (false);
    const bool listChanged = (inputs != lastPhysicalInputs || outputs != lastPhysicalOutputs);

    if (! listChanged && ! forceNotify)
        return;

    lastPhysicalInputs = inputs;
    lastPhysicalOutputs = outputs;
    deviceListGeneration.fetch_add (1, std::memory_order_relaxed);
    eeq::log::write ("device scan: input=[" + inputs.joinIntoString ("; ")
                     + "] / output=[" + outputs.joinIntoString ("; ") + "]");

    const auto setupNow = logicalSetup();
    const bool inputGone = setupNow.inputDeviceName.isNotEmpty() && ! inputs.contains (setupNow.inputDeviceName);
    const bool outputGone = setupNow.outputDeviceName.isNotEmpty() && ! outputs.contains (setupNow.outputDeviceName);

    if (inputGone || outputGone || deviceManager.getCurrentAudioDevice() == nullptr)
    {
        stopExcitation();
        measurement.stopMeasurement();

        juce::AudioDeviceManager::AudioDeviceSetup fallback = setupNow;
        if (inputGone || fallback.inputDeviceName.isEmpty())
            fallback.inputDeviceName = selectFallbackDeviceName (rawInputs,
                                                                type->getDefaultDeviceIndex (true),
                                                                inputs);
        if (outputGone || fallback.outputDeviceName.isEmpty())
            fallback.outputDeviceName = selectFallbackDeviceName (rawOutputs,
                                                                 type->getDefaultDeviceIndex (false),
                                                                 outputs);

        const auto missingName = inputGone ? setupNow.inputDeviceName : setupNow.outputDeviceName;
        const auto physicalFallback = toPhysicalSetup (fallback);
        const auto err = deviceManager.setAudioDeviceSetup (physicalFallback, true);
        releaseUnusedAggregates();

        if (err.isEmpty() && deviceManager.getCurrentAudioDevice() != nullptr)
        {
            usingFallbackDevice = true;
            eeq::log::write ("audio hot-unplug: switched to fallback "
                             + fallback.inputDeviceName + " / " + fallback.outputDeviceName);
            const juce::ScopedLock lock (errorMutex);
            fallbackNotice = juce::String (u8"オーディオデバイス（") + missingName
                           + juce::String (u8"）が切断されたため、既定のデバイスに切り替えました: ")
                           + fallback.inputDeviceName + " / " + fallback.outputDeviceName;
            hasFallbackNotice.store (true, std::memory_order_release);
        }
        return;
    }

    // フォールバック中かつ測定・発振が止まっているとき、元の優先デバイスが再接続されたら自動復帰する
    if (usingFallbackDevice && ! isExcitationAudible() && ! measurement.isMeasuring())
    {
        const bool wantInReady = preferredInputDeviceName.isNotEmpty() && inputs.contains (preferredInputDeviceName);
        const bool wantOutReady = preferredOutputDeviceName.isNotEmpty() && outputs.contains (preferredOutputDeviceName);
        const bool differsFromCurrent = (wantInReady && preferredInputDeviceName != setupNow.inputDeviceName)
                                     || (wantOutReady && preferredOutputDeviceName != setupNow.outputDeviceName);

        if (wantInReady && wantOutReady && differsFromCurrent)
        {
            auto restore = setupNow;
            restore.inputDeviceName = preferredInputDeviceName;
            restore.outputDeviceName = preferredOutputDeviceName;
            if (settings != nullptr)
            {
                if (const auto r = settings->getDoubleValue ("sampleRate", 0.0); r > 0.0)
                    restore.sampleRate = r;
                if (const auto b = settings->getIntValue ("bufferSize", 0); b > 0)
                    restore.bufferSize = b;
            }
            const auto err = deviceManager.setAudioDeviceSetup (toPhysicalSetup (restore), true);
            releaseUnusedAggregates();
            if (err.isEmpty())
            {
                if (auto* dev = deviceManager.getCurrentAudioDevice())
                    restoreSavedAssignment (dev->getActiveInputChannels().countNumberOfSetBits(),
                                            dev->getActiveOutputChannels().countNumberOfSetBits());
                usingFallbackDevice = false;
                eeq::log::write ("audio hot-plug: restored preferred devices \""
                                 + preferredInputDeviceName + "\" / \"" + preferredOutputDeviceName + "\"");
            }
        }
    }
}

//==============================================================================
// 起動時のデバイスオープン

void AudioEngine::openInitialDevice()
{
    const SuppressListEventsGuard guard (suppressListChangeEvents);
    juce::OwnedArray<juce::AudioIODeviceType> types;
    deviceManager.createAudioDeviceTypes (types);

    if (types.isEmpty())
        return;

    // デバイスタイプの優先順位（仕様 6.1）:
    //   Windows は ASIO を最優先、なければ WASAPI（共有 "Windows Audio"）へフォールバック。
    //   Mac は CoreAudio。どれも使えなければ先頭の型
    auto hasDevices = [] (juce::AudioIODeviceType* type)
    {
        type->scanForDevices();
        return type->getDeviceNames (true).size() + type->getDeviceNames (false).size() > 0;
    };

    auto findType = [&types, &hasDevices] (bool exact, const juce::String& name)
    {
        for (auto* type : types)
        {
            const auto matches = exact ? type->getTypeName() == name
                                       : type->getTypeName().containsIgnoreCase (name);

            if (matches && hasDevices (type))
                return type;
        }

        return (juce::AudioIODeviceType*) nullptr;
    };

    juce::AudioIODeviceType* chosen = nullptr;

   #if JUCE_WINDOWS
    chosen = findType (false, "ASIO");           // 仕様 6.1: ASIO を優先
    if (chosen == nullptr)
        chosen = findType (true, "Windows Audio"); // WASAPI 共有
    if (chosen == nullptr)
        chosen = findType (false, "Windows Audio"); // WASAPI の他のモード
   #elif JUCE_MAC
    chosen = findType (true, "CoreAudio");
   #endif

    if (chosen == nullptr && hasDevices (types[0]))
        chosen = types[0];

    if (chosen == nullptr)
    {
        eeq::log::write ("audio open FAILED: no usable device type");
        return;
    }

    deviceManager.setCurrentAudioDeviceType (chosen->getTypeName(), true);

    // 起動直後はまだ deviceManager がデバイス型を持っていない（initialise 内のスキャンで
    // 作られる）ため、ローカルの types で列挙する
    auto* typeForEnumeration = chosen;
    typeForEnumeration->scanForDevices(); // 遅延スキャンを明示的に起こす

    eeq::log::write ("device type: " + typeForEnumeration->getTypeName()
                     + " / input devices: [" + typeForEnumeration->getDeviceNames (true).joinIntoString ("; ")
                     + "] / output devices: [" + typeForEnumeration->getDeviceNames (false).joinIntoString ("; ") + "]");

    auto setup = deviceManager.getAudioDeviceSetup();

    // デバイス名が未指定のときは、入力/出力それぞれの既定デバイスを明示的に埋める。
    // （名前が空のまま setAudioDeviceSetup に渡すと、JUCE はエラー無しで何も開かない）
    if (setup.inputDeviceName.isEmpty())
    {
        const auto names = typeForEnumeration->getDeviceNames (true);

        if (! names.isEmpty())
            setup.inputDeviceName = names[typeForEnumeration->getDefaultDeviceIndex (true)];
    }

    if (setup.outputDeviceName.isEmpty())
    {
        const auto names = typeForEnumeration->getDeviceNames (false);

        if (! names.isEmpty())
            setup.outputDeviceName = names[typeForEnumeration->getDefaultDeviceIndex (false)];
    }
    setup.useDefaultInputChannels = false;
    setup.useDefaultOutputChannels = false;
    setup.inputChannels.clear();
    setup.inputChannels.setRange (0, 64, true);
    setup.outputChannels.clear();
    setup.outputChannels.setRange (0, 64, true);

    if (settings != nullptr)
    {
        const auto savedInputName = settings->getValue ("inputDeviceName");
        const auto savedOutputName = settings->getValue ("outputDeviceName");

        if (savedInputName.isNotEmpty())
            setup.inputDeviceName = savedInputName;

        if (savedOutputName.isNotEmpty())
            setup.outputDeviceName = savedOutputName;

        const auto savedRate = settings->getDoubleValue ("sampleRate", 0.0);

        if (savedRate > 0.0)
            setup.sampleRate = savedRate;

        const auto savedBuffer = settings->getIntValue ("bufferSize", 0);

        if (savedBuffer > 0)
            setup.bufferSize = savedBuffer;
    }

    preferredInputDeviceName = setup.inputDeviceName;
    preferredOutputDeviceName = setup.outputDeviceName;

    const auto physicalSetup = toPhysicalSetup (setup);
    auto error = deviceManager.initialise (0, 0, nullptr, true, {}, &physicalSetup);

    eeq::log::write ("initialise result: \"" + error + "\" setup: input=\"" + setup.inputDeviceName
                     + "\" output=\"" + setup.outputDeviceName + "\"");

    usingFallbackDevice = false;
    if (error.isNotEmpty() || deviceManager.getCurrentAudioDevice() == nullptr)
    {
        // フォールバック（issue #124）: 保存したデバイスが無い（未接続）などで開けなかったら、
        // この型の既定の入出力デバイスを「名前を明示して」開き直す。
        // JUCE は失敗時に currentSetup のデバイス名を消すため、getAudioDeviceSetup() から作ると
        // 名前が空のまま initialise され、エラーも出ずに何も開かない（=無音で起動していた）
        eeq::log::write ("initial open FAILED: " + (error.isNotEmpty() ? error : juce::String ("no device"))
                         + " (falling back to the default devices)");

        juce::AudioDeviceManager::AudioDeviceSetup fallback;
        const auto inputs = typeForEnumeration->getDeviceNames (true);
        const auto outputs = typeForEnumeration->getDeviceNames (false);

        if (! inputs.isEmpty())
            fallback.inputDeviceName = inputs[juce::jmax (0, typeForEnumeration->getDefaultDeviceIndex (true))];

        if (! outputs.isEmpty())
            fallback.outputDeviceName = outputs[juce::jmax (0, typeForEnumeration->getDefaultDeviceIndex (false))];

        fallback.sampleRate = 0.0;
        fallback.bufferSize = 0;

        const auto physicalFallback = toPhysicalSetup (fallback);
        const auto fallbackError = deviceManager.initialise (0, 0, nullptr, true, {}, &physicalFallback);

        if (deviceManager.getCurrentAudioDevice() != nullptr)
        {
            usingFallbackDevice = true;
            const juce::ScopedLock lock (errorMutex);
            fallbackNotice = juce::String (u8"前回のオーディオデバイス（")
                           + (setup.inputDeviceName.isNotEmpty() ? setup.inputDeviceName : setup.outputDeviceName)
                           + juce::String (u8"）が見つからないため、既定のデバイスで開きました: ")
                           + fallback.inputDeviceName + " / " + fallback.outputDeviceName;
            hasFallbackNotice.store (true, std::memory_order_release);
        }
        else
        {
            eeq::log::write ("fallback open FAILED: " + fallbackError);
            const juce::ScopedLock lock (errorMutex);
            pendingErrorMessage = juce::String (u8"オーディオデバイスを開けませんでした。上部バーで入力・出力を選んでください。")
                                + (fallbackError.isNotEmpty() ? "\n" + fallbackError : juce::String());
            hasPendingError.store (true, std::memory_order_release);
        }
    }

    int numInputs = 0, numOutputs = 0;

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        numInputs = device->getActiveInputChannels().countNumberOfSetBits();
        numOutputs = device->getActiveOutputChannels().countNumberOfSetBits();

        releaseUnusedAggregates();
        const auto setupNow = logicalSetup();
        const auto viaAggregate = AggregateDevicePair::isAggregateName (deviceManager.getAudioDeviceSetup().inputDeviceName);
        eeq::log::write (juce::String (viaAggregate ? "(via aggregate device) " : "") + "audio opened: input=\"" + (setupNow.inputDeviceName.isNotEmpty() ? setupNow.inputDeviceName : juce::String (u8"(既定)"))
                         + "\" output=\"" + (setupNow.outputDeviceName.isNotEmpty() ? setupNow.outputDeviceName : juce::String (u8"(既定)"))
                         + "\" rate=" + juce::String (juce::roundToInt (device->getCurrentSampleRate()))
                         + " buffer=" + juce::String (device->getCurrentBufferSizeSamples())
                         + " in=" + juce::String (numInputs) + "ch"
                         + " out=" + juce::String (numOutputs) + "ch");
    }
    else
    {
        eeq::log::write ("audio open FAILED: no device");
    }

    // 既定のサンプルレートは 48 kHz（仕様 2.）。保存された設定がなければ切り替える
    if (settings != nullptr && settings->getDoubleValue ("sampleRate", 0.0) == 0.0)
    {
        if (auto* device = deviceManager.getCurrentAudioDevice())
        {
            if (device->getAvailableSampleRates().contains (48000.0)
                && std::abs (device->getCurrentSampleRate() - 48000.0) > 0.5)
                applyRateAndBuffer (48000.0, -1);
        }
    }

    restoreSavedAssignment (numInputs, numOutputs);

    if (auto* activeType = deviceManager.getCurrentDeviceTypeObject())
    {
        lastPhysicalInputs = getAvailableDeviceNames (true);
        lastPhysicalOutputs = getAvailableDeviceNames (false);
        if (listenedDeviceType != activeType)
        {
            if (listenedDeviceType != nullptr)
                listenedDeviceType->removeListener (this);
            activeType->addListener (this);
            listenedDeviceType = activeType;
        }
    }
}

void AudioEngine::restoreSavedAssignment (int numInputs, int numOutputs)
{
    const auto clamp = [] (int saved, int available, int fallback)
    { return saved >= 0 && saved < available ? saved : fallback; };

    const auto savedRef = settings != nullptr ? settings->getIntValue ("refChannel", 1) : 1;
    const auto savedMeas = settings != nullptr ? settings->getIntValue ("measChannel", 0) : 0;
    const auto savedOut = settings != nullptr ? settings->getIntValue ("outputChannel", 0) : 0;

    if (savedRef == internalRefChannel)
    {
        refChannel.store (internalRefChannel, std::memory_order_relaxed);
    }
    else
    {
        // 入力が1chしかないときは Ref を内部参照にする（マイクを Meas に残すため）
        refChannel.store (clamp (savedRef, numInputs, numInputs > 1 ? 1 : internalRefChannel),
                          std::memory_order_relaxed);
    }
    measChannel.store (clamp (savedMeas, numInputs, numInputs > 0 ? 0 : -1), std::memory_order_relaxed);
    outputChannel.store (clamp (savedOut, numOutputs, 0), std::memory_order_relaxed);

    // 系統ルーティング。保存があれば復元し、なければ出力1chだけ
    if (settings != nullptr)
    {
        const auto savedMask = (uint64_t) settings->getValue ("outputMask",
                                                              juce::String (1ull << outputChannel.load (std::memory_order_relaxed)))
                                       .getLargeIntValue();

        // 保存したマスクは今のデバイスの出力chと照合する（存在しない ch だけを指していると
        // どこからも音が出ないのにメーターは振れる: issue #126）
        if (const auto valid = savedMask & channelMaskFor (numOutputs); valid != 0)
            outputMask.store (valid, std::memory_order_relaxed);
        else
            outputMask.store (1ull << juce::jlimit (0, 63, outputChannel.load (std::memory_order_relaxed)),
                              std::memory_order_relaxed);

        const auto savedCeiling = (float) settings->getDoubleValue ("outputCeilingDb", 0.0);
        const auto safeCeiling = std::isfinite (savedCeiling) ? juce::jlimit (-60.0f, 0.0f, savedCeiling) : -60.0f;
        outputCeilingDb.store (safeCeiling, std::memory_order_release);
    }

    if (settings != nullptr)
    {
        // 起動時は確認ダイアログの上限（−20 dBFS）を超えて復元しない（issue #100:
        // 上限測定などで上げたレベルが保存され、次回起動後に確認なしで大音量が出ていた）
        const auto savedLevel = (float) settings->getDoubleValue ("noiseLevelDb", defaultNoiseLevelDb);
        noiseLevelDb.store (juce::jlimit (-60.0f, outputLevelLimitDb, std::isfinite (savedLevel) ? savedLevel : defaultNoiseLevelDb),
                            std::memory_order_relaxed);
    }

    // 起動時の Ref == Meas（内部参照でない同一物理ch）を防ぐ（S-8）。伝達関数が 0 dB で
    // 平らになる誤測定を避けるため、内部参照へフォールバックする（issue #125 と同じ方針）
    if (const auto r = refChannel.load (std::memory_order_relaxed);
        r != internalRefChannel && r >= 0 && r == measChannel.load (std::memory_order_relaxed))
        refChannel.store (internalRefChannel, std::memory_order_relaxed);
}

bool AudioEngine::checkInputHealth (juce::uint32 nowMs)
{
    const auto generation = deviceGeneration.load (std::memory_order_relaxed);

    if (generation != diagLastGeneration)
    {
        // デバイスが開き直された: 立ち上がりを待ってから判定し直す
        diagLastGeneration = generation;
        {
            const auto setupNow = logicalSetup();
            builtInSpeakerKeepAlive.update (setupNow.inputDeviceName, setupNow.outputDeviceName);
        }
        diagLastCheckMs = nowMs;
        diagLastBlocks = diagBlocks.load (std::memory_order_relaxed);
        diagInputPeak.store (0.0f, std::memory_order_relaxed);
        diagLastState = -1;
        return false;
    }

    if (nowMs - diagLastCheckMs < 2000u)
        return diagLastState > 0;

    // クロック差の補正の開始・停止をログに残す（約 2 秒ごとに確認）
    {
        const auto ppm = measurement.getCompensatedDriftPpm();
        const bool compensating = ppm != 0.0f;

        if (compensating != diagLastDriftCompensating)
        {
            eeq::log::write (compensating ? "clock drift: compensating " + juce::String (ppm, 1)
                                                + " ppm between the output and input clocks"
                                          : juce::String ("clock drift: compensation stopped"));
            diagLastDriftCompensating = compensating;
        }
    }

    const auto elapsedMs = nowMs - diagLastCheckMs;
    const auto blocks = diagBlocks.load (std::memory_order_relaxed);
    const auto newBlocks = blocks - diagLastBlocks;
    const auto peak = diagInputPeak.exchange (0.0f, std::memory_order_relaxed);
    diagLastCheckMs = nowMs;
    diagLastBlocks = blocks;

    auto* device = deviceManager.getCurrentAudioDevice();
    // コールバックが一度も来ていないと diagNumInputs は 0 のままなので、デバイスの有効chで判定する
    const auto numInputs = device != nullptr ? device->getActiveInputChannels().countNumberOfSetBits() : 0;

    if (device == nullptr || numInputs <= 0)
        return false; // 入力が無い構成は判定しない

    const int state = newBlocks == 0 ? 2 : (peak <= 0.0f ? 1 : 0);

    // M-1: コールバックが止まっている（state == 2）のに停止要求も無い場合、
    // noiseState が鳴っているまま残って UI に「発振中」が出続けるのを防ぐ
    if (state == 2 && excitationRequest.load (std::memory_order_acquire) == 0)
        noiseState.store (NoiseState::idle, std::memory_order_relaxed);

    if (state != diagLastState)
    {
        const auto setup = logicalSetup();
        const auto bufferSize = juce::jmax (1, device->getCurrentBufferSizeSamples());
        const auto expectedBlocks = currentSampleRate.load() * (double) elapsedMs / 1000.0 / (double) bufferSize;

        juce::String text = state == 0 ? "input check: OK" : state == 1 ? juce::String ("input check: DIGITAL SILENCE (all input samples are exactly 0)") + (builtInSpeakerKeepAlive.inputIsBuiltInMic() ? " [built-in mic: is the built-in speaker volume 0 or muted?]" : "")
                                                                        : "input check: NO CALLBACKS (audio thread is not running)";
        text << " | input=\"" << setup.inputDeviceName << "\" output=\"" << setup.outputDeviceName << "\""
             << " channels=" << numInputs
             << " peak=" << (peak > 0.0f ? juce::String (juce::Decibels::gainToDecibels (peak), 1) + " dBFS" : juce::String ("0"))
             << " blocks=" << juce::String ((juce::int64) newBlocks) << "/" << juce::String (juce::roundToInt (expectedBlocks)) << " expected"
             << " xruns=" << device->getXRunCount();
        eeq::log::write (text);
        diagLastState = state;
    }

    return state > 0;
}

} // namespace eeq::audio
