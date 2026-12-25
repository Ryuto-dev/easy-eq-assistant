#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "Core/JuceModules.h"

#include "../DSP/MeasurementEngine.h"
#include "../DSP/RtaSplAnalyzer.h"
#include "AggregateDevicePair.h"
#include "DanteTransport.h"
#include "BuiltInSpeakerKeepAlive.h"
#include "PinkNoiseGenerator.h"
#include "ProgramNoiseGenerator.h"

namespace eeq::dsp
{
class MultiChannelSplMonitor;
class MultiMeasurementManager;
}

namespace eeq::audio
{

// 1系統ぶんのメーター値。オーディオスレッドが書き、UIスレッドが読む。
struct MeterState
{
    std::atomic<float> peakLinear { 0.0f };
    std::atomic<float> rmsLinear { 0.0f };
    std::atomic<bool> clip { false };          // 表示用。最後のクリップから clipHoldMs 経つと UI 側の updateClipHold が消す
    std::atomic<std::uint32_t> clipEvents { 0 }; // オーディオスレッドがクリップを検出したブロック数（UI が変化を見る）

    // ---- UIスレッド専用（updateClipHold）----
    std::uint32_t lastSeenClipEvents = 0;
    std::uint32_t lastClipMs = 0;
};

// オーディオI/Oの中心。デバイス管理、チャンネル割当（Ref/Meas/出力）、
// ピンクノイズ出力（フェードイン/アウト付き）、レベルメーターを担う。
// 設計方針（仕様 2.）: オーディオスレッド内ではメモリ確保・ロック・ファイルI/Oをしない。
class AudioEngine : private juce::AudioIODeviceCallback,
                    private juce::AudioIODeviceType::Listener
{
public:
    explicit AudioEngine (juce::PropertiesFile* settingsToUse);
    ~AudioEngine() override;

    /** デバイスを開く。マイク許可の確定後に呼ぶこと。
        （デバイスオープンに伴うCoreAudioの要求と許可要求が重なると、この環境では
        TCCがダイアログを出さずに自動拒否するため） */
    void openInitialDevice();

    // ---- デバイス（入力と出力は別々に選べる）----

    juce::StringArray getAvailableDeviceNames (bool wantInputNames) const;
    juce::String getSelectedInputDeviceName() const;
    juce::String getSelectedOutputDeviceName() const;
    /** 入力デバイスだけを選び直す。成功時は空文字、失敗時はエラーメッセージを返す */
    juce::String selectInputDevice (const juce::String& deviceName);
    /** 出力デバイスだけを選び直す。成功時は空文字、失敗時はエラーメッセージを返す */
    juce::String selectOutputDevice (const juce::String& deviceName);
    /** 現在の設定のまま入出力を開き直す（マイク許可を得た後などに使う） */
    void reopenDevices();
    /** サンプルレート / バッファサイズを変更する（負/0の項目は変更しない） */
    juce::String applyRateAndBuffer (double sampleRate, int bufferSize);

    juce::Array<double> getAvailableSampleRates() const;
    juce::Array<int> getAvailableBufferSizes() const;

    /** 開かれている入力/出力チャンネルの番号と表示名（"1: 名称"）を得る */
    void getOpenedInputChannels (juce::Array<int>& indicesOut, juce::StringArray& namesOut) const;
    void getOpenedOutputChannels (juce::Array<int>& indicesOut, juce::StringArray& namesOut) const;

    // デバイスが開いた/開き直されたら増える番号。UIは変化を検出してコンボを更新する
    uint32_t getDeviceGeneration() const noexcept { return deviceGeneration.load (std::memory_order_relaxed); }
    // デバイス一覧（USB挿抜等）が変わったら増える番号
    uint32_t getDeviceListGeneration() const noexcept { return deviceListGeneration.load (std::memory_order_relaxed); }

    /** 接続中のオーディオデバイスを再スキャンし、抜線フォールバックや元の機器の自動復帰を行う */
    void rescanDevices (bool forceNotify = true);

    /** 集約デバイスを含む生の一覧（rawNames）と、集約を除いた実際に選べる一覧（physicalNames）から
        フォールバック先の名前を解決する（W6-4 / A-12）。
        rawNames に対する defaultIndex を physicalNames の添字として使わず、名前で照合する。
        システム既定デバイスが仮想無音ケーブル（VB-Cable 等）で、他に物理デバイスがあれば
        物理デバイスを優先し、物理デバイスが無い場合だけ仮想デバイスへ戻す。 */
    [[nodiscard]] static juce::String selectFallbackDeviceName (const juce::StringArray& rawNames,
                                                                int defaultIndex,
                                                                const juce::StringArray& physicalNames);

    /** 仮想無音デバイス（VB-Cable / BlackHole / Loopback / EShareAudio / Soundflower 等）か。
        これらは実機が繋がっていなくても一覧に現れ、選ぶと無音になるためフォールバックでは後回しにする */
    [[nodiscard]] static bool isVirtualSilentDeviceName (const juce::String& deviceName);

    /** 入力の健全性チェック（メッセージスレッドから定期的に呼ぶ）。
        コールバックが来ているか・入力が完全な無音（デジタル 0）でないかを約2秒ごとに判定し、
        状態が変わったときだけログに残す。戻り値: 入力がデジタル無音または停止中なら true */
    bool checkInputHealth (juce::uint32 nowMs);
    double getCurrentSampleRate() const noexcept { return currentSampleRate.load (std::memory_order_relaxed); }
    int getCurrentBufferSize() const noexcept { return currentBufferSize.load (std::memory_order_relaxed); }
    /** OS が申告する入力＋出力のレイテンシ（サンプル）。内部参照の遅延にはこれが含まれる */
    int getReportedRoundTripLatency() const noexcept
    { return reportedInputLatency.load (std::memory_order_relaxed) + reportedOutputLatency.load (std::memory_order_relaxed); }
    juce::String getStatusText() const;

    // ---- チャンネル割当（デバイスのチャンネル番号・0開始。負は特別値）----
    // Ref は internalRefChannel を選べる（仕様 3.1 (b) 内部参照: アプリの出力信号を
    // そのまま基準信号として使う。配線が不要で、Ref入力chを消費しない）

    static constexpr int internalRefChannel = -2; // Ref = アプリの出力信号（内部参照）
    static constexpr int noChannel = -1;          // 未割当

    bool isRefInternal() const noexcept { return getRefChannel() == internalRefChannel; }
    int getRefChannel() const noexcept { return refChannel.load (std::memory_order_relaxed); }
    int getMeasChannel() const noexcept { return measChannel.load (std::memory_order_relaxed); }
    /** ルーティングマスクの最下位ビット（互換用。系統選択は setOutputRoutingMask を使う） */
    int getOutputChannel() const noexcept { return outputChannel.load (std::memory_order_relaxed); }
    void setRefChannel (int index) noexcept
    {
        refChannel.store (index, std::memory_order_relaxed);
        if (index >= 0
            && ! aoipMasterActive.load (std::memory_order_acquire)
            && aoipActiveTransport.load (std::memory_order_acquire) != nullptr
            && aoipRxActive.load (std::memory_order_acquire))
            aoipLoopChannel.store (index, std::memory_order_relaxed);
    }
    void setMeasChannel (int index) noexcept
    {
        measChannel.store (index, std::memory_order_relaxed);
        if (index >= 0
            && ! aoipMasterActive.load (std::memory_order_acquire)
            && aoipActiveTransport.load (std::memory_order_acquire) != nullptr
            && aoipRxActive.load (std::memory_order_acquire))
            aoipMeasChannel.store (index, std::memory_order_relaxed);
    }
    void setOutputChannel (int index) noexcept
    {
        // 64ch 以上・負値ではシフトを未定義動作にしない（issue #126 / S-8）。
        // 範囲外は「どこも鳴らさない」に倒し、ch0 へ誤って漏らさない
        if (index >= 0 && index < 64)
        {
            outputChannel.store (index, std::memory_order_relaxed);
            outputMask.store ((uint64_t) 1 << index, std::memory_order_relaxed);
        }
        else
        {
            outputChannel.store (noChannel, std::memory_order_relaxed);
            outputMask.store (0ull, std::memory_order_relaxed);
        }
    }

    /** 出力の系統ルーティング（仕様 3.3.4）。ビット t が立っている出力chに励起信号を出す。
        「全体（合成）」は全系統分のビットを立てる */
    static constexpr std::uint64_t dualChannel12Mask = 0x3ull;
    void setOutputRoutingMask (uint64_t mask) noexcept { outputMask.store (mask, std::memory_order_relaxed); }
    uint64_t getOutputRoutingMask() const noexcept { return outputMask.load (std::memory_order_relaxed); }
    bool isOutputDual12() const noexcept { return outputMask.load (std::memory_order_relaxed) == dualChannel12Mask; }
    void setOutputDual12() noexcept
    {
        outputChannel.store (0, std::memory_order_relaxed);
        outputMask.store (dualChannel12Mask, std::memory_order_relaxed);
    }

    // ---- 出力チャンネル別トリム・別名・プリセット（#77）----
    static constexpr int maxOutputTrimChannels = 64;

    void setOutputChannelTrimDb (int channel, float trimDb) noexcept
    {
        if (channel < 0 || channel >= maxOutputTrimChannels)
            return;
        const float safeDb = std::isfinite (trimDb) ? juce::jlimit (-24.0f, 6.0f, trimDb) : 0.0f;
        outputChannelTrimDb[(size_t) channel].store (safeDb, std::memory_order_relaxed);
        outputChannelTrimLinear[(size_t) channel].store (std::pow (10.0f, safeDb / 20.0f), std::memory_order_relaxed);
    }

    [[nodiscard]] float getOutputChannelTrimDb (int channel) const noexcept
    {
        if (channel < 0 || channel >= maxOutputTrimChannels)
            return 0.0f;
        return outputChannelTrimDb[(size_t) channel].load (std::memory_order_relaxed);
    }

    void setOutputChannelName (int channel, const juce::String& name)
    {
        if (channel < 0 || channel >= maxOutputTrimChannels)
            return;
        const std::lock_guard<std::mutex> sl (outputPresetLock);
        outputChannelCustomNames[(size_t) channel] = name;
    }

    [[nodiscard]] juce::String getOutputChannelName (int channel) const
    {
        if (channel < 0 || channel >= maxOutputTrimChannels)
            return {};
        const std::lock_guard<std::mutex> sl (outputPresetLock);
        return outputChannelCustomNames[(size_t) channel];
    }

    struct OutputRoutingPreset
    {
        juce::String name;
        std::uint64_t routingMask = 1;
        std::array<float, maxOutputTrimChannels> trimDb {};
        std::array<juce::String, maxOutputTrimChannels> channelNames {};

        [[nodiscard]] juce::var toVar() const
        {
            auto* obj = new juce::DynamicObject();
            obj->setProperty ("name", name);
            obj->setProperty ("routingMask", juce::String (juce::int64 (routingMask)));
            juce::Array<juce::var> trims;
            juce::Array<juce::var> names;
            for (int ch = 0; ch < maxOutputTrimChannels; ++ch)
            {
                trims.add (trimDb[(size_t) ch]);
                names.add (channelNames[(size_t) ch]);
            }
            obj->setProperty ("trimDb", trims);
            obj->setProperty ("channelNames", names);
            return juce::var (obj);
        }

        static OutputRoutingPreset fromVar (const juce::var& v)
        {
            OutputRoutingPreset p;
            if (auto* obj = v.getDynamicObject())
            {
                p.name = obj->getProperty ("name").toString();
                const auto maskVar = obj->getProperty ("routingMask");
                p.routingMask = maskVar.isString() ? (std::uint64_t) maskVar.toString().getLargeIntValue()
                                                   : (std::uint64_t) (juce::int64) maskVar;
                if (const auto* trims = obj->getProperty ("trimDb").getArray())
                    for (int i = 0; i < juce::jmin (trims->size(), maxOutputTrimChannels); ++i)
                        p.trimDb[(size_t) i] = juce::jlimit (-24.0f, 6.0f, (float) (double) (*trims)[i]);
                if (const auto* names = obj->getProperty ("channelNames").getArray())
                    for (int i = 0; i < juce::jmin (names->size(), maxOutputTrimChannels); ++i)
                        p.channelNames[(size_t) i] = (*names)[i].toString();
            }
            return p;
        }
    };

    void applyOutputRoutingPreset (const OutputRoutingPreset& preset)
    {
        {
            const std::lock_guard<std::mutex> sl (outputPresetLock);
            for (int ch = 0; ch < maxOutputTrimChannels; ++ch)
                outputChannelCustomNames[(size_t) ch] = preset.channelNames[(size_t) ch];
        }
        for (int ch = 0; ch < maxOutputTrimChannels; ++ch)
            setOutputChannelTrimDb (ch, preset.trimDb[(size_t) ch]);
        setOutputRoutingMask (preset.routingMask);
    }

    /** 出力ルーティングマスクを "ch1" / "ch1+2" のような短縮表記に整形する */
    [[nodiscard]] static juce::String formatOutputChannels (std::uint64_t mask)
    {
        if (mask == 0)
            return {};

        juce::StringArray parts;
        for (int ch = 0; ch < 64; ++ch)
        {
            if ((mask & (1ull << ch)) != 0)
            {
                if (parts.size() >= 3)
                {
                    parts.add ("...");
                    break;
                }
                parts.add (juce::String (ch + 1));
            }
        }
        return "ch" + parts.joinIntoString ("+");
    }

    // ---- メーター ----

    const MeterState& getRefMeter() const noexcept { return refMeter; }
    const MeterState& getMeasMeter() const noexcept { return measMeter; }
    const MeterState& getOutMeter() const noexcept { return outMeter; }
    void clearClipLatches() noexcept;
    /** UI タイマーから呼ぶ。最後のクリップから clipHoldMs 経ったら CLIP 表示を消す */
    void updateClipHold (std::uint32_t nowMs) noexcept;
    static constexpr std::uint32_t clipHoldMs = 2000;

    // ---- 励起信号（仕様 3.2 / 3.3.4）----

    enum class ExcitationSource : int
    {
        pinkNoise, // アプリ内蔵のピンクノイズ（既定）
        sweep,     // 対数スイープ（セットアップ時の測定用）
        wavFile,   // WAVファイルの再生
        external,  // アプリは出力せず取り込みだけ（本番素材での測定）
        tone1k,    // SPL校正用: 1 kHz トーン（安定させたいとき。仕様 3.4）
        bandNoise1k, // SPL校正用: 1 kHz 中心の帯域制限ピンクノイズ（比較校正の既定。仕様 3.4）
        mNoise,      // AES75 準拠 M-noise 風信号（高域高クレスト。仕様 / Issue #181）
        iecProgramNoise // IEC 60268-1 準拠プログラムノイズ（仕様 / Issue #181）
    };

    /** 励起信号の種類を選ぶ。音が出ている間に変えると、オーディオスレッドが短くフェードアウト →
        切替 → フェードインで反映する（issue #104: 段差的に別の信号・別のスピーカーへ切り替えない） */
    void setExcitationSource (ExcitationSource source) noexcept
    { excitationSource.store (source, std::memory_order_relaxed); }
    ExcitationSource getExcitationSource() const noexcept
    { return excitationSource.load (std::memory_order_relaxed); }

    /** オーディオスレッドが実際に鳴らしている（切替フェード完了後に確定した）励起ソース。
        要求（getExcitationSource）と違い、フェードアウト中は旧ソースのまま（W6-3 / A-5） */
    ExcitationSource getAppliedExcitationSource() const noexcept
    { return appliedSourceAtomic.load (std::memory_order_acquire); }

    /** 実際にスイープ再生を開始した回数。setSweep() のフェードアウトや構成切替では増えず、
        オーディオスレッドが sweep を fadeIn へ遷移させたときだけ増える（W6-3 / A-5） */
    std::uint64_t getSweepStartGeneration() const noexcept
    { return sweepStartGeneration.load (std::memory_order_acquire); }

    /** 出力をフェードイン付きで開始する */
    void startExcitation() noexcept;
    /** 出力をフェードアウト付きで停止する */
    void stopExcitation() noexcept;
    /** 互換用エイリアス（ピンクノイズ） */
    void startNoise() noexcept { startExcitation(); }
    void stopNoise() noexcept { stopExcitation(); }
    bool isNoiseAudible() const noexcept { return isExcitationAudible(); }

    void setNoiseLevelDb (float levelDb) noexcept { noiseLevelDb.store (levelDb, std::memory_order_relaxed); }
    float getNoiseLevelDb() const noexcept { return noiseLevelDb.load (std::memory_order_relaxed); }
    /** 音が出ている（フェードイン/定常）状態か */
    bool isExcitationAudible() const noexcept;
    /** 出力が完全に止まった（idle）状態か。フェードアウト完了の確認に使う */
    bool isExcitationIdle() const noexcept
    { return noiseState.load (std::memory_order_relaxed) == NoiseState::idle; }

    /** 対数スイープを生成して渡す（UIスレッドで生成。長さ 2〜30 秒: 仕様 3.2） */
    void setSweep (std::vector<float> sweepSamples);
    /** WAVファイルを読み込んで励起信号にする（モノラルにダウンミックス）。失敗時 false */
    bool loadWavExcitation (const juce::File& file, juce::String& errorOut);
    /** WAV を読んでデバイスのレートのモノラル（ピーク 1.0）にする。どのスレッドから呼んでもよい */
    static bool decodeWavExcitation (const juce::File& file, double deviceRate, std::vector<float>& out,
                                     juce::String& errorOut, juce::String& summaryOut);
    /** decodeWavExcitation の結果を励起信号にする（メッセージスレッド）。鳴っていれば新しい曲で鳴り続ける */
    void publishWavExcitation (std::vector<float> samples, const juce::String& summary);
    /** スイープ/WAVの再生位置（0..1）。ノイズのときは意味を持たない */
    double getExcitationProgress() const noexcept;
    /** スイープ/WAV の長さ（サンプル。無ければ 0） */
    int getExcitationLengthSamples() const noexcept
    {
        const auto source = excitationSource.load (std::memory_order_relaxed);
        const auto* buffer = activeBufferFor (source);
        return buffer != nullptr ? (int) buffer->size() : 0;
    }
    /** スイープ/WAVが最後まで再生されたら true を1度だけ返す */
    bool consumeExcitationFinished() noexcept
    { return excitationFinished.exchange (false, std::memory_order_relaxed); }

    // 出力の安全装置（仕様 3.7 / 6.3）: 生成サンプルをこの dBFS でハードクリップする
    void setOutputCeilingDb (float ceilingDb) noexcept
    {
        // NaN / Inf はそのまま保存せず、最も安全側（−60 dBFS）へ倒す（S-8）。
        // 有効値は −60..0 dBFS にクランプする
        const auto safe = std::isfinite (ceilingDb) ? juce::jlimit (-60.0f, 0.0f, ceilingDb) : -60.0f;
        outputCeilingDb.store (safe, std::memory_order_release);
    }
    float getOutputCeilingDb() const noexcept
    {
        // M-3: テスト中だけの一時天井が有効ならそちらを優先する。
        // 保存（saveSettings）はベースラインの outputCeilingDb だけを使うので、
        // 一時天井が終了時に永続化されることはない
        const auto temporary = temporaryOutputCeilingDb.load (std::memory_order_acquire);
        return std::isfinite (temporary) ? temporary
                                         : outputCeilingDb.load (std::memory_order_acquire);
    }

    /** テスト中だけベースラインの天井を上書きする（メッセージスレッド）。
        NaN / Inf は最も安全側（−60 dBFS）、有効値は −60..0 dBFS にクランプする。
        設定ファイルには保存されない（M-3 / P0-4） */
    void setTemporaryOutputCeilingDb (float ceilingDb) noexcept
    {
        const auto safe = std::isfinite (ceilingDb) ? juce::jlimit (-60.0f, 0.0f, ceilingDb) : -60.0f;
        temporaryOutputCeilingDb.store (safe, std::memory_order_release);
    }

    /** 一時天井を解除してベースラインの天井へ戻す（メッセージスレッド） */
    void clearTemporaryOutputCeilingDb() noexcept
    {
        temporaryOutputCeilingDb.store (noTemporaryCeilingDb, std::memory_order_release);
    }

    bool hasTemporaryOutputCeiling() const noexcept
    {
        return std::isfinite (temporaryOutputCeilingDb.load (std::memory_order_acquire));
    }

    /** ユニットRMSピンクノイズの実測クレスト（ピーク/RMS）。テストで 12〜16 dB に固定。
        「RMS = 設定値」なので、設定が ceiling − この値 を超えると生成器出力が
        天井でクリップする（issue #52）。UI のレベル上限はこれで決める */
    static constexpr float excitationCrestDb = 14.3f;

    /** 励起ソース別の目安クレストファクタ [dB] */
    [[nodiscard]] static constexpr float excitationCrestDbFor (ExcitationSource source) noexcept
    {
        switch (source)
        {
            case ExcitationSource::mNoise:
                return 18.0f;
            case ExcitationSource::sweep:
            case ExcitationSource::tone1k:
                return 3.1f;
            case ExcitationSource::pinkNoise:
            case ExcitationSource::bandNoise1k:
            case ExcitationSource::iecProgramNoise:
            case ExcitationSource::wavFile:
            case ExcitationSource::external:
            default:
                return excitationCrestDb;
        }
    }

    /** この天井でクリップしない最大 RMS レベル（クレストファクタぶんの余裕を残す）。
        C-2: 天井が低いときもピンクノイズ等のピークが天井を超えない上限を返す */
    [[nodiscard]] static float maxSafeNoiseLevelDbForCeiling (float ceilingDb) noexcept
    {
        return juce::jmax (-60.0f, ceilingDb - excitationCrestDb);
    }

    [[nodiscard]] static float maxSafeNoiseLevelDbForCeiling (float ceilingDb, ExcitationSource source) noexcept
    {
        return juce::jmax (-60.0f, ceilingDb - excitationCrestDbFor (source));
    }

    /** 励起ソースごとの RMS 正規化係数（issue #51）。
        「設定レベル = dBFS RMS（0 dBFS = 実効値 1.0）」に全ソースを揃えるための係数。
        ピンクノイズ / M-noise / IEC プログラムノイズ: 生成器が RMS 1.0。スイープ/1kHzトーン: ピーク1.0・実効0.7071 の
        正弦系なので √2。WAV: ピーク正規化（= dBFS ピーク基準）。
        1kHz帯域ノイズ: フィルタ通過後の実測 RMS 0.314（tests/AudioTests.cpp が検証） */
    [[nodiscard]] static float rmsNormaliseFor (ExcitationSource source) noexcept
    {
        switch (source)
        {
            case ExcitationSource::sweep:
            case ExcitationSource::tone1k:
                return 1.41421356f;
            case ExcitationSource::bandNoise1k:
                return 3.18f;
            case ExcitationSource::wavFile:
            case ExcitationSource::pinkNoise:
            case ExcitationSource::mNoise:
            case ExcitationSource::iecProgramNoise:
            case ExcitationSource::external:
            default:
                return 1.0f;
        }
    }

    /** フェード包絡の純粋関数（issue #53 のテスト用）。
        stateInt: 0=idle, 1=fadeIn, 2=running, 3=fadeOut。
        startEnvelope はフェード開始時点の包絡値（フェードイン中の停止で
        フルレベルへ跳ねないように、現在値からフェードアウトを始める） */
    [[nodiscard]] static float fadeEnvelopeAt (int stateInt, int position, int length,
                                               float startEnvelope) noexcept
    {
        const auto fraction = juce::jlimit (0.0f, 1.0f,
                                            (float) position / (float) juce::jmax (1, length));

        switch (stateInt)
        {
            case 1:  return startEnvelope + (1.0f - startEnvelope) * fraction; // fadeIn
            case 2:  return 1.0f;                                              // running
            case 3:  return startEnvelope * (1.0f - fraction);                 // fadeOut
            default: return 0.0f;                                              // idle
        }
    }

    /** 緊急停止（Esc。仕様 6.3）: 出力をフェードアウトし、測定も止める */
    void emergencyStop() noexcept;

    // ---- SPL校正信号（仕様 3.4）----

    enum class CalibrationSignal : int { bandNoise1k, tone1k, pinkBroadband };

    /** 比較校正の信号を開始する（既定は1kHz中心の帯域制限ピンクノイズ） */
    void startCalibrationSignal (CalibrationSignal signal);

    // これを超える出力レベルは確認ダイアログを出す（仕様 3.2: 既定 −20 dBFS）
    static constexpr float outputLevelLimitDb = -20.0f;
    static constexpr double fadeOutSeconds = 0.15;
    /** 緊急停止（Esc）専用の短いフェード。通常停止 150 ms に対し 25 ms で素早く黙らせる（S-4） */
    static constexpr double emergencyFadeOutSeconds = 0.025;
    static constexpr double uiWatchdogSilenceBudgetSeconds = 3.0;

    /** Reserve time for the fade and up to one block before the next block-start check. */
    [[nodiscard]] static constexpr std::uint64_t uiWatchdogTimeoutSamplesFor (double sampleRate,
                                                                               int bufferSize) noexcept
    {
        const auto rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        const auto budget = static_cast<std::uint64_t> (rate * uiWatchdogSilenceBudgetSeconds);
        const auto fade = static_cast<std::uint64_t> (rate * fadeOutSeconds);
        const auto block = static_cast<std::uint64_t> (bufferSize > 0 ? bufferSize : 1);
        const auto reserved = fade + block;
        return budget > reserved ? budget - reserved : 1;
    }

    // ---- RTA・SPL（仕様 3.4 / 5.4）: Meas 1chだけで常時動く ----

    eeq::dsp::RtaSplAnalyzer& getSplAnalyzer() noexcept { return splAnalyzer; }

    // ---- デバイスエラー（UIが消費する。仕様 6.1）----

    /** エラーが滞留していれば true を返して内容を out に入れ、滞留を消す */
    bool consumeDeviceError (juce::String& messageOut);

    /** 起動時に保存デバイスが無く既定デバイスで開いたとき、その説明を一度だけ返す（issue #124） */
    bool consumeFallbackNotice (juce::String& messageOut);

    /** フェードアウトが完了して停止したことをUIが消費する（診断ログ用） */
    bool consumeNoiseReachedIdle() noexcept
    { return noiseReachedIdle.exchange (false, std::memory_order_relaxed); }

    /** UIタイマーから呼ぶ。励起中だけ音声サンプル基準の停止期限を延長する */
    void kickUiWatchdog() noexcept;
    /** UI停止監視が励起を止めたことを一度だけ返す */
    bool consumeUiWatchdogStop() noexcept
    { return uiWatchdogStopPending.exchange (false, std::memory_order_relaxed); }

    // ---- 設定の保存（仕様 6.2 相当の軽量保存）----

    void saveSettings();

    // ---- 伝達関数測定（フェーズ2）----

    dsp::MeasurementEngine& getMeasurement() noexcept { return measurement; }

    // ---- AoIP / Dante / AES67 ネットワーク音声（Wave 2C / Wave 3）----

    struct AoipRoutingConfig
    {
        AoipMode mode = AoipMode::nativeDante;
        DanteConfig dante;
        AoipTxConfig tx;
        AoipRxConfig rx;
        bool sapDiscoveryEnabled = false;
        bool independentClockMaster = true;
        bool mutePhysicalOutputs = true;
    };

    /** AoIP の送受信設定を適用する。失敗時は errorOut に理由を入れて false を返す */
    bool configureAoip (const AoipRoutingConfig& config, juce::String& errorOut);
    /** 実行中の AoIP 送受信・SAP 監視を止める */
    void stopAoip();
    [[nodiscard]] AoipRoutingConfig getAoipConfig() const;
    [[nodiscard]] AoipStats getAoipStats() const;
    [[nodiscard]] std::vector<AoipStreamInfo> getDiscoveredAoipStreams() const;
    [[nodiscard]] bool isAoipActive() const noexcept;
    [[nodiscard]] bool isAoipMasterActive() const noexcept
    { return aoipMasterActive.load (std::memory_order_acquire); }
    [[nodiscard]] bool isAoipInputActive() const noexcept;
    [[nodiscard]] bool isAoipOutputActive() const noexcept;
    [[nodiscard]] juce::String getAoipDeviceDisplayName() const;
    [[nodiscard]] juce::String getAoipBackendName() const;
    [[nodiscard]] DanteStatus getDanteStatus() const;
    [[nodiscard]] std::vector<net::NetworkInterfaceInfo> getAvailableNetworkInterfaces() const;
    bool subscribeDanteRxChannel (int localCh, const juce::String& remoteHost, const juce::String& remoteCh);
    void unsubscribeDanteRxChannel (int localCh);
    void refreshDanteDiscovery();
    /** テスト用にトランスポートを差し替える（nullptr で既定トランスポートに戻る） */
    void setAoipTransportForTesting (std::unique_ptr<AoipTransport> customTransport);

    // ---- Wave 2B-2 ロックフリー連携フック ----

    void setMultiChannelSplMonitor (eeq::dsp::MultiChannelSplMonitor* monitor) noexcept;
    void setMultiMeasurementManager (eeq::dsp::MultiMeasurementManager* manager) noexcept;

private:
    friend struct AudioEngineCallbackTestAccess;

    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples, const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    void audioDeviceError (const juce::String& errorMessage) override;
    void audioDeviceListChanged() override;

    void restoreSavedAssignment (int numInputs, int numOutputs);

public:
    /** 終了時: 鳴っていればフェードアウトして無音になるまで（最大 timeoutMs）待つ（issue #105） */
    void fadeOutAndWait (int timeoutMs);

    /** 出力の有効chマスク（0..numOut-1 が立ったマスク）。64ch でも未定義動作にしない（issue #126） */
    [[nodiscard]] static constexpr std::uint64_t channelMaskFor (int numChannels) noexcept
    {
        return numChannels <= 0 ? 0ull : numChannels >= 64 ? ~0ull : ((1ull << numChannels) - 1ull);
    }

    /** デバイスが止まったことで励起が止められたか（1度だけ true）。UI が理由を表示する（issue #102） */
    bool consumeStoppedByDeviceRestart() noexcept
    { return stoppedByDeviceRestart.exchange (false, std::memory_order_relaxed); }

    static constexpr double switchFadeSeconds = 0.03; // 構成切替時の短いフェードアウト（issue #104）

private:
    struct ExcitationBufferSlot
    {
        std::shared_ptr<const std::vector<float>> ownedBuffers[3]; // メッセージスレッドだけが触る
        std::atomic<const std::vector<float>*> activeBufferPtr { nullptr };
        std::atomic<const std::vector<float>*> adoptedBufferPtr { nullptr }; // オーディオスレッドが鳴らしている世代
        std::vector<std::shared_ptr<const std::vector<float>>> retiredBuffers; // 3世代より古いが使用中のもの
    };

    /** スイープ/WAVバッファを公開する（メッセージスレッド専用。3世代＋使用中の世代を保持） */
    void publishExcitationBuffer (ExcitationBufferSlot& slot, std::vector<float> samples);

    const std::vector<float>* activeBufferFor (ExcitationSource source) const noexcept
    {
        if (source == ExcitationSource::sweep)
            return sweepBufferSlot.activeBufferPtr.load (std::memory_order_acquire);
        if (source == ExcitationSource::wavFile)
            return wavBufferSlot.activeBufferPtr.load (std::memory_order_acquire);
        return nullptr;
    }

    juce::AudioDeviceManager deviceManager;
    juce::PropertiesFile* settings = nullptr;

    // ---- 以下はオーディオスレッドと共有する状態（atomic）----

    MeterState refMeter, measMeter, outMeter;
    std::atomic<int> refChannel { -1 }, measChannel { -1 }, outputChannel { 0 };
    std::atomic<float> noiseLevelDb { -20.0f };

    enum class NoiseState : int { idle, fadeIn, running, fadeOut };
    enum class NoiseCommand : int { none, start, stop };

    // UI はコマンドだけを出す。状態遷移はオーディオスレッドが一括して管理する
    //（UI が直接 state を書くと、コールバックの書き戻しと競合するため）
    std::atomic<NoiseState> noiseState { NoiseState::idle };
    std::atomic<int> fadePosition { 0 };
    std::atomic<int> fadeInLength { 1 };
    std::atomic<int> fadeOutLength { 1 };
    // 緊急停止（Esc）用の短フェード長。UI が書き、オーディオスレッドが停止開始時に1度だけ消費する。
    // 0 は「指定なし（通常の fadeOutSeconds を使う）」
    std::atomic<int> fadeOutLengthOverride { 0 };
    // フェード開始時点の包絡（issue #53: フェードイン中に停止しても現在のレベルから
    // フェードアウトする。running からの停止は 1.0）
    std::atomic<float> fadeStartEnvelope { 0.0f };

    std::atomic<ExcitationSource> excitationSource { ExcitationSource::pinkNoise };
    // オーディオスレッドが実際に適用しているソース（UI スレッドが誤認しないよう公開する。W6-3 / A-5）。
    // フェードアウト中は旧ソースのまま。確定したときだけ release で更新する
    std::atomic<ExcitationSource> appliedSourceAtomic { ExcitationSource::pinkNoise };
    // 実際にスイープ再生を開始した回数（fadeIn へ遷移したときだけ増やす）
    std::atomic<std::uint64_t> sweepStartGeneration { 0 };
    std::atomic<float> outputCeilingDb { 0.0f };

    // M-3: テスト中だけの一時天井。NaN は「一時天井なし」を表す（有効値は −60..0 dBFS）。
    // getOutputCeilingDb() とオーディオスレッドが優先して読み、saveSettings() は保存しない
    static constexpr float noTemporaryCeilingDb = std::numeric_limits<float>::quiet_NaN();
    std::atomic<float> temporaryOutputCeilingDb { noTemporaryCeilingDb };

    // スイープと WAV のバッファは独立スロットで保持する（THD テストの setSweep() が
    // ロード済み WAV バッファを上書きして壊さないため、および RT 安全な 3 世代ローテーション用）。
    ExcitationBufferSlot sweepBufferSlot;
    ExcitationBufferSlot wavBufferSlot;
    std::atomic<int> playbackPosition { 0 }; // オーディオスレッドだけが書く
    std::atomic<bool> excitationFinished { false };
    std::atomic<uint64_t> outputMask { 1 };
    std::array<std::atomic<float>, maxOutputTrimChannels> outputChannelTrimDb {};
    std::array<std::atomic<float>, maxOutputTrimChannels> outputChannelTrimLinear {};
    mutable std::mutex outputPresetLock;
    std::array<juce::String, maxOutputTrimChannels> outputChannelCustomNames {};

    std::atomic<double> currentSampleRate { 48000.0 };
    std::atomic<int> currentBufferSize { 512 };
    std::atomic<int> reportedInputLatency { 0 }, reportedOutputLatency { 0 };
    std::atomic<uint32_t> deviceGeneration { 0 };
    std::atomic<uint32_t> deviceListGeneration { 0 };
    std::atomic<bool> suppressListChangeEvents { false };
    std::atomic<bool> rescanScheduled { false };
    std::shared_ptr<std::atomic<bool>> aliveFlag { std::make_shared<std::atomic<bool>> (true) };
    juce::AudioIODeviceType* listenedDeviceType = nullptr;
    juce::StringArray lastPhysicalInputs, lastPhysicalOutputs;
    juce::String preferredInputDeviceName, preferredOutputDeviceName;
    bool usingFallbackDevice = false;

    // 入力の健全性（checkInputHealth 用）。オーディオスレッドが書き、メッセージスレッドが読んで戻す
    std::atomic<std::uint64_t> diagBlocks { 0 };
    std::atomic<float> diagInputPeak { 0.0f };   // 全入力chの最大値（前回の読み出し以降）
    // 以下はメッセージスレッドだけ
    juce::uint32 diagLastCheckMs = 0;
    std::uint64_t diagLastBlocks = 0;
    uint32_t diagLastGeneration = 0xffffffff;
    int diagLastState = -1; // 0=正常 1=デジタル無音 2=コールバック停止
    bool diagLastDriftCompensating = false;
    BuiltInSpeakerKeepAlive builtInSpeakerKeepAlive; // 内蔵マイクの回避策（macOS）
    // 入力と出力が別デバイスのときの集約デバイス（macOS。クロックのドリフト補正）
    AggregateDevicePair aggregates;
    /** ユーザーが選んだ（論理）デバイス名のセットアップ。集約デバイスは元の入力/出力名に戻す */
    juce::AudioDeviceManager::AudioDeviceSetup logicalSetup() const;
    /** 論理セットアップを JUCE に渡す形へ（別デバイスなら集約デバイスと有効chに置き換える） */
    juce::AudioDeviceManager::AudioDeviceSetup toPhysicalSetup (juce::AudioDeviceManager::AudioDeviceSetup setup);
    void releaseUnusedAggregates();

public:
    /** 入力が内蔵マイクか（無音警告の文言を変えるため） */
    bool inputIsBuiltInMic() const noexcept { return builtInSpeakerKeepAlive.inputIsBuiltInMic(); }

private:

    juce::CriticalSection errorMutex;
    juce::String pendingErrorMessage;
    std::atomic<bool> hasPendingError { false };
    juce::String fallbackNotice;
    std::atomic<bool> hasFallbackNotice { false };
    std::atomic<bool> noiseReachedIdle { false };
    // UI watchdogはオーディオコールバックのサンプルカウンターで進める。
    // RT側はatomic load/storeだけを使い、時計・ロック・割り当て・ログを使わない。
    std::atomic<std::uint64_t> audioSampleCounter { 0 };
    // One atomic publication: zero means stop; otherwise the upper bits hold
    // the deadline and the low bit indicates an unconsumed start.
    static constexpr std::uint64_t pendingStartBit = 1;
    std::atomic<std::uint64_t> excitationRequest { 0 };
    std::atomic<std::uint64_t> uiWatchdogTimeoutSamples
        { uiWatchdogTimeoutSamplesFor (48000.0, 512) };
    std::atomic<bool> uiWatchdogStopPending { false };
    std::atomic<bool> stoppedByDeviceRestart { false };

    // 実際に鳴らしている構成（オーディオスレッドだけが触る）。要求（excitationSource/outputMask/
    // activeBufferPtr）と違えば、フェードを挟んでから切り替える（issue #104）
    ExcitationSource appliedSource = ExcitationSource::pinkNoise;
    std::uint64_t appliedMask = 1;
    const std::vector<float>* appliedBuffer = nullptr;
    bool switchPending = false;
    bool pendingResumeAfterSwitch = false;
    // 進行中フェードアウトの長さ（サンプル）。0 は fadeOutLength を使う（S-4: 緊急停止の短フェードを保持）
    int currentFadeOutLength = 0;

    PinkNoiseGenerator noise;
    MNoiseGenerator mNoise;
    IecProgramNoiseGenerator iecNoise;
    juce::AudioFormatManager formatManager;
    eeq::dsp::RtaSplAnalyzer splAnalyzer;

    // 校正信号（1kHzトーン/帯域制限ピンクノイズ）の状態。オーディオスレッドだけが触る
    double tonePhase = 0.0;
    double bandNoiseCoeffs[5] = {}; // RBJ bandpass b0,b1,b2,a1,a2（サンプルレートが変わったら作り直す）
    double bandNoiseCoeffsRate = 0.0;
    double bandNoiseX1 = 0.0, bandNoiseX2 = 0.0, bandNoiseY1 = 0.0, bandNoiseY2 = 0.0;

    // 測定ストリーム（フェーズ2）: オーディオスレッド → リングバッファ → 解析スレッド
    dsp::SampleRingBuffer measurementRing;
    dsp::MeasurementEngine measurement;
    std::vector<float> refStream, measStream;

    void aoipMasterThreadLoop();

    // ---- AoIP / Dante / AES67（Wave 2C / Wave 3）----
    static constexpr int maxAoipFrames = 4096;
    static constexpr int maxAoipScratchChannels = 8;
    static constexpr int defaultAoipMasterBufferSize = 256;

    std::unique_ptr<AoipTransport> aoipTransport;
    DanteTransport* danteTransportPtr = nullptr; // aoipTransport が DanteTransport のときだけ非 null（非所有）
    bool usingCustomAoipTransport = false;
    std::atomic<AoipTransport*> aoipActiveTransport { nullptr };
    mutable std::mutex aoipConfigMutex;
    AoipRoutingConfig aoipConfig;
    std::atomic<bool> aoipTxActive { false };
    std::atomic<bool> aoipRxActive { false };
    std::atomic<bool> aoipUseForRef { false };
    std::atomic<bool> aoipUseForMeas { false };
    std::atomic<bool> aoipMutePhysicalOutputs { true };
    std::atomic<int> aoipTxChannels { 0 };
    std::atomic<int> aoipRxChannels { 0 };
    std::atomic<int> aoipLoopChannel { 0 };
    std::atomic<int> aoipMeasChannel { 1 };
    std::vector<float> aoipTxScratch, aoipRxScratch;

    // 独立 AoIP マスタークロックモード
    std::atomic<bool> aoipMasterActive { false };
    std::atomic<bool> aoipMasterStop { false };
    std::atomic<bool> shuttingDown { false };
    std::thread aoipMasterThread;
    int aoipMasterSampleRate = 48000;
    int aoipMasterBufferSize = defaultAoipMasterBufferSize;
    int aoipMasterInChannels = 0;
    int aoipMasterOutChannels = 0;
    std::vector<std::vector<float>> aoipMasterInBuffers;
    std::vector<std::vector<float>> aoipMasterOutBuffers;
    std::vector<const float*> aoipMasterInPtrs;
    std::vector<float*> aoipMasterOutPtrs;
    std::vector<float> aoipMasterOutInterleaved;

    // ---- Wave 2B-2 連携（オーディオスレッドから acquire 読みする）----
    std::atomic<eeq::dsp::MultiChannelSplMonitor*> multiSplMonitorPtr { nullptr };
    std::atomic<eeq::dsp::MultiMeasurementManager*> multiMeasurementMgrPtr { nullptr };

    static constexpr float defaultNoiseLevelDb = -20.0f;
    static constexpr float clipThresholdLinear = 0.98f; // 約 −0.2 dBFS（仕様 3.5 のクリップ検出）
    static constexpr double fadeInSeconds = 0.3;
};

} // namespace eeq::audio
