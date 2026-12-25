#include "MainComponent.h"

#include <BuildInfo.h>

#include <cmath>

#if JUCE_MAC || JUCE_LINUX || JUCE_BSD
#include <sys/stat.h>
#endif

#include "Core/Log.h"
#include "Core/FilePermissions.h"
#include "Core/DelayService.h"
#include "Core/RoomReport.h"
#include "Core/ReportExporter.h"
#include "Core/SnapshotService.h"
#include "DSP/ImpulseResponseBuilder.h"
#include "DSP/SystemAlignment.h"
#include "Core/MicPermission.h"
#include "UI/AoipDialog.h"
#include "UI/Strings.h"
#include "UI/Theme.h"

// MainComponent はグローバル名前空間なので短い別名を用意する
namespace theme = eeq::ui::theme;
namespace strings = eeq::strings;

MainComponent::MainComponent()
    : engine (appPropertiesStorage.properties.getUserSettings()),
      statusStrip (context),
      bottomBar (engine),
      applySummary (context),
      setupPage (context),
      applyPage (context),
      transferTab (context),
      delayTab (context),
      rtaSplTab (context),
      eqTab (context),
      limitTab (context),
      utilitiesTab (context),
      venueTab (context),
      reverbTab (context, sweepSession),
      logTab (context),
      liveOverlay (engine),
      multiSplMonitor(),
      splWebViewer(),
      multiMeasurementManager(),
      timerMacroRunner(),
      timerMacroDef(),
      lastMacroTickSec (0.0)
{
    context.sweep = &sweepSession;
    // スイープ IR の直接音ピークをそのまま遅延として自動適用へ結線する（W5-3 / #163）
    sweepSession.onSweepDelayDetected = [this] (double peakSamples)
    {
        delayTab.applySweepDetectedDelay (peakSamples);
    };
    eeq::log::write ("--- Easy EQ Assistant started --- v" + juce::String (eeq::buildinfo::version) + " commit " + eeq::buildinfo::commit
                     + " built " + eeq::buildinfo::builtAt);
    setOpaque (true);

    // アプリ全体の LookAndFeel（ダイアログ・メニューもテーマに追従させる: issue #132）
    applyLookAndFeelColours();
    juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    // macOS メニューバー（H-2）: 「表示」メニューで完全な生位相を切り替える
    uiState.showUncorrectedRawPhase.store (appPropertiesStorage.properties.getUserSettings()
                                               ->getBoolValue ("showUncorrectedRawPhase", false));
#if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (this);
#endif

    setupPage.onError = [this] (const juce::String& message) { showError (message); };
    setupPage.onResetDataRequested = [this] { resetDisplayedSessionData(); };
    statusStrip.onLiveModeRequested = [this]
    {
        liveOverlay.beginLiveMode();
        liveOverlay.toFront (true);
        liveOverlay.setBounds (getLocalBounds());
    };
    sideNav.onThemeToggle = [this]
    {
        theme::toggle();
        applyThemeToComponents();

        // テーマ選択を保存する（issue #9: 再起動後もライト/ダークを維持）
        auto* settings = appPropertiesStorage.properties.getUserSettings();
        settings->setValue ("themeMode", (int) theme::mode());
        settings->saveIfNeeded();
    };
    sideNav.onShortcutHelp = [this] { showShortcutHelp(); };
    sideNav.onPageSelected = [this] (int page) { showPage (page); };

    // 作業の流れ（番号付き）と道具
    sideNav.setItems ({
        { pageSetup, strings::navSetup, strings::navSetupSub, 1 },
        { pageMeasure, strings::navMeasure, strings::navMeasureSub, 2 },
        { pageDelay, strings::navDelay, strings::navDelaySub, 3 },
        { pageEq, strings::navEq, strings::navEqSub, 4 },
        { pageApply, strings::navApply, strings::navApplySub, 5 },
        { pageRta, strings::navRta, {}, 0 },
        { pageReverb, strings::navReverb, {}, 0 },
        { pageLog, strings::navLog, {}, 0 },
        { pageLimit, strings::navLimit, {}, 0 },
        { pageTools, strings::navTools, {}, 0 },
        { pageVenue, strings::navVenue, {}, 0 },
    });

    statusStrip.onNavigate = [this] (eeq::ui::StatusStrip::Target target)
    {
        using T = eeq::ui::StatusStrip::Target;
        switch (target)
        {
            case T::setup:   showPage (pageSetup); break;
            case T::measure: showPage (pageMeasure); break;
            case T::delay:   showPage (pageDelay); break;
            case T::apply:   showPage (pageApply); break;
            case T::venue:   showPage (pageVenue); break;
            case T::rta:     showPage (pageRta); break;
            case T::none:
            default:         break;
        }
    };

    // StatusStrip 系統切替コールバック（T012: §2.1 系統セレクタ表示・選択）
    statusStrip.onSystemSwitchRequested = [this]
    {
        // 会場タブに移動して系統管理 UI を表示（現状の仕様）
        showPage (pageVenue);
    };
    statusStrip.onSystemSelected = [this] (const juce::String& newSystemName)
    {
        if (newSystemName.isNotEmpty() && newSystemName != uiState.currentSystemName)
        {
            uiState.currentSystemName = newSystemName;

            // "全体（合成）" が選ばれたときは、現在の会場全系統の outputChannel を OR したマスクを適用
            if (newSystemName == strings::systemsAll)
            {
                std::uint64_t mask = 0;
                auto& venue = project.currentVenue();
                for (const auto& system : venue.systems)
                {
                    if (system.outputChannel >= 0 && system.outputChannel < 64)
                        mask |= (std::uint64_t) 1 << system.outputChannel;
                }
                // 系統が空または全範囲外なら既存マスクを維持（0 のときは outputChannel 由来のマスクへ）
                if (mask == 0)
                    mask = engine.getOutputRoutingMask();
                engine.setOutputRoutingMask (mask);
            }
            else
            {
                // 既存の単一系統切替ロジック
                auto& venue = project.currentVenue();
                for (const auto& system : venue.systems)
                {
                    if (system.name == newSystemName && system.outputChannel >= 0 && system.outputChannel < 64)
                    {
                        engine.setOutputRoutingMask ((std::uint64_t) 1 << system.outputChannel);
                        break;
                    }
                }
            }
        }
    };

    setupPage.onNavigate = [this] (eeq::ui::SetupPage::Destination destination)
    {
        using D = eeq::ui::SetupPage::Destination;
        switch (destination)
        {
            case D::loopback:       showPage (pageDelay); break;
            case D::gainAssist:     showPage (pageRta); break;
            case D::splCalibration: showPage (pageRta); break;
            case D::measure:
            default:                showPage (pageMeasure); break;
        }
    };

    applySummary.onOpenSheet = [this] { showPage (pageApply); };

    // ApplySheetPage: 「この系統を測る」→ 測定ページへ遷移（P3-4）
    applyPage.onGoToMeasure = [this] { showPage (pageMeasure); };

    // SetupPage: ループバック校正開始 → DelayIrTab へ遷移して校正測定を始める
    setupPage.onStartLoopbackCalibration = [this] { delayTab.measureLoopback(); };

    // ApplySheetPage レポート作成要求: 新しい ReportDialog を開く
    applyPage.onReportRequested = [this]
    {
        eeq::ui::report_v2::ReportDialog::show (context, buildLiveSplSummary());
    };

    measurementPanel.setSettings (appPropertiesStorage.properties.getUserSettings());
    transferTab.setSettings (appPropertiesStorage.properties.getUserSettings());
    liveOverlay.setSettings (appPropertiesStorage.properties.getUserSettings());
    measurementPanel.onSettingsChanged = [this] { applyMeasurementSettings(); };
    measurementPanel.onResetAllDataRequested = [this] { resetDisplayedSessionData(); };

    bottomBar.onSnapshotRequested = [this] { transferTab.showSaveSnapshotDialog(); };
    bottomBar.onDelayMeasureRequested = [this] { delayTab.runDelayMeasurement (true); };
    bottomBar.onCalibrationRequested = [this] { showPage (pageSetup); };

    liveOverlay.onHideRequested = [this] { liveOverlay.endLiveMode(); };

    // VenueTab のレポート作成ボタン → 新しい ReportDialog を開く（T016）
    venueTab.onReportDialogRequested = [this]
    {
        eeq::ui::report_v2::ReportDialog::show (context, buildLiveSplSummary());
    };

    addAndMakeVisible (statusStrip);
    addAndMakeVisible (sideNav);
    addAndMakeVisible (bottomBar);
    addAndMakeVisible (measurementPanel);
    addAndMakeVisible (applySummary);

    for (auto* page : { (juce::Component*) &setupPage, (juce::Component*) &transferTab, (juce::Component*) &delayTab,
                        (juce::Component*) &eqTab, (juce::Component*) &applyPage, (juce::Component*) &rtaSplTab,
                        (juce::Component*) &limitTab, (juce::Component*) &utilitiesTab, (juce::Component*) &venueTab,
                        (juce::Component*) &reverbTab, (juce::Component*) &logTab })
        addChildComponent (page);

    addChildComponent (liveOverlay);

    // 前回開いていた画面から始める（初回は「準備」）
    showPage (appPropertiesStorage.properties.getUserSettings()->getIntValue ("currentPage", pageSetup));

    // キーボードショートカット（仕様 5.2 / 6.3）:
    // Space=測定、N=発振器、D=遅延検出、S=スナップ、R=リセット、Esc=緊急停止
    setWantsKeyboardFocus (true);

    // ツールチップ（issue #149）。TooltipWindow がないと setTooltip は表示されない
    tooltipWindow.setMillisecondsBeforeTipAppears (600);

    setSize (1280, 820);
    applyMeasurementSettings();

    // 前回のプロジェクトがあれば復元する（仕様 6.4）
    {
        const auto projectFile = eeq::core::ProjectStore::defaultProjectFile();

        if (projectFile.existsAsFile())
        {
            const auto error = project.loadFromFile (projectFile);
            eeq::log::write (error.isEmpty() ? "project restored: " + projectFile.getFullPathName()
                                             : "project restore FAILED: " + error);

            // ループバック校正（システム補正）はプロジェクトからは復元しない（issue #121）。
            // 補正はオーディオインターフェースの特性なので、正本はアプリ設定（下）に一本化する。
            // プロジェクトから戻すと、クリアした補正が再起動で復活していた

            // タブ類に一覧の張り直しを促す（スナップショット等の生ポインタも入れ替わる）
            uiState.snapshotVersion.fetch_add (1);
            uiState.eqVersion.fetch_add (1);

            // 起動時のプロジェクト読込後に EQTab を同期（T044: ターゲット曲線同期）
            eqTab.syncFromVenue();
            lastSyncedVenueIndex = project.getCurrentVenueIndex();
        }
    }

    // VenueTab のプロジェクト読込通知 → EQTab 同期（T044: 会場切替時のターゲット曲線同期）
    venueTab.onProjectLoaded = [this]
    {
        lastSyncedVenueIndex = project.getCurrentVenueIndex();
        eqTab.syncFromVenue();
    };

    // ---- Wave 2B-2 / 2C 結線 ----

    // Engine に MultiChannelSplMonitor と MultiMeasurementManager を登録
    engine.setMultiChannelSplMonitor (&multiSplMonitor);
    engine.setMultiMeasurementManager (&multiMeasurementManager);

    // timerMacroDef の復元（PropertiesFile のキー "timerMacroDefinitionJson"）
    {
        auto* settings = appPropertiesStorage.properties.getUserSettings();
        const auto savedJson = settings->getValue ("timerMacroDefinitionJson");
        if (savedJson.isNotEmpty())
        {
            timerMacroDef = eeq::core::MacroDefinition::fromVar (juce::JSON::parse (savedJson));
        }
        // 安全のため起動時は必ず globalAllowExcitation = false にリセット
        timerMacroDef.globalAllowExcitation = false;
    }

    // TopBar (SetupPage.getDevicePanel()) のコールバック結線
    setupPage.getDevicePanel().onOutputRoutingRequested = [this]
    {
        eeq::ui::OutputRoutingDialogContent::show (this, engine, appPropertiesStorage.properties.getUserSettings());
    };
    setupPage.getDevicePanel().onMultiMeasureMacroRequested = [this]
    {
        eeq::ui::MultiMeasureMacroDialogContent::show (this, engine, multiMeasurementManager, timerMacroRunner, timerMacroDef,
                                                       [this] { return makeMacroCallbacks(); },
                                                       appPropertiesStorage.properties.getUserSettings());
    };
    setupPage.getDevicePanel().onAoipRequested = [this]
    {
        eeq::ui::AoipDialogContent::show (this, engine, appPropertiesStorage.properties.getUserSettings());
    };

    // RtaSplTab のコールバック結線
    rtaSplTab.onMultiSplRequested = [this]
    {
        eeq::ui::MultiSplWebDialogContent::show (this, engine, multiSplMonitor, splWebViewer, appPropertiesStorage.properties.getUserSettings());
    };
    rtaSplTab.getMultiSplStatusText = [this] -> juce::String
    {
        juce::String text;
        if (splWebViewer.isRunning())
        {
            text << juce::String (u8"WebViewer: ポート ") << splWebViewer.getPort();
        }
        else
        {
            text << juce::String (u8"WebViewer: 停止中");
        }
        // multiSplMonitor.snapshotAll() の警報チャンネル数
        const auto statuses = multiSplMonitor.snapshotAll();
        int alarmCount = 0;
        for (const auto& s : statuses)
        {
            for (bool a : s.alarmActive)
                if (a) ++alarmCount;
        }
        if (alarmCount > 0)
        {
            if (text.isNotEmpty()) text << juce::String (u8" | ");
            text << juce::String (u8"警報: ") << alarmCount << juce::String (u8"ch");
        }
        return text;
    };

    // ループバック補正（システム補正）を復元する（issue #21）。
    // fftSize/サンプルレートが現在と違う場合は matches() が適用を止めるので安全
    {
        const auto* settings = appPropertiesStorage.properties.getUserSettings();
        const auto saved = settings->getValue ("loopbackCorrection");

        if (saved.isNotEmpty())
        {
            if (context.correction.fromVar (juce::JSON::parse (saved)))
            {
                eeq::log::write (juce::String ("loopback correction restored (measured on device: ")
                                     + settings->getValue ("loopbackDevice") + ")");
                delayTab.refreshLoopbackStatus();
            }
            else
            {
                // 復元できなかったことを利用者に知らせる（issue #89: 気づかないまま補正なしで測っていた）
                eeq::log::write ("loopback correction restore FAILED (saved data was invalid)");
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                    strings::loopbackSection, strings::loopbackRestoreFailed, strings::okButton, this, nullptr);
            }
        }
    }

    // マイク補正ファイル（ロードマップ B-5）。マイク固有の値なので SPL 校正と違って起動後も保つ
    eeq::ui::SetupPage::restoreMicCalibration (context);

    // マイク許可（TCC）。**デバイスを開く前に**許可を確定させる:
    // CoreAudioの入力オープンと許可要求が重なると、この環境ではTCCが
    // ダイアログを出さずに自動拒否する（probe.app では正常にダイアログが出ることを確認済み）
    const auto micStatus = eeq::mic::getStatus();
    lastMicStatus = micStatus;
    eeq::log::write (juce::String ("mic permission: ")
                     + (micStatus == eeq::mic::Status::granted ? "granted"
                        : micStatus == eeq::mic::Status::denied ? "DENIED"
                        : "undetermined"));

    if (micStatus == eeq::mic::Status::undetermined)
    {
        juce::Component::SafePointer<MainComponent> safeThis { this };

        eeq::mic::request ([safeThis] (bool granted)
        {
            if (safeThis == nullptr)
                return;

            eeq::log::write (granted ? "mic permission: granted" : "mic permission: DENIED by user");
            safeThis->lastMicStatus = granted ? eeq::mic::Status::granted : eeq::mic::Status::denied;
            safeThis->engine.openInitialDevice();
            safeThis->applySplCalibrationForCurrentInputDevice();
        });
    }
    else
    {
        if (micStatus == eeq::mic::Status::denied)
        {
            eeq::log::write ("mic permission denied: input stays silent until enabled in System Settings");

            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                eeq::strings::micDeniedTitle, eeq::strings::micDeniedMessage, eeq::strings::okButton, this, nullptr);
        }

        engine.openInitialDevice();
        applySplCalibrationForCurrentInputDevice();
    }

    // 初回起動ウィザード（仕様 5.5）: 機材選択→ループバック校正→ゲイン調整→測定の順に案内
    if (! appPropertiesStorage.properties.getUserSettings()->getBoolValue ("wizardShown", false))
    {
        wizardShown = true;
        appPropertiesStorage.properties.getUserSettings()->setValue ("wizardShown", true);
        appPropertiesStorage.properties.getUserSettings()->saveIfNeeded();

        const auto guide = juce::String (strings::wizardTitle) + "\n\n"
                         + strings::wizardStep1 + "\n"
                         + strings::wizardStep2 + "\n"
                         + strings::wizardStep3 + "\n"
                         + strings::wizardStep4 + "\n\n"
                         + strings::shortcutHint + " / " + strings::emergencyStopHint + "\n"
                         + strings::wizardFootnote;

        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
            strings::wizardTitle, guide, strings::wizardClose, this, nullptr);
    }

    startTimerHz (30); // 解析は別スレッド、UI操作と表示更新は30Hzで維持

    // 自動操作サーバ（127.0.0.1 のみ）。同じ Mac 上のスクリプト・エージェントから
    // デバイス選択・測定・遅延・SPL・レポートを操作するための入口。
    // 設定 automationServer=false で無効にできる。トークンはログに 1 度書く
    {
        auto* settings = appPropertiesStorage.properties.getUserSettings();

        if (settings->getBoolValue ("automationServer", true))
        {
            auto token = juce::SystemStats::getEnvironmentVariable ("EEA_AUTOMATION_TOKEN", {});
            auto tokenFile = settings->getFile().getParentDirectory().getChildFile ("automation.token");

            // トークンの決定順: 環境変数 → 0600 のトークンファイル → 旧設定（後方互換）→ 新規生成
            if (token.isEmpty() && tokenFile.existsAsFile())
                token = tokenFile.loadFileAsString().trim();

            if (token.isEmpty())
                token = settings->getValue ("automationToken"); // 後方互換移行

            if (token.isEmpty())
                token = juce::Uuid().toDashedString();

            // EasyEQAssistant.xml への平文トークン保存を廃止する（C-3 / P0-1）
            settings->removeValue ("automationToken");
            settings->saveIfNeeded();

            // 読み取り専用トークン（任意）。指定時は読み取り系コマンドだけを許可する
            const auto readOnlyToken = juce::SystemStats::getEnvironmentVariable ("EEA_AUTOMATION_RO_TOKEN", {});

            if (readOnlyToken.isNotEmpty())
                automationServer.setReadOnlyToken (readOnlyToken);

            const auto requestedPort = settings->getIntValue ("automationPort", 47823);

            // トークンをログへ平文で出さない（S-3 / issue #155）。アプリ設定ディレクトリに
            // automation.token を所有者限定権限で作り、ログにはファイルパスだけを残す（#179）
            tokenFile.getParentDirectory().createDirectory();
            tokenFile.replaceWithText (token);
            juce::String permError;
            if (! eeq::core::restrictFileToOwner (tokenFile, &permError))
                eeq::log::write ("automation server: WARNING failed to restrict token file permissions: " + permError);

            const auto actualPort = automationServer.start (
                requestedPort,
                [this] (const juce::String& command, const juce::var& request)
                {
                    return handleAutomationCommand (command, request);
                },
                token);

            if (actualPort > 0)
                eeq::log::write ("automation server: 127.0.0.1:" + juce::String (actualPort)
                                 + " token-file " + tokenFile.getFullPathName());
            else
                eeq::log::write ("automation server: FAILED to listen on port " + juce::String (requestedPort));
        }
    }

    lastAutoSave = juce::Time::getCurrentTime();
}

juce::var MainComponent::handleAutomationCommand (const juce::String& command, const juce::var& request)
{
    auto* args = request.getDynamicObject();

    auto makeError = [] (const juce::String& message)
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("error", message);
        return juce::var (object);
    };
    auto has = [args] (const char* key) { return args != nullptr && args->hasProperty (key); };
    auto getString = [args] (const char* key) { return args != nullptr ? args->getProperty (key).toString() : juce::String(); };
    auto getDouble = [args] (const char* key, double fallback = 0.0)
    {
        return args != nullptr && args->hasProperty (key) ? (double) args->getProperty (key) : fallback;
    };

    // 本番モード中は、事故につながる操作を自動化 API から拒否する（S-3 / issue #155）。
    // 読み取り系（state / spl / frame など）は従来どおり利用できる
    if (liveOverlay.isVisible())
    {
        if (command == "channel" || command == "setDevices")
            return makeError (juce::String (u8"本番モード中は出力・デバイスの変更はできません"));

        if ((command == "noise" || command == "sweep") && getString ("action").toLowerCase() == "start")
            return makeError (juce::String (u8"本番モード中は励起信号を開始できません"));
    }

    auto& measurement = engine.getMeasurement();

    if (command == "ping")
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("app", "EasyEQAssistant");
        o->setProperty ("version", eeq::buildinfo::version);
        o->setProperty ("commit", eeq::buildinfo::commit);
        return juce::var (o);
    }

    if (command == "help")
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("commands", juce::String (
            "ping, help, state, devices, setDevices{input,output,sampleRate,bufferSize}, "
            "measurement{action:start|stop}, frame{curve?,points?}, spl, noise{action:start|stop,levelDb?}, "
            "delay{samples|ms}, channel{output?,ref?,meas?,routingMask?}, temperature{c}, "
            "log{lines?}, report{format?,preset?}, ui{page}, snapshots, snapshotSave{name?,micPoint?,systemName?}, snapshotDelete{index}, "
            "delayDetect{phat?,apply?}, rta, venue{...get/set,micPointName?}, systemAdd{name,outputChannel?}, "
            "sweep{action:start|stop|status,seconds?}, mtw{enabled?}, align{a,b,crossoverHz?}"));
        return juce::var (o);
    }

    if (command == "state")
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("version", eeq::buildinfo::version);
        o->setProperty ("commit", eeq::buildinfo::commit);
        o->setProperty ("inputDevice", engine.getSelectedInputDeviceName());
        o->setProperty ("outputDevice", engine.getSelectedOutputDeviceName());
        o->setProperty ("sampleRate", engine.getCurrentSampleRate());
        o->setProperty ("bufferSize", engine.getCurrentBufferSize());
        o->setProperty ("status", engine.getStatusText());
        o->setProperty ("measuring", measurement.isMeasuring());
        o->setProperty ("averages", measurement.getAverages());
        o->setProperty ("averageCapacity", measurement.getAverageCapacity());
        o->setProperty ("fftSize", measurement.getFftSize());
        o->setProperty ("refDelaySamples", measurement.getReferenceDelaySamples());
        o->setProperty ("estimatedDriftPpm", (double) measurement.getEstimatedDriftPpm());
        o->setProperty ("compensatedDriftPpm", (double) measurement.getCompensatedDriftPpm());
        o->setProperty ("driftRealignments", measurement.getDriftRealignments());
        o->setProperty ("noiseAudible", engine.isExcitationAudible());
        o->setProperty ("noiseLevelDb", (double) engine.getNoiseLevelDb());
        o->setProperty ("outputChannel", engine.getOutputChannel());
        o->setProperty ("refChannel", engine.getRefChannel());
        o->setProperty ("measChannel", engine.getMeasChannel());
        o->setProperty ("routingMask", (juce::int64) engine.getOutputRoutingMask());
        o->setProperty ("venue", project.currentVenue().name);
        o->setProperty ("systems", (int) project.currentVenue().systems.size());
        o->setProperty ("snapshots", (int) project.snapshots().size());
        o->setProperty ("page", currentPage);
        o->setProperty ("outputCeilingDb", (double) engine.getOutputCeilingDb());
        o->setProperty ("showUncorrectedRawPhase", uiState.showUncorrectedRawPhase.load());

        eeq::dsp::RtaSplAnalyzer::SplSnapshot spl;

        if (engine.getSplAnalyzer().tryCopySpl (spl))
        {
            auto* so = new juce::DynamicObject();
            so->setProperty ("currentDb", spl.currentDb);
            so->setProperty ("leq1minDb", spl.leq1minDb);
            so->setProperty ("leq15minDb", spl.leq15minDb);
            so->setProperty ("leqSessionDb", spl.leqSessionDb);
            so->setProperty ("peakDb", spl.peakDb);
            so->setProperty ("hasSignal", spl.hasSignal);
            o->setProperty ("spl", juce::var (so));
        }

        return juce::var (o);
    }

    if (command == "devices")
    {
        auto* o = new juce::DynamicObject();

        auto toStringArrayVar = [] (const juce::StringArray& values)
        {
            juce::Array<juce::var> list;
            for (const auto& v : values)
                list.add (v);
            return juce::var (list);
        };

        o->setProperty ("inputs", toStringArrayVar (engine.getAvailableDeviceNames (true)));
        o->setProperty ("outputs", toStringArrayVar (engine.getAvailableDeviceNames (false)));
        o->setProperty ("currentInput", engine.getSelectedInputDeviceName());
        o->setProperty ("currentOutput", engine.getSelectedOutputDeviceName());
        o->setProperty ("sampleRate", engine.getCurrentSampleRate());
        o->setProperty ("bufferSize", engine.getCurrentBufferSize());

        juce::Array<juce::var> rates;
        for (const auto r : engine.getAvailableSampleRates())
            rates.add (r);
        o->setProperty ("sampleRates", juce::var (rates));

        juce::Array<juce::var> buffers;
        for (const auto b : engine.getAvailableBufferSizes())
            buffers.add (b);
        o->setProperty ("bufferSizes", juce::var (buffers));

        juce::Array<int> inputIndices, outputIndices;
        juce::StringArray inputNames, outputNames;
        engine.getOpenedInputChannels (inputIndices, inputNames);
        engine.getOpenedOutputChannels (outputIndices, outputNames);
        o->setProperty ("openedInputChannels", toStringArrayVar (inputNames));
        o->setProperty ("openedOutputChannels", toStringArrayVar (outputNames));

        return juce::var (o);
    }

    if (command == "setDevices")
    {
        juce::String error;

        if (has ("input"))
            error = engine.selectInputDevice (getString ("input"));

        if (error.isEmpty() && has ("output"))
            error = engine.selectOutputDevice (getString ("output"));

        if (error.isEmpty() && (has ("sampleRate") || has ("bufferSize")))
            error = engine.applyRateAndBuffer (has ("sampleRate") ? getDouble ("sampleRate") : engine.getCurrentSampleRate(),
                                               has ("bufferSize") ? (int) getDouble ("bufferSize") : engine.getCurrentBufferSize());

        if (error.isNotEmpty())
            return makeError (error);

        eeq::log::write ("automation: setDevices input=" + engine.getSelectedInputDeviceName()
                         + " output=" + engine.getSelectedOutputDeviceName());

        auto* o = new juce::DynamicObject();
        o->setProperty ("inputDevice", engine.getSelectedInputDeviceName());
        o->setProperty ("outputDevice", engine.getSelectedOutputDeviceName());
        o->setProperty ("sampleRate", engine.getCurrentSampleRate());
        o->setProperty ("bufferSize", engine.getCurrentBufferSize());
        return juce::var (o);
    }

    if (command == "measurement")
    {
        const auto action = getString ("action").toLowerCase();

        if (action == "start")
        {
            measurement.startMeasurement();
            eeq::log::write ("automation: measurement start");
        }
        else if (action == "stop")
        {
            measurement.stopMeasurement();
            eeq::log::write ("automation: measurement stop");
        }
        else
        {
            return makeError (juce::String (u8"action は start か stop です"));
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("measuring", measurement.isMeasuring());
        return juce::var (o);
    }

    if (command == "frame")
    {
        auto buildFrameVar = [&] (const eeq::dsp::SpectrumFrame& frame, const juce::String& kindName)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("kind", kindName);
            o->setProperty ("fftSize", frame.fftSize);
            o->setProperty ("sampleRate", frame.sampleRate);
            o->setProperty ("averages", frame.averages);
            o->setProperty ("refDelaySamples", frame.refDelaySamples);
            o->setProperty ("hasReliableCoherence", frame.hasReliableCoherence());

            double coherenceSum = 0.0;
            int coherenceCount = 0;

            if (frame.hasReliableCoherence() && ! frame.coherence.empty() && frame.fftSize > 0)
            {
                const auto binHz = frame.sampleRate / (double) frame.fftSize;

                for (int k = (int) std::ceil (100.0 / binHz); k <= (int) std::floor (10000.0 / binHz) && k < (int) frame.coherence.size(); ++k)
                {
                    coherenceSum += frame.coherence[(size_t) k];
                    ++coherenceCount;
                }
            }

            o->setProperty ("coherenceMean", coherenceCount > 0 ? coherenceSum / coherenceCount : -1.0);

            const auto levels = eeq::core::report::octaveBandLevels (frame);
            juce::Array<juce::var> bandLevels;
            for (const auto level : levels)
            {
                if (std::isfinite (level))
                    bandLevels.add (level);
                else
                    bandLevels.add (juce::var());
            }
            o->setProperty ("octaveLevelsDb", juce::var (bandLevels));

            // 帯域ごとのコヒーレンス平均（低域だけ悪い = モード/時間、全帯域薄く悪い = S/N、の切り分け用）
            juce::Array<juce::var> octaveCoherence;
            const auto cohBinHz = frame.sampleRate / (double) frame.fftSize;

            for (int b = 0; b < eeq::core::report::numOctaveBands; ++b)
            {
                const auto lo = eeq::core::report::octaveBandsHz[b] / std::sqrt (2.0);
                const auto hi = eeq::core::report::octaveBandsHz[b] * std::sqrt (2.0);
                double sum = 0.0;
                int count = 0;

                if (frame.hasReliableCoherence() && ! frame.coherence.empty())
                    for (int k = std::max (1, (int) std::ceil (lo / cohBinHz));
                         k <= (int) std::floor (hi / cohBinHz) && k < (int) frame.coherence.size(); ++k)
                    {
                        sum += frame.coherence[(size_t) k];
                        ++count;
                    }

                if (count > 0)
                    octaveCoherence.add (sum / count);
                else
                    octaveCoherence.add (juce::var());
            }

            o->setProperty ("octaveCoherence", juce::var (octaveCoherence));

            if (has ("curve") && (bool) args->getProperty ("curve") && ! frame.magnitudeDb.empty())
            {
                const auto points = juce::jlimit (32, 4096, (int) getDouble ("points", 512));
                const auto bins = (int) frame.magnitudeDb.size();
                const auto step = juce::jmax (1, bins / points);
                const auto binHz = frame.sampleRate / (double) frame.fftSize;

                juce::Array<juce::var> freqs, magnitude, phase, coherence;
                for (int k = 1; k < bins; k += step)
                {
                    freqs.add (k * binHz);
                    magnitude.add (frame.magnitudeDb[(size_t) k]);
                    phase.add ((size_t) k < frame.phaseDeg.size() ? frame.phaseDeg[(size_t) k] : 0.0f);
                    coherence.add ((size_t) k < frame.coherence.size() ? frame.coherence[(size_t) k] : 0.0f);
                }

                o->setProperty ("freqHz", juce::var (freqs));
                o->setProperty ("magnitudeDb", juce::var (magnitude));
                o->setProperty ("phaseDeg", juce::var (phase));
                o->setProperty ("coherence", juce::var (coherence));
            }

            return juce::var (o);
        };

        const auto kind = getString ("kind").toLowerCase();
        if (kind == "mtw")
        {
            auto mtw = measurement.getLatestMtwFrame();
            if (mtw == nullptr)
                return makeError (juce::String (u8"まだ測定結果がありません（measurement start のあと、音を出して待ってください）"));
            return buildFrameVar (*mtw, "mtw");
        }
        if (kind == "both")
        {
            auto single = measurement.getLatestFrame();
            if (single == nullptr)
                return makeError (juce::String (u8"まだ測定結果がありません（measurement start のあと、音を出して待ってください）"));
            auto* o = new juce::DynamicObject();
            o->setProperty ("single", buildFrameVar (*single, "single"));
            if (auto mtw = measurement.getLatestMtwFrame(); mtw != nullptr)
                o->setProperty ("mtw", buildFrameVar (*mtw, "mtw"));
            return juce::var (o);
        }

        auto frame = measurement.getLatestFrame();
        if (frame == nullptr)
            return makeError (juce::String (u8"まだ測定結果がありません（measurement start のあと、音を出して待ってください）"));
        return buildFrameVar (*frame, "single");
    }

    if (command == "spl")
    {
        eeq::dsp::RtaSplAnalyzer::SplSnapshot spl;

        if (! engine.getSplAnalyzer().tryCopySpl (spl))
            return makeError (juce::String (u8"SPL を取得できませんでした（解析中）"));

        auto* o = new juce::DynamicObject();
        o->setProperty ("currentDb", spl.currentDb);
        o->setProperty ("leq1minDb", spl.leq1minDb);
        o->setProperty ("leq15minDb", spl.leq15minDb);
        o->setProperty ("leqSessionDb", spl.leqSessionDb);
        o->setProperty ("peakDb", spl.peakDb);
        o->setProperty ("sessionSeconds", spl.sessionSeconds);
        o->setProperty ("hasSignal", spl.hasSignal);
        o->setProperty ("weighting", (int) engine.getSplAnalyzer().getWeighting());
        o->setProperty ("calibrationOffsetDb", engine.getSplAnalyzer().getCalibrationOffsetDb());
        return juce::var (o);
    }

    if (command == "noise")
    {
        // action を先に検証する（不正 action でレベルだけ変わらないようにする。S-3）
        const auto action = getString ("action").toLowerCase();

        if (action != "start" && action != "stop")
            return makeError (juce::String (u8"action は start か stop です"));

        if (has ("levelDb"))
        {
            const auto requested = getDouble ("levelDb");

            if (! std::isfinite (requested))
                return makeError (juce::String (u8"levelDb が不正です"));

            // −20 dBFS 超は自動操作からは許可しない（-20 を超える大音量は UI での確認を要する）
            if (requested > (double) eeq::audio::AudioEngine::outputLevelLimitDb)
                return makeError (juce::String (
                    u8"−20 dBFS 超は安全のためアプリ UI からの確認が必要です"));

            engine.setNoiseLevelDb ((float) juce::jlimit (-60.0, (double) eeq::audio::AudioEngine::outputLevelLimitDb,
                                                          requested));
        }

        if (action == "start")
        {
            // levelDb を省略した場合も、現在の出力レベルが安全上限を超えていたら開始しない（P0-1 / C-3）
            const auto currentLevel = (double) engine.getNoiseLevelDb();

            if (currentLevel > (double) eeq::audio::AudioEngine::outputLevelLimitDb
                || currentLevel > (double) eeq::audio::AudioEngine::maxSafeNoiseLevelDbForCeiling (engine.getOutputCeilingDb()))
                return makeError (juce::String (
                    u8"現在の出力レベルが安全上限を超えています。levelDb を下げてから開始してください"));

            // 励起ソースが校正信号やスイープのままになっていることがあるので、
            // ピンクノイズを明示してから鳴らす（UI のノイズボタンと同じ）
            engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::pinkNoise);
            engine.startExcitation();
            eeq::log::write ("automation: noise start (pink)");
        }
        else
        {
            engine.stopExcitation();
            eeq::log::write ("automation: noise stop");
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("audible", engine.isExcitationAudible());
        o->setProperty ("levelDb", (double) engine.getNoiseLevelDb());
        return juce::var (o);
    }

    if (command == "delay")
    {
        int samples = -1;

        if (has ("samples"))
            samples = (int) getDouble ("samples");
        else if (has ("ms"))
            samples = (int) std::lround (getDouble ("ms") * engine.getCurrentSampleRate() / 1000.0);
        else
            return makeError (juce::String (u8"samples か ms を指定してください"));

        samples = juce::jlimit (0, eeq::dsp::MeasurementEngine::maxReferenceDelaySamples, samples);

        eeq::core::DelayService::DelayTargets targets;
        targets.appliedDelaySamples = &uiState.appliedDelaySamples;
        targets.measurement = &measurement;
        eeq::core::DelayService::applyDelaySamples ((double) samples, targets);

        auto* o = new juce::DynamicObject();
        o->setProperty ("samples", samples);
        o->setProperty ("ms", samples * 1000.0 / juce::jmax (1.0, engine.getCurrentSampleRate()));
        return juce::var (o);
    }

    if (command == "channel")
    {
        if (has ("routingMask"))
        {
            const auto maskValue = getDouble ("routingMask");

            if (! std::isfinite (maskValue) || maskValue < 0.0)
                return makeError (juce::String (u8"routingMask は 0 以上の整数で指定してください"));

            engine.setOutputRoutingMask ((juce::uint64) (juce::int64) maskValue);
        }

        if (has ("output"))
        {
            const auto out = getDouble ("output");

            if (! std::isfinite (out) || out < -1.0 || out >= 64.0)
                return makeError (juce::String (u8"output は 0〜63（または -1）で指定してください"));

            engine.setOutputChannel ((int) out);
        }

        // Ref と Meas に同じ物理チャンネルを指定させない（0 dB で平らな誤測定になる。S-3）
        if (has ("ref") || has ("meas"))
        {
            const auto newRef = has ("ref") ? (int) getDouble ("ref") : engine.getRefChannel();
            const auto newMeas = has ("meas") ? (int) getDouble ("meas") : engine.getMeasChannel();

            if (newRef >= 0 && newRef == newMeas)
                return makeError (juce::String (u8"ref と meas に同じ物理チャンネルは指定できません"));

            if (has ("ref"))
                engine.setRefChannel (newRef);
            if (has ("meas"))
                engine.setMeasChannel (newMeas);
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("outputChannel", engine.getOutputChannel());
        o->setProperty ("refChannel", engine.getRefChannel());
        o->setProperty ("measChannel", engine.getMeasChannel());
        o->setProperty ("routingMask", (juce::int64) engine.getOutputRoutingMask());
        return juce::var (o);
    }

    if (command == "temperature")
    {
        const auto celsius = getDouble ("c", 20.0);
        uiState.airTemperatureC.store (celsius);
        project.currentVenue().temperatureC = celsius;

        auto* o = new juce::DynamicObject();
        o->setProperty ("c", celsius);
        return juce::var (o);
    }

    if (command == "log")
    {
        const auto lines = juce::jlimit (1, 5000, (int) getDouble ("lines", 80));
        const auto file = eeq::log::currentLogFile();

        if (! file.existsAsFile())
            return makeError (juce::String (u8"ログファイルがありません: ") + file.getFullPathName());

        auto all = juce::StringArray::fromLines (file.loadFileAsString());
        const auto start = juce::jmax (0, all.size() - lines);

        auto* o = new juce::DynamicObject();
        o->setProperty ("path", file.getFullPathName());
        o->setProperty ("lines", all.joinIntoString ("\n", start, lines));
        return juce::var (o);
    }

    if (command == "report")
    {
        const auto& venue = project.currentVenue();

        // format 引数: "pdf" | "png" | "html" （既定 "pdf"）
        const auto formatStr = getString ("format").toLowerCase();
        eeq::core::report_v2::ReportFormat format = eeq::core::report_v2::ReportFormat::pdf;
        if (formatStr == "png")
            format = eeq::core::report_v2::ReportFormat::png;
        else if (formatStr == "html")
            format = eeq::core::report_v2::ReportFormat::html;

        // preset 引数: "pa_sheet" | "alignment_detail" | "room_acoustics" | "live_spl" （既定 "pa_sheet"）
        const auto presetStr = getString ("preset");
        auto config = eeq::core::report_v2::ReportConfig::makePreset (presetStr.isEmpty() ? u8"pa_sheet" : presetStr);
        config.format = format;

        // MeasurementEnvInfo を構築（ReportDialog::buildEnvInfo と同等）
        eeq::core::report_v2::MeasurementEnvInfo env;
        auto latestFrame = context.latestDisplayFrame();
        if (latestFrame != nullptr)
            env.systemCorrectionActive = context.correction.matches (*latestFrame, context.currentReferenceMode());
        else
            env.systemCorrectionActive = false;

        env.micCalibrationLoaded = uiState.micCalibration != nullptr;
        env.micCalibrationName = uiState.micCalibration ? uiState.micCalibration->name : u8"";
        env.splCalibrated = engine.getSplAnalyzer().getCalibrationOffsetDb() != 0.0;
        env.splCalibrationOffsetDb = engine.getSplAnalyzer().getCalibrationOffsetDb();
        env.appVersion = eeq::buildinfo::version;
        env.commitHash = eeq::buildinfo::commit;

        // 出力先ディレクトリとファイル名を決定
        const auto dir = eeq::core::report::reportDirectory (eeq::core::report::defaultReportBase(),
                                                             venue.name, juce::Time::getCurrentTime());
        dir.createDirectory();
        const auto destFile = dir.getChildFile (eeq::core::report_v2::suggestedFileName (venue, config));

        // エクスポート実行
        const auto res = eeq::core::report_v2::exportReport (venue, config, env, destFile, buildLiveSplSummary());

        if (! res.ok)
            return makeError (res.errorMessage);

        eeq::log::write ("automation: report written to " + dir.getFullPathName());

        auto* o = new juce::DynamicObject();
        juce::Array<juce::var> filesArray;
        for (const auto& f : res.writtenFiles)
            filesArray.add (f.getFullPathName());
        o->setProperty ("files", filesArray);
        o->setProperty ("directory", dir.getFullPathName());
        o->setProperty ("format", formatStr.isEmpty() ? u8"pdf" : formatStr);
        o->setProperty ("preset", config.presetId);
        if (! res.writtenFiles.isEmpty())
            o->setProperty ("path", res.writtenFiles[0].getFullPathName());
        return juce::var (o);
    }

    if (command == "snapshots")
    {
        juce::Array<juce::var> list;

        for (const auto& snapshot : project.snapshots())
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", snapshot.name);
            o->setProperty ("system", snapshot.systemName);
            o->setProperty ("micPoint", snapshot.micPoint);
            o->setProperty ("averages", snapshot.frame.averages);
            o->setProperty ("fftSize", snapshot.frame.fftSize);
            o->setProperty ("refDelaySamples", snapshot.frame.refDelaySamples);
            o->setProperty ("measuredAt", snapshot.timestamp.formatted ("%Y-%m-%d %H:%M:%S"));
            list.add (juce::var (o));
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("snapshots", list);
        return juce::var (o);
    }

    if (command == "align")
    {
        // 別々に測った 2 系統（A が基準、B が合わせる側）の合成を予測して、
        // 位相・レベル・極性を合わせる値を求める（issue #72 の系統合わせ）
        auto findLatest = [this] (const juce::String& name) -> const eeq::core::Snapshot*
        {
            const eeq::core::Snapshot* best = nullptr;

            for (const auto& snapshot : project.snapshots())
                if (snapshot.name == name)
                    if (best == nullptr || snapshot.timestamp >= best->timestamp)
                        best = &snapshot;

            return best;
        };

        const auto nameA = getString ("a");
        const auto nameB = getString ("b");
        const auto* snapshotA = findLatest (nameA);
        const auto* snapshotB = findLatest (nameB);

        if (nameA.isEmpty() || nameB.isEmpty())
            return makeError (juce::String (u8"a と b にスナップショット名を指定してください（snapshots で一覧）"));

        if (snapshotA == nullptr)
            return makeError (juce::String (u8"スナップショットが見つかりません: ") + nameA);

        if (snapshotB == nullptr)
            return makeError (juce::String (u8"スナップショットが見つかりません: ") + nameB);

        if (snapshotA == snapshotB || snapshotA->micPoint != snapshotB->micPoint)
            return makeError (juce::String (u8"同じ測定点の異なる単体測定を指定してください"));

        if (! snapshotA->frame.hasReliableCoherence() || ! snapshotB->frame.hasReliableCoherence())
            return makeError (juce::String (u8"位相合わせにはコヒーレンスを評価できる平均測定が必要です"));

        auto pair = eeq::dsp::align::makePair (snapshotA->frame, snapshotB->frame);

        if (pair.freq.empty())
            return makeError (juce::String (u8"スナップショットの周波数データが足りません"));

        // クロスオーバー: 指定がなければ会場の入力、それもなければ振幅の交点から推定
        auto crossover = has ("crossoverHz") ? getDouble ("crossoverHz") : project.currentVenue().subCrossoverHz;

        if (crossover <= 0.0)
            crossover = eeq::dsp::align::estimateCrossover (pair);

        if (crossover <= 0.0)
            return makeError (juce::String (u8"クロスオーバーを決められませんでした。crossoverHz を指定してください"));

        // IR はすでに測定用 Ref 遅延を戻した実時間のピーク。
        const auto irA = eeq::dsp::buildImpulseResponse (snapshotA->frame);
        const auto irB = eeq::dsp::buildImpulseResponse (snapshotB->frame);
        if (irA.peakValue == 0.0 || irB.peakValue == 0.0)
            return makeError (juce::String (u8"IR のピークを検出できませんでした"));

        const auto arrivalDiffMs = irB.peakTimeMs() - irA.peakTimeMs();
        const auto rangeMs = has ("rangeMs") ? getDouble ("rangeMs")
                                             : juce::jmax (20.0, 1000.0 / crossover * 0.75);
        if (rangeMs <= 0.0 || rangeMs > 1000.0)
            return makeError (juce::String (u8"rangeMs は 0 より大きく 1000 以下で指定してください"));

        const auto align = eeq::dsp::align::alignByPhase (pair, crossover, -arrivalDiffMs, rangeMs, 1.0, 0.5,
                                                          getDouble ("trimADb"), getDouble ("trimBDb"));

        if (! align.valid || align.lowCoherence)
            return makeError (juce::String (u8"位相を合わせられませんでした（コヒーレンスが足りない可能性）"));

        const auto level = eeq::dsp::align::levelDifference (pair, crossover * 0.5, crossover * 2.0, 0.5);

        eeq::dsp::align::SumParams params;
        params.relDelayMs = align.relDelayMs;
        params.invertB = align.invertB;
        params.trimADb = getDouble ("trimADb");
        params.trimBDb = getDouble ("trimBDb");
        const auto quality = eeq::dsp::align::evaluateSum (pair, params, crossover, 1.0, 0.5);

        // 遅延の割り当て（A に今入っている値を保ちながら B−A を作る）
        const auto baseAMs = getDouble ("baseDelayMs");
        const auto assignment = eeq::dsp::align::assignDelays (baseAMs, align.relDelayMs);

        auto* o = new juce::DynamicObject();
        o->setProperty ("a", snapshotA->name);
        o->setProperty ("b", snapshotB->name);
        o->setProperty ("crossoverHz", crossover);
        o->setProperty ("arrivalDiffMs", arrivalDiffMs);
        o->setProperty ("usableBins", align.usableBins);
        o->setProperty ("bandBins", align.totalBins);
        o->setProperty ("relDelayMs", align.relDelayMs);
        o->setProperty ("invertB", align.invertB);
        o->setProperty ("efficiency", align.efficiency);
        o->setProperty ("candidates", align.candidates);
        o->setProperty ("lowCoherence", align.lowCoherence);

        if (level.valid)
        {
            o->setProperty ("levelADb", level.levelADb);
            o->setProperty ("levelBDb", level.levelBDb);
            o->setProperty ("levelDifferenceDb", level.differenceDb);
            o->setProperty ("recommendedTrimBDb", level.recommendedTrimBDb);
        }

        if (quality.valid)
        {
            auto* q = new juce::DynamicObject();
            q->setProperty ("trimADb", params.trimADb);
            q->setProperty ("trimBDb", params.trimBDb);
            q->setProperty ("sumAtCrossoverDb", quality.sumAtCrossoverDb);
            q->setProperty ("idealAtCrossoverDb", quality.idealAtCrossoverDb);
            q->setProperty ("worstDipDb", quality.worstDipDb);
            q->setProperty ("worstDipHz", quality.worstDipHz);
            q->setProperty ("efficiency", quality.efficiency);
            o->setProperty ("quality", juce::var (q));
        }

        auto* delays = new juce::DynamicObject();
        delays->setProperty ("delayAMs", assignment.delayAMs);
        delays->setProperty ("delayBMs", assignment.delayBMs);
        delays->setProperty ("changesA", assignment.changesA);
        o->setProperty ("delays", juce::var (delays));

        eeq::log::write ("automation: align a=" + snapshotA->name + " b=" + snapshotB->name
                         + " crossover=" + juce::String (crossover, 1) + " relDelay=" + juce::String (align.relDelayMs, 2)
                         + " ms invert=" + (align.invertB ? "yes" : "no"));
        return juce::var (o);
    }

    if (command == "delayDetect")
    {
        // D キーと同じ処理を遠隔から。apply: true なら検出値をそのまま適用する
        const bool phat = has ("phat") ? (bool) args->getProperty ("phat") : true;
        const auto estimate = measurement.estimateCurrentDelay (phat);

        if (! estimate.valid)
            return makeError (juce::String (u8"遅延を検出できませんでした（励起が鳴っているか、Ref/Meas の割り当てを確認してください）"));

        bool applied = false;

        if (has ("apply") && (bool) args->getProperty ("apply"))
        {
            const auto samples = juce::jlimit (0, eeq::dsp::MeasurementEngine::maxReferenceDelaySamples,
                                               (int) std::lround (estimate.delaySamples));

            eeq::core::DelayService::DelayTargets targets;
            targets.appliedDelaySamples = &uiState.appliedDelaySamples;
            targets.measurement = &measurement;
            eeq::core::DelayService::applyDelaySamples ((double) samples, targets);
            eeq::core::DelayService::markPhaseMeasured (project.currentSession().phaseMeasured);
            applied = true;
            eeq::log::write ("automation: delay detected and applied " + juce::String (samples) + " samples");
        }
        else
        {
            project.currentSession().phaseMeasured = true;
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("samples", estimate.delaySamples);
        o->setProperty ("ms", estimate.delaySamples * 1000.0 / juce::jmax (1.0, engine.getCurrentSampleRate()));
        o->setProperty ("confidence", estimate.confidence);
        o->setProperty ("peakToSidelobeDb", estimate.peakToSidelobe);
        o->setProperty ("applied", applied);
        return juce::var (o);
    }

    if (command == "rta")
    {
        eeq::dsp::RtaSplAnalyzer::RtaFrame rta;

        if (! engine.getSplAnalyzer().tryCopyRta (rta))
            return makeError (juce::String (u8"RTA を取得できませんでした（解析中）"));

        juce::Array<juce::var> freqs, nominal, levels, peaks;
        for (const auto f : rta.centerFreq) freqs.add (f);
        for (const auto f : rta.nominalFreq) nominal.add (f);
        for (const auto v : rta.levelDb) levels.add (v);
        for (const auto v : rta.peakHoldDb) peaks.add (v);

        auto* o = new juce::DynamicObject();
        o->setProperty ("centerFreqHz", juce::var (freqs));
        o->setProperty ("nominalFreq", juce::var (nominal));
        o->setProperty ("levelDb", juce::var (levels));
        o->setProperty ("peakHoldDb", juce::var (peaks));
        o->setProperty ("weighting", (int) engine.getSplAnalyzer().getWeighting());
        return juce::var (o);
    }

    if (command == "venue")
    {
        auto& venue = project.currentVenue();

        if (has ("name")) venue.name = getString ("name");
        if (has ("temperatureC"))
        {
            venue.temperatureC = getDouble ("temperatureC");
            uiState.airTemperatureC.store (venue.temperatureC);
        }
        if (has ("humidityPercent")) venue.humidityPercent = getDouble ("humidityPercent");
        if (has ("subCrossoverHz")) venue.subCrossoverHz = getDouble ("subCrossoverHz");
        if (has ("roomWidthM")) venue.roomWidthM = getDouble ("roomWidthM");
        if (has ("roomDepthM")) venue.roomDepthM = getDouble ("roomDepthM");
        if (has ("roomHeightM")) venue.roomHeightM = getDouble ("roomHeightM");

        // systemName があれば既存系統の設置位置（3D 図用）を更新する
        if (has ("systemName"))
        {
            const auto targetName = getString ("systemName").trim();
            auto existing = std::find_if (venue.systems.begin(), venue.systems.end(),
                                          [&] (const auto& s) { return s.name == targetName; });

            if (existing != venue.systems.end() && has ("systemX") && has ("systemY") && has ("systemZ"))
            {
                existing->positionSet = true;
                existing->x = getDouble ("systemX");
                existing->y = getDouble ("systemY");
                existing->z = getDouble ("systemZ");
            }
        }

        // micPointName があればマイクポイントを登録/更新する（座標は任意。既存点なら座標を上書き）
        if (has ("micPointName"))
        {
            const auto pointName = getString ("micPointName").trim();

            if (pointName.isNotEmpty())
            {
                auto existing = std::find_if (venue.micPoints.begin(), venue.micPoints.end(),
                                              [&] (const auto& p) { return p.name == pointName; });

                if (existing == venue.micPoints.end())
                {
                    eeq::core::MicPoint point;
                    point.name = pointName;
                    venue.micPoints.push_back (point);
                    existing = std::prev (venue.micPoints.end());
                }

                if (has ("micPointDescription"))
                    existing->description = getString ("micPointDescription");

                if (has ("x") && has ("y") && has ("z"))
                {
                    existing->positionSet = true;
                    existing->x = getDouble ("x");
                    existing->y = getDouble ("y");
                    existing->z = getDouble ("z");
                }
            }
        }

        juce::Array<juce::var> points;
        for (const auto& p : venue.micPoints)
        {
            auto* po = new juce::DynamicObject();
            po->setProperty ("name", p.name);
            po->setProperty ("positionSet", p.positionSet);
            po->setProperty ("x", p.x);
            po->setProperty ("y", p.y);
            po->setProperty ("z", p.z);
            points.add (juce::var (po));
        }

        juce::Array<juce::var> systems;
        for (const auto& s : venue.systems)
        {
            auto* so = new juce::DynamicObject();
            so->setProperty ("name", s.name);
            so->setProperty ("outputChannel", s.outputChannel);
            so->setProperty ("delaySet", s.delaySet);
            so->setProperty ("delayMs", s.delayMs);
            so->setProperty ("invertPolarity", s.invertPolarity);
            so->setProperty ("positionSet", s.positionSet);
            so->setProperty ("x", s.x);
            so->setProperty ("y", s.y);
            so->setProperty ("z", s.z);
            systems.add (juce::var (so));
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("name", venue.name);
        o->setProperty ("temperatureC", venue.temperatureC);
        o->setProperty ("humidityPercent", venue.humidityPercent);
        o->setProperty ("subCrossoverHz", venue.subCrossoverHz);
        o->setProperty ("roomWidthM", venue.roomWidthM);
        o->setProperty ("roomDepthM", venue.roomDepthM);
        o->setProperty ("roomHeightM", venue.roomHeightM);
        o->setProperty ("micPoints", points);
        o->setProperty ("systems", systems);
        o->setProperty ("reverbRecords", (int) venue.reverbRecords.size());
        o->setProperty ("snapshots", (int) project.snapshots().size());
        return juce::var (o);
    }

    if (command == "systemAdd")
    {
        auto& systems = project.currentVenue().systems;
        const auto name = getString ("name").trim();

        if (name.isNotEmpty()
            && std::any_of (systems.begin(), systems.end(), [&] (const auto& s) { return s.name == name; }))
            return makeError (juce::String (u8"同じ名前の系統があります: ") + name);

        eeq::core::SpeakerSystemInfo info;
        info.name = name.isNotEmpty() ? name : juce::String (u8"系統 ") + juce::String ((int) systems.size() + 1);
        info.outputChannel = has ("outputChannel") ? (int) getDouble ("outputChannel")
                                                   : juce::jmax (0, engine.getOutputChannel());
        info.positionSet = has ("x") && has ("y") && has ("z");
        info.x = getDouble ("x");
        info.y = getDouble ("y");
        info.z = getDouble ("z");
        const juce::Colour palette[] = { theme::get (theme::ColourId::accent), theme::get (theme::ColourId::snapshotPalette1),
                                         theme::get (theme::ColourId::snapshotPalette3), theme::get (theme::ColourId::snapshotPalette4),
                                         theme::get (theme::ColourId::snapshotPalette2), theme::get (theme::ColourId::snapshotPalette6) };
        info.colour = palette[systems.size() % 6];
        systems.push_back (info);
        uiState.snapshotVersion.fetch_add (1);
        eeq::log::write ("automation: system added " + info.name);

        auto* o = new juce::DynamicObject();
        o->setProperty ("name", info.name);
        o->setProperty ("outputChannel", info.outputChannel);
        o->setProperty ("count", (int) systems.size());
        return juce::var (o);
    }

    if (command == "snapshotSave")
    {
        // SnapshotService へ移行（T044: 重複排除・統一化）
        auto latest = context.latestDisplayFrame();

        if (latest == nullptr || latest->averages == 0)
            return makeError (juce::String (u8"保存できる測定結果がありません（測定を開始して平均をためてください）"));

        // パレット色を UI と同じ順序で用意（snapshotPalette1..6）
        std::array<juce::Colour, 6> palette = {
            theme::get (theme::ColourId::snapshotPalette1),
            theme::get (theme::ColourId::snapshotPalette2),
            theme::get (theme::ColourId::snapshotPalette3),
            theme::get (theme::ColourId::snapshotPalette4),
            theme::get (theme::ColourId::snapshotPalette5),
            theme::get (theme::ColourId::snapshotPalette6)
        };

        eeq::core::SnapshotService::Request req;
        req.name = getString ("name").trim();
        req.micPoint = getString ("micPoint").trim();
        req.systemName = getString ("systemName").trim();
        if (req.systemName.isEmpty())
            req.systemName = uiState.currentSystemName;
        req.temperatureC = uiState.airTemperatureC.load();
        req.delaySamples = uiState.appliedDelaySamples.load();
        req.frame = *latest;
        req.micCalibration = uiState.micCalibration.get();
        req.loopbackEnabled = uiState.loopbackEnabled.load();
        req.referenceMode = context.currentReferenceMode();
        req.palette = palette;
        req.snapshotVersion = &uiState.snapshotVersion;

        const auto result = eeq::core::SnapshotService::saveSnapshot (project, context.correction, req);

        if (! result.ok)
            return makeError (result.error);

        const auto& stored = *result.saved;
        eeq::log::write ("automation: snapshot saved " + stored.name + " system=" + stored.systemName
                         + " point=" + stored.micPoint);

        auto* o = new juce::DynamicObject();
        o->setProperty ("name", stored.name);
        o->setProperty ("systemName", stored.systemName);
        o->setProperty ("micPoint", stored.micPoint);
        o->setProperty ("index", result.index);
        o->setProperty ("count", result.count);
        return juce::var (o);
    }

    if (command == "snapshotDelete")
    {
        auto& snapshots = project.snapshots();
        const auto indexValue = request.getProperty ("index", juce::var());
        if (! indexValue.isInt() && ! indexValue.isInt64())
            return makeError (juce::String (u8"削除する index を整数で指定してください"));
        const auto index = (juce::int64) indexValue;

        if (index < 0 || index >= (int) snapshots.size())
            return makeError (juce::String (u8"index が範囲外です（0〜") + juce::String ((int) snapshots.size() - 1) + "）");

        const auto deletedName = snapshots[(size_t) index].name;
        snapshots.erase (snapshots.begin() + index);
        uiState.snapshotVersion.fetch_add (1);
        eeq::log::write ("automation: snapshot deleted [" + juce::String (index) + "] " + deletedName);

        auto* o = new juce::DynamicObject();
        o->setProperty ("deleted", deletedName);
        o->setProperty ("count", (int) snapshots.size());
        return juce::var (o);
    }

    if (command == "sweep")
    {
        const auto action = getString ("action").isEmpty() ? juce::String ("status") : getString ("action");

        if (action == "start")
        {
            // 現在の出力レベルが安全上限を超えていたらスイープを開始しない（P0-1 / C-3）
            const auto currentLevel = (double) engine.getNoiseLevelDb();

            if (currentLevel > (double) eeq::audio::AudioEngine::outputLevelLimitDb
                || currentLevel > (double) engine.getOutputCeilingDb() - 3.5)
                return makeError (juce::String (
                    u8"現在の出力レベルが安全上限を超えています。levelDb を下げてから開始してください"));

            sweepSession.startSweep (has ("seconds") ? getDouble ("seconds") : 10.0);
            eeq::log::write ("automation: sweep started");
        }
        else if (action == "stop")
        {
            engine.stopExcitation();
            eeq::log::write ("automation: sweep stop requested");
        }
        else if (action != "status")
        {
            return makeError (juce::String (u8"action は start / stop / status です"));
        }

        const auto reverb = sweepSession.getReverb();
        auto* o = new juce::DynamicObject();
        o->setProperty ("phase", (int) sweepSession.getPhase());
        o->setProperty ("progress", sweepSession.getProgress());
        o->setProperty ("failureText", sweepSession.getFailureText());
        o->setProperty ("reverbBands", reverb != nullptr ? (int) reverb->bands.size() : 0);

        if (reverb != nullptr)
        {
            o->setProperty ("sti", reverb->sti);
            o->setProperty ("measuredAt", sweepSession.getResultTime().formatted ("%H:%M:%S"));

            juce::Array<juce::var> t30;
            for (const auto& band : reverb->bands)
            {
                if (band.t30 > 0.0)
                    t30.add (band.t30);
                else
                    t30.add (juce::var());
            }
            o->setProperty ("t30", juce::var (t30));
        }

        return juce::var (o);
    }

    if (command == "mtw")
    {
        // MTW（帯域ごとに窓長を変えた表示）の ON/OFF。系統合わせの材料にするスナップショットは
        // 単一 FFT の方が位相の取り扱いが素直なので、測定前に off にできるようにしている
        if (has ("enabled"))
        {
            measurement.setMtwEnabled ((bool) args->getProperty ("enabled"));
            measurementPanel.setResolutionDisplay (measurement.isMtwEnabled());
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("enabled", measurement.isMtwEnabled());
        return juce::var (o);
    }

    if (command == "ui")
    {
        const auto page = getString ("page").toLowerCase();
        const std::pair<const char*, int> pages[] = {
            { "setup", pageSetup }, { "measure", pageMeasure }, { "delay", pageDelay }, { "eq", pageEq },
            { "apply", pageApply }, { "rta", pageRta }, { "limit", pageLimit }, { "tools", pageTools },
            { "venue", pageVenue }, { "reverb", pageReverb }, { "log", pageLog }
        };

        for (const auto& entry : pages)
            if (page == entry.first)
            {
                showPage (entry.second);
                auto* o = new juce::DynamicObject();
                o->setProperty ("page", entry.first);
                return juce::var (o);
            }

        return makeError (juce::String (u8"page が不明です: ") + page);
    }

    return makeError (juce::String (u8"不明な cmd です: ") + command);
}

MainComponent::~MainComponent()
{
    // 破棄前にメニューバーから外す（ダングリングポインタ防止。H-2）
#if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (nullptr);
#endif
    automationServer.stop();
    stopTimer();
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);

    for (auto& target : modalEscapeTargets)
        if (target != nullptr)
            target->removeKeyListener (this);

    modalEscapeTargets.clear();
    modalEscapeRoot = nullptr;

    // Wave 2B-2 / 2C: タイマーマクロ・WebViewer・マルチ測定・マルチSPL の確実な停止
    // （メンバー破棄前、かつ engine.fadeOutAndWait 周辺で呼ぶ）
    if (timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::running
        || timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::paused)
    {
        timerMacroRunner.abort (juce::String (u8"アプリ終了"), makeMacroCallbacks());
    }
    splWebViewer.stop();
    multiMeasurementManager.stopAll();
    engine.setMultiChannelSplMonitor (nullptr);
    engine.setMultiMeasurementManager (nullptr);
    engine.stopAoip();

    // 鳴らしたまま閉じてもポップ音を出さない（issue #105）: フェードアウトが終わるまで待ってから閉じる
    engine.fadeOutAndWait (400);
    limitTab.restoreForShutdown(); // テスト中の一時天井を保存前に戻す（M-3 / P0-4）
    engine.saveSettings();
    // 最終保存は同期的に行う（自動保存がワーカースレッドのまま終了すると、
    // 終了処理に書き込みが殺されて失われる可能性があるため）。
    // 進行中の自動保存（古い内容）が最終保存のあとに書き終わって上書きしないよう、先に完了を待つ（issue #122）
    for (int i = 0; i < 300 && saveInFlight->load(); ++i)
        juce::Thread::sleep (10);

    {
        const auto error = project.saveToFile (eeq::core::ProjectStore::defaultProjectFile());

        if (error.isNotEmpty())
            eeq::log::write ("project save FAILED: " + error);
    }
    appPropertiesStorage.properties.getUserSettings()->saveIfNeeded();
}

void MainComponent::saveProjectIfPossible()
{
    // 自動保存はワーカースレッドへ移す（issue #58）: スナップショットが増えると
    // JSON化が数百 ms になり、60秒ごとのタイマーで UI が固まるため。
    // メッセージスレッドではデータのコピーだけを行い（数 ms）、JSON 化と書き込みを
    // 別スレッドで行う。inFlight フラグは shared_ptr で持ち、保存中にコンポーネントが
    // 破棄されてもフラグの開放が安全に行われるようにする
    if (saveInFlight->exchange (true))
        return;

    auto venues = project.venues(); // 深いコピー（メッセージスレッドで安全に取る）
    const auto currentIndex = project.getCurrentVenueIndex();
    const auto file = eeq::core::ProjectStore::defaultProjectFile();
    auto unknownRoot = project.getUnknownRootProperties(); // 新しい版の項目も消さない（A-7）
    auto inFlight = saveInFlight;

    juce::Thread::launch ([inFlight, venues = std::move (venues), currentIndex, file, unknownRoot = std::move (unknownRoot)]
    {
        const auto error = eeq::core::ProjectStore::saveVenuesToFile (venues, currentIndex, file, unknownRoot);

        if (error.isNotEmpty())
            eeq::log::write ("project auto-save FAILED: " + error);

        // 次の保存を許可する。終了処理が完了を待てるよう、ここで直接下ろす（atomic なので安全）
        inFlight->store (false);
    });
}

bool MainComponent::handleEscapeKey (const juce::KeyPress& key)
{
    // 本番モード中は Esc のみで緊急停止（Shift 判定不要）
    if (liveOverlay.isVisible())
    {
        if (key.isKeyCode (juce::KeyPress::escapeKey))
        {
            engine.emergencyStop();
            limitTab.stopActiveTest();
            delayTab.cancelLoopback();
            bottomBar.resetOverLimitConfirmation();
            if (timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::running
                || timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::paused)
            {
                timerMacroRunner.abort (juce::String (u8"Esc 緊急停止"), makeMacroCallbacks());
            }
            eeq::log::write ("EMERGENCY STOP (Esc): output and measurement stopped");
            return true;
        }
        return false;
    }

    // モーダルダイアログが開いているとき
    if (key.isKeyCode (juce::KeyPress::escapeKey))
    {
        const auto modalOpen = juce::ModalComponentManager::getInstance()->getModalComponent (0) != nullptr;

        if (modalOpen)
        {
            // モーダルが開いている：通常の Esc はモーダルに渡す、Shift+Esc で緊急停止
            // KeyPress の修飾キー判定は getModifiers().isShiftDown() で行うが、
            // JUCE の仕様上 Shift 単独押下では getTextCharacter() == 0 になるため、
            // isKeyCode(escapeKey) と isShiftDown() の組み合わせで判定する。
            if (key.getModifiers().isShiftDown())
            {
                engine.emergencyStop();
                limitTab.stopActiveTest();
                delayTab.cancelLoopback();
                bottomBar.resetOverLimitConfirmation();
                if (timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::running
                    || timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::paused)
                {
                    timerMacroRunner.abort (juce::String (u8"Esc 緊急停止"), makeMacroCallbacks());
                }
                eeq::log::write ("EMERGENCY STOP (Shift+Esc): output and measurement stopped");
                return true;
            }
            return false; // モーダルにキャンセルを任せる
        }

        // モーダルが開いていない：通常の Esc で緊急停止
        engine.emergencyStop();
        limitTab.stopActiveTest();
        delayTab.cancelLoopback();
        bottomBar.resetOverLimitConfirmation();
        if (timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::running
            || timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::paused)
        {
            timerMacroRunner.abort (juce::String (u8"Esc 緊急停止"), makeMacroCallbacks());
        }
        eeq::log::write ("EMERGENCY STOP (Esc): output and measurement stopped");
        return true;
    }

    return false;
}

//==============================================================================
// macOS メニューバー（H-2）

juce::StringArray MainComponent::getMenuBarNames()
{
    return { juce::String (u8"表示"), juce::String (u8"拡張ツール") };
}

juce::PopupMenu MainComponent::getMenuForIndex (int topLevelMenuIndex, const juce::String&)
{
    juce::PopupMenu menu;

    if (topLevelMenuIndex == 0)
    {
        menu.addItem (1,
                      juce::String (u8"完全な生位相（ループバック・マイク補正もバイパス）"),
                      true,
                      uiState.showUncorrectedRawPhase.load());
    }
    else if (topLevelMenuIndex == 1)
    {
        menu.addItem (101, juce::String (u8"Dante / AES67 (AoIP)..."));
        menu.addItem (102, juce::String (u8"出力トリム / ルーティング..."));
        menu.addItem (103, juce::String (u8"多ch SPL / WebViewer..."));
        menu.addSeparator();
        menu.addItem (104, juce::String (u8"マルチポイント同時測定..."));
        menu.addItem (105, juce::String (u8"タイマーマクロ..."));
    }

    return menu;
}

void MainComponent::menuItemSelected (int menuItemID, int)
{
    if (menuItemID == 1)
    {
        const auto next = ! uiState.showUncorrectedRawPhase.load();
        uiState.showUncorrectedRawPhase.store (next);

        if (auto* settings = appPropertiesStorage.properties.getUserSettings())
        {
            settings->setValue ("showUncorrectedRawPhase", next);
            settings->saveIfNeeded();
        }

        menuItemsChanged();
        return;
    }

    auto* settings = appPropertiesStorage.properties.getUserSettings();

    switch (menuItemID)
    {
        case 101:
            eeq::ui::AoipDialogContent::show (this, engine, settings);
            break;
        case 102:
            eeq::ui::OutputRoutingDialogContent::show (this, engine, settings);
            break;
        case 103:
            eeq::ui::MultiSplWebDialogContent::show (this, engine, multiSplMonitor, splWebViewer, settings);
            break;
        case 104:
        case 105:
            eeq::ui::MultiMeasureMacroDialogContent::show (this, engine, multiMeasurementManager, timerMacroRunner, timerMacroDef,
                                                            [this] { return makeMacroCallbacks(); },
                                                            settings);
            break;
        default:
            break;
    }
}

void MainComponent::paint (juce::Graphics& g)
{
    // ダーク/ライトテーマ（仕様 5.）。グラフの下地は各ビューが描く
    g.fillAll (theme::get (theme::ColourId::windowBackground));
}

//==============================================================================
// ページ切替（2026-11 リデザイン）

juce::Component* MainComponent::componentForPage (int page)
{
    switch (page)
    {
        case pageSetup:   return &setupPage;
        case pageMeasure: return &transferTab;
        case pageDelay:   return &delayTab;
        case pageEq:      return &eqTab;
        case pageApply:   return &applyPage;
        case pageRta:     return &rtaSplTab;
        case pageLimit:   return &limitTab;
        case pageTools:   return &utilitiesTab;
        case pageVenue:   return &venueTab;
        case pageReverb:  return &reverbTab;
        case pageLog:     return &logTab;
        default:          return nullptr;
    }
}

bool MainComponent::pageHasInspector (int page) const noexcept
{
    // 測定設定（FFT・平均・スムージング）と入れる値の要約は、測って計算する画面でだけ出す
    return page == pageMeasure || page == pageDelay || page == pageEq;
}

void MainComponent::showPage (int page)
{
    if (componentForPage (page) == nullptr)
        page = pageMeasure;

    currentPage = page;

    for (int p : { (int) pageSetup, (int) pageMeasure, (int) pageDelay, (int) pageEq, (int) pageApply, (int) pageRta,
                   (int) pageLimit, (int) pageTools, (int) pageVenue, (int) pageReverb, (int) pageLog })
        if (auto* component = componentForPage (p))
            component->setVisible (p == page);

    measurementPanel.setVisible (pageHasInspector (page));
    applySummary.setVisible (pageHasInspector (page));
    sideNav.setSelectedPage (page);

    if (auto* settings = appPropertiesStorage.properties.getUserSettings())
        settings->setValue ("currentPage", page);

    resized();
}

void MainComponent::prepareScreenshot (int page, bool light, bool live, bool measure, bool sweep)
{
    if (sweep)
    {
        juce::Component::SafePointer<MainComponent> safeThis (this);
        juce::Timer::callAfterDelay (1500, [safeThis]
        {
            if (safeThis != nullptr)
                safeThis->sweepSession.startSweep (5.0);
        });
    }

    if (measure)
    {
        // 実機で鳴らして測りながら撮る（デバイスが開くのを待ってから）
        juce::Component::SafePointer<MainComponent> safeThis (this);
        juce::Timer::callAfterDelay (1500, [safeThis]
        {
            if (safeThis == nullptr)
                return;
            safeThis->engine.startExcitation();
            eeq::log::write ("excitation: start requested (screenshot measure)");
            safeThis->engine.getMeasurement().startMeasurement();
        });
    }

    if (light != (theme::mode() == theme::Mode::light))
    {
        theme::setMode (light ? theme::Mode::light : theme::Mode::dark);
        applyThemeToComponents();
    }

    if (page >= 0)
        showPage (page);

    if (live)
        statusStrip.onLiveModeRequested();
}

void MainComponent::showShortcutHelp()
{
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, strings::shortcutHelpTitle,
                                            strings::shortcutHelpBody, strings::okButton, this, nullptr);
}

void MainComponent::applyLookAndFeelColours()
{
    // PopupMenu・AlertWindow などは LookAndFeel の配色で描かれる（issue #132）
    lookAndFeel.refreshColours();
}

void MainComponent::applyThemeToComponents()
{
    applyLookAndFeelColours();
    // 生成時に各ウィジェットへ焼き込まれた色を、現在のテーマで塗り直す（issue #9/#50）
    eeq::ui::restyleTree (this);

    // 全ページを再描画する（非表示のページも、次に表示したときに新しい色で描かれるように）
    for (int p : { (int) pageSetup, (int) pageMeasure, (int) pageDelay, (int) pageEq, (int) pageApply, (int) pageRta,
                   (int) pageLimit, (int) pageTools, (int) pageVenue, (int) pageReverb, (int) pageLog })
        if (auto* component = componentForPage (p))
            component->repaint();

    statusStrip.repaint();
    sideNav.repaint();
    applySummary.repaint();
    bottomBar.repaint();
    measurementPanel.repaint();
    repaint();
}

void MainComponent::resized()
{
    auto area = getLocalBounds();

    statusStrip.setBounds (area.removeFromTop (eeq::ui::StatusStrip::preferredHeight));
    bottomBar.setBounds (area.removeFromBottom (bottomBarHeight));
    // 狭いウィンドウではナビと右パネルを少し細くして、中央のページに幅を回す
    const auto narrow = getWidth() < 1300;
    sideNav.setBounds (area.removeFromLeft (narrow ? 156 : eeq::ui::SideNav::preferredWidth));

    if (pageHasInspector (currentPage))
    {
        auto inspector = area.removeFromRight (narrow ? 214 : inspectorWidth);
        applySummary.setBounds (inspector.removeFromBottom (applySummaryHeight).reduced (10, 10));
        measurementPanel.setBounds (inspector);
    }

    if (auto* page = componentForPage (currentPage))
        page->setBounds (area);

    liveOverlay.setBounds (getLocalBounds());
}

void MainComponent::attachEscapeListenerRecursively (juce::Component& component)
{
    component.addKeyListener (this);
    modalEscapeTargets.emplace_back (&component);

    for (int i = 0; i < component.getNumChildComponents(); ++i)
        if (auto* child = component.getChildComponent (i))
            attachEscapeListenerRecursively (*child);
}

void MainComponent::updateModalEscapeListener()
{
    auto* modal = juce::ModalComponentManager::getInstance()->getModalComponent (0);

    if (modal == modalEscapeRoot.getComponent())
        return;

    for (auto& target : modalEscapeTargets)
        if (target != nullptr)
            target->removeKeyListener (this);

    modalEscapeTargets.clear();
    modalEscapeRoot = modal;

    if (modal != nullptr)
        attachEscapeListenerRecursively (*modal);
}

void MainComponent::timerCallback()
{
    engine.kickUiWatchdog();

    // 起動直後にキーボードフォーカスを取る（クリックしなくても Space/Esc が効くように: issue #140）
    if (! initialFocusTaken && isShowing())
    {
        initialFocusTaken = true;
        grabKeyboardFocus();
    }

    updateModalEscapeListener();
    const auto nowMs = juce::Time::getMillisecondCounter();

    // 起動時に拒否されていたマイク許可が OS 設定で後から付与されたら、自動で開き直す（M-2）
    if (lastMicStatus == eeq::mic::Status::denied && (nowMs - lastMicPermissionCheckMs) >= 2000u)
    {
        lastMicPermissionCheckMs = nowMs;

        if (eeq::mic::getStatus() == eeq::mic::Status::granted)
        {
            lastMicStatus = eeq::mic::Status::granted;
            eeq::log::write ("mic permission: granted after startup; reopening input devices");
            engine.reopenDevices();
            applySplCalibrationForCurrentInputDevice();
        }
    }

    if (engine.consumeUiWatchdogStop())
    {
        uiWatchdogWarningUntilMs = nowMs + 3000u;
        eeq::log::write ("UI watchdog: timer stalled; excitation and measurement were stopped");
    }

    // 定期オートセーブ（issue #38）: 60秒ごとに last_project.eea へ書く。
    // クラッシュ・強制終了・電源断でも直近60秒以内の状態が残る。
    // 書き込みはアトミック（ProjectStore::saveToFile）なので、
    // 途中で落ちても既存ファイルは壊れない
    if ((juce::Time::getCurrentTime() - lastAutoSave).inSeconds() >= 60)
    {
        lastAutoSave = juce::Time::getCurrentTime();
        saveProjectIfPossible();
    }

    // 会場切替検知 → EQTab 同期（T044: ターゲット曲線同期）
    if (project.getCurrentVenueIndex() != lastSyncedVenueIndex)
    {
        lastSyncedVenueIndex = project.getCurrentVenueIndex();
        eqTab.syncFromVenue();
    }

    // 適用中の遅延で Ref を時間合わせする（issue #106: 位相表示だけでなく H1 とコヒーレンスの偏りを無くす）
    {
        // ループバック校正中（suspendReferenceDelay）は、自動推定した仮の往復遅延を優先する（W5-1）。
        // 仮遅延が未設定（0.5 サンプル未満）のときだけ従来どおり 0 にする
        const auto suspended = uiState.suspendReferenceDelay.load();
        const auto tempLoopback = uiState.loopbackTempRefDelaySamples.load();
        const auto applied = suspended
                                 ? (tempLoopback > 0.5 ? tempLoopback : 0.0)
                                 : uiState.appliedDelaySamples.load();
        const auto wanted = juce::jlimit (0, eeq::dsp::MeasurementEngine::maxReferenceDelaySamples,
                                          (int) std::lround (std::isfinite (applied) ? applied : 0.0));

        if (wanted != engine.getMeasurement().getReferenceDelaySamples())
        {
            engine.getMeasurement().setReferenceDelaySamples (wanted);
            eeq::log::write ("measurement: reference delay compensation = " + juce::String (wanted) + " samples");
        }
    }

    statusStrip.update();
    bottomBar.update();

    // 測定設定のスムージングをタブへ橋渡しする（仕様 3.1: 計算値は保持、表示のみ適用）
    uiState.smoothingDenom = measurementPanel.getSmoothingOctaveDenominator();

    // 解析結果（約30fps: 仕様 2. の (3)）。
    // 非表示タブは重い再計算（IR再構築・スムージング等）を止める（issue #37）:
    // 再表示後の最初のティックで自然に最新化される。ただし実行中のリミットテストは
    // 進行・自動停止を保つため常時回す。venueTab は軽いので常時
    const auto uiShowing = isShowing();
    const auto liveMode = liveOverlay.isVisible();
    const auto active = [&] (int page) { return uiShowing && ! liveMode && currentPage == page; };

    if (active (pageSetup)) setupPage.timerTick();
    if (active (pageMeasure)) transferTab.timerTick();
    if (active (pageDelay)) delayTab.timerTick();
    else delayTab.timerTickBackground(); // ループバック測定の進行は非表示でも止めない（issue #55）
    if (active (pageRta)) rtaSplTab.timerTick();
    else rtaSplTab.timerTickBackground(); // SPL校正待ちの進行も同様（issue #55）
    if (active (pageEq)) eqTab.timerTick();
    if (active (pageApply)) applyPage.timerTick();
    limitTab.timerTick();
    venueTab.timerTick();
    const auto previousSweepVersion = sweepSession.getResultVersion();
    sweepSession.timerTick(); // スイープ測定の進行（どのページからでも）
    if (sweepSession.getResultVersion() != previousSweepVersion)
        project.currentSession().phaseMeasured = true;

    // タイマーマクロランナーの進行（約30Hz ティックから経過秒を算出して advance）
    const auto nowSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const auto dt = nowSec - lastMacroTickSec;
    lastMacroTickSec = nowSec;
    if (timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::running)
        timerMacroRunner.advance (dt, makeMacroCallbacks());

    if (active (pageReverb)) reverbTab.timerTick();
    if (active (pageLog)) logTab.timerTick();

    if (active (pageTools))
        utilitiesTab.timerTick();

    if (pageHasInspector (currentPage))
        applySummary.update();

    // 作業ナビの完了マーク: 準備 = 確認リストが OK / 測定 = 遅延が決まって平均が溜まった /
    // 遅延・位相 = 遅延または位相を測定済み / EQ = 補正案がある / 入れる値 = 全系統が卓に入力済み
    // pageMeasure 完了条件（T012）: 遅延適用済み ＆ (今セッションでスナップショット 1 件以上 または 平均 8 回以上達成済み)
    // 平均リセット R で ✓ が消えないよう、セッションフラグで「平均 8 回以上達成」を記憶する
    if (! active (pageSetup))
        setupPage.timerTick(); // 判定だけは常に回す（軽い）
    {
        const auto& systems = project.currentVenue().systems;
        bool allEntered = ! systems.empty();
        bool anySystemDelaySet = false;
        for (const auto& system : systems)
        {
            allEntered = allEntered && system.entered;
            anySystemDelaySet = anySystemDelaySet || system.delaySet;
        }

        sideNav.setStepState (pageSetup, setupPage.isReady(), setupPage.needsAttention());

        // pageMeasure 完了判定（T012: 遅延適用済み ＆ (スナップショット 1 件以上 または平均 8 回以上達成済み)）
        // 平均リセット R で ✓ が消えないよう、session.phaseMeasured を「完了条件を満たしたことがある」フラグとして兼用
        const auto delayApplied = std::abs (uiState.appliedDelaySamples.load()) >= 0.5;
        auto& session = project.currentSession();
        const auto hasSnapshot = ! session.snapshots.empty();
        const auto averagesNow = engine.getMeasurement().getAverages();
        const auto averagesReached8 = averagesNow >= 8;

        // phaseMeasured が true なら「完了条件を満たしたことがある」とみなす（平均リセットで消えない）
        const auto measureComplete = delayApplied && (hasSnapshot || averagesReached8 || session.phaseMeasured);
        sideNav.setStepState (pageMeasure, measureComplete, false);

        // 位相の完了マークは「測定中」に限って拾う。無条件にすると、セッションを切り替えた直後に
        // 停止済みの古い publishedFrame で勝手に点灯してしまう
        //（ProjectFormat.PhaseMeasurementSurvivesStopAndReloadOnlyInItsSession の意図を保つ）。
        // MTW（帯域ごとに窓長を変えた解析）が有効ならそのフレームを使う
        if (! session.phaseMeasured && engine.getMeasurement().isMeasuring())
        {
            const auto& measurement = engine.getMeasurement();
            const auto frame = measurement.isMtwEnabled() ? measurement.getLatestMtwFrame()
                                                          : measurement.getLatestFrame();

            if (frame != nullptr && frame->averages > 0)
                session.notePhaseFrame (*frame);
        }

        // 前回セッションから復元した phaseMeasured だけで測定前に ✓ が点かないよう、
        // 現在の遅延適用・系統ディレイ記録・スナップショット保存のいずれかを伴うときだけ完了とする
        const auto delayComplete = delayApplied || anySystemDelaySet || (session.phaseMeasured && hasSnapshot);
        sideNav.setStepState (pageDelay, delayComplete, false);
        sideNav.setStepState (pageEq, ! uiState.proposedBands.empty(), false);
        sideNav.setStepState (pageApply, allEntered, false);
    }

    if (liveMode)
        liveOverlay.timerTick();

    measurementPanel.setAverageCountDisplay (engine.getMeasurement().getAverages());

    engine.updateClipHold (nowMs); // CLIP 表示は最後のクリップから 2 秒で消える
    const auto inputSilent = engine.checkInputHealth (nowMs); // 約2秒ごとに判定（無音なら下部バーで警告）
    const auto status = engine.getStatusText();
    const auto watchdogWarningActive = (std::int32_t) (uiWatchdogWarningUntilMs - nowMs) > 0;
    const auto deviceStopNoticeActive = (std::int32_t) (deviceStopNoticeUntilMs - nowMs) > 0;
    bottomBar.setStatusText (watchdogWarningActive ? strings::uiWatchdogStoppedNotice
                             : deviceStopNoticeActive ? strings::deviceRestartStoppedNotice
                             : inputSilent ? (engine.inputIsBuiltInMic() ? strings::builtInMicSilenceNotice
                                                                         : strings::inputDigitalSilenceNotice)
                             : status.isNotEmpty() ? juce::String() // 機器・クロックは上のステータス帯に出ている
                                                   : eeq::strings::noDeviceInfo);

    // デバイスが開き直されたら測定設定（サンプルレート）を合わせ直し、ドリフト推定・入力デバイス別SPL校正を更新する
    if (engine.getDeviceGeneration() != lastSeenGeneration)
    {
        lastSeenGeneration = engine.getDeviceGeneration();
        engine.getMeasurement().requestDriftReset();
        applyMeasurementSettings();
        applySplCalibrationForCurrentInputDevice();

        // デバイス切替時に過大レベル確認をリセット（T012: §2.1）
        bottomBar.resetOverLimitConfirmation();

        // RTA/SPL解析器は RtaSplTab が保存済みのユーザー設定で張り直す
        //（ここでハードコードするとユーザーの設定が上書きされるため触らない）
    }

    if (engine.consumeStoppedByDeviceRestart())
    {
        // デバイスが止まったので励起を止めた。再オープン後も自動では鳴らさない（issue #102）
        deviceStopNoticeUntilMs = nowMs + 8000u;
        eeq::log::write ("excitation: stopped because the audio device stopped (not resumed automatically)");
    }

    if (engine.consumeNoiseReachedIdle())
        eeq::log::write ("excitation: reached idle (fade-out completed on audio thread)");

    if (engine.consumeExcitationFinished())
    {
        eeq::log::write ("excitation: playback reached the end");
        sweepSession.notifyPlaybackFinished();
    }

    juce::String fallbackNotice;

    if (engine.consumeFallbackNotice (fallbackNotice))
    {
        eeq::log::write ("audio: " + fallbackNotice);
        showError (fallbackNotice);
    }

    juce::String deviceError;

    if (engine.consumeDeviceError (deviceError))
    {
        // デバイスエラーの記録と測定停止はここ（メッセージスレッド）で行う（issue #57）
        eeq::log::write ("audio device error: " + deviceError + " (noise and measurement stopped)");
        engine.getMeasurement().stopMeasurement();
        showError (deviceError.isNotEmpty()
                       ? eeq::strings::deviceErrorMessage + "\n\n" + deviceError
                       : eeq::strings::deviceErrorMessage);
    }
}

void MainComponent::applySplCalibrationForCurrentInputDevice()
{
    const auto inputDevice = engine.getSelectedInputDeviceName();
    if (inputDevice != lastSeenInputDeviceName)
    {
        if (lastSeenInputDeviceName.isNotEmpty())
            uiState.gainConfigured.store (false, std::memory_order_relaxed);
        lastSeenInputDeviceName = inputDevice;
    }
    rtaSplTab.syncCalibrationForCurrentDevice();
}

void MainComponent::applyMeasurementSettings()
{
    engine.getMeasurement().configure (measurementPanel.getFftSize(), engine.getCurrentSampleRate(),
                                       measurementPanel.getAveragingConfig(), measurementPanel.getWindowMethod());
    engine.getMeasurement().setMtwEnabled (measurementPanel.isMtwEnabled());
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    // Esc / Shift+Esc 共通処理（本番モード・モーダル・緊急停止を一元化）
    if (handleEscapeKey (key))
        return true;

    // 本番モード中は他のキーを受け付けない（誤操作防止）
    if (liveOverlay.isVisible())
        return false;

    // L = 本番モードトグル（入力欄にフォーカスがないとき: 仕様 §2.1）
    if (key.getTextCharacter() == 'l' || key.getTextCharacter() == 'L')
    {
        // フォーカスが TextEditor 等の入力コンポーネントにあるときは無視
        if (auto* focused = juce::Component::getCurrentlyFocusedComponent())
        {
            if (dynamic_cast<juce::TextEditor*> (focused) != nullptr ||
                dynamic_cast<juce::ComboBox*> (focused) != nullptr)
            {
                return false;
            }
        }

        statusStrip.onLiveModeRequested();
        return true;
    }

    // Space = 測定の開始/停止だけ（発振器は鳴らさない: issue #131）。
    // 止めるときも発振器は止めない（音楽ソースや校正音で測っている場合があるため）
    if (key.isKeyCode (juce::KeyPress::spaceKey))
    {
        auto& measurement = engine.getMeasurement();

        if (measurement.isMeasuring())
            measurement.stopMeasurement();
        else
            measurement.startMeasurement();

        return true;
    }

    // N = 発振器（励起信号）の開始/停止（issue #141）
    if (key == 'n' || key == 'N')
    {
        if (engine.isNoiseAudible())
        {
            engine.stopExcitation();
            eeq::log::write ("excitation: stop requested (N key)");
        }
        else
        {
            engine.startExcitation();
            eeq::log::write ("excitation: start requested (N key)");
        }

        return true;
    }

    // D = 遅延を検出して適用（Delay Finder: issue #142）。画面は移動しない（結果は上のステータス帯に出る）
    if (key == 'd' || key == 'D')
    {
        delayTab.runDelayMeasurement (true);
        return true;
    }

    // 1〜5 = 作業の流れの画面へ
    for (int step = 1; step <= 5; ++step)
        if (key.getKeyCode() == '0' + step && ! key.getModifiers().isAnyModifierKeyDown())
        {
            showPage (step - 1);
            return true;
        }

    if (key.getTextCharacter() == '?')
    {
        showShortcutHelp();
        return true;
    }

    if (key == 's' || key == 'S')
    {
        transferTab.showSaveSnapshotDialog();
        return true;
    }

    if (key == 'r' || key == 'R')
    {
        engine.getMeasurement().resetAverages();
        engine.clearClipLatches();
        return true;
    }

    return false;
}

bool MainComponent::keyPressed (const juce::KeyPress& key, juce::Component* originatingComponent)
{
    juce::ignoreUnused (originatingComponent);

    // Esc / Shift+Esc 共通処理（本番モード・モーダル・緊急停止を一元化）
    return handleEscapeKey (key);
}

void MainComponent::resetDisplayedSessionData()
{
    juce::Component::SafePointer<MainComponent> safeThis { this };
    eeq::ui::confirmThen (this,
                          strings::resetSessionDataConfirmTitle,
                          strings::resetSessionDataConfirmMessage,
                          strings::okButton,
                          strings::cancelButton,
                          [safeThis]
                          {
                              if (safeThis == nullptr)
                                  return;

                              auto& self = *safeThis;
                              self.engine.getMeasurement().clearAllData();
                              self.engine.getSplAnalyzer().resetSpl();
                              self.engine.getSplAnalyzer().resetPeakHold();
                              self.engine.clearClipLatches();
                              self.sweepSession.clearResult();

                              eeq::core::DelayService::DelayTargets delayTargets;
                              delayTargets.appliedDelaySamples = &self.uiState.appliedDelaySamples;
                              eeq::core::DelayService::clearDelay (delayTargets);
                              self.uiState.loopbackTempRefDelaySamples.store (0.0);
                              self.uiState.manualDelayMs.store (0.0);
                              self.uiState.showRawPhase.store (false);
                              self.uiState.showUncorrectedRawPhase.store (false);
                              if (auto* settings = self.appPropertiesStorage.properties.getUserSettings())
                              {
                                  settings->setValue ("showUncorrectedRawPhase", false);
                                  settings->saveIfNeeded();
                              }
                              self.menuItemsChanged();
                              self.uiState.proposedBands.clear();
                              self.uiState.targetPoints.clear();
                              self.uiState.predictionPoints.clear();
                              self.uiState.targetLevelOffsetDb = 0.0;
                              self.uiState.eqVersion.fetch_add (1);

                              self.transferTab.clearDisplayedData();
                              self.delayTab.clearDisplayedData();
                              self.eqTab.clearDisplayedData();
                              self.reverbTab.repaint();
                              self.applySummary.update();
                              eeq::log::write ("session data reset (venue data preserved)");
                          });
}

void MainComponent::showError (const juce::String& message)
{
    if (errorDialogOpen)
        return;

    errorDialogOpen = true;
    juce::Component::SafePointer<MainComponent> safeThis { this };

    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
        eeq::strings::deviceErrorTitle, message, eeq::strings::okButton, this,
        juce::ModalCallbackFunction::create ([safeThis] (int)
        {
            if (safeThis != nullptr)
                safeThis->errorDialogOpen = false;
        }));
}

eeq::core::report_v2::LiveSplSummary MainComponent::buildLiveSplSummary()
{
    eeq::core::report_v2::LiveSplSummary summary;
    const auto hist = liveOverlay.getSplHistorySnapshot();

    // 1 秒間隔の履歴を (経過分, dB) に変換して詰める
    for (size_t i = 0; i < hist.historySpl.size(); ++i)
    {
        summary.historyPoints.emplace_back ((double) i / 60.0, (double) hist.historySpl[i]);
    }

    summary.warningCount = hist.warningCount;
    summary.limitExceedCount = hist.limitExceedCount;

    if (hist.maxSplDb > -199.0f)
        summary.maxSplDb = (double) hist.maxSplDb;

    // 現在の SPL スナップショットから補完情報を取得
    eeq::dsp::RtaSplAnalyzer::SplSnapshot spl;
    if (engine.getSplAnalyzer().tryCopySpl (spl))
    {
        summary.hasData = true;
        summary.calibrated = engine.getSplAnalyzer().getCalibrationOffsetDb() != 0.0;
        summary.calibrationOffsetDb = engine.getSplAnalyzer().getCalibrationOffsetDb();
        const auto w = engine.getSplAnalyzer().getWeighting();
        summary.weighting = w == eeq::dsp::RtaSplAnalyzer::Weighting::aWeighted ? "A"
                        : w == eeq::dsp::RtaSplAnalyzer::Weighting::cWeighted ? "C" : "Z";
        summary.leqSessionDb = spl.leqSessionDb;
        summary.peakDb = spl.peakDb;

        // maxSplDb が履歴から取れなかった場合のフォールバック
        if (summary.maxSplDb == 0.0)
            summary.maxSplDb = spl.peakDb;
    }

    if (! summary.historyPoints.empty())
        summary.hasData = true;

    return summary;
}

eeq::core::TimerMacroRunner::Callbacks MainComponent::makeMacroCallbacks()
{
    eeq::core::TimerMacroRunner::Callbacks cb;
    cb.isDeviceHealthy = [this] { return ! engine.checkInputHealth (juce::Time::getMillisecondCounter()); };
    cb.startMeasurement = [this] (const eeq::core::MacroStep& step)
    {
        if (step.mode == eeq::core::MacroStep::Mode::transferFunction)
        {
            engine.getMeasurement().setMtwEnabled (true);
            engine.getMeasurement().startMeasurement();
        }
        else // rtaSpl
        {
            // RTA/SPL 測定の場合は測定設定・SPL 計測開始（または計測中維持）
            // ここではメインの SPL 解析器は常時動作しているため、特に何もしない
            // 必要に応じて RtaSplTab の設定を適用することもできる
        }
    };
    cb.stopMeasurement = [this] { engine.getMeasurement().stopMeasurement(); };
    cb.startExcitation = [this] (float levelDb) { engine.setNoiseLevelDb (levelDb); engine.startExcitation(); };
    cb.stopExcitation = [this] { engine.stopExcitation(); };
    cb.saveSnapshot = [this] (const eeq::core::MacroStep& step)
    {
        // SnapshotService::saveSnapshot を用いてスナップショット保存
        auto latest = context.latestDisplayFrame();
        if (latest != nullptr && latest->averages > 0)
        {
            std::array<juce::Colour, 6> palette = {
                theme::get (theme::ColourId::snapshotPalette1),
                theme::get (theme::ColourId::snapshotPalette2),
                theme::get (theme::ColourId::snapshotPalette3),
                theme::get (theme::ColourId::snapshotPalette4),
                theme::get (theme::ColourId::snapshotPalette5),
                theme::get (theme::ColourId::snapshotPalette6)
            };

            eeq::core::SnapshotService::Request req;
            req.name = step.name.isEmpty() ? juce::String (u8"マクロ ") + juce::Time::getCurrentTime().formatted ("%H:%M:%S") : step.name;
            req.micPoint = juce::String (u8"マクロ自動保存");
            req.systemName = uiState.currentSystemName;
            req.temperatureC = uiState.airTemperatureC.load();
            req.delaySamples = uiState.appliedDelaySamples.load();
            req.frame = *latest;
            req.micCalibration = uiState.micCalibration.get();
            req.loopbackEnabled = uiState.loopbackEnabled.load();
            req.referenceMode = context.currentReferenceMode();
            req.palette = palette;
            req.snapshotVersion = &uiState.snapshotVersion;

            const auto result = eeq::core::SnapshotService::saveSnapshot (project, context.correction, req);
            if (! result.ok)
            {
                eeq::log::write ("macro snapshot save failed: " + result.error);
            }
        }
    };
    return cb;
}
