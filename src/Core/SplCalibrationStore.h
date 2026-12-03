#pragma once

#include "Core/JuceModules.h"

#include <cmath>

namespace eeq::core
{

// 入力デバイスごとの SPL 校正オフセット保持（感度の異なるマイク／インターフェースに
// 別デバイスの校正値が流用されるのを防ぐ）。
// 旧形式のグローバルキー（splCalibrationOffsetDb）は、保存されていた inputDeviceName と
// 一致するデバイスに対してのみ初回マイグレーションを行う。
class SplCalibrationStore
{
public:
    struct Entry
    {
        double offsetDb = 0.0;
        juce::String savedAt;

        [[nodiscard]] bool isCalibrated() const noexcept
        {
            return std::isfinite (offsetDb) && std::abs (offsetDb) >= 1.0e-9;
        }
    };

    static constexpr const char* mapKey = "splCalibrationByInputDevice";
    static constexpr const char* legacyOffsetKey = "splCalibrationOffsetDb";
    static constexpr const char* legacySavedAtKey = "splCalibrationSavedAt";
    static constexpr const char* legacyInputDeviceKey = "inputDeviceName";

    [[nodiscard]] static Entry load (juce::PropertiesFile& settings, const juce::String& inputDeviceName)
    {
        if (inputDeviceName.trim().isEmpty())
            return {};

        const auto mapText = settings.getValue (mapKey);
        const auto mapVar = juce::JSON::parse (mapText);
        auto* obj = mapVar.getDynamicObject();
        const bool mapHasEntries = obj != nullptr && ! obj->getProperties().isEmpty();

        if (obj != nullptr && obj->hasProperty (inputDeviceName))
        {
            const auto entryVar = obj->getProperty (inputDeviceName);
            if (auto* entryObj = entryVar.getDynamicObject())
            {
                Entry e;
                const auto v = (double) entryObj->getProperty ("offsetDb");
                e.offsetDb = std::isfinite (v) ? v : 0.0;
                e.savedAt = entryObj->getProperty ("savedAt").toString();
                return e;
            }
        }

        // 旧グローバルキーからの安全マイグレーション:
        // mapKey が未作成（初回）のときだけ、保存されていた inputDeviceName と一致する
        // デバイスに限って移行する。すでに他デバイスが登録済みなら、未登録デバイスには
        // 必ず未校正 { 0.0, "" } を返す（別マイクへ校正値を流用しない: W5-2）
        if (mapHasEntries)
            return {};

        const auto legacyOffset = settings.getDoubleValue (legacyOffsetKey, 0.0);
        const auto legacyDevice = settings.getValue (legacyInputDeviceKey);
        if (std::isfinite (legacyOffset) && std::abs (legacyOffset) >= 1.0e-9
            && legacyDevice.isNotEmpty() && legacyDevice == inputDeviceName)
        {
            Entry migrated;
            migrated.offsetDb = legacyOffset;
            migrated.savedAt = settings.getValue (legacySavedAtKey);
            save (settings, inputDeviceName, migrated.offsetDb, migrated.savedAt);
            return migrated;
        }

        return {};
    }

    static void save (juce::PropertiesFile& settings, const juce::String& inputDeviceName,
                      double offsetDb, const juce::String& savedAt)
    {
        if (inputDeviceName.trim().isEmpty())
            return;

        auto mapVar = juce::JSON::parse (settings.getValue (mapKey));
        auto* rootObj = mapVar.getDynamicObject();
        juce::DynamicObject::Ptr holder;
        if (rootObj == nullptr)
        {
            holder = new juce::DynamicObject();
            rootObj = holder.get();
            mapVar = juce::var (rootObj);
        }

        auto* entryObj = new juce::DynamicObject();
        const auto safeOffset = std::isfinite (offsetDb) ? offsetDb : 0.0;
        entryObj->setProperty ("offsetDb", safeOffset);
        entryObj->setProperty ("savedAt", savedAt);
        rootObj->setProperty (inputDeviceName, juce::var (entryObj));

        settings.setValue (mapKey, juce::JSON::toString (mapVar, true));
        // 旧グローバルキーは書き戻さない（書き戻すと次のデバイス切替で誤マイグレーションする: W5-2）
        settings.saveIfNeeded();
    }

    static void clear (juce::PropertiesFile& settings, const juce::String& inputDeviceName)
    {
        if (inputDeviceName.trim().isEmpty())
            return;

        auto mapVar = juce::JSON::parse (settings.getValue (mapKey));
        if (auto* rootObj = mapVar.getDynamicObject())
        {
            rootObj->removeProperty (inputDeviceName);
            settings.setValue (mapKey, juce::JSON::toString (mapVar, true));
        }

        // 旧グローバルキーは削除しない（mapKey のみを正とする: W5-2）
        settings.saveIfNeeded();
    }
};

} // namespace eeq::core
