#pragma once

#include "Core/JuceModules.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace eeq::core
{

/** Timer Macro の 1 ステップ定義（Issue #79） */
struct MacroStep
{
    enum class Mode
    {
        transferFunction = 0,
        rtaSpl = 1
    };

    juce::String name;
    Mode mode = Mode::transferFunction;
    double durationSeconds = 5.0;
    int fftSize = 8192;
    bool allowExcitation = false; // globalAllowExcitation と両方 true のときだけ励起音を開始する
    float excitationLevelDb = -30.0f;
    bool saveSnapshotOnFinish = true;

    [[nodiscard]] juce::var toVar() const
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("name", name);
        o->setProperty ("mode", (int) mode);
        o->setProperty ("durationSeconds", durationSeconds);
        o->setProperty ("fftSize", fftSize);
        o->setProperty ("allowExcitation", allowExcitation);
        o->setProperty ("excitationLevelDb", (double) excitationLevelDb);
        o->setProperty ("saveSnapshotOnFinish", saveSnapshotOnFinish);
        return juce::var (o);
    }

    static MacroStep fromVar (const juce::var& v)
    {
        MacroStep s;
        if (auto* o = v.getDynamicObject())
        {
            s.name = o->getProperty ("name").toString();
            s.mode = (Mode) juce::jlimit (0, 1, (int) o->getProperty ("mode"));
            s.durationSeconds = (double) o->getProperty ("durationSeconds");
            s.fftSize = (int) o->getProperty ("fftSize");
            s.allowExcitation = (bool) o->getProperty ("allowExcitation");
            s.excitationLevelDb = (float) (double) o->getProperty ("excitationLevelDb");
            s.saveSnapshotOnFinish = (bool) o->getProperty ("saveSnapshotOnFinish");
        }
        return s;
    }
};

/** Timer Macro 全体定義 */
struct MacroDefinition
{
    juce::String name;
    bool globalAllowExcitation = false;
    std::vector<MacroStep> steps;

    [[nodiscard]] juce::var toVar() const
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("name", name);
        o->setProperty ("globalAllowExcitation", globalAllowExcitation);
        juce::Array<juce::var> arr;
        for (const auto& st : steps)
            arr.add (st.toVar());
        o->setProperty ("steps", arr);
        return juce::var (o);
    }

    static MacroDefinition fromVar (const juce::var& v)
    {
        MacroDefinition d;
        if (auto* o = v.getDynamicObject())
        {
            d.name = o->getProperty ("name").toString();
            d.globalAllowExcitation = (bool) o->getProperty ("globalAllowExcitation");
            if (const auto* arr = o->getProperty ("steps").getArray())
                for (const auto& item : *arr)
                    d.steps.push_back (MacroStep::fromVar (item));
        }
        return d;
    }
};

/** RTA / Transfer Function 測定タスクを順序と時間で自動実行する安全ステートマシン（Issue #79） */
class TimerMacroRunner
{
public:
    enum class State
    {
        idle,
        running,
        paused,
        completed,
        aborted,
        failed
    };

    struct Callbacks
    {
        std::function<bool()> isDeviceHealthy;
        std::function<void (const MacroStep&)> startMeasurement;
        std::function<void()> stopMeasurement;
        std::function<void (float levelDb)> startExcitation;
        std::function<void()> stopExcitation;
        std::function<void (const MacroStep&)> saveSnapshot;
    };

    bool start (const MacroDefinition& def, const Callbacks& cb, juce::String& errorOut)
    {
        if (def.steps.empty())
        {
            fail ("macro has no steps", cb);
            errorOut = failReason;
            return false;
        }

        for (size_t i = 0; i < def.steps.size(); ++i)
        {
            const auto& st = def.steps[i];
            if (! (st.durationSeconds > 0.0) || ! std::isfinite (st.durationSeconds)
                || ! std::isfinite (st.excitationLevelDb))
            {
                fail ("invalid duration or level in step " + juce::String ((int) i + 1), cb);
                errorOut = failReason;
                return false;
            }
        }

        if (cb.isDeviceHealthy != nullptr && ! cb.isDeviceHealthy())
        {
            fail ("audio device not healthy", cb);
            errorOut = failReason;
            return false;
        }

        definition = def;
        stepIdx = 0;
        stepElapsed = 0.0;
        failReason.clear();
        currentState = State::running;
        enterCurrentStep (cb);
        return true;
    }

    void advance (double dtSeconds, const Callbacks& cb)
    {
        if (currentState != State::running || dtSeconds <= 0.0)
            return;

        if (cb.isDeviceHealthy != nullptr && ! cb.isDeviceHealthy())
        {
            fail ("device disconnected or unhealthy", cb);
            return;
        }

        double remainingDt = dtSeconds;
        while (remainingDt > 0.0 && currentState == State::running)
        {
            const auto& step = definition.steps[stepIdx];
            const double left = std::max (0.0, step.durationSeconds - stepElapsed);
            if (remainingDt + 1.0e-9 < left)
            {
                stepElapsed += remainingDt;
                remainingDt = 0.0;
            }
            else
            {
                remainingDt -= left;
                exitCurrentStep (cb, true);
                ++stepIdx;
                stepElapsed = 0.0;

                if (stepIdx >= definition.steps.size())
                {
                    currentState = State::completed;
                    break;
                }

                enterCurrentStep (cb);
            }
        }
    }

    void pause (const Callbacks& cb)
    {
        if (currentState != State::running)
            return;

        if (cb.stopExcitation != nullptr)
            cb.stopExcitation();
        if (cb.stopMeasurement != nullptr)
            cb.stopMeasurement();
        currentState = State::paused;
    }

    void resume (const Callbacks& cb)
    {
        if (currentState != State::paused || stepIdx >= definition.steps.size())
            return;

        if (cb.isDeviceHealthy != nullptr && ! cb.isDeviceHealthy())
        {
            fail ("device disconnected or unhealthy", cb);
            return;
        }

        currentState = State::running;
        enterCurrentStep (cb);
    }

    void abort (const juce::String& reason, const Callbacks& cb)
    {
        if (cb.stopExcitation != nullptr)
            cb.stopExcitation();
        if (cb.stopMeasurement != nullptr)
            cb.stopMeasurement();
        failReason = reason.isNotEmpty() ? reason : juce::String ("aborted by user");
        currentState = State::aborted;
    }

    [[nodiscard]] State state() const noexcept { return currentState; }
    [[nodiscard]] size_t currentStepIndex() const noexcept { return stepIdx; }
    [[nodiscard]] size_t totalSteps() const noexcept { return definition.steps.size(); }
    [[nodiscard]] double remainingStepSeconds() const noexcept
    {
        if (stepIdx >= definition.steps.size())
            return 0.0;
        return std::max (0.0, definition.steps[stepIdx].durationSeconds - stepElapsed);
    }

    [[nodiscard]] double progress() const noexcept
    {
        if (definition.steps.empty())
            return 0.0;
        if (currentState == State::completed)
            return 1.0;

        double total = 0.0, done = 0.0;
        for (size_t i = 0; i < definition.steps.size(); ++i)
        {
            total += definition.steps[i].durationSeconds;
            if (i < stepIdx)
                done += definition.steps[i].durationSeconds;
            else if (i == stepIdx)
                done += std::min (stepElapsed, definition.steps[i].durationSeconds);
        }
        return total > 0.0 ? std::clamp (done / total, 0.0, 1.0) : 0.0;
    }

    [[nodiscard]] const juce::String& failureReason() const noexcept { return failReason; }

private:
    void enterCurrentStep (const Callbacks& cb)
    {
        const auto& step = definition.steps[stepIdx];
        if (cb.startMeasurement != nullptr)
            cb.startMeasurement (step);

        // 明示的に全体とステップの両方で許可されない限り、励起音を暗黙に開始しない
        if (definition.globalAllowExcitation && step.allowExcitation && cb.startExcitation != nullptr)
            cb.startExcitation (step.excitationLevelDb);
    }

    void exitCurrentStep (const Callbacks& cb, bool saveSnap)
    {
        const auto& step = definition.steps[stepIdx];
        if (saveSnap && step.saveSnapshotOnFinish && cb.saveSnapshot != nullptr)
            cb.saveSnapshot (step);

        if (cb.stopExcitation != nullptr)
            cb.stopExcitation();
        if (cb.stopMeasurement != nullptr)
            cb.stopMeasurement();
    }

    void fail (const juce::String& reason, const Callbacks& cb)
    {
        if (cb.stopExcitation != nullptr)
            cb.stopExcitation();
        if (cb.stopMeasurement != nullptr)
            cb.stopMeasurement();
        failReason = reason;
        currentState = State::failed;
    }

    MacroDefinition definition;
    State currentState = State::idle;
    size_t stepIdx = 0;
    double stepElapsed = 0.0;
    juce::String failReason;
};

} // namespace eeq::core
