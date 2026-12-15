#include "BottomBar.h"

#include <thread>

#include <cmath>

#include "../Core/Log.h"
#include "../DSP/SweepGenerator.h"
#include "Buttons.h"
#include "Strings.h"

namespace eeq::ui
{

// 発振ボタンのラベル用: 現在の励起ソース名（短縮表記。仕様 §2.3 の例に合わせる）
static juce::String shortSourceName (eeq::audio::AudioEngine::ExcitationSource source)
{
    using Source = eeq::audio::AudioEngine::ExcitationSource;

    switch (source)
    {
        case Source::sweep:       return juce::String (u8"スイープ");
        case Source::wavFile:     return juce::String (u8"WAV");
        case Source::external:    return juce::String (u8"外部入力");
        case Source::tone1k:      return juce::String (u8"1kHzトーン");
        case Source::bandNoise1k:     return juce::String (u8"1kHz帯域");
        case Source::mNoise:          return juce::String (u8"M-noise");
        case Source::iecProgramNoise: return juce::String (u8"IEC番組");
        case Source::pinkNoise:
        default:                      return juce::String (u8"ピンクノイズ");
    }
}

BottomBar::BottomBar (eeq::audio::AudioEngine& engineIn)
    : engine (engineIn)
{
    styleAccentButton (measurementButton);
    measurementButton.setButtonText (strings::measurementStartButton);
    measurementButton.onClick = [this]
    {
        auto& measurement = engine.getMeasurement();

        // Space キーと同じ動作: 測定だけを開始/停止し、発振器には触れない
        if (measurement.isMeasuring())
            measurement.stopMeasurement();
        else
            measurement.startMeasurement();
    };
    addAndMakeVisible (measurementButton);

    styleButton (pauseButton);
    pauseButton.setButtonText (juce::String (u8"一時停止"));
    pauseButton.setTooltip (juce::String (u8"蓄積データを保持したまま測定を一時停止 / 再開します（励起音には触れません）"));
    pauseButton.onClick = [this]
    {
        auto& measurement = engine.getMeasurement();
        if (measurement.isPaused())
            measurement.resumeMeasurement();
        else if (measurement.isMeasuring())
            measurement.pauseMeasurement();
    };
    addAndMakeVisible (pauseButton);

    styleButton (resetButton);
    resetButton.setButtonText (strings::transportReset);
    resetButton.onClick = [this]
    {
        engine.getMeasurement().resetAverages();
        engine.clearClipLatches();
    };
    addAndMakeVisible (resetButton);

    styleButton (snapshotButton);
    snapshotButton.setButtonText (strings::transportSave);
    snapshotButton.onClick = [this]
    {
        if (onSnapshotRequested != nullptr)
            onSnapshotRequested();
    };
    addAndMakeVisible (snapshotButton);

    styleButton (delayButton);
    delayButton.setButtonText (strings::transportDelay);
    delayButton.setTooltip (strings::delayMeasureTooltip);
    delayButton.onClick = [this]
    {
        if (onDelayMeasureRequested != nullptr)
            onDelayMeasureRequested();
    };
    addAndMakeVisible (delayButton);

    styleButton (calibrationButton);
    calibrationButton.setButtonText (strings::calibrationButton);
    calibrationButton.onClick = [this]
    {
        if (onCalibrationRequested != nullptr)
            onCalibrationRequested();
    };
    addChildComponent (calibrationButton); // 校正は「準備」画面の確認リストから開く

    // 全停止（Esc と同じ。どの画面でも右下の同じ位置にある）
    styleDangerButton (stopAllButton);
    stopAllButton.setButtonText (strings::stopAllButton);
    stopAllButton.onClick = [this]
    {
        resetOverLimitConfirmation(); // 停止後は上限確認からやり直す
        eeq::log::write ("excitation: stop-all clicked");
        engine.emergencyStop();
    };
    addAndMakeVisible (stopAllButton);

    // 励起信号（仕様 3.2）: ピンクノイズ（既定）/ スイープ / WAV / 外部入力のみ
    styleCombo (excitationCombo);
    excitationCombo.addItem (strings::excitationPinkNoise, 1);
    excitationCombo.addItem (strings::excitationSweep, 2);
    excitationCombo.addItem (strings::excitationWav, 3);
    excitationCombo.addItem (strings::excitationExternal, 4);
    excitationCombo.addItem (juce::String (u8"M-noise (AES75)"), 7);
    excitationCombo.addItem (juce::String (u8"IEC プログラムノイズ"), 8);
    // 校正用の信号は各タブが切り替える。表示だけに使い、ここからは選ばせない
    excitationCombo.addItem (strings::excitationCalTone, 5);
    excitationCombo.addItem (strings::excitationCalBandNoise, 6);
    excitationCombo.setItemEnabled (5, false);
    excitationCombo.setItemEnabled (6, false);
    excitationCombo.setSelectedId (1, juce::dontSendNotification);
    excitationCombo.onChange = [this] { applyExcitationSource (excitationCombo.getSelectedId()); };
    addAndMakeVisible (excitationCombo);

    styleAccentButton (noiseButton);
    noiseButton.setButtonText (strings::startNoiseButton);
    noiseButton.onClick = [this]
    {
        if (engine.isNoiseAudible())
        {
            eeq::log::write ("excitation button: stop clicked");
            engine.stopExcitation();
        }
        else
        {
            eeq::log::write ("excitation button: start clicked");
            engine.startExcitation();
        }
    };
    addAndMakeVisible (noiseButton);

    levelTitle.setText (strings::outputLevelLabel, juce::dontSendNotification);
    levelTitle.setJustificationType (juce::Justification::centredRight);
    styleLabel (levelTitle);
    addAndMakeVisible (levelTitle);

    styleSlider (levelSlider);
    // 上限は「クリップしない最大 RMS」: ピンクノイズのクレスト（約 14.3 dB）ぶんの
    // 余裕を残す。これを超えると生成器の出力が天井でクリップし、
    // 測定そのものが歪むため、スライダーで入れられないようにする
    levelSlider.setRange (-60.0,
                          (double) eeq::audio::AudioEngine::maxSafeNoiseLevelDbForCeiling (engine.getOutputCeilingDb()),
                          0.5);
    levelSlider.setValue (engine.getNoiseLevelDb(), juce::dontSendNotification);
    levelSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 84, 28);
    levelSlider.setTextValueSuffix (" dBFS");
    levelSlider.addListener (this);
    addAndMakeVisible (levelSlider);

    // 発振中インジケータ: 常時目立つ表示（赤地に白抜き）
    oscillatorActiveLabel.setText (strings::oscillatorActiveLabel, juce::dontSendNotification);
    oscillatorActiveLabel.setColour (juce::Label::textColourId, juce::Colours::white);
    oscillatorActiveLabel.setColour (juce::Label::backgroundColourId, theme::get (theme::ColourId::danger));
    oscillatorActiveLabel.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
    oscillatorActiveLabel.setJustificationType (juce::Justification::centred);
    oscillatorActiveLabel.setInterceptsMouseClicks (false, false);
    oscillatorActiveLabel.setVisible (false);
    addAndMakeVisible (oscillatorActiveLabel);

    // ショートカットヒント
    shortcutsLabel.setText (strings::shortcutsHint, juce::dontSendNotification);
    shortcutsLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    shortcutsLabel.setFont (juce::Font (juce::FontOptions (12.0f)));
    shortcutsLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (shortcutsLabel);

    statusLabel.setColour (juce::Label::textColourId, theme::get (theme::ColourId::textDim));
    statusLabel.setFont (juce::Font (juce::FontOptions (12.0f)));
    statusLabel.setMinimumHorizontalScale (0.8f);
    statusLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (statusLabel);
}

void BottomBar::applyExcitationSource (int comboId)
{
    // 同じ項目の選び直しも受け付ける（表示とエンジンがずれていても選べば必ず反映される）
    lastExcitationId = comboId;
    resetOverLimitConfirmation(); // ソース切替後は出力レベル上限の確認からやり直す

    switch (comboId)
    {
        case 2:
        {
            // ログスイープ（既定 10 秒。長さは IR・遅延タブで変えられる。仕様 3.2: 2〜30秒）
            // ピーク1.0で生成する。レベル設定はオーディオスレッドが
            // 実効RMS基準で一括して掛けるので、ここで焼き込まない
            const auto sampleRate = engine.getCurrentSampleRate();
            auto sweep = eeq::dsp::LogSweepGenerator::generate (sampleRate, 10.0, 20.0, 20000.0, 1.0f);
            engine.setSweep (std::move (sweep));
            break;
        }

        case 3:
        {
            // W5-4 / A-9: WAV 選択ダイアログ（iCloud Drive 等）は macOS のネイティブ
            // メッセージループを止めることがある。発振中に開くと UI watchdog の誤発動や
            // 状態競合を招くため、安全側で先に止めてから開く
            if (engine.isExcitationAudible())
            {
                engine.stopExcitation();
                eeq::log::write ("excitation: stopped before WAV file chooser");
            }

            // WAVファイルを選んで読み込む
            auto chooser = std::make_shared<juce::FileChooser> (strings::wavFileChooserTitle,
                                                                juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                                "*.wav;*.aiff;*.aif");
            juce::Component::SafePointer<BottomBar> safeThis { this };
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [safeThis, chooser] (const juce::FileChooser& fc)
                {
                    if (safeThis == nullptr)
                        return;

                    const auto file = fc.getResult();

                    if (file == juce::File())
                    {
                        // キャンセル: 元の選択へ安全に戻す（発振は停止したまま。必要なら N で再開）
                        safeThis->lastExcitationId = 1;
                        safeThis->excitationCombo.setSelectedId (1, juce::sendNotificationSync);
                        eeq::log::write ("excitation: WAV file chooser cancelled; restored pink noise source");
                        return;
                    }

                    // 読み込みは別スレッドで行う
                    safeThis->loadingWav = true;
                    safeThis->loadingWavName = file.getFileName();
                    const auto deviceRate = safeThis->engine.getCurrentSampleRate();
                    juce::Component::SafePointer<BottomBar> safeThis2 { safeThis };

                    std::thread ([safeThis2, file, deviceRate]
                    {
                        auto samples = std::make_shared<std::vector<float>>();
                        juce::String error, summary;
                        const auto ok = eeq::audio::AudioEngine::decodeWavExcitation (file, deviceRate, *samples, error, summary);

                        juce::MessageManager::callAsync ([safeThis2, ok, samples, error, summary]
                        {
                            if (safeThis2 == nullptr)
                                return;

                            safeThis2->loadingWav = false;

                            if (! ok)
                            {
                                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                    strings::wavLoadFailed, error, strings::okButton, nullptr, nullptr);
                                safeThis2->lastExcitationId = 1;
                                safeThis2->excitationCombo.setSelectedId (1, juce::sendNotificationSync);
                                eeq::log::write ("excitation: WAV load failed; restored pink noise source");
                                return;
                            }

                            safeThis2->engine.publishWavExcitation (std::move (*samples), summary);
                            safeThis2->loadedWavName = safeThis2->loadingWavName;
                        });
                    }).detach();
                });
            break;
        }

        case 4:
            engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::external);
            break;

        case 7:
            engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::mNoise);
            break;

        case 8:
            engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::iecProgramNoise);
            break;

        case 1:
        default:
            engine.setExcitationSource (eeq::audio::AudioEngine::ExcitationSource::pinkNoise);
            break;
    }
}

void BottomBar::update()
{
    const auto audible = engine.isNoiseAudible();

    // 発振ボタンのラベルに現在の励起ソース名を反映（仕様 §2.3）
    const auto sourceName = shortSourceName (engine.getExcitationSource());

    const auto noiseButtonText = loadingWav ? strings::transportWavLoading
                                           : sourceName + juce::String (u8"  N");
    noiseButton.setButtonText (noiseButtonText);
    noiseButton.setEnabled (! loadingWav);
    noiseButton.setToggleState (audible, juce::dontSendNotification); // ON の間はアクセント色で塗る

    // 発振中インジケータ: レベルとソースも出す
    oscillatorActiveLabel.setVisible (false); // 出力中の表示は上のステータス帯と発振ボタンの色で示す

    if (audible)
    {
        const auto text = outputStatusText (engine);

        if (oscillatorActiveLabel.getText() != text)
            oscillatorActiveLabel.setText (text, juce::dontSendNotification);
    }

    // 各タブがソースを切り替えても表示を追従させる
    const auto sourceId = comboIdForSource (engine.getExcitationSource());

    if (sourceId != excitationCombo.getSelectedId() && ! excitationCombo.isPopupActive() && ! loadingWav)
    {
        excitationCombo.setSelectedId (sourceId, juce::dontSendNotification);
        lastExcitationId = sourceId;
    }

    const auto measuring = engine.getMeasurement().isMeasuring();
    const auto paused = engine.getMeasurement().isPaused();
    measurementButton.setButtonText (measuring ? strings::transportMeasureOn : strings::transportMeasureOff);
    measurementButton.setToggleState (measuring, juce::dontSendNotification);
    pauseButton.setEnabled (measuring || paused);
    pauseButton.setButtonText (paused ? juce::String (u8"再開") : juce::String (u8"一時停止"));
    pauseButton.setToggleState (paused, juce::dontSendNotification);

    // C-2: 出力天井（テスト中の一時天井を含む）が変わったら、スライダーの上限を
    // 「天井でクリップしない最大 RMS」へ追従させる。ドラッグ中は範囲を書き換えない
    const auto ceilingDb = engine.getOutputCeilingDb();

    if (! levelSlider.isMouseButtonDown() && std::abs (ceilingDb - lastCeilingDb) > 1.0e-4f)
    {
        lastCeilingDb = ceilingDb;
        const auto maxSafe = (double) eeq::audio::AudioEngine::maxSafeNoiseLevelDbForCeiling (ceilingDb);

        updatingSliderRange = true;
        levelSlider.setRange (-60.0, juce::jmax (-60.0, maxSafe), 0.5);

        // 現在値が新しい上限を超えていたら下げる（通知しない。無限再帰・確認ダイアログを避ける）
        if (levelSlider.getValue() > maxSafe)
            levelSlider.setValue (maxSafe, juce::dontSendNotification);

        updatingSliderRange = false;
    }

    // 出力レベルは他タブからも変更されるため、ドラッグ中に
    // なければエンジンの現在値へ同期する
    if (! levelSlider.isMouseButtonDown()
        && std::abs (levelSlider.getValue() - (double) engine.getNoiseLevelDb()) > 0.01)
        levelSlider.setValue ((double) engine.getNoiseLevelDb(), juce::dontSendNotification);
}

void BottomBar::setStatusText (const juce::String& text)
{
    if (statusLabel.getText() != text)
        statusLabel.setText (text, juce::dontSendNotification);
}

void BottomBar::paint (juce::Graphics& g)
{
    g.setColour (theme::get (theme::ColourId::sidebarBackground));
    g.fillRect (getLocalBounds());

    // 区切り線
    g.setColour (theme::get (theme::ColourId::controlOutline));
    for (auto* c : { (juce::Component*) &excitationCombo, (juce::Component*) &delayButton })
        g.fillRect (c->getX() - 11, getHeight() / 2 - 12, 1, 24);
    g.setColour (theme::get (theme::ColourId::controlOutline));
    g.fillRect (getLocalBounds().removeFromTop (1));
}

int BottomBar::comboIdForSource (eeq::audio::AudioEngine::ExcitationSource source) noexcept
{
    using Source = eeq::audio::AudioEngine::ExcitationSource;

    switch (source)
    {
        case Source::sweep:       return 2;
        case Source::wavFile:     return 3;
        case Source::external:    return 4;
        case Source::tone1k:          return 5;
        case Source::bandNoise1k:     return 6;
        case Source::mNoise:          return 7;
        case Source::iecProgramNoise: return 8;
        case Source::pinkNoise:
        default:                      return 1;
    }
}

juce::String BottomBar::outputStatusText (const eeq::audio::AudioEngine& engine)
{
    return juce::String (u8"● ") + strings::oscillatorActiveLabel + "  " + juce::String (engine.getNoiseLevelDb(), 1)
         + " dBFS  " + shortSourceName (engine.getExcitationSource());
}

void BottomBar::resized()
{
    // 1 段の操作バー（仕様 §2.3）:
    // [測定 Space][リセット R] | [信号][発振 N][レベル────(最小140px)────] | [遅延 D][保存 S]   状態表示   [■ 全停止 Esc]
    auto row = getLocalBounds().reduced (14, 0);
    const auto h = 36;

    auto place = [&row, h] (juce::Component& c, int width, int gapAfter)
    {
        c.setBounds (row.removeFromLeft (width).withSizeKeepingCentre (width, h));
        row.removeFromLeft (gapAfter);
    };

    // 最小幅（1100px）でも重ならないよう、幅に合わせて縮める（下限 0.75 で視認性と余裕を確保）
    const auto scale = juce::jlimit (0.75f, 1.0f, (float) getWidth() / 1500.0f);
    auto w = [scale] (int width) { return (int) std::round ((float) width * scale); };

    // 右端固定: 全停止 Esc ボタン（赤強調、幅 112px 固定）
    stopAllButton.setBounds (row.removeFromRight (112).withSizeKeepingCentre (112, h));
    row.removeFromRight (16);

    place (measurementButton, w (120), 6);
    place (pauseButton, w (82), 6);
    place (resetButton, w (94), w (18));
    place (excitationCombo, w (128), 6);
    place (noiseButton, w (128), 10);

    // levelSlider 最小幅 140px を保証（1100px 時は右側の通知テキストを優先縮小）
    const int minSliderWidth = 140;
    const auto sliderWidth = juce::jmax (minSliderWidth, getWidth() >= 1400 ? 230 : w (180));
    levelSlider.setBounds (row.removeFromLeft (sliderWidth).withSizeKeepingCentre (sliderWidth, h));
    row.removeFromLeft (w (18));

    place (delayButton, w (92), 6);
    place (snapshotButton, w (92), 14);

    levelTitle.setVisible (false);
    shortcutsLabel.setVisible (false); // キーはボタンの文字に入れた。一覧はナビの「キー一覧」
    statusLabel.setBounds (row);
    oscillatorActiveLabel.setBounds ({});
}

void BottomBar::sliderValueChanged (juce::Slider* slider)
{
    if (slider != &levelSlider)
        return;

    // update() が天井に合わせて範囲・値を調整している間の通知は無視する（C-2）
    if (updatingSliderRange)
        return;

    const auto value = (float) levelSlider.getValue();
    const auto limit = eeq::audio::AudioEngine::outputLevelLimitDb;

    if (value <= limit)
    {
        overLimitConfirmed = false;
        engine.setNoiseLevelDb (value);
        return;
    }

    // 上限超え：未承認ならエンジンへは適用せず、スライダー値だけ動かす
    // ドラッグ中は limit でクランプした値を出しておく（音が出ないように）
    if (! overLimitConfirmed)
    {
        if (levelSlider.isMouseButtonDown())
            engine.setNoiseLevelDb (limit);
        else
            confirmOverLimitIfNeeded();
    }
    else
    {
        // 承認済みならそのまま適用
        engine.setNoiseLevelDb (value);
    }
}

void BottomBar::sliderDragEnded (juce::Slider* slider)
{
    if (slider == &levelSlider)
        confirmOverLimitIfNeeded();
}

void BottomBar::confirmOverLimitIfNeeded()
{
    const auto value = (float) levelSlider.getValue();
    const auto limit = eeq::audio::AudioEngine::outputLevelLimitDb;

    if (value <= limit || overLimitConfirmed || dialogOpen)
        return;

    dialogOpen = true;
    juce::Component::SafePointer<BottomBar> safeThis { this };

    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon,
        strings::overLimitTitle, strings::overLimitMessage,
        strings::overLimitOk, strings::overLimitCancel, this,
        juce::ModalCallbackFunction::create ([safeThis, value, limit] (int result) mutable
        {
            if (safeThis == nullptr)
                return;

            safeThis->dialogOpen = false;

            if (result == 0)
            {
                // キャンセル：−20 dBFS に戻す
                safeThis->levelSlider.setValue ((double) limit, juce::sendNotificationSync);
            }
            else
            {
                // OK：承認フラグを立てて、エンジンへ適用
                safeThis->overLimitConfirmed = true;
                safeThis->engine.setNoiseLevelDb (value);
            }
        }));
}

} // namespace eeq::ui