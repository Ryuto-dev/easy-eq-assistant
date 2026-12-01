#include "VenueTab.h"

#include "../Core/Log.h"
#include "../Core/Exporters.h"
#include "../Core/RoomReport.h"
#include "Buttons.h"
#include "Strings.h"
#include "Theme.h"

#include <BuildInfo.h>

namespace eeq::ui
{

namespace
{
class MicPointListModel : public juce::ListBoxModel
{
public:
    explicit MicPointListModel (VenueTab& ownerIn) : owner (ownerIn) {}

    int getNumRows() override { return owner.getNumMicPoints(); }

    void paintListBoxItem (int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override
    {
        g.fillAll (rowIsSelected ? theme::get (theme::ColourId::control)
                                 : theme::get (theme::ColourId::panelBackground));
        g.setColour (theme::get (theme::ColourId::text));
        g.setFont (juce::Font (juce::FontOptions (12.0f)));
        g.drawText (owner.getMicPointText (rowNumber), 6, 0, width - 10, height, juce::Justification::centredLeft);
    }

    void selectedRowsChanged (int lastRowSelected) override { owner.micPointRowSelected (lastRowSelected); }

private:
    VenueTab& owner;
};

class SessionListModel : public juce::ListBoxModel
{
public:
    explicit SessionListModel (VenueTab& ownerIn) : owner (ownerIn) {}

    int getNumRows() override { return owner.getNumSessions(); }

    void paintListBoxItem (int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override
    {
        g.fillAll (rowIsSelected ? theme::get (theme::ColourId::control)
                                 : theme::get (theme::ColourId::panelBackground));
        g.setColour (theme::get (theme::ColourId::text));
        g.setFont (juce::Font (juce::FontOptions (12.0f)));
        g.drawText (owner.getSessionText (rowNumber), 6, 0, width - 10, height, juce::Justification::centredLeft);
    }

private:
    VenueTab& owner;
};
} // namespace

int VenueTab::getNumMicPoints() const
{
    return (int) ctx.project.currentVenue().micPoints.size();
}

juce::String VenueTab::getMicPointText (int row) const
{
    const auto& points = ctx.project.currentVenue().micPoints;

    if (row < 0 || row >= (int) points.size())
        return {};

    return points[(size_t) row].name + " - " + points[(size_t) row].description;
}

int VenueTab::getNumSessions() const
{
    return (int) ctx.project.currentVenue().sessions.size();
}

juce::String VenueTab::getSessionText (int row) const
{
    const auto& sessions = ctx.project.currentVenue().sessions;

    if (row < 0 || row >= (int) sessions.size())
        return {};

    return sessions[(size_t) row].name + "  ("
         + juce::String (sessions[(size_t) row].snapshots.size())
         + juce::String (u8" スナップショット)");
}

VenueTab::VenueTab (UiContext& context)
    : ctx (context)
{
    listTitle.setText (strings::venueSection, juce::dontSendNotification);
    styleLabel (listTitle, 13.0f, false);
    addAndMakeVisible (listTitle);

    searchTitle.setText (strings::venueSearchLabel, juce::dontSendNotification);
    styleLabel (searchTitle);
    addAndMakeVisible (searchTitle);

    styleTextEditor (searchEditor);
    searchEditor.onTextChange = [this] { refreshVenueList(); };
    addAndMakeVisible (searchEditor);

    venueList.setColour (juce::ListBox::backgroundColourId, theme::get (theme::ColourId::panelBackground));
    venueList.setRowHeight (22);
    addAndMakeVisible (venueList);

    styleButton (newVenueButton);
    newVenueButton.setButtonText (strings::venueNewButton);
    newVenueButton.onClick = [this]
    {
        eeq::core::Venue venue;
        venue.name = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H:%M");
        venue.date = juce::Time::getCurrentTime();
        venue.temperatureC = ctx.state.airTemperatureC.load();
        auto& venues = ctx.project.venues();
        venues.push_back (venue);
        const auto newIndex = (int) venues.size() - 1;
        ctx.project.setCurrentVenueIndex (newIndex);
        selectedVenueIndex = newIndex;
        ctx.state.snapshotVersion.fetch_add (1);
        refreshVenueList();
        loadSelectedVenueFields();
        micPointList.updateContent();
        sessionList.updateContent();
    };
    addAndMakeVisible (newVenueButton);

    // ---- 会場のフィールド ----
    auto makeField = [this] (juce::Label& label, juce::TextEditor& editor, const juce::String& title, bool multiline = false)
    {
        label.setText (title, juce::dontSendNotification);
        styleLabel (label);
        addAndMakeVisible (label);

        styleTextEditor (editor);

        if (multiline)
            editor.setMultiLine (true, true);

        editor.onTextChange = [this] { saveFieldsToVenue(); };
        addAndMakeVisible (editor);
    };

    makeField (nameLabel, nameEditor, strings::venueNameLabel);
    makeField (tempLabel2, tempEditor, strings::venueTempLabel);
    makeField (humidityLabel, humidityEditor, strings::venueHumidityLabel);
    makeField (crossoverLabel, crossoverEditor, juce::String (u8"サブのクロスオーバー周波数 (Hz。0=未入力)"));
    makeField (equipmentLabel, equipmentEditor, strings::venueEquipmentLabel);
    makeField (notesLabel, notesEditor, strings::venueNotesLabel, true);

    tempEditor.setInputRestrictions (8, "0123456789.-");
    humidityEditor.setInputRestrictions (6, "0123456789.");
    crossoverEditor.setInputRestrictions (8, "0123456789.");

    // ---- 部屋の大きさ（部屋レポートの 3D 図・平面ヒートマップ。issue #99） ----
    roomSizeTitle.setText (juce::String (u8"部屋の大きさ (m。レポートの 3D 図に使う)"), juce::dontSendNotification);
    styleLabel (roomSizeTitle, 12.0f, false);
    addAndMakeVisible (roomSizeTitle);

    auto makeDim = [this] (juce::Label& label, juce::TextEditor& editor, const juce::String& title)
    {
        label.setText (title, juce::dontSendNotification);
        styleLabel (label);
        addAndMakeVisible (label);
        styleTextEditor (editor);
        editor.setInputRestrictions (6, "0123456789.");
        editor.setTextToShowWhenEmpty ("0", theme::get (theme::ColourId::textDim));
        editor.onTextChange = [this] { saveFieldsToVenue(); };
        addAndMakeVisible (editor);
    };
    makeDim (roomWidthLabel, roomWidthEditor, juce::String (u8"幅"));
    makeDim (roomDepthLabel, roomDepthEditor, juce::String (u8"奥行"));
    makeDim (roomHeightLabel, roomHeightEditor, juce::String (u8"高さ"));

    // ---- マイクポイント ----
    micPointsTitle.setText (strings::venueMicPoints, juce::dontSendNotification);
    styleLabel (micPointsTitle, 12.5f, false);
    addAndMakeVisible (micPointsTitle);

    micPointList.setColour (juce::ListBox::backgroundColourId, theme::get (theme::ColourId::panelBackground));
    micPointList.setRowHeight (20);
    addAndMakeVisible (micPointList);

    styleTextEditor (micPointNameEditor);
    styleTextEditor (micPointDescEditor);
    micPointNameEditor.setTextToShowWhenEmpty (strings::venueMicPointName, theme::get (theme::ColourId::textDim));
    micPointDescEditor.setTextToShowWhenEmpty (strings::venueMicPointDesc, theme::get (theme::ColourId::textDim));
    addAndMakeVisible (micPointNameEditor);
    addAndMakeVisible (micPointDescEditor);

    // 座標（m）。選んだマイクポイントの位置を入れると、部屋レポートの 3D 図と平面ヒートマップに出る
    micPointPosLabel.setText (juce::String (u8"位置 x / y / z (m)"), juce::dontSendNotification);
    styleLabel (micPointPosLabel, 11.0f);
    addAndMakeVisible (micPointPosLabel);

    auto makeCoord = [this] (juce::TextEditor& editor, const juce::String& emptyText)
    {
        styleTextEditor (editor);
        editor.setInputRestrictions (6, "0123456789.-");
        editor.setTextToShowWhenEmpty (emptyText, theme::get (theme::ColourId::textDim));
        editor.onTextChange = [this] { saveMicPointFields(); };
        addAndMakeVisible (editor);
    };
    makeCoord (micPointXEditor, "x");
    makeCoord (micPointYEditor, "y");
    makeCoord (micPointZEditor, "z");

    styleButton (micPointAddButton);
    micPointAddButton.setButtonText (strings::addButton);
    micPointAddButton.onClick = [this]
    {
        const auto name = micPointNameEditor.getText().trim();

        if (name.isEmpty())
            return;

        eeq::core::MicPoint point;
        point.name = name;
        point.description = micPointDescEditor.getText().trim();
        ctx.project.currentVenue().micPoints.push_back (point);
        micPointNameEditor.clear();
        micPointDescEditor.clear();
        micPointList.updateContent();
    };
    addAndMakeVisible (micPointAddButton);

    styleButton (micPointRemoveButton);
    micPointRemoveButton.setButtonText (strings::removeButton);
    micPointRemoveButton.onClick = [this]
    {
        auto& points = ctx.project.currentVenue().micPoints;
        const auto selected = micPointList.getSelectedRow();

        if (selected >= 0 && selected < (int) points.size())
        {
            confirmThen (this, strings::venueMicPoints, strings::confirmDeleteMicPoint + "\n" + points[(size_t) selected].name,
                         strings::okButton, strings::cancelButton, [this, selected]
                         {
                             auto& current = ctx.project.currentVenue().micPoints;

                             if (selected < (int) current.size())
                             {
                                 current.erase (current.begin() + selected);
                                 micPointList.updateContent();
                             }
                         });
        }
    };
    addAndMakeVisible (micPointRemoveButton);

    // ---- セッション ----
    sessionsTitle.setText (strings::venueSessions, juce::dontSendNotification);
    styleLabel (sessionsTitle, 12.5f, false);
    addAndMakeVisible (sessionsTitle);

    sessionList.setColour (juce::ListBox::backgroundColourId, theme::get (theme::ColourId::panelBackground));
    sessionList.setRowHeight (20);
    addAndMakeVisible (sessionList);

    // 「＋ 新規セッション」ボタン（ProjectStore連動準備）
    styleButton (newSessionButton);
    newSessionButton.setButtonText (juce::String (u8"＋ 新規セッション"));
    newSessionButton.onClick = [this]
    {
        auto& venue = ctx.project.currentVenue();
        eeq::core::Session session;
        session.name = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H:%M");
        session.startedAt = juce::Time::getCurrentTime();
        venue.sessions.push_back (session);
        ctx.state.snapshotVersion.fetch_add (1);
        sessionList.updateContent();
        // 新規セッションを選択
        sessionList.selectRow ((int) venue.sessions.size() - 1, true);
    };
    addAndMakeVisible (newSessionButton);

    // ---- プロジェクト入出力 ----
    styleButton (saveProjectButton);
    saveProjectButton.setButtonText (strings::venueSaveProject);
    saveProjectButton.onClick = [this] { saveProject(); };
    addAndMakeVisible (saveProjectButton);

    styleButton (loadProjectButton);
    loadProjectButton.setButtonText (strings::venueLoadProject);
    loadProjectButton.onClick = [this] { loadProject(); };
    addAndMakeVisible (loadProjectButton);

    // 統一されたレポート作成ダイアログ（T016: PDF/PNG/HTML 選択可能・ブラウザ自動起動なし）
    styleButton (reportButton);
    reportButton.setButtonText (u8"レポート作成 (PDF/PNG)…");
    reportButton.onClick = [this]
    {
        if (onReportDialogRequested)
            onReportDialogRequested();
    };
    addAndMakeVisible (reportButton);

    // 旧 HTML レポートボタンは同じダイアログを開く（ラベル統一・ブラウザ自動起動なし）
    styleButton (reportHtmlButton);
    reportHtmlButton.setButtonText (u8"レポート作成 (PDF/PNG)…");
    reportHtmlButton.onClick = [this]
    {
        if (onReportDialogRequested)
            onReportDialogRequested();
    };
    addAndMakeVisible (reportHtmlButton);

    // Issue #148: プロジェクトクリア確認
    styleButton (clearProjectButton);
    clearProjectButton.setButtonText (strings::clearProjectButton);
    clearProjectButton.onClick = [this]
    {
        juce::Component::SafePointer<VenueTab> safeThis { this };
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon,
            strings::venueSection, strings::confirmClearProject,
            strings::okButton, strings::cancelButton, this,
            juce::ModalCallbackFunction::create ([safeThis] (int result) mutable
            {
                if (safeThis == nullptr || result == 0)
                    return;

                safeThis->ctx.project = eeq::core::ProjectStore();
                safeThis->ctx.state.snapshotVersion.fetch_add (1);
                safeThis->ctx.state.eqVersion.fetch_add (1);
                safeThis->refreshVenueList();
                safeThis->loadSelectedVenueFields();
            }));
    };
    addAndMakeVisible (clearProjectButton);

    statusLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    addAndMakeVisible (statusLabel);

    micPointModel = std::make_unique<MicPointListModel> (*this);
    sessionModel = std::make_unique<SessionListModel> (*this);
    micPointList.setModel (micPointModel.get());
    sessionList.setModel (sessionModel.get());

    refreshVenueList();
    loadSelectedVenueFields();
}

void VenueTab::timerTick()
{
    // プロジェクトの復元/読込などでスナップショットのバージョンが進んだら一覧を張り直す
    const auto version = (int) ctx.state.snapshotVersion.load();

    if (version != seenSnapshotVersion)
    {
        seenSnapshotVersion = version;
        refreshVenueList();
        loadSelectedVenueFields();
    }
}

void VenueTab::refreshVenueList()
{
    const auto query = searchEditor.getText();
    const auto matches = ctx.project.findVenues (query);

    venueIndices.clear();

    for (const auto index : matches)
        venueIndices.push_back (index);

    selectedVenueIndex = ctx.project.getCurrentVenueIndex();
    venueList.updateContent();

    int selectedRow = -1;

    for (int row = 0; row < (int) venueIndices.size(); ++row)
    {
        if (venueIndices[(size_t) row] == selectedVenueIndex)
        {
            selectedRow = row;
            break;
        }
    }

    if (selectedRow >= 0)
        venueList.selectRow (selectedRow, true);
    else
        venueList.deselectAllRows();

    micPointList.updateContent();
    sessionList.updateContent();
}

void VenueTab::loadSelectedVenueFields()
{
    const auto& venue = ctx.project.currentVenue();
    nameEditor.setText (venue.name, juce::dontSendNotification);
    tempEditor.setText (juce::String (venue.temperatureC, 1), juce::dontSendNotification);
    // 会場を選んだら、その会場の気温を測定の換算（遅延⇄距離・温度ずれ）にも使う（issue #136）
    ctx.state.airTemperatureC.store (venue.temperatureC);
    humidityEditor.setText (juce::String (juce::roundToInt (venue.humidityPercent)), juce::dontSendNotification);
    crossoverEditor.setText (venue.subCrossoverHz > 0.0 ? juce::String (juce::roundToInt (venue.subCrossoverHz)) : "0",
                             juce::dontSendNotification);
    equipmentEditor.setText (venue.equipment, juce::dontSendNotification);
    notesEditor.setText (venue.notes, juce::dontSendNotification);
    roomWidthEditor.setText (venue.roomWidthM > 0.0 ? juce::String (venue.roomWidthM, 2) : juce::String(), juce::dontSendNotification);
    roomDepthEditor.setText (venue.roomDepthM > 0.0 ? juce::String (venue.roomDepthM, 2) : juce::String(), juce::dontSendNotification);
    roomHeightEditor.setText (venue.roomHeightM > 0.0 ? juce::String (venue.roomHeightM, 2) : juce::String(), juce::dontSendNotification);

    // 会場を切り替えたらマイクポイントの座標欄は空にする（別の会場の点を書き換えない）
    editingMicPointRow = -1;
    loadMicPointFields (-1);
}

void VenueTab::saveFieldsToVenue()
{
    auto& venue = ctx.project.currentVenue();

    if (nameEditor.getText().trim().isNotEmpty())
        venue.name = nameEditor.getText().trim();

    const auto tempText = tempEditor.getText().trim();
    const auto temp = tempText.getDoubleValue();

    // 空欄や入力途中（"-" など）は 0 ℃ として扱わない（issue #136）
    if (tempText.containsAnyOf ("0123456789") && temp > -20.0 && temp < 60.0)
    {
        venue.temperatureC = temp;
        ctx.state.airTemperatureC.store (temp); // 気温は測定の換算にも使う（仕様 3.3.2）
    }

    venue.humidityPercent = humidityEditor.getText().getDoubleValue();
    venue.subCrossoverHz = crossoverEditor.getText().getDoubleValue(); // 0 = 未入力
    venue.equipment = equipmentEditor.getText();
    venue.notes = notesEditor.getText();
    venue.roomWidthM = roomWidthEditor.getText().getDoubleValue();
    venue.roomDepthM = roomDepthEditor.getText().getDoubleValue();
    venue.roomHeightM = roomHeightEditor.getText().getDoubleValue();

    // 会場の測定日は初回だけ入れる（P-2）。編集や書き出しのたびに現在時刻で上書きすると、
    // 過去の会場の測定日が消えてしまう
    if (venue.date.toMilliseconds() <= 0)
        venue.date = juce::Time::getCurrentTime();
}

void VenueTab::micPointRowSelected (int row)
{
    loadMicPointFields (row);
}

void VenueTab::loadMicPointFields (int row)
{
    loadingMicPointFields = true;
    editingMicPointRow = row;

    auto& points = ctx.project.currentVenue().micPoints;
    const bool valid = row >= 0 && row < (int) points.size();

    if (valid)
    {
        const auto& p = points[(size_t) row];
        micPointXEditor.setText (p.positionSet ? juce::String (p.x, 2) : juce::String(), juce::dontSendNotification);
        micPointYEditor.setText (p.positionSet ? juce::String (p.y, 2) : juce::String(), juce::dontSendNotification);
        micPointZEditor.setText (p.positionSet ? juce::String (p.z, 2) : juce::String(), juce::dontSendNotification);
    }
    else
    {
        micPointXEditor.clear();
        micPointYEditor.clear();
        micPointZEditor.clear();
    }

    micPointXEditor.setEnabled (valid);
    micPointYEditor.setEnabled (valid);
    micPointZEditor.setEnabled (valid);
    loadingMicPointFields = false;
}

void VenueTab::saveMicPointFields()
{
    if (loadingMicPointFields)
        return;

    auto& points = ctx.project.currentVenue().micPoints;

    if (editingMicPointRow < 0 || editingMicPointRow >= (int) points.size())
        return;

    auto& p = points[(size_t) editingMicPointRow];
    const auto x = micPointXEditor.getText().trim();
    const auto y = micPointYEditor.getText().trim();
    const auto z = micPointZEditor.getText().trim();

    p.positionSet = x.isNotEmpty() && y.isNotEmpty() && z.isNotEmpty();

    if (p.positionSet)
    {
        p.x = x.getDoubleValue();
        p.y = y.getDoubleValue();
        p.z = z.getDoubleValue();
    }
}

void VenueTab::saveProject()
{
    saveFieldsToVenue();

    auto chooser = std::make_shared<juce::FileChooser> ("project.eea",
                                                        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                        "*.eea");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis = juce::Component::SafePointer<VenueTab> (this), chooser] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();

            if (file == juce::File() || safeThis == nullptr)
                return;

            const auto error = safeThis->ctx.project.saveToFile (file);
            safeThis->statusLabel.setText (error.isEmpty() ? strings::venueSaveOk : strings::venueSaveFailed + ": " + error,
                                           juce::dontSendNotification);
            eeq::log::write (error.isEmpty() ? "project saved: " + file.getFullPathName()
                                             : "project save FAILED: " + error);
        });
}

void VenueTab::loadProject()
{
    // 読み込むと現在のプロジェクトは置き換わる（未保存分は自動保存にしか残らない）ので確認する（issue #148）
    confirmThen (this, strings::fileChooserOpen, strings::confirmLoadProject, strings::okButton, strings::cancelButton,
                 [this] { loadProjectConfirmed(); });
}

void VenueTab::loadProjectConfirmed()
{
    auto chooser = std::make_shared<juce::FileChooser> (strings::fileChooserOpen,
                                                        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                        "*.eea");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis = juce::Component::SafePointer<VenueTab> (this), chooser] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();

            if (file == juce::File() || safeThis == nullptr)
                return;

            const auto error = safeThis->ctx.project.loadFromFile (file);
            safeThis->statusLabel.setText (error.isEmpty() ? strings::venueLoadOk : strings::venueLoadFailed + ": " + error,
                                           juce::dontSendNotification);
            // ループバック校正（システム補正）は読み込んだプロジェクトからは適用しない（issue #121）。
            // 補正はこの機材で測ったもの（アプリ設定）を使い続ける。別の会場ファイルの補正を
            // 黙って上書き・残留させない
            safeThis->ctx.state.snapshotVersion.fetch_add (1);
            safeThis->refreshVenueList();
            safeThis->loadSelectedVenueFields();
        });
}

void VenueTab::exportReportPng()
{
    // 会場情報・カーブ・遅延値・補正EQ案を1枚にまとめたPNGレポート（仕様 6.2 / 6.4、書き出しは任意）
    saveFieldsToVenue();
    const auto& venue = ctx.project.currentVenue();

    const int width = 900, height = 640;
    juce::Image image (juce::Image::ARGB, width, height, true);
    juce::Graphics g (image);

    g.fillAll (juce::Colours::white);
    g.setColour (juce::Colours::black);

    int y = 30;
    g.setFont (juce::Font (juce::FontOptions (22.0f, juce::Font::bold)));
    g.drawText (venue.name, 30, y, width - 60, 30, juce::Justification::centredLeft);
    y += 34;

    g.setFont (juce::Font (juce::FontOptions (13.0f)));
    g.drawText (venue.date.toString (true, true, false, true), 30, y, width - 60, 18, juce::Justification::centredLeft);
    y += 24;
    g.drawText (juce::String (u8"気温: ") + juce::String (venue.temperatureC, 1)
                    + juce::String (u8"℃  湿度: ") + juce::String (juce::roundToInt (venue.humidityPercent)) + "%",
                30, y, width - 60, 18, juce::Justification::centredLeft);
    y += 24;

    juce::String systemsText;

    for (const auto& system : venue.systems)
        systemsText += (systemsText.isEmpty() ? "" : ", ") + system.name + " (ch" + juce::String (system.outputChannel + 1) + ")";

    g.drawText (juce::String (u8"スピーカー構成: ") + (systemsText.isEmpty() ? u8"未登録" : systemsText),
                30, y, width - 60, 18, juce::Justification::centredLeft);
    y += 24;
    g.drawText (juce::String (u8"サブのクロスオーバー: ")
                    + (venue.subCrossoverHz > 0.0 ? juce::String (juce::roundToInt (venue.subCrossoverHz)) + " Hz" : juce::String (u8"未入力")),
                30, y, width - 60, 18, juce::Justification::centredLeft);
    y += 26;

    if (venue.notes.isNotEmpty())
    {
        g.drawText (juce::String (u8"メモ: "), 30, y, width - 60, 16, juce::Justification::centredLeft);
        y += 18;
        g.drawMultiLineText (venue.notes, 40, y + 12, width - 80);
        y += 60;
    }

    // 補正EQ案（仕様 6.4）
    g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
    g.drawText (juce::String (u8"補正EQ案"), 30, y, width - 60, 20, juce::Justification::centredLeft);
    y += 24;
    g.setFont (juce::Font (juce::FontOptions (12.0f)));

    int index = 1;

    for (const auto& band : ctx.state.proposedBands)
    {
        g.drawText (juce::String (index) + ": " + juce::String (band.frequency, 1) + " Hz  "
                        + (band.gainDb > 0 ? "+" : "") + juce::String (band.gainDb, 2) + " dB  Q "
                        + juce::String (band.q, 2),
                    40, y, width - 80, 16, juce::Justification::centredLeft);
        y += 18;
        ++index;
    }

    if (ctx.state.proposedBands.empty())
        g.drawText (juce::String (u8"（帯域なし）"), 40, y, width - 80, 16, juce::Justification::centredLeft);

    auto chooser = std::make_shared<juce::FileChooser> ("report.png",
                                                        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                        "*.png");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [chooser, image] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();

            if (file == juce::File())
                return;

            const auto error = eeq::core::exporters::writePng (image, file);

            if (error.isNotEmpty())
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                        strings::snapshotExportTitle, error, strings::okButton,
                                                        nullptr, nullptr);
        });
}

void VenueTab::exportRoomReport()
{
    // 旧実装: HTML 書き出し＋ブラウザ自動起動。
    // T016: この関数は onReportDialogRequested コールバック経由で新しい ReportDialog を開くように置換されたため、
    // 互換性のために残すが、ブラウザ自動起動 (launchInDefaultBrowser) は行わない。
    // 将来的にはこの関数自体を削除し、ReportExporter::exportReport (HTML) を直接呼ぶ形に統一する。
    saveFieldsToVenue();
    const auto& venue = ctx.project.currentVenue();
    const auto data = eeq::core::report::collect (venue, eeq::buildinfo::version, eeq::buildinfo::commit);
    const auto dir = eeq::core::report::reportDirectory (eeq::core::report::defaultReportBase(),
                                                         venue.name, juce::Time::getCurrentTime());
    const auto error = eeq::core::report::writeReport (data, dir);

    if (error.isNotEmpty())
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                juce::String (u8"レポートを書き出せませんでした"), error,
                                                strings::okButton, nullptr, nullptr);
        return;
    }

    const auto html = dir.getChildFile ("summary.html");
    statusLabel.setText (juce::String (u8"レポート: ") + dir.getFullPathName(), juce::dontSendNotification);
    eeq::log::write ("room report written: " + dir.getFullPathName());

    // ブラウザ自動起動は行わない（T016: 仕様 §6.2 ブラウザ非依存）
    // html.revealToUser(); // 必要ならフォルダ表示のみ行う
}

int VenueTab::getNumRows()
{
    return venueIndices.size();
}

void VenueTab::paintListBoxItem (int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected)
{
    const auto& venues = ctx.project.venues();

    if (rowNumber < 0 || rowNumber >= venueIndices.size())
        return;

    const auto& venue = venues[(size_t) venueIndices[(size_t) rowNumber]];

    g.fillAll (rowIsSelected ? theme::get (theme::ColourId::control)
                             : theme::get (theme::ColourId::panelBackground));
    g.setColour (theme::get (theme::ColourId::text));
    g.setFont (juce::Font (juce::FontOptions (12.5f)));
    g.drawText (venue.name, 6, 0, width - 12, height, juce::Justification::centredLeft);
}

void VenueTab::listBoxItemClicked (int rowNumber, const juce::MouseEvent&)
{
    if (rowNumber < 0 || rowNumber >= venueIndices.size())
        return;

    selectedVenueIndex = venueIndices[(size_t) rowNumber];
    ctx.project.setCurrentVenueIndex (selectedVenueIndex);

    // 会場が変わるとスナップショット一覧（vector）も入れ替わる。
    // 他タブが保持する生ポインタを張り替えさせるためバージョンを進める
    ctx.state.snapshotVersion.fetch_add (1);

    loadSelectedVenueFields();
    micPointList.updateContent();
    sessionList.updateContent();
}

void VenueTab::paint (juce::Graphics& g)
{
    g.fillAll (theme::get (theme::ColourId::windowBackground));
}

void VenueTab::resized()
{
    auto bounds = getLocalBounds().reduced (8);

    // 左: 会場一覧
    auto left = bounds.removeFromLeft (bounds.getWidth() * 2 / 7);
    listTitle.setBounds (left.removeFromTop (18));
    auto searchRow = left.removeFromTop (26);
    searchTitle.setBounds (searchRow.removeFromLeft (46));
    searchEditor.setBounds (searchRow);
    left.removeFromTop (4);
    venueList.setBounds (left.removeFromTop (200));
    left.removeFromTop (4);
    newVenueButton.setBounds (left.removeFromTop (26).removeFromLeft (110));

    // 中: 会場のフィールド
    auto middle = bounds.removeFromLeft (bounds.getWidth() / 2);
    auto field = [&middle] (juce::Label& label, juce::TextEditor& editor, int height)
    {
        label.setBounds (middle.removeFromTop (16));
        middle.removeFromTop (2);
        editor.setBounds (middle.removeFromTop (height));
        middle.removeFromTop (4);
    };

    field (nameLabel, nameEditor, 24);

    auto tripleRow = middle.removeFromTop (24);
    tempLabel2.setBounds (tripleRow.removeFromLeft (80));
    tempEditor.setBounds (tripleRow.removeFromLeft (60));
    tripleRow.removeFromLeft (8);
    humidityLabel.setBounds (tripleRow.removeFromLeft (70));
    humidityEditor.setBounds (tripleRow.removeFromLeft (50));

    // クロスオーバーは独立したフィールドにする（同じ行に詰めると中カラム幅に
    // 収まらず、入力欄の幅が 0 になって入力できなくなる）
    middle.removeFromTop (4);
    field (crossoverLabel, crossoverEditor, 24);

    // 部屋の大きさ（幅・奥行・高さ）
    roomSizeTitle.setBounds (middle.removeFromTop (16));
    middle.removeFromTop (2);
    auto roomRow = middle.removeFromTop (24);
    roomWidthLabel.setBounds (roomRow.removeFromLeft (26));
    roomWidthEditor.setBounds (roomRow.removeFromLeft (56));
    roomRow.removeFromLeft (8);
    roomDepthLabel.setBounds (roomRow.removeFromLeft (34));
    roomDepthEditor.setBounds (roomRow.removeFromLeft (56));
    roomRow.removeFromLeft (8);
    roomHeightLabel.setBounds (roomRow.removeFromLeft (34));
    roomHeightEditor.setBounds (roomRow.removeFromLeft (56));
    middle.removeFromTop (4);

    field (equipmentLabel, equipmentEditor, 24);
    field (notesLabel, notesEditor, std::max (40, middle.getHeight() - 10));

    // 右: マイクポイント / セッション / 保存
    auto right = bounds;
    micPointsTitle.setBounds (right.removeFromTop (18));
    micPointList.setBounds (right.removeFromTop (110));
    right.removeFromTop (4);
    auto micRow = right.removeFromTop (24);
    micPointNameEditor.setBounds (micRow.removeFromLeft (juce::jmax (70, micRow.getWidth() / 4)));
    micRow.removeFromLeft (4);
    micPointDescEditor.setBounds (micRow.removeFromLeft (juce::jmax (80, micRow.getWidth() / 3)));
    micRow.removeFromLeft (4);

    // ボタンは右端から固定幅で確保し、最小幅でも潰れないようにする（issue #28）
    micPointRemoveButton.setBounds (micRow.removeFromRight (60));
    micRow.removeFromRight (4);
    micPointAddButton.setBounds (micRow.removeFromRight (60));

    // 座標（x / y / z）。選んだマイクポイントの位置
    right.removeFromTop (4);
    micPointPosLabel.setBounds (right.removeFromTop (14));
    auto coordRow = right.removeFromTop (24);
    const auto coordWidth = juce::jmax (40, (coordRow.getWidth() - 8) / 3);
    micPointXEditor.setBounds (coordRow.removeFromLeft (coordWidth));
    coordRow.removeFromLeft (4);
    micPointYEditor.setBounds (coordRow.removeFromLeft (coordWidth));
    coordRow.removeFromLeft (4);
    micPointZEditor.setBounds (coordRow.removeFromLeft (coordWidth));

    right.removeFromTop (8);
    sessionsTitle.setBounds (right.removeFromTop (18));
    sessionList.setBounds (right.removeFromTop (110));

    right.removeFromTop (4);
    // 新規セッションボタンを独立行に配置
    newSessionButton.setBounds (right.removeFromTop (26).removeFromLeft (180));
    right.removeFromTop (4);

    // saveRow を2行に分割して折り返し対応（1100pxで「プロジェクトをクリア」が消えないようにする）
    auto saveRow1 = right.removeFromTop (28);
    saveProjectButton.setBounds (saveRow1.removeFromLeft (juce::jmin (170, saveRow1.getWidth())));
    saveRow1.removeFromLeft (6);
    loadProjectButton.setBounds (saveRow1.removeFromLeft (juce::jmin (150, saveRow1.getWidth())));
    saveRow1.removeFromLeft (6);
    clearProjectButton.setBounds (saveRow1.removeFromLeft (juce::jmin (130, saveRow1.getWidth())));

    right.removeFromTop (4);
    // レポートボタンは独立行にする（同じ行だと右カラム幅に収まらず潰れる）
    reportButton.setBounds (right.removeFromTop (26).removeFromLeft (juce::jmin (180, right.getWidth())));
    right.removeFromTop (4);
    reportHtmlButton.setBounds (right.removeFromTop (26).removeFromLeft (juce::jmin (180, right.getWidth())));
    statusLabel.setBounds (right.removeFromTop (18));
}

} // namespace eeq::ui
