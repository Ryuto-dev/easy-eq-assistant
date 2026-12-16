#pragma once

#include "MeasurementEngine.h"
#include "RtaSplAnalyzer.h"

#include "Core/JuceModules.h"

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace eeq::dsp
{

/** 1 エンジン分の測定構成設定（Issue #78） */
struct MultiEngineConfig
{
    juce::String id;
    juce::String name;
    int refChannel = -1;  // -1 = 内部リファレンス、0.. = 物理入力チャンネル
    int measChannel = 0;  // 測定マイク入力チャンネル
    int fftSize = 8192;
    AveragingConfig averaging { AveragingConfig::Mode::exponential, 16 };
    juce::dsp::WindowingFunction<float>::WindowingMethod window = juce::dsp::WindowingFunction<float>::hann;
    bool mtwEnabled = true;

    [[nodiscard]] juce::var toVar() const
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", id);
        o->setProperty ("name", name);
        o->setProperty ("refChannel", refChannel);
        o->setProperty ("measChannel", measChannel);
        o->setProperty ("fftSize", fftSize);
        o->setProperty ("avgMode", (int) averaging.mode);
        o->setProperty ("maxAverages", averaging.maxAverages);
        o->setProperty ("window", (int) window);
        o->setProperty ("mtwEnabled", mtwEnabled);
        return juce::var (o);
    }

    static MultiEngineConfig fromVar (const juce::var& v)
    {
        MultiEngineConfig c;
        if (auto* o = v.getDynamicObject())
        {
            c.id = o->getProperty ("id").toString();
            c.name = o->getProperty ("name").toString();
            c.refChannel = (int) o->getProperty ("refChannel");
            c.measChannel = (int) o->getProperty ("measChannel");
            const int fft = (int) o->getProperty ("fftSize");
            c.fftSize = fft >= 256 ? fft : 8192;
            c.averaging.mode = (AveragingConfig::Mode) juce::jlimit (0, 2, (int) o->getProperty ("avgMode"));
            c.averaging.maxAverages = juce::jlimit (1, 256, (int) o->getProperty ("maxAverages"));
            c.window = (juce::dsp::WindowingFunction<float>::WindowingMethod) juce::jlimit (0, 5, (int) o->getProperty ("window"));
            c.mtwEnabled = (bool) o->getProperty ("mtwEnabled");
        }
        return c;
    }
};

/** 複数チャンネルペア・設定の独立 RTA / Transfer Function MeasurementEngine を同時運用するマネージャ（Issue #78） */
class MultiMeasurementManager
{
public:
    static constexpr int maxEngines = 8;

    ~MultiMeasurementManager() { stopAll(); }

    bool addEngine (const MultiEngineConfig& cfg, double sampleRate, juce::String& errorOut)
    {
        if (cfg.id.isEmpty())
        {
            errorOut = "engine id must not be empty";
            return false;
        }

        const std::lock_guard<std::mutex> sl (configMutex);
        if ((int) slots.size() >= maxEngines)
        {
            errorOut = "maximum number of simultaneous measurement engines reached";
            return false;
        }

        for (const auto& existing : slots)
        {
            if (existing->config.id == cfg.id)
            {
                errorOut = "duplicate engine id: " + cfg.id;
                return false;
            }
        }

        const double fs = sampleRate > 0.0 ? sampleRate : 48000.0;
        auto slot = std::make_unique<EngineSlot>();
        slot->config = cfg;
        slot->ring = std::make_unique<SampleRingBuffer> (1 << 17);
        slot->engine = std::make_unique<MeasurementEngine> (*slot->ring);
        slot->spl = std::make_unique<RtaSplAnalyzer>();

        slot->engine->configure (cfg.fftSize, fs, cfg.averaging, cfg.window);
        slot->engine->setMtwEnabled (cfg.mtwEnabled);
        slot->spl->configure (fs, 3, 1.0);
        slot->engine->setSplAnalyzer (slot->spl.get());

        slots.push_back (std::move (slot));
        return true;
    }

    bool removeEngine (const juce::String& id)
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        for (auto it = slots.begin(); it != slots.end(); ++it)
        {
            if ((*it)->config.id == id)
            {
                if ((*it)->engine != nullptr)
                    (*it)->engine->stopMeasurement();
                slots.erase (it);
                return true;
            }
        }
        return false;
    }

    bool startEngine (const juce::String& id)
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        if (auto* slot = findSlot (id))
        {
            slot->engine->startMeasurement();
            return true;
        }
        return false;
    }

    bool stopEngine (const juce::String& id)
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        if (auto* slot = findSlot (id))
        {
            slot->engine->stopMeasurement();
            return true;
        }
        return false;
    }

    bool pauseEngine (const juce::String& id)
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        if (auto* slot = findSlot (id))
        {
            slot->engine->pauseMeasurement();
            return true;
        }
        return false;
    }

    bool resumeEngine (const juce::String& id)
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        if (auto* slot = findSlot (id))
        {
            slot->engine->resumeMeasurement();
            return true;
        }
        return false;
    }

    void startAll()
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        for (auto& slot : slots)
            if (slot->engine != nullptr)
                slot->engine->startMeasurement();
    }

    void stopAll()
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        for (auto& slot : slots)
            if (slot->engine != nullptr)
                slot->engine->stopMeasurement();
    }

    void pauseAll()
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        for (auto& slot : slots)
            if (slot->engine != nullptr)
                slot->engine->pauseMeasurement();
    }

    void resumeAll()
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        for (auto& slot : slots)
            if (slot->engine != nullptr)
                slot->engine->resumeMeasurement();
    }

    /** 各スロットに設定された Ref / Meas チャンネルペアをそれぞれのリングバッファへ分配（非ブロッキング） */
    void routeAudioBlock (const float* const* inputChannelData, int numInputChannels,
                          const float* internalRef, int numSamples)
    {
        if (numSamples <= 0)
            return;

        std::unique_lock<std::mutex> ul (configMutex, std::try_to_lock);
        if (! ul.owns_lock())
            return;

        std::array<float, 1024> zeroBuf {};

        for (auto& slot : slots)
        {
            if (slot->ring == nullptr)
                continue;

            const float* refPtr = nullptr;
            if (slot->config.refChannel < 0)
                refPtr = internalRef;
            else if (inputChannelData != nullptr && slot->config.refChannel < numInputChannels)
                refPtr = inputChannelData[slot->config.refChannel];

            const float* measPtr = nullptr;
            if (inputChannelData != nullptr && slot->config.measChannel >= 0 && slot->config.measChannel < numInputChannels)
                measPtr = inputChannelData[slot->config.measChannel];

            int offset = 0;
            while (offset < numSamples)
            {
                const int chunk = std::min (numSamples - offset, (int) zeroBuf.size());
                const float* r = refPtr != nullptr ? (refPtr + offset) : zeroBuf.data();
                const float* m = measPtr != nullptr ? (measPtr + offset) : zeroBuf.data();
                slot->ring->write (r, m, chunk);
                offset += chunk;
            }
        }
    }

    [[nodiscard]] std::shared_ptr<const SpectrumFrame> getLatestFrame (const juce::String& id) const
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        if (const auto* slot = findSlot (id))
            return slot->config.mtwEnabled ? slot->engine->getLatestMtwFrame() : slot->engine->getLatestFrame();
        return nullptr;
    }

    [[nodiscard]] std::optional<RtaSplAnalyzer::SplSnapshot> getSplSnapshot (const juce::String& id) const
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        if (const auto* slot = findSlot (id); slot != nullptr && slot->spl != nullptr)
        {
            RtaSplAnalyzer::SplSnapshot out;
            slot->spl->copySpl (out);
            return out;
        }
        return std::nullopt;
    }

    [[nodiscard]] int getAverages (const juce::String& id) const
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        if (const auto* slot = findSlot (id); slot != nullptr && slot->engine != nullptr)
            return slot->engine->getAveragesLockFree();
        return 0;
    }

    [[nodiscard]] int engineCount() const
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        return (int) slots.size();
    }

    [[nodiscard]] int activeEngineCount() const
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        int active = 0;
        for (const auto& s : slots)
            if (s->engine != nullptr && s->engine->isMeasuring() && ! s->engine->isPaused())
                ++active;
        return active;
    }

    [[nodiscard]] double estimatedCpuLoadPercent() const
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        double load = 0.0;
        for (const auto& s : slots)
        {
            if (s->engine != nullptr && s->engine->isMeasuring() && ! s->engine->isPaused())
            {
                const double oct = std::log2 ((double) std::max (256, s->config.fftSize));
                load += oct * (s->config.mtwEnabled ? 0.55 : 0.35);
            }
        }
        return std::clamp (load, 0.0, 100.0);
    }

    [[nodiscard]] juce::var toVar() const
    {
        const std::lock_guard<std::mutex> sl (configMutex);
        juce::Array<juce::var> arr;
        for (const auto& s : slots)
            arr.add (s->config.toVar());
        return juce::var (arr);
    }

    void loadFromVar (const juce::var& v, double sampleRate)
    {
        stopAll();
        {
            const std::lock_guard<std::mutex> sl (configMutex);
            slots.clear();
        }
        if (const auto* arr = v.getArray())
        {
            for (const auto& item : *arr)
            {
                juce::String err;
                (void) addEngine (MultiEngineConfig::fromVar (item), sampleRate, err);
            }
        }
    }

private:
    struct EngineSlot
    {
        MultiEngineConfig config;
        std::unique_ptr<SampleRingBuffer> ring;
        std::unique_ptr<MeasurementEngine> engine;
        std::unique_ptr<RtaSplAnalyzer> spl;
    };

    EngineSlot* findSlot (const juce::String& id) const noexcept
    {
        for (const auto& s : slots)
            if (s->config.id == id)
                return s.get();
        return nullptr;
    }

    mutable std::mutex configMutex;
    std::vector<std::unique_ptr<EngineSlot>> slots;
};

} // namespace eeq::dsp
