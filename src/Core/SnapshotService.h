#pragma once

#include "MicCalibration.h"
#include "ProjectStore.h"
#include "SystemCorrection.h"

#include "Core/JuceModules.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace eeq::core
{

// スナップショット保存の共通処理（仕様 3.5）。
//
// 保存ダイアログ（TransferFunctionTab::showSaveSnapshotDialog）と
// オートメーション（MainComponent の snapshotSave）に同じ手順が重複していたため、
//   ・パレット色の割り当て（snapshotPalette1..6 相当）
//   ・ループバック補正の適用（表示と同じ補正をかけて保存する。issue #32）
//   ・マイク補正の適用
//   ・履歴フレームの記録（Session::notePhaseFrame）
//   ・snapshots への追加と snapshotVersion のカウントアップ
// をここ 1 箇所に集約する。ヘッダオンリー（EasyEQTests からも追加リンクなしで呼べる）。
//
// Core から UI へ依存しないよう、テーマ由来のパレット色は呼び出し側が palette で渡す
// （未指定なら defaultPalette() のダークテーマ相当の 6 色を使う）。
namespace SnapshotService
{

/** 呼び出し側がパレットを渡さなかったときの既定色（UI の snapshotPalette1..6 と同じ値） */
inline const std::array<juce::Colour, 6>& defaultPalette() noexcept
{
    static const std::array<juce::Colour, 6> colours {
        juce::Colour (0xffc084fc), juce::Colour (0xfff472b6), juce::Colour (0xff60a5fa),
        juce::Colour (0xfffacc15), juce::Colour (0xff4ade80), juce::Colour (0xfffb923c)
    };
    return colours;
}

/** 保存 1 回分の入力。UI の UiState / UiContext に依存しない形で受け取る */
struct Request
{
    juce::String name;        // 空なら保存時刻（%H:%M:%S）で補う
    juce::String note;
    juce::String micPoint;    // 空 = 未選択
    juce::String systemName;  // 測定時の系統名（空でもよい）
    double temperatureC = 20.0;
    double delaySamples = 0.0;
    eeq::dsp::SpectrumFrame frame;

    /** 表示に使っているマイク補正（nullptr = 補正なし）。呼び出し中だけ参照する */
    const MicCalibration* micCalibration = nullptr;

    /** ループバック補正をかけてよいか（UI の loopbackEnabled 相当） */
    bool loopbackEnabled = true;

    /** 補正の整合性判定に使う参照モード（UI の currentReferenceMode() 相当） */
    SystemCorrection::ReferenceMode referenceMode = SystemCorrection::ReferenceMode::internal;

    /** パレット色（UI 側で theme::get (snapshotPaletteN) を詰める。既定は defaultPalette()） */
    std::array<juce::Colour, 6> palette = defaultPalette();

    /** 指定すると保存後に fetch_add(1) する（UI の state.snapshotVersion 相当） */
    std::atomic<std::uint32_t>* snapshotVersion = nullptr;
};

/** 保存 1 回分の結果 */
struct Result
{
    bool ok = false;
    juce::String error; // ok == false のときの理由（日本語）
    int index = -1;     // 追加したスナップショットの位置
    int count = 0;      // 追加後の総数
    const Snapshot* saved = nullptr; // 追加直後の実体（次の追加まで有効。push_back 後のため）
};

/** スナップショットを保存する。失敗したら ok == false と error を返す（project は変更しない） */
inline Result saveSnapshot (ProjectStore& project, SystemCorrection& correction, const Request& request)
{
    Result result;

    if (request.frame.averages == 0)
    {
        result.error = juce::String (u8"測定結果がまだありません。測定を開始し、平均がたまってから保存してください。");
        return result;
    }

    Snapshot snapshot;
    snapshot.name = request.name.trim();
    if (snapshot.name.isEmpty())
        snapshot.name = juce::Time::getCurrentTime().formatted ("%H:%M:%S");

    snapshot.note = request.note;
    snapshot.micPoint = request.micPoint;
    snapshot.systemName = request.systemName;
    snapshot.temperatureC = request.temperatureC;
    snapshot.delaySamples = request.delaySamples;
    snapshot.timestamp = juce::Time::getCurrentTime();
    snapshot.frame = request.frame;

    auto& snapshots = project.snapshots();
    snapshot.colour = request.palette[(size_t) ((int) snapshots.size() % (int) request.palette.size())];

    // 画面と同じ補正を適用してから保存する（issue #32）:
    // 表示・EQ案・保存データの3つが同じものを指すようにする。
    // 補正済みであることも .eea に記録する
    if (request.loopbackEnabled && correction.isActive()
        && correction.matches (snapshot.frame, request.referenceMode))
    {
        eeq::dsp::SpectrumFrame corrected;
        correction.apply (snapshot.frame, corrected, true);
        snapshot.frame = corrected;
        snapshot.correctionApplied = true;
    }

    // マイク補正も表示と同じようにかけて保存する
    if (request.micCalibration != nullptr)
        request.micCalibration->applyTo (snapshot.frame);

    project.currentSession().notePhaseFrame (snapshot.frame);
    snapshots.push_back (std::move (snapshot));
    if (request.snapshotVersion != nullptr)
        request.snapshotVersion->fetch_add (1, std::memory_order_relaxed);

    result.ok = true;
    result.index = (int) snapshots.size() - 1;
    result.count = (int) snapshots.size();
    result.saved = &snapshots.back();
    return result;
}

} // namespace SnapshotService

} // namespace eeq::core
