#pragma once

#include "../DSP/GEQ.h"
#include "../DSP/PEQ.h"
#include "../DSP/SweepAnalysis.h"
#include "../DSP/TransferFunctionAccumulator.h"

#include "Core/JuceModules.h"

#include <atomic>
#include <cstdint>
#include <utility>
#include <vector>

namespace eeq::core
{

/** スナップショットの識別子（表示キャッシュの鍵。保存はしない） */
inline std::uint64_t nextSnapshotId() noexcept
{
    static std::atomic<std::uint64_t> counter { 1 };
    return counter.fetch_add (1, std::memory_order_relaxed);
}

// 前方宣言（循環参照回避: SystemCorrection.h が ProjectStore.h を include するため）
class SystemCorrection;

// スナップショット（仕様 3.5 / 5.2）: 測定結果に名前・色・系統・マイクポイントを付けたもの。
// データはマイクポイント単位で扱う前提（仕様 5.4.1）を守るため、micPoint を必ず持つ。
// Issue #143: dBオフセット、遅延オフセット、スナップショットごとの平滑化オーバーライドを追加
struct Snapshot
{
    juce::String name;
    juce::String systemName;  // 系統名（測定時に自動で付く。仕様 3.3.4）
    juce::String micPoint;    // マイクポイント名（FOH、ステージ上手など）
    juce::Colour colour { 0xffe0567a };
    juce::Time timestamp;
    double temperatureC = 20.0;
    juce::String note;        // スナップショットごとのメモ（仕様 6.4）
    double delaySamples = 0.0; // 測定時に検出していた遅延
    bool visible = true;       // グラフへの表示ON/OFF（仕様 5.2）
    bool isSelectedA = false;  // 差分（A−B）表示用の選択（仕様 5.2）
    bool isSelectedB = false;
    bool correctionApplied = false; // システム補正済みのフレームか（issue #32）

    // Issue #143: スナップショットごとの表示調整
    double dbOffset = 0.0;         // dB オフセット（垂直シフト）
    double delayOffset = 0.0;      // 位相表示の遅延オフセット（サンプル。frame.sampleRate 基準）
    int smoothingOverride = -1;    // -1 = グローバル設定を使用、0 = なし、3 = 1/3 oct 等
    bool showPhase = false;        // 位相も重ね描きする

    // 表示キャッシュの識別子。frame を差し替えたら新しい id を振ること
    std::uint64_t id = nextSnapshotId();

    eeq::dsp::SpectrumFrame frame;
};

// 部屋の座標（多地点測定・部屋レポート。issue #99）: 単位 m。
//   原点 = ステージ側の壁の左隅（客席からステージを見て左）、床の高さ
//   x = 左右（客席からステージを見て右へ +）、y = 前後（ステージ側 = 0、後方へ +）、z = 高さ（床 = 0）
struct MicPoint
{
    juce::String name;
    juce::String description;
    bool positionSet = false; // 座標を入れたか（入れていない点は 3D 図に出さない）
    double x = 0.0, y = 0.0, z = 0.0;
};

// 残響測定 1 回分の記録（issue #99 / 残響レポート）。減衰曲線は 10 ms ごとに間引いて保存する
struct ReverbRecord
{
    juce::String id;          // 一意な識別子（Uuid）
    juce::Time timestamp;
    juce::String micPoint;    // 測った位置（会場のマイクポイント名。空 = 未選択）
    double sampleRate = 0.0;
    eeq::dsp::ReverbResult result; // 帯域ごとの値（0 = 測れなかった、hasClarity = 明瞭度が有効）＋最後に広帯域

    /** 解析結果から記録を作る（曲線を間引き、最長 10 秒に切る） */
    static ReverbRecord fromResult (const eeq::dsp::ReverbResult& result, const juce::String& micPoint,
                                    double sampleRate, juce::Time when);
};

// スピーカー構成の1系統（仕様 3.3.4 / 6.4）。会場メモと測定UIで共通にする
struct SpeakerSystemInfo
{
    juce::String name;
    int outputChannel = 0;
    juce::Colour colour { 0xff3fc9d2 };

    // 「システムに入れる値」（2026-11 リデザイン）: 測って計算した結果のうち、卓・プロセッサーへ
    // 実際に入力する値。測定画面・遅延画面・EQ 画面の「記録」ボタンがここへ書き、
    // 「入れる値」画面が一覧にする。*Set が false の項目はまだ決まっていない
    bool delaySet = false;
    double delayMs = 0.0;          // この系統に入れるディレイ（系統比較の提案値。到達時間そのものではない）
    bool polaritySet = false;
    bool invertPolarity = false;
    bool eqSet = false;
    std::vector<eeq::dsp::peq::Band> eqBands;
    bool geqSet = false;
    eeq::dsp::geq::Settings geqSettings;
    bool entered = false;          // 卓・プロセッサーに入力済み（チェックリスト）
    juce::String tuningNote;       // 決めた根拠など（「サブ基準 +2.1 ms、FOH で測定」）
    juce::Time tuningUpdated;

    // 部屋の中の位置（任意。部屋レポートの 3D 図に出す。座標の決め方は MicPoint と同じ）
    bool positionSet = false;
    double x = 0.0, y = 0.0, z = 0.0;
};

struct Session
{
    juce::String name;
    juce::Time startedAt;
    std::vector<Snapshot> snapshots;
    bool phaseMeasured = false;
    void notePhaseFrame (const eeq::dsp::SpectrumFrame& frame);
};

// EQ案タブのターゲット曲線設定（issue #177-2 / P2-4）。会場ごとに保存し、
// プロジェクトを読み直しても EQTab と双方向に同期する
struct TargetCurveConfig
{
    int type = 0; // 0: flat, 1: tilt, 2: csv
    double tiltDbPerOct = -1.0;
    double minFreqHz = 40.0;
    double maxFreqHz = 16000.0;
    std::vector<std::pair<double, double>> csvPoints;
};

// 会場（仕様 6.4）。会場 → 測定セッション → スナップショットの階層で1つの .eea に保存する
struct Venue
{
    juce::String name;
    juce::Time date;
    double temperatureC = 20.0;
    double humidityPercent = 0.0;
    juce::String notes;
    juce::String equipment; // 使用機材とマイクのゲイン位置
    double subCrossoverHz = 0.0; // 0 = 未入力（仕様 3.3.3: 既定値を置かない）

    // 部屋の大きさ（m。0 = 未入力）。幅 = x、奥行き = y、高さ = z（MicPoint の座標の決め方）
    double roomWidthM = 0.0, roomDepthM = 0.0, roomHeightM = 0.0;

    TargetCurveConfig targetCurve; // EQ案タブのターゲット曲線設定（issue #177-2）

    std::vector<SpeakerSystemInfo> systems;
    std::vector<MicPoint> micPoints;
    std::vector<Session> sessions;
    std::vector<ReverbRecord> reverbRecords; // 残響測定の記録（測った順）

    // この版が知らない項目（新しい版で保存したファイルを開いたとき）。保存時にそのまま書き戻して消さない（A-7）
    juce::NamedValueSet unknownProperties;
};

// プロジェクト（.eea）の入出力。複数会場を保持でき、会場名・日付で一覧・検索する
class ProjectStore
{
public:
    ProjectStore();

    std::vector<Venue>& venues() noexcept { return venues_; }
    Venue& currentVenue() noexcept { return venues_[(size_t) juce::jlimit (0, (int) venues_.size() - 1, currentVenueIndex)]; }

    /** 現在のセッション（なければ現在の会場に新しく作る） */
    Session& currentSession();

    /** 現在のセッションのスナップショット一覧 */
    std::vector<Snapshot>& snapshots() { return currentSession().snapshots; }

    void setCurrentVenueIndex (int index) noexcept { currentVenueIndex = index; }
    int getCurrentVenueIndex() const noexcept { return currentVenueIndex; }

    /** 検索（会場名・日付。仕様 6.4） */
    std::vector<int> findVenues (const juce::String& query) const;

    /** .eea（JSON）として保存/読込。エラーメッセージ（成功時は空文字）を返す */
    [[nodiscard]] juce::String saveToFile (const juce::File& file) const;
    [[nodiscard]] juce::String loadFromFile (const juce::File& file);

    /** 会場データのコピーをファイルへ保存する静的版（issue #58）。
        自動保存をワーカースレッドで行うため、メッセージスレッドが取った
        コピーを渡して UI スレッドをブロックしない */
    [[nodiscard]] static juce::String saveVenuesToFile (const std::vector<Venue>& venues, int currentIndex,
                                                        const juce::File& file,
                                                        const juce::NamedValueSet& unknownRootProperties = {});

    // ---- ファイル形式のバージョン管理（ロードマップ A-7）----
    /** このアプリが書く形式の版。読み込みは古い版から migrate() で上げる */
    // v3: 部屋の大きさ・マイクポイント/系統の座標・残響測定の記録（issue #99）
    static constexpr int formatVersion = 3;
    /** 読み込んだファイルの版（新しい版なら formatVersion より大きい） */
    int getLoadedVersion() const noexcept { return loadedVersion; }
    /** 最上位でこの版が知らない項目（自動保存にも渡して消さない） */
    const juce::NamedValueSet& getUnknownRootProperties() const noexcept { return unknownRoot; }
    /** 古い版の JSON を今の版へ上げる（純粋関数。テスト用に公開） */
    static void migrate (juce::DynamicObject& root, int fromVersion);
    /** 世代バックアップの置き場所（<保存先>/backups）。10 分に 1 個、最大 maxBackups 個 */
    static juce::File backupDirectoryFor (const juce::File& file) { return file.getParentDirectory().getChildFile ("backups"); }
    static constexpr int maxBackups = 30;
    static constexpr int backupIntervalMinutes = 10;

    /** 起動時の復元先（前回保存したプロジェクトの自動復元用） */
    static juce::File defaultProjectFile();

    /** SpectrumFrame のJSONシリアライズ（SystemCorrection の保存など外部でも使う） */
    static juce::var spectrumFrameToVar (const eeq::dsp::SpectrumFrame& frame) { return frameToVar (frame); }
    /** SpectrumFrame のデシリアライズ。壊れたデータは fftSize=0 の空フレームを返す */
    static eeq::dsp::SpectrumFrame spectrumFrameFromVar (const juce::var& v) { return frameFromVar (v); }

    /** システム補正（ループバック校正）の保存・復元（仕様 6.1） */
    void setSystemCorrection (const eeq::core::SystemCorrection& correction);
    void setSystemCorrectionFrame (const eeq::dsp::SpectrumFrame& frame, double delaySamples, int referenceMode = 0);
    void restoreSystemCorrection (eeq::core::SystemCorrection& outCorrection) const;

private:
    /** 保存処理同士の衝突を防ぐ（自動保存のワーカースレッドと UI スレッドの保存が重なっても
        バックアップ作成・一時ファイル置換が絡み合わないようにする） */
    static juce::CriticalSection saveSection;

    static juce::String writeProjectJson (const juce::var& object, const juce::File& file);
    static juce::var venueToVar (const Venue& venue);
    static Venue venueFromVar (const juce::var& v);
    static juce::var snapshotToVar (const Snapshot& snapshot);
    static Snapshot snapshotFromVar (const juce::var& v);
    static juce::var reverbRecordToVar (const ReverbRecord& record);
    static ReverbRecord reverbRecordFromVar (const juce::var& v);
    static juce::var frameToVar (const eeq::dsp::SpectrumFrame& frame);
    static eeq::dsp::SpectrumFrame frameFromVar (const juce::var& v);
    static juce::var correctionToVar (const eeq::dsp::SpectrumFrame& frame, double delaySamples, const juce::Time& measuredAt, bool active, int referenceMode);
    static void correctionFromVar (const juce::var& v, eeq::dsp::SpectrumFrame& outFrame, double& outDelaySamples, juce::Time& outMeasuredAt, bool& outActive, int& outReferenceMode);

    std::vector<Venue> venues_;
    int loadedVersion = formatVersion;
    juce::NamedValueSet unknownRoot;
    int currentVenueIndex = 0;

    // システム補正データを個別に保存（SystemCorrection は CriticalSection を持つためコピー不可）
    eeq::dsp::SpectrumFrame correctionFrame_;
    double correctionDelaySamples_ = 0.0;
    juce::Time correctionMeasuredAt_;
    bool correctionActive_ = false;
    int correctionReferenceMode_ = 0;
};

} // namespace eeq::core
