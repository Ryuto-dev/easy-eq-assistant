# タスク指示書: T050-wave2bc-ui-wiring

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、ビルド無し統合配線タスクを高速・安定完遂できるため選定）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#188` / `#189` §4.5、`#181` Part 3（`#75`–`#79`）

## 1. 目的と完了条件
- 目的:
  Wave 2C (`AoipDialogContent`) および Wave 2B-2 (`OutputRoutingDialogContent`, `MultiSplWebDialogContent`, `MultiMeasureMacroDialogContent`) を `TopBar`、`RtaSplTab`、`MainComponent` へ結線する。
- 完了条件:
  - [ ] `src/UI/TopBar.h` & `src/UI/TopBar.cpp`:
    - `preferredHeight` (232) および `1100×700` レイアウトを崩さないこと。
    - public コールバックを追加: `std::function<void()> onOutputRoutingRequested;`, `std::function<void()> onMultiMeasureMacroRequested;`
    - `channels` 列の空き 4 行目に `aoipTitle`（`u8"ネットワーク"`）と `aoipButton`（初期文言 `u8"Dante / AES67: OFF"`）を配置する。クリックで `AoipDialogContent::show (this, engine)` を開く。`timerTick()` で `engine.isAoipActive()` に応じて `Dante / AES67: 稼働中` / `Dante / AES67: OFF` を同期する（文言変化時のみ `setButtonText`）。
    - `channelsTitleArea` 右端にコンパクトなゴーストボタン `outputRoutingButton`（`u8"出力トリム"`、`removeFromRight (88)`）を配置し、クリックで `onOutputRoutingRequested` を呼ぶ。
    - `levelsTitleArea` 右端にコンパクトなゴーストボタン `multiMacroButton`（`u8"マルチ/マクロ"`、`removeFromRight (104)`）を配置し、クリックで `onMultiMeasureMacroRequested` を呼ぶ。
  - [ ] `src/UI/RtaSplTab.h` & `src/UI/RtaSplTab.cpp`:
    - public コールバックを追加: `std::function<void()> onMultiSplRequested;`, `std::function<juce::String()> getMultiSplStatusText;`
    - 右カラム（`rightViewport` 内の `rightContent`）の末尾にコンパクトなカード（または SPL カード下部）を追加し、`multiSplButton`（`u8"多ch SPL / WebViewer..."`）と状態ラベル `multiSplStatusLabel` を配置する。`contentH` を拡張して `1100×700` でもスクロールで崩れないようにすること。
    - `timerTick()` で `getMultiSplStatusText` の戻り値を `multiSplStatusLabel` に反映（変化時のみ更新）。
  - [ ] `src/MainComponent.h` & `src/MainComponent.cpp`:
    - 新規メンバを追加（ヘッダ include を適切に追加）:
      - `eeq::dsp::MultiChannelSplMonitor multiSplMonitor;`
      - `eeq::automation::SplWebViewerServer splWebViewer;`
      - `eeq::dsp::MultiMeasurementManager multiMeasurementManager;`
      - `eeq::core::TimerMacroRunner timerMacroRunner;`
      - `eeq::core::MacroDefinition timerMacroDef;`
      - `double lastMacroTickSec = 0.0;`
      - ヘルパメソッド `eeq::core::TimerMacroRunner::Callbacks makeMacroCallbacks();`
    - コンストラクタ:
      - `engine.setMultiChannelSplMonitor (&multiSplMonitor);`
      - `engine.setMultiMeasurementManager (&multiMeasurementManager);`
      - `PropertiesFile` のキー `"timerMacroDefinitionJson"` が存在すれば `MacroDefinition::fromVar (juce::JSON::parse (...))` で復元し、安全のため起動時は必ず `timerMacroDef.globalAllowExcitation = false;` にリセットする。
      - `setupPage.getDevicePanel().onOutputRoutingRequested` → `OutputRoutingDialogContent::show (this, engine, appPropertiesStorage.properties.getUserSettings());`
      - `setupPage.getDevicePanel().onMultiMeasureMacroRequested` → `MultiMeasureMacroDialogContent::show (this, engine, multiMeasurementManager, timerMacroRunner, timerMacroDef, [this] { return makeMacroCallbacks(); }, appPropertiesStorage.properties.getUserSettings());`
      - `rtaSplTab.onMultiSplRequested` → `MultiSplWebDialogContent::show (this, engine, multiSplMonitor, splWebViewer, appPropertiesStorage.properties.getUserSettings());`
      - `rtaSplTab.getMultiSplStatusText` → `splWebViewer.isRunning()`（ポート番号表示）と `multiSplMonitor.snapshotAll()` の警報チャンネル数を返す。
    - `makeMacroCallbacks()` 実装:
      - `isDeviceHealthy`: `[this] { return ! engine.checkInputHealth (juce::Time::getMillisecondCounter()); }`
      - `startMeasurement`: `step.mode == MacroStep::Mode::transferFunction` のときは `engine.getMeasurement().setMtwEnabled(true); engine.getMeasurement().startMeasurement();`、`rtaSpl` のときは測定設定・SPL 計測開始（または計測中維持）
      - `stopMeasurement`: `[this] { engine.getMeasurement().stopMeasurement(); }`
      - `startExcitation`: `[this] (float levelDb) { engine.setNoiseLevelDb (levelDb); engine.startExcitation(); }`
      - `stopExcitation`: `[this] { engine.stopExcitation(); }`
      - `saveSnapshot`: `SnapshotService::saveSnapshot` を用いてスナップショット保存（`snapshotPalette1..6`, `uiState.micCalibration.get()`, `uiState.loopbackEnabled.load()`, `context.currentReferenceMode()`, `&uiState.snapshotVersion`）
    - `~MainComponent()`:
      - `timerMacroRunner` が `running` / `paused` なら即座に `abort (juce::String (u8"アプリ終了"), makeMacroCallbacks())`
      - `splWebViewer.stop();`
      - `multiMeasurementManager.stopAll();`
      - `engine.setMultiChannelSplMonitor (nullptr);`
      - `engine.setMultiMeasurementManager (nullptr);`
      - `engine.stopAoip();`
      をメンバー破棄前（かつ `engine.fadeOutAndWait(400)` 周辺）で確実に呼ぶこと。
    - `timerCallback()`:
      - `juce::Time::getMillisecondCounterHiRes() * 0.001` から経過 `dt` を算出し、`timerMacroRunner.state() == eeq::core::TimerMacroRunner::State::running` なら `timerMacroRunner.advance (dt, makeMacroCallbacks())` を呼ぶ。
    - `handleEscapeKey()`:
      - 緊急停止分岐（本番モード・モーダル Shift+Esc・通常 Esc）の 3 箇所すべてで、`timerMacroRunner.state() == running || paused` なら `timerMacroRunner.abort (juce::String (u8"Esc 緊急停止"), makeMacroCallbacks())` を実行する。
    - `getMenuBarNames()` / `getMenuForIndex()` / `menuItemSelected()`:
      - 第 2 トップレベルメニュー `juce::String (u8"拡張ツール")` を追加し、ID 101..105 を割り当ててそれぞれ `AoipDialogContent::show`, `OutputRoutingDialogContent::show`, `MultiSplWebDialogContent::show`, `MultiMeasureMacroDialogContent::show`（マルチ測定・マクロ）を開く。
  - [ ] `.orchestra/reports/T050-wave2bc-ui-wiring.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/TopBar.h`
  - `src/UI/TopBar.cpp`
  - `src/UI/RtaSplTab.h`
  - `src/UI/RtaSplTab.cpp`
  - `src/MainComponent.h`
  - `src/MainComponent.cpp`
  - `.orchestra/reports/T050-wave2bc-ui-wiring.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`AudioEngine.*`, `CMakeLists.txt`, `AoipDialog.*` 等は触らない）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/UI/AoipDialog.h`
  - `src/UI/OutputRoutingDialog.h`
  - `src/UI/MultiSplWebDialog.h`
  - `src/UI/MultiMeasureMacroDialog.h`
  - `src/Core/SnapshotService.h`
- 制約:
  - **このタスク内では `cmake` / `make` / `ninja` によるビルドやテストを実行しないこと**。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使用すること。
  - `TopBar.h` で `preferredHeight = 232` を変更しないこと。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T050-wave2bc-ui-wiring.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T050-wave2bc-ui-wiring.md` を作成して終了すること。
