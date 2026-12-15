#include "ProjectStore.h"

#include "Exporters.h"
#include "SystemCorrection.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace eeq::core
{

namespace
{
// DynamicObject::getProperty は既定値版を持たないので、未定義のときの既定値を返すヘルパ
template <typename T>
T getPropertyWithDefault (const juce::DynamicObject* object, const char* name, T fallback)
{
    const auto value = object->getProperty (name);
    return value.isVoid() ? fallback : static_cast<T> (value);
}

// 数値配列は base64（float列）で格納して .eea をコンパクトに保つ
juce::var floatArrayToVar (const std::vector<float>& values)
{
    return juce::Base64::toBase64 (values.data(), (int) (values.size() * sizeof (float)));
}

std::vector<float> floatArrayFromVar (const juce::var& v, size_t expectedSize)
{
    juce::MemoryOutputStream decoded;
    juce::Base64::convertFromBase64 (decoded, v.toString());

    const auto& bytes = decoded.getMemoryBlock();
    std::vector<float> values (expectedSize, 0.0f);

    if (bytes.getSize() == expectedSize * sizeof (float) && expectedSize > 0)
        std::memcpy (values.data(), bytes.getData(), bytes.getSize());

    return values;
}

// 長さを保存していない float 列（残響の減衰曲線など）。壊れたデータでは空を返す
std::vector<float> floatArrayFromVarAnySize (const juce::var& v, size_t maxSize)
{
    juce::MemoryOutputStream decoded;
    juce::Base64::convertFromBase64 (decoded, v.toString());
    const auto& bytes = decoded.getMemoryBlock();
    const auto count = bytes.getSize() / sizeof (float);

    if (count == 0 || count > maxSize || bytes.getSize() % sizeof (float) != 0)
        return {};

    std::vector<float> values (count);
    std::memcpy (values.data(), bytes.getData(), count * sizeof (float));
    return values;
}

juce::var colourToVar (juce::Colour colour)
{
    return juce::var ((juce::int64) colour.getARGB());
}

juce::Colour colourFromVar (const juce::var& v, juce::Colour fallback)
{
    return v.isVoid() ? fallback : juce::Colour ((juce::uint32) (juce::int64) v);
}

juce::var timeToVar (juce::Time time)
{
    return juce::var ((juce::int64) time.toMilliseconds());
}

juce::Time timeFromVar (const juce::var& v)
{
    return juce::Time (v.isVoid() ? juce::Time::getCurrentTime().toMilliseconds() : (juce::int64) v);
}
} // namespace

juce::CriticalSection ProjectStore::saveSection;

//==============================================================================
// 残響測定の記録（issue #99）

ReverbRecord ReverbRecord::fromResult (const eeq::dsp::ReverbResult& source, const juce::String& micPointName,
                                       double rate, juce::Time when)
{
    ReverbRecord record;
    record.id = juce::Uuid().toDashedString();
    record.timestamp = when;
    record.micPoint = micPointName;
    record.sampleRate = rate;
    record.result = source;

    // 曲線は 10 ms ごとに間引く（減衰曲線は滑らかなので間引き、包絡は区間の最大を取る）。最長 10 秒
    const auto step = source.stepSeconds > 0.0 ? source.stepSeconds : 0.001;
    const auto factor = juce::jmax (1, juce::roundToInt (0.01 / step));
    const auto maxPoints = (size_t) std::ceil (10.0 / (step * factor));
    record.result.stepSeconds = step * factor;

    for (auto& band : record.result.bands)
    {
        auto decimate = [&] (const std::vector<float>& in, bool takeMax)
        {
            std::vector<float> out;
            for (size_t i = 0; i < in.size() && out.size() < maxPoints; i += (size_t) factor)
            {
                auto value = in[i];
                if (takeMax)
                    for (size_t j = i + 1; j < std::min (in.size(), i + (size_t) factor); ++j)
                        value = std::max (value, in[j]);
                out.push_back (std::isfinite (value) ? std::max (value, -200.0f) : -200.0f);
            }
            return out;
        };
        band.edcDb = decimate (band.edcDb, false);
        band.envelopeDb = decimate (band.envelopeDb, true);
    }

    return record;
}

juce::var ProjectStore::reverbRecordToVar (const ReverbRecord& record)
{
    auto* o = new juce::DynamicObject();
    juce::var object (o);
    o->setProperty ("id", record.id);
    o->setProperty ("timestamp", timeToVar (record.timestamp));
    o->setProperty ("micPoint", record.micPoint);
    o->setProperty ("sampleRate", record.sampleRate);
    o->setProperty ("sti", record.result.sti);
    o->setProperty ("stepSeconds", record.result.stepSeconds);

    juce::Array<juce::var> bands;
    for (const auto& band : record.result.bands)
    {
        auto* bo = new juce::DynamicObject();
        bo->setProperty ("centreHz", band.centreHz);
        bo->setProperty ("edt", band.edt);
        bo->setProperty ("t20", band.t20);
        bo->setProperty ("t30", band.t30);
        bo->setProperty ("dynamicRangeDb", band.dynamicRangeDb);
        bo->setProperty ("hasClarity", band.hasClarity);
        bo->setProperty ("c50", band.c50);
        bo->setProperty ("c80", band.c80);
        bo->setProperty ("d50", band.d50);
        bo->setProperty ("centreTimeMs", band.centreTimeMs);
        bo->setProperty ("mti", band.mti);
        bo->setProperty ("edcDb", floatArrayToVar (band.edcDb));
        bo->setProperty ("envelopeDb", floatArrayToVar (band.envelopeDb));
        bands.add (juce::var (bo));
    }
    o->setProperty ("bands", bands);
    return object;
}

ReverbRecord ProjectStore::reverbRecordFromVar (const juce::var& v)
{
    ReverbRecord record;

    if (auto* o = v.getDynamicObject())
    {
        record.id = o->getProperty ("id").toString();
        if (record.id.isEmpty())
            record.id = juce::Uuid().toDashedString();
        record.timestamp = timeFromVar (o->getProperty ("timestamp"));
        record.micPoint = o->getProperty ("micPoint").toString();
        record.sampleRate = getPropertyWithDefault (o, "sampleRate", 0.0);
        record.result.sti = getPropertyWithDefault (o, "sti", -1.0);
        record.result.stepSeconds = juce::jlimit (0.0001, 1.0, getPropertyWithDefault (o, "stepSeconds", 0.01));

        if (const auto* bands = o->getProperty ("bands").getArray())
            for (const auto& bandVar : *bands)
                if (auto* bo = bandVar.getDynamicObject())
                {
                    eeq::dsp::ReverbBand band;
                    band.centreHz = getPropertyWithDefault (bo, "centreHz", 0.0);
                    band.edt = getPropertyWithDefault (bo, "edt", 0.0);
                    band.t20 = getPropertyWithDefault (bo, "t20", 0.0);
                    band.t30 = getPropertyWithDefault (bo, "t30", 0.0);
                    band.dynamicRangeDb = getPropertyWithDefault (bo, "dynamicRangeDb", 0.0);
                    band.hasClarity = getPropertyWithDefault (bo, "hasClarity", false);
                    band.c50 = getPropertyWithDefault (bo, "c50", 0.0);
                    band.c80 = getPropertyWithDefault (bo, "c80", 0.0);
                    band.d50 = getPropertyWithDefault (bo, "d50", 0.0);
                    band.centreTimeMs = getPropertyWithDefault (bo, "centreTimeMs", 0.0);
                    band.mti = getPropertyWithDefault (bo, "mti", -1.0);
                    band.edcDb = floatArrayFromVarAnySize (bo->getProperty ("edcDb"), 100000);
                    band.envelopeDb = floatArrayFromVarAnySize (bo->getProperty ("envelopeDb"), 100000);
                    record.result.bands.push_back (std::move (band));
                }
    }

    return record;
}

ProjectStore::ProjectStore()
{
    // 既定の会場を1つ用意する（空のまま保存・読込ができる）
    venues_.push_back ({});
    venues_.front().name = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H:%M");
    venues_.front().date = juce::Time::getCurrentTime();
}

void Session::notePhaseFrame (const eeq::dsp::SpectrumFrame& frame)
{
    if (phaseMeasured || frame.averages <= 0)
        return;

    // ゼロ遅延・正相の測定も有効。位相角や手入力した遅延ではなく複素応答を見る。
    for (size_t k = 1; k < frame.transfer.size(); ++k)
    {
        const auto power = std::norm (frame.transfer[k]);
        if (power > 0.0f && std::isfinite (power))
        {
            phaseMeasured = true;
            return;
        }
    }
}

Session& ProjectStore::currentSession()
{
    auto& venue = currentVenue();

    if (venue.sessions.empty())
    {
        Session session;
        session.name = juce::Time::getCurrentTime().formatted ("%H:%M");
        session.startedAt = juce::Time::getCurrentTime();
        venue.sessions.push_back (session);
    }

    return venue.sessions.back();
}

std::vector<int> ProjectStore::findVenues (const juce::String& query) const
{
    std::vector<int> matches;

    // 仕様 6.4: 会場名だけでなく日付でも検索できるようにする。
    // 「2026-11」のような年月の部分一致でも引っかかるよう、代表的な表記を照合する
    static const char* const dateFormats[] = { "%Y-%m-%d", "%Y/%m/%d", "%Y-%m-%d %H:%M", "%Y%m%d" };

    for (int i = 0; i < (int) venues_.size(); ++i)
    {
        const auto& venue = venues_[(size_t) i];

        if (query.isEmpty())
        {
            matches.push_back (i);
            continue;
        }

        if (venue.name.containsIgnoreCase (query))
        {
            matches.push_back (i);
            continue;
        }

        if (venue.date.toMilliseconds() > 0)
            for (const auto* format : dateFormats)
                if (venue.date.formatted (format).containsIgnoreCase (query))
                {
                    matches.push_back (i);
                    break;
                }
    }

    return matches;
}

juce::File ProjectStore::defaultProjectFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("EasyEQAssistant")
        .getChildFile ("last_project.eea");
}

//==============================================================================
// システム補正（ループバック校正）の保存・復元（仕様 6.1）
//==============================================================================

juce::var ProjectStore::correctionToVar (const eeq::dsp::SpectrumFrame& frame, double delaySamples, const juce::Time& measuredAt, bool active, int referenceMode)
{
    juce::DynamicObject* o = new juce::DynamicObject();
    juce::var object (o);

    o->setProperty ("active", active);

    if (! active)
        return object;

    o->setProperty ("delaySamples", delaySamples);
    o->setProperty ("referenceMode", referenceMode);
    o->setProperty ("measuredAt", timeToVar (measuredAt));
    o->setProperty ("frame", frameToVar (frame));

    return object;
}

void ProjectStore::correctionFromVar (const juce::var& v, eeq::dsp::SpectrumFrame& outFrame, double& outDelaySamples, juce::Time& outMeasuredAt, bool& outActive, int& outReferenceMode)
{
    outActive = false;
    outDelaySamples = 0.0;
    outReferenceMode = 0;
    outMeasuredAt = juce::Time();
    outFrame = {};

    if (auto* o = v.getDynamicObject())
    {
        outActive = getPropertyWithDefault (o, "active", false);

        if (! outActive)
            return;

        outDelaySamples = getPropertyWithDefault (o, "delaySamples", 0.0);
        outReferenceMode = getPropertyWithDefault (o, "referenceMode", 0);
        outMeasuredAt = timeFromVar (o->getProperty ("measuredAt"));
        outFrame = frameFromVar (o->getProperty ("frame"));
    }
}

//==============================================================================
// 公開メソッド

void ProjectStore::setSystemCorrection (const eeq::core::SystemCorrection& correction)
{
    // SystemCorrection からデータを抽出して個別に保存
    correctionActive_ = correction.isActive();

    if (! correctionActive_)
    {
        correctionFrame_ = {};
        correctionDelaySamples_ = 0.0;
        correctionReferenceMode_ = 0;
        correctionMeasuredAt_ = juce::Time();
        return;
    }

    // frame と delay をコピー（CriticalSection はコピーしない）
    correctionDelaySamples_ = correction.getRoundtripDelaySamples();
    correctionReferenceMode_ = (int) correction.getReferenceMode();
    correctionMeasuredAt_ = correction.getMeasuredAt();
}

void ProjectStore::restoreSystemCorrection (eeq::core::SystemCorrection& outCorrection) const
{
    if (! correctionActive_)
        return;

    // 再構築
    if (correctionFrame_.fftSize > 0)
    {
        outCorrection.setCorrection (correctionFrame_, correctionDelaySamples_,
                                     (eeq::core::SystemCorrection::ReferenceMode) correctionReferenceMode_);
    }
}

void ProjectStore::setSystemCorrectionFrame (const eeq::dsp::SpectrumFrame& frame, double delaySamples, int referenceMode)
{
    correctionFrame_ = frame;
    correctionDelaySamples_ = delaySamples;
    correctionReferenceMode_ = referenceMode;
    correctionActive_ = true;
    correctionMeasuredAt_ = juce::Time::getCurrentTime();
}

//==============================================================================
// JSON変換

juce::var ProjectStore::frameToVar (const eeq::dsp::SpectrumFrame& frame)
{
    juce::DynamicObject* o = new juce::DynamicObject();
    juce::var object (o);

    o->setProperty ("fftSize", frame.fftSize);
    o->setProperty ("sampleRate", frame.sampleRate);
    o->setProperty ("averages", frame.averages);
    o->setProperty ("refDelaySamples", frame.refDelaySamples);

    // 振幅/位相は複素伝達関数から復元できるので保存しない（復元時に作る）
    std::vector<float> re (frame.transfer.size()), im (frame.transfer.size());

    for (size_t k = 0; k < frame.transfer.size(); ++k)
    {
        re[k] = frame.transfer[k].real();
        im[k] = frame.transfer[k].imag();
    }

    o->setProperty ("transferRe", floatArrayToVar (re));
    o->setProperty ("transferIm", floatArrayToVar (im));
    o->setProperty ("coherence", floatArrayToVar (frame.coherence));
    o->setProperty ("refPowerDb", floatArrayToVar (frame.refPowerDb));
    o->setProperty ("measPowerDb", floatArrayToVar (frame.measPowerDb));

    return object;
}

eeq::dsp::SpectrumFrame ProjectStore::frameFromVar (const juce::var& v)
{
    eeq::dsp::SpectrumFrame frame;

    if (auto* o = v.getDynamicObject())
    {
        frame.fftSize = o->getProperty ("fftSize");
        frame.sampleRate = o->getProperty ("sampleRate");
        frame.averages = o->getProperty ("averages");
        frame.refDelaySamples = getPropertyWithDefault (o, "refDelaySamples", 0.0);

        // 破損したファイルの fftSize で巨大な確保や負のサイズ変換をしない
        if (frame.fftSize < 256 || frame.fftSize > (1 << 20) || (frame.fftSize & (frame.fftSize - 1)) != 0)
        {
            frame = {};
            return frame;
        }

        const auto size = (size_t) (frame.fftSize / 2 + 1);
        const auto re = floatArrayFromVar (o->getProperty ("transferRe"), size);
        const auto im = floatArrayFromVar (o->getProperty ("transferIm"), size);

        frame.transfer.resize (size);
        frame.magnitudeDb.resize (size);
        frame.phaseDeg.resize (size);

        for (size_t k = 0; k < size; ++k)
        {
            frame.transfer[k] = { re[k], im[k] };
            frame.magnitudeDb[k] = (float) (20.0 * std::log10 (std::max (std::abs (frame.transfer[k]), 1e-9f)));
            frame.phaseDeg[k] = (float) (std::arg (std::complex<double> (frame.transfer[k].real(),
                                                                     frame.transfer[k].imag()))
                                         * 180.0 / juce::MathConstants<double>::pi);
        }

        frame.coherence = floatArrayFromVar (o->getProperty ("coherence"), size);
        frame.refPowerDb = floatArrayFromVar (o->getProperty ("refPowerDb"), size);
        frame.measPowerDb = floatArrayFromVar (o->getProperty ("measPowerDb"), size);
    }

    return frame;
}

juce::var ProjectStore::snapshotToVar (const Snapshot& snapshot)
{
    juce::DynamicObject* o = new juce::DynamicObject();
    juce::var object (o);

    o->setProperty ("name", snapshot.name);
    o->setProperty ("systemName", snapshot.systemName);
    o->setProperty ("micPoint", snapshot.micPoint);
    o->setProperty ("colour", colourToVar (snapshot.colour));
    o->setProperty ("timestamp", timeToVar (snapshot.timestamp));
    o->setProperty ("temperatureC", snapshot.temperatureC);
    o->setProperty ("note", snapshot.note);
    o->setProperty ("delaySamples", snapshot.delaySamples);
    o->setProperty ("visible", snapshot.visible);
    o->setProperty ("isSelectedA", snapshot.isSelectedA);
    o->setProperty ("isSelectedB", snapshot.isSelectedB);
    o->setProperty ("correctionApplied", snapshot.correctionApplied);
    // Issue #143: 新しいフィールド
    o->setProperty ("dbOffset", snapshot.dbOffset);
    o->setProperty ("delayOffset", snapshot.delayOffset);
    o->setProperty ("smoothingOverride", snapshot.smoothingOverride);
    o->setProperty ("showPhase", snapshot.showPhase);
    o->setProperty ("frame", frameToVar (snapshot.frame));

    return object;
}

Snapshot ProjectStore::snapshotFromVar (const juce::var& v)
{
    Snapshot snapshot;

    if (auto* o = v.getDynamicObject())
    {
        snapshot.name = o->getProperty ("name").toString();
        snapshot.systemName = o->getProperty ("systemName").toString();
        snapshot.micPoint = o->getProperty ("micPoint").toString();
        snapshot.colour = colourFromVar (o->getProperty ("colour"), snapshot.colour);
        snapshot.timestamp = timeFromVar (o->getProperty ("timestamp"));
        snapshot.temperatureC = getPropertyWithDefault (o, "temperatureC", snapshot.temperatureC);
        snapshot.note = o->getProperty ("note").toString();
        snapshot.delaySamples = getPropertyWithDefault (o, "delaySamples", snapshot.delaySamples);
        snapshot.visible = getPropertyWithDefault (o, "visible", true);
        snapshot.isSelectedA = getPropertyWithDefault (o, "isSelectedA", false);
        snapshot.isSelectedB = getPropertyWithDefault (o, "isSelectedB", false);
        snapshot.correctionApplied = getPropertyWithDefault (o, "correctionApplied", false);
        // Issue #143: 新しいフィールド
        snapshot.dbOffset = getPropertyWithDefault (o, "dbOffset", snapshot.dbOffset);
        snapshot.delayOffset = getPropertyWithDefault (o, "delayOffset", snapshot.delayOffset);
        snapshot.smoothingOverride = getPropertyWithDefault (o, "smoothingOverride", snapshot.smoothingOverride);
        snapshot.showPhase = getPropertyWithDefault (o, "showPhase", snapshot.showPhase);
        snapshot.frame = frameFromVar (o->getProperty ("frame"));
    }

    return snapshot;
}

juce::var ProjectStore::venueToVar (const Venue& venue)
{
    juce::DynamicObject* o = new juce::DynamicObject();
    juce::var object (o);

    // この版が知らない項目を先に書く（知っている項目は下で上書きされる。A-7）
    for (const auto& property : venue.unknownProperties)
        o->setProperty (property.name, property.value);

    o->setProperty ("name", venue.name);
    o->setProperty ("date", timeToVar (venue.date));
    o->setProperty ("temperatureC", venue.temperatureC);
    o->setProperty ("humidityPercent", venue.humidityPercent);
    o->setProperty ("notes", venue.notes);
    o->setProperty ("equipment", venue.equipment);
    o->setProperty ("subCrossoverHz", venue.subCrossoverHz);
    o->setProperty ("roomWidthM", venue.roomWidthM);
    o->setProperty ("roomDepthM", venue.roomDepthM);
    o->setProperty ("roomHeightM", venue.roomHeightM);

    // ターゲット曲線設定（issue #177-2 / P2-4）
    {
        juce::DynamicObject* to = new juce::DynamicObject();
        to->setProperty ("type", venue.targetCurve.type);
        to->setProperty ("tiltDbPerOct", venue.targetCurve.tiltDbPerOct);
        to->setProperty ("minFreqHz", venue.targetCurve.minFreqHz);
        to->setProperty ("maxFreqHz", venue.targetCurve.maxFreqHz);

        juce::Array<juce::var> csvPoints;
        for (const auto& point : venue.targetCurve.csvPoints)
        {
            juce::DynamicObject* po = new juce::DynamicObject();
            po->setProperty ("freqHz", point.first);
            po->setProperty ("db", point.second);
            csvPoints.add (juce::var (po));
        }
        to->setProperty ("csvPoints", csvPoints);

        o->setProperty ("targetCurve", juce::var (to));
    }

    {
        juce::Array<juce::var> systems;

        for (const auto& system : venue.systems)
        {
            juce::DynamicObject* so = new juce::DynamicObject();
            so->setProperty ("name", system.name);
            so->setProperty ("outputChannel", system.outputChannel);
            so->setProperty ("colour", colourToVar (system.colour));
            so->setProperty ("delaySet", system.delaySet);
            so->setProperty ("delayMs", system.delayMs);
            so->setProperty ("polaritySet", system.polaritySet);
            so->setProperty ("invertPolarity", system.invertPolarity);
            so->setProperty ("eqSet", system.eqSet);
            so->setProperty ("geqSet", system.geqSet);
            {
                auto* go = new juce::DynamicObject();
                go->setProperty ("enabled", system.geqSettings.enabled);
                go->setProperty ("topology", (int) system.geqSettings.topology);
                go->setProperty ("stepDb", system.geqSettings.stepDb);
                go->setProperty ("maxCutDb", system.geqSettings.maxCutDb);
                go->setProperty ("maxBoostDb", system.geqSettings.maxBoostDb);
                juce::Array<juce::var> geqGains;
                for (int bi = 0; bi < eeq::dsp::geq::kBandCount; ++bi)
                    geqGains.add (system.geqSettings.gainsDb[(size_t) bi]);
                go->setProperty ("gainsDb", geqGains);
                so->setProperty ("geqSettings", juce::var (go));
            }
            so->setProperty ("entered", system.entered);
            so->setProperty ("tuningNote", system.tuningNote);
            so->setProperty ("tuningUpdated", system.tuningUpdated.toMilliseconds());
            so->setProperty ("positionSet", system.positionSet);
            so->setProperty ("x", system.x);
            so->setProperty ("y", system.y);
            so->setProperty ("z", system.z);

            juce::Array<juce::var> bands;
            for (const auto& band : system.eqBands)
            {
                auto* bo = new juce::DynamicObject();
                bo->setProperty ("type", (int) band.type);
                bo->setProperty ("frequency", band.frequency);
                bo->setProperty ("gainDb", band.gainDb);
                bo->setProperty ("q", band.q);
                bo->setProperty ("enabled", band.enabled);
                bands.add (juce::var (bo));
            }
            so->setProperty ("eqBands", bands);
            systems.add (juce::var (so));
        }

        o->setProperty ("systems", systems);
    }

    {
        juce::Array<juce::var> micPoints;

        for (const auto& point : venue.micPoints)
        {
            juce::DynamicObject* po = new juce::DynamicObject();
            po->setProperty ("name", point.name);
            po->setProperty ("description", point.description);
            po->setProperty ("positionSet", point.positionSet);
            po->setProperty ("x", point.x);
            po->setProperty ("y", point.y);
            po->setProperty ("z", point.z);
            micPoints.add (juce::var (po));
        }

        o->setProperty ("micPoints", micPoints);
    }

    {
        juce::Array<juce::var> sessions;

        for (const auto& session : venue.sessions)
        {
            juce::DynamicObject* so = new juce::DynamicObject();
            so->setProperty ("name", session.name);
            so->setProperty ("startedAt", timeToVar (session.startedAt));
            so->setProperty ("phaseMeasured", session.phaseMeasured);

            juce::Array<juce::var> snapshots;

            for (const auto& snapshot : session.snapshots)
                snapshots.add (snapshotToVar (snapshot));

            so->setProperty ("snapshots", snapshots);
            sessions.add (juce::var (so));
        }

        o->setProperty ("sessions", sessions);
    }

    {
        juce::Array<juce::var> records;
        for (const auto& record : venue.reverbRecords)
            records.add (reverbRecordToVar (record));
        o->setProperty ("reverbRecords", records);
    }

    return object;
}

Venue ProjectStore::venueFromVar (const juce::var& v)
{
    Venue venue;

    if (auto* o = v.getDynamicObject())
    {
        venue.name = o->getProperty ("name").toString();
        venue.date = timeFromVar (o->getProperty ("date"));
        venue.temperatureC = getPropertyWithDefault (o, "temperatureC", venue.temperatureC);
        venue.humidityPercent = getPropertyWithDefault (o, "humidityPercent", venue.humidityPercent);
        venue.notes = o->getProperty ("notes").toString();
        venue.equipment = o->getProperty ("equipment").toString();
        venue.subCrossoverHz = getPropertyWithDefault (o, "subCrossoverHz", 0.0);
        venue.roomWidthM = getPropertyWithDefault (o, "roomWidthM", 0.0);
        venue.roomDepthM = getPropertyWithDefault (o, "roomDepthM", 0.0);
        venue.roomHeightM = getPropertyWithDefault (o, "roomHeightM", 0.0);

        // ターゲット曲線設定（issue #177-2）。無い旧 .eea では既定値のまま安全に読む
        if (auto* to = o->getProperty ("targetCurve").getDynamicObject())
        {
            venue.targetCurve.type = juce::jlimit (0, 2, getPropertyWithDefault (to, "type", 0));
            venue.targetCurve.tiltDbPerOct = getPropertyWithDefault (to, "tiltDbPerOct", -1.0);
            venue.targetCurve.minFreqHz = getPropertyWithDefault (to, "minFreqHz", 40.0);
            venue.targetCurve.maxFreqHz = getPropertyWithDefault (to, "maxFreqHz", 16000.0);

            if (const auto* csvPoints = to->getProperty ("csvPoints").getArray())
                for (const auto& pointVar : *csvPoints)
                    if (auto* po = pointVar.getDynamicObject())
                    {
                        const auto freqHz = getPropertyWithDefault (po, "freqHz", 0.0);
                        const auto db = getPropertyWithDefault (po, "db", 0.0);
                        if (freqHz > 0.0)
                            venue.targetCurve.csvPoints.push_back ({ freqHz, db });
                    }
        }

        if (const auto* systems = o->getProperty ("systems").getArray())
            for (const auto& systemVar : *systems)
            {
                if (auto* so = systemVar.getDynamicObject())
                {
                    SpeakerSystemInfo system;
                    system.name = so->getProperty ("name").toString();
                    system.outputChannel = getPropertyWithDefault (so, "outputChannel", 0);
                    system.colour = colourFromVar (so->getProperty ("colour"), system.colour);
                    system.delaySet = getPropertyWithDefault (so, "delaySet", false);
                    system.delayMs = getPropertyWithDefault (so, "delayMs", 0.0);
                    system.polaritySet = getPropertyWithDefault (so, "polaritySet", false);
                    system.invertPolarity = getPropertyWithDefault (so, "invertPolarity", false);
                    system.eqSet = getPropertyWithDefault (so, "eqSet", false);
                    system.geqSet = getPropertyWithDefault (so, "geqSet", false);
                    if (auto* go = so->getProperty ("geqSettings").getDynamicObject())
                    {
                        system.geqSettings.enabled = getPropertyWithDefault (go, "enabled", false);
                        system.geqSettings.topology = (eeq::dsp::geq::Topology) juce::jlimit (
                            0, 1, (int) getPropertyWithDefault (go, "topology", 0));
                        system.geqSettings.stepDb = juce::jlimit (0.0, 3.0, getPropertyWithDefault (go, "stepDb", 0.5));
                        system.geqSettings.maxCutDb = juce::jlimit (0.0, 24.0, getPropertyWithDefault (go, "maxCutDb", 12.0));
                        system.geqSettings.maxBoostDb = juce::jlimit (0.0, 24.0, getPropertyWithDefault (go, "maxBoostDb", 6.0));
                        system.geqSettings.gainsDb.fill (0.0);
                        if (const auto* gains = go->getProperty ("gainsDb").getArray())
                        {
                            const int count = juce::jmin (gains->size(), eeq::dsp::geq::kBandCount);
                            for (int bi = 0; bi < count; ++bi)
                                system.geqSettings.gainsDb[(size_t) bi] = juce::jlimit (-24.0, 24.0, (double) (*gains)[bi]);
                        }
                    }
                    system.entered = getPropertyWithDefault (so, "entered", false);
                    system.tuningNote = so->getProperty ("tuningNote").toString();
                    system.tuningUpdated = juce::Time ((juce::int64) getPropertyWithDefault (so, "tuningUpdated", 0.0));
                    system.positionSet = getPropertyWithDefault (so, "positionSet", false);
                    system.x = getPropertyWithDefault (so, "x", 0.0);
                    system.y = getPropertyWithDefault (so, "y", 0.0);
                    system.z = getPropertyWithDefault (so, "z", 0.0);

                    if (const auto* bands = so->getProperty ("eqBands").getArray())
                        for (const auto& bandVar : *bands)
                            if (auto* bo = bandVar.getDynamicObject())
                            {
                                eeq::dsp::peq::Band band;
                                band.type = (eeq::dsp::peq::Band::Type) juce::jlimit (0, 4, (int) getPropertyWithDefault (bo, "type", 0));
                                band.frequency = getPropertyWithDefault (bo, "frequency", 1000.0);
                                band.gainDb = getPropertyWithDefault (bo, "gainDb", 0.0);
                                band.q = getPropertyWithDefault (bo, "q", 0.7071);
                                band.enabled = getPropertyWithDefault (bo, "enabled", true);
                                system.eqBands.push_back (band);
                            }

                    eeq::dsp::peq::sortByFrequency (system.eqBands);
                    venue.systems.push_back (system);
                }
            }

        if (const auto* micPoints = o->getProperty ("micPoints").getArray())
            for (const auto& pointVar : *micPoints)
            {
                if (auto* po = pointVar.getDynamicObject())
                {
                    MicPoint point;
                    point.name = po->getProperty ("name").toString();
                    point.description = po->getProperty ("description").toString();
                    point.positionSet = getPropertyWithDefault (po, "positionSet", false);
                    point.x = getPropertyWithDefault (po, "x", 0.0);
                    point.y = getPropertyWithDefault (po, "y", 0.0);
                    point.z = getPropertyWithDefault (po, "z", 0.0);
                    venue.micPoints.push_back (point);
                }
            }

        if (const auto* sessions = o->getProperty ("sessions").getArray())
            for (const auto& sessionVar : *sessions)
            {
                if (auto* so = sessionVar.getDynamicObject())
                {
                    Session session;
                    session.name = so->getProperty ("name").toString();
                    session.startedAt = timeFromVar (so->getProperty ("startedAt"));
                    session.phaseMeasured = (bool) so->getProperty ("phaseMeasured");

                    if (const auto* snapshots = so->getProperty ("snapshots").getArray())
                        for (const auto& snapshotVar : *snapshots)
                        {
                            session.snapshots.push_back (snapshotFromVar (snapshotVar));
                            session.notePhaseFrame (session.snapshots.back().frame);
                        }

                    venue.sessions.push_back (session);
                }
            }

        if (const auto* records = o->getProperty ("reverbRecords").getArray())
            for (const auto& recordVar : *records)
                if (recordVar.isObject())
                    venue.reverbRecords.push_back (reverbRecordFromVar (recordVar));
    }

    // 知らない項目を覚えておく: 読み込んだ値を今の版で書き出したときに出てこない名前（A-7）
    if (auto* o = v.getDynamicObject())
    {
        const auto known = venueToVar (venue);
        if (auto* k = known.getDynamicObject())
            for (const auto& property : o->getProperties())
                if (! k->hasProperty (property.name))
                    venue.unknownProperties.set (property.name, property.value);
    }

    return venue;
}

juce::String ProjectStore::writeProjectJson (const juce::var& object, const juce::File& file)
{
    // 自動保存（ワーカースレッド）と手動保存・終了時保存が重なっても、バックアップ作成と
    // 一時ファイルの置換が衝突しないようにする
    const juce::ScopedLock lock (saveSection);

    if (! file.getParentDirectory().exists())
        file.getParentDirectory().createDirectory();

    // 直前の版を1世代だけ残す（壊れた保存・誤操作からの復旧用）
    if (file.existsAsFile())
    {
        file.copyFileTo (file.withFileExtension (file.getFileExtension().trimCharactersAtStart (".") + ".bak"));

        // 世代バックアップ（A-7）: 10 分に 1 個、日時つきで backups/ に残し、古いものから消して最大 maxBackups 個
        const auto dir = backupDirectoryFor (file);
        auto backups = dir.findChildFiles (juce::File::findFiles, false, file.getFileNameWithoutExtension() + "_*" + file.getFileExtension());
        std::sort (backups.begin(), backups.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName() < b.getFileName(); });
        const auto newest = backups.isEmpty() ? juce::Time() : backups.getLast().getLastModificationTime();

        if (backups.isEmpty() || (juce::Time::getCurrentTime() - newest).inMinutes() >= backupIntervalMinutes)
        {
            dir.createDirectory();
            const auto name = file.getFileNameWithoutExtension() + "_" + juce::Time::getCurrentTime().formatted ("%Y%m%d_%H%M%S")
                            + file.getFileExtension();
            const auto target = dir.getChildFile (name);
            const auto existed = target.existsAsFile(); // 同じ秒に 2 回（時計の巻き戻しなど）なら上書きするだけ
            if (file.copyFileTo (target) && ! existed)
                backups.add (target);

            while (backups.size() > maxBackups)
            {
                backups.getFirst().deleteFile();
                backups.remove (0);
            }
        }
    }

    // 真の原子的書き込み（issue #38 / #122 / P-1）: 一時ファイルへ書いて flush と
    // getStatus().wasOk() を確かめ、成功したときだけ rename（POSIX）/ ReplaceFile（Windows）で
    // 置き換える。書き込みに失敗しても元の .eea には一切触れない
    const auto json = juce::JSON::toString (object);
    const auto error = exporters::writeFileAtomically (file, [&json] (juce::OutputStream& out)
    {
        return out.write (json.toRawUTF8(), (size_t) json.getNumBytesAsUTF8());
    });

    if (error.isNotEmpty())
        return juce::String (u8"保存ファイルを書き込めませんでした: ") + file.getFullPathName();

    return {};
}

juce::String ProjectStore::saveToFile (const juce::File& file) const
{
    // インスタンス版: 会場データ + システム補正も保存する
    juce::DynamicObject* root = new juce::DynamicObject();
    juce::var object (root);

    for (const auto& property : unknownRoot) // 新しい版の項目は消さずに書き戻す（A-7）
        root->setProperty (property.name, property.value);

    root->setProperty ("format", "eea-project");
    // 新しい版で作られたファイルを古い版で保存し直すときは、版を下げない（新しい版が自分の項目を読めるように）
    root->removeProperty ("_loadedVersion");
    root->setProperty ("version", juce::jmax (formatVersion, loadedVersion));
    root->setProperty ("writtenByVersion", formatVersion);

    juce::Array<juce::var> venueArray;

    for (const auto& venue : venues_)
        venueArray.add (venueToVar (venue));

    root->setProperty ("venues", venueArray);
    root->setProperty ("currentVenueIndex", currentVenueIndex);
    root->setProperty ("systemCorrection", correctionToVar (correctionFrame_, correctionDelaySamples_, correctionMeasuredAt_, correctionActive_, correctionReferenceMode_));

    return writeProjectJson (object, file);
}

juce::String ProjectStore::saveVenuesToFile (const std::vector<Venue>& venues, int currentIndex,
                                             const juce::File& file, const juce::NamedValueSet& unknownRootProperties)
{
    // 静的版（issue #58）: 会場データのコピーを受け取り、JSON化と書き込みを行う。
    // 呼び出し側（自動保存のワーカースレッド）はメッセージスレッドで取ったコピーを渡すので、
    // UI スレッドをブロックせずに保存できる
    // 注: 静的版ではシステム補正は保存しない（会場データのみ）
    juce::DynamicObject* root = new juce::DynamicObject();
    juce::var object (root);

    for (const auto& property : unknownRootProperties)
        root->setProperty (property.name, property.value);

    root->setProperty ("format", "eea-project");
    root->setProperty ("version", juce::jmax (formatVersion, (int) unknownRootProperties.getWithDefault ("_loadedVersion", formatVersion)));
    root->removeProperty ("_loadedVersion");
    root->setProperty ("writtenByVersion", formatVersion);

    juce::Array<juce::var> venueArray;

    for (const auto& venue : venues)
        venueArray.add (venueToVar (venue));

    root->setProperty ("venues", venueArray);
    root->setProperty ("currentVenueIndex", currentIndex);

    return writeProjectJson (object, file);
}

void ProjectStore::migrate (juce::DynamicObject& root, int fromVersion)
{
    // v1 → v2: 構造の変更はない（版の管理を始めた版）。今後の変更はここに 1 段ずつ足す
    if (fromVersion < 2)
        root.setProperty ("version", 2);
    // v2 → v3: 部屋の大きさ・座標・残響の記録を足しただけ（無ければ既定値 = 未入力で読む）
    if (fromVersion < 3)
        root.setProperty ("version", 3);
}

juce::String ProjectStore::loadFromFile (const juce::File& file)
{
    const auto text = file.loadFileAsString();

    if (text.isEmpty())
        return juce::String (u8"ファイルを読み込めませんでした: ") + file.getFullPathName();

    const auto parsed = juce::JSON::parse (text);

    if (auto* root = parsed.getDynamicObject())
    {
        if (root->getProperty ("format").toString() != "eea-project")
            return juce::String (u8"Easy EQ Assistant のプロジェクトファイルではありません");

        // 版の移行（A-7）。新しい版のファイルはそのまま読み、知らない項目は保存時に書き戻す
        const auto version = juce::jmax (1, (int) getPropertyWithDefault (root, "version", 1));
        if (version < formatVersion)
            migrate (*root, version);

        std::vector<Venue> loaded;

        if (const auto* venueArray = root->getProperty ("venues").getArray())
        {
            for (const auto& venueVar : *venueArray)
                loaded.push_back (venueFromVar (venueVar));
        }

        if (loaded.empty())
            return juce::String (u8"会場データがありません");

        venues_ = std::move (loaded);
        currentVenueIndex = juce::jlimit (0, (int) venues_.size() - 1,
                                          getPropertyWithDefault (root, "currentVenueIndex", 0));

        // システム補正を復元
        correctionFromVar (root->getProperty ("systemCorrection"),
                           correctionFrame_, correctionDelaySamples_, correctionMeasuredAt_, correctionActive_, correctionReferenceMode_);

        loadedVersion = version;
        unknownRoot.clear();
        for (const auto& property : root->getProperties())
            if (! juce::StringArray { "format", "version", "writtenByVersion", "venues", "currentVenueIndex", "systemCorrection" }
                      .contains (property.name.toString()))
                unknownRoot.set (property.name, property.value);
        if (version > formatVersion)
            unknownRoot.set ("_loadedVersion", version); // 自動保存（静的版）でも版を下げないための印

        return {};
    }

    return juce::String (u8"JSONとして読み込めませんでした");
}

} // namespace eeq::core
