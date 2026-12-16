# タスク指示書: T048-wave2b2-ui-dialogs-part2

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `sakura/preview/GLM-5.3-Flash`（`~/.orchestra-eval/model-notes.md` より、単独 1 枠での新規モジュール・既存コア小修正において精度とコンパイル通過率が極めて高いため選定）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#181` Part 3（`#75`, `#76`, `#78`, `#79`）、`#189` §5

## 1. 目的と完了条件
- 目的:
  1. `MultiChannelSplMonitor::processBlock` をオーディオスレッド安全（ノンブロッキング `try_to_lock`）にする。
  2. 多チャンネル SPL 監視・警報・PDF エクスポート＋読み取り専用 LAN SPL WebViewer ダイアログ（`MultiSplWebDialog`）を新規実装する。
  3. マルチポイント同時測定管理＋タイマーマクロ実行ダイアログ（`MultiMeasureMacroDialog`）を新規実装する。
- 完了条件:
  - [ ] `src/DSP/MultiChannelSplMonitor.h`:
    - `processBlock(...)` 内の `const std::lock_guard<std::mutex> sl (lock);` を `std::unique_lock<std::mutex> ul (lock, std::try_to_lock); if (! ul.owns_lock()) return;` に変更する（他のメソッドは変更しない）。
  - [ ] `src/UI/MultiSplWebDialog.h` & `src/UI/MultiSplWebDialog.cpp` を新規作成し、`namespace eeq::ui` に `MultiSplWebDialogContent`（`public juce::Component, private juce::Timer`）を実装する（`#75` & `#76`）:
    - コンストラクタ: `(eeq::audio::AudioEngine& engine, eeq::dsp::MultiChannelSplMonitor& monitor, eeq::automation::SplWebViewerServer& webServer, juce::PropertiesFile* settings)`
    - 上段（**#75 多チャンネル SPL 監視・警報・PDF**）:
      - 8 チャンネル行（`Viewport` 内スクロール可）: 有効トグル、入力 ch (`1..16`)、ラベル、校正オフセット dB、重み付け (`A`/`C`/`Z`)、時定数 (`Slow`/`Fast`)、警報しきい値 dB（ヒステリシス解除値 = `threshold - 3.0`）、リアルタイムバー＋`Current / Leq1m / Leq15m / Peak`＋`OK`/`ALARM` 表示（10 Hz タイマー更新）
      - ボタン: `設定適用`（`monitor.configure(engine.getCurrentSampleRate(), configs)`）、`リセット`（`monitor.resetAll()`）、`PDF エクスポート...`（`juce::FileChooser` 非同期保存 → `monitor.exportPdfReport(file)`、エラー時は `AlertWindow` 表示）
    - 下段（**#76 読み取り専用 LAN SPL WebViewer**）:
      - セキュリティ注記: `既定 OFF・GET 専用・認証トークン必須（読み取り専用）`
      - ポート入力（既定 `18765`）、バインドアドレス選択（`127.0.0.1 (ローカル)` / `0.0.0.0 (LAN 公開)`）、アクセストークン入力（空なら初回表示時に 16 桁ランダム hex を自動生成）、`トークン再生成` ボタン
      - `開始` / `停止` トグルボタン: トークンが空なら開始を拒否してエラー表示。開始時は `monitor.toJsonVar()`（`channels` が空のときは `engine.getSplAnalyzer()` の現在値スナップショットもフォールバックで返す）を返す `SnapshotProvider` を渡して `webServer.start (port, provider, token, bindAddr)` を呼ぶ
      - 稼働中の URL 表示（`0.0.0.0` のときは `juce::IPAddress::getAllAddresses(false)` からループバック以外の IPv4 を優先表示、無ければ `127.0.0.1`、`http://<ip>:<port>/?token=<token>`）と `URL コピー` ボタン
    - `static void show (juce::Component* parent, eeq::audio::AudioEngine& engine, eeq::dsp::MultiChannelSplMonitor& monitor, eeq::automation::SplWebViewerServer& webServer, juce::PropertiesFile* settings);`（約 780×660）
  - [ ] `src/UI/MultiMeasureMacroDialog.h` & `src/UI/MultiMeasureMacroDialog.cpp` を新規作成し、`namespace eeq::ui` に `MultiMeasureMacroDialogContent`（`public juce::Component, private juce::Timer`）を実装する（`#78` & `#79`）:
    - コンストラクタ: `(eeq::audio::AudioEngine& engine, eeq::dsp::MultiMeasurementManager& manager, eeq::core::TimerMacroRunner& runner, eeq::core::MacroDefinition& macroDef, std::function<eeq::core::TimerMacroRunner::Callbacks()> makeCallbacks, juce::PropertiesFile* settings)`
    - `juce::TabbedComponent` で 2 タブ構成:
      - タブ 1（`マルチ測定 (#78)`）:
        - 上部サマリ: `稼働エンジン: X / Y (上限 8)  推定 CPU 負荷: Z.Z%`（10 Hz 更新）
        - 追加フォーム: 名前入力、Ref ch (`内部参照 (-1)`, `In 1..16`)、Meas ch (`In 1..16`)、FFT (`4096`/`8192`/`16384`)、MTW トグル、`スロット追加`（`manager.addEngine(...)`）、`全て開始`、`全て停止`
        - スロット一覧（`Viewport` 内）: 名前、Ref/Meas、平均回数 (`getAverages`)、SPL (`getSplSnapshot`)、`開始`/`停止`、`一時停止`/`再開`、`削除` ボタン
      - タブ 2（`タイマーマクロ (#79)`）:
        - 安全確認付き全体オプトイン: `全体の発音許可 (globalAllowExcitation)` トグル（既定 OFF。ON にする際は `juce::AlertWindow::showOkCancelBox` で確認し、キャンセル時は OFF に戻す）
        - ステップ追加・編集: ステップ名、モード (`伝達関数` / `RTA・SPL`)、秒数、FFT、個別発音許可 (`allowExcitation` — `globalAllowExcitation && step.allowExcitation` 両方 ON のときのみ発音する旨を注記)、レベル dB (`-60..-6`)、完了時スナップショット保存トグル、`ステップ追加`、`選択/末尾削除`
        - 操作バー: `開始`（`runner.start(macroDef, makeCallbacks(), err)`）、`一時停止`/`再開`、`緊急停止`（赤ボタン、`runner.abort(...)`）、`設定保存`（`PropertiesFile` の `"timerMacroDefinitionJson"` へ `macroDef.toVar()` を保存）
        - 進行表示（10 Hz 更新）: 状態、ステップ `i / N`、残り秒数、プログレスバー（`runner.progress()`）、失敗/中断理由
    - `static void show (...);`（約 760×620）
  - [ ] `.orchestra/reports/T048-wave2b2-ui-dialogs-part2.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/DSP/MultiChannelSplMonitor.h`（`processBlock` のロックを `try_to_lock` へ変更する箇所のみ）
  - `src/UI/MultiSplWebDialog.h`
  - `src/UI/MultiSplWebDialog.cpp`
  - `src/UI/MultiMeasureMacroDialog.h`
  - `src/UI/MultiMeasureMacroDialog.cpp`
  - `.orchestra/reports/T048-wave2b2-ui-dialogs-part2.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/DSP/MultiChannelSplMonitor.h`
  - `src/Automation/SplWebViewerServer.h` / `.cpp`
  - `src/DSP/MultiMeasurementManager.h`
  - `src/Core/TimerMacroRunner.h`
  - `src/UI/Theme.h`, `src/UI/Buttons.h`
- 制約:
  - **このタスク内では `cmake` / `make` / `ninja` を実行しないこと**。
  - 日本語文字列には必ず C++20 `u8"..."` を使用し、`juce::String (u8"...")` で構築すること。
  - ダイアログが開いている最中に閉じる・親破棄が起きてもクラッシュしないよう、ファイル選択や `AlertWindow` の非同期コールバックでは `juce::Component::SafePointer<...>` を使用すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T048-wave2b2-ui-dialogs-part2.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T048-wave2b2-ui-dialogs-part2.md` を作成して終了すること。
