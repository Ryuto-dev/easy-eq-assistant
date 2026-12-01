#pragma once

#include "Core/JuceModules.h"

#include "UiContext.h"

namespace eeq::ui
{

// 「会場」タブ（仕様 6.2 / 6.4）。
// 会場ごとに、会場名・日付・気温・湿度・メモ・スピーカー構成（系統）・使用機材を保存する。
// マイクポイントを登録し、スナップショットと SPLログに紐づける。
// 会場→測定セッション→スナップショットの階層を .eea ファイルとして保存/読込する。
class VenueTab : public juce::Component,
                 private juce::ListBoxModel
{
public:
    explicit VenueTab (UiContext& context);

    void timerTick();
    void paint (juce::Graphics&) override;
    void resized() override;

    /** リストモデル用のアクセサ（cpp 内の ListBoxModel から使う） */
    int getNumMicPoints() const;
    juce::String getMicPointText (int row) const;
    int getNumSessions() const;
    juce::String getSessionText (int row) const;
    void micPointRowSelected (int row);

    /** 新しいレポート作成ダイアログを開くコールバック（T016: 旧 exportReportPng / exportRoomReport を置換） */
    std::function<void()> onReportDialogRequested;

private:
    // ListBoxModel（会場一覧）
    int getNumRows() override;
    void paintListBoxItem (int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
    void listBoxItemClicked (int rowNumber, const juce::MouseEvent&) override;

    void refreshVenueList();
    void loadSelectedVenueFields();
    void saveFieldsToVenue();
    void saveProject();
    void loadProject();
    void loadProjectConfirmed();
    void exportReportPng();        // 旧実装（互換用・将来削除）
    void exportRoomReport();       // 旧実装（互換用・将来削除）
    void loadMicPointFields (int row);
    void saveMicPointFields();

    UiContext& ctx;

    juce::Label listTitle, searchTitle, micPointsTitle, sessionsTitle;
    juce::TextEditor searchEditor;
    juce::ListBox venueList { {}, this };
    juce::TextButton newVenueButton;

    juce::Label nameLabel, tempLabel2, humidityLabel, crossoverLabel, equipmentLabel, notesLabel;
    juce::TextEditor nameEditor, tempEditor, humidityEditor, crossoverEditor, equipmentEditor, notesEditor;

    // 部屋の大きさ（m。部屋レポートの 3D 図と平面ヒートマップに使う。issue #99）
    juce::Label roomSizeTitle, roomWidthLabel, roomDepthLabel, roomHeightLabel;
    juce::TextEditor roomWidthEditor, roomDepthEditor, roomHeightEditor;

    juce::ListBox micPointList { {}, nullptr };
    std::unique_ptr<juce::ListBoxModel> micPointModel;
    juce::TextEditor micPointNameEditor, micPointDescEditor;
    // マイクポイントの座標（m。原点 = ステージ側の壁の左隅・床）
    juce::Label micPointPosLabel;
    juce::TextEditor micPointXEditor, micPointYEditor, micPointZEditor;
    juce::TextButton micPointAddButton, micPointRemoveButton;
    int editingMicPointRow = -1;
    bool loadingMicPointFields = false;

    juce::ListBox sessionList { {}, nullptr };
    std::unique_ptr<juce::ListBoxModel> sessionModel;

    juce::TextButton saveProjectButton, loadProjectButton, reportButton, reportHtmlButton, clearProjectButton;
    juce::TextButton newSessionButton; // 「＋ 新規セッション」ボタン
    juce::Label statusLabel;

    int selectedVenueIndex = 0;
    int seenSnapshotVersion = -1;
    std::vector<int> venueIndices;
};

} // namespace eeq::ui
