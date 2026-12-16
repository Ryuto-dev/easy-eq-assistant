# タスク指示書: T051b-fix-multispl-and-macro-dialogs

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free`（`~/.orchestra-eval/model-notes.md` より、4 ファイルの UI クラス修正を高速に完遂できるため選定）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#181` Part 3 (`#75`, `#76`, `#78`, `#79`)

## 1. 目的と完了条件
- 目的:
  `T048` で作成した `MultiSplWebDialog` と `MultiMeasureMacroDialog` のコンパイルエラー（非ムーブ可能 JUCE ウィジェットの `std::vector` 格納・ヘッダ include 不足・`ProgressBar` 引数・ローカル `juce::Label` 破棄など）および UI 結線不具合を修正する。
- 完了条件:
  - [ ] `src/UI/MultiSplWebDialog.h` & `src/UI/MultiSplWebDialog.cpp`:
    - `std::vector<ChannelRowWidgets> channelRows;` を `juce::OwnedArray<ChannelRowWidgets>`（または `std::vector<std::unique_ptr<ChannelRowWidgets>>`）へ変更すること（JUCE ウィジェットはコピー・ムーブ不可のため）。
    - `build*` や `resized` 内でスタック上に生成して即破棄されていた `juce::Label` をすべてメンバ変数または `juce::OwnedArray<juce::Label>` にして `addAndMakeVisible` すること。
    - `juce::ProgressBar` が指す `double` 変数は各行（`ChannelRowWidgets` 内）のメンバ `double levelProgress = 0.0;` として `ProgressBar` より寿命が長いようにし、`timerCallback()` で `0.0..1.0` に正規化して更新すること。
    - `ComboBox::addItem` で ID `0` を一切使わないこと（必ず `>= 1`）。
    - 全ボタン（`設定適用`, `リセット`, `PDF エクスポート...`, `トークン再生成`, `開始/停止`, `URL コピー`）のコールバックが有効で、非同期 `FileChooser` 等では `juce::Component::SafePointer` を使うこと。
    - `MultiSplWebDialogContent::show(...)` のシグネチャは変更しないこと。
  - [ ] `src/UI/MultiMeasureMacroDialog.h` & `src/UI/MultiMeasureMacroDialog.cpp`:
    - `MultiMeasureMacroDialog.h` に `"Core/TimerMacroRunner.h"` と `"DSP/RtaSplAnalyzer.h"` を `#include` し、`TimerMacroRunner::Callbacks` と `std::optional<eeq::dsp::RtaSplAnalyzer::SplSnapshot>` がヘッダ単体で解決できるようにすること。
    - `std::vector<EngineRowWidgets>` と `std::vector<StepRowWidgets>` を `juce::OwnedArray<...>`（または `std::vector<std::unique_ptr<...>>`）へ変更すること。
    - スタック上のローカル `juce::Label`（`l`, `stateTitle`, `stepTitle`, `remTitle`, `progTitle`, `failTitle` 等）をすべてメンバ変数または `juce::OwnedArray<juce::Label>` に置き換え、`addAndMakeVisible` すること。
    - `progressBar`（`std::unique_ptr<juce::ProgressBar>`）にはメンバ `double macroProgressValue = 0.0;` を渡し、`timerCallback()` で `macroProgressValue = runner.progress();` を更新すること。
    - `ComboBox::addItem` で ID `0` を使わないこと（必ず `>= 1`）。
    - タブ1（マルチ測定）およびタブ2（タイマーマクロ）のすべてのボタン・トグルの動作、レイアウト（`760×620` 内での `TabbedComponent` + `Viewport` 配置）、および `AlertWindow` 非同期コールバックの `SafePointer` 保護を確認・修正すること。
    - `MultiMeasureMacroDialogContent::show(...)` のシグネチャは変更しないこと。
  - [ ] `.orchestra/reports/T051b-fix-multispl-and-macro-dialogs.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/MultiSplWebDialog.h`
  - `src/UI/MultiSplWebDialog.cpp`
  - `src/UI/MultiMeasureMacroDialog.h`
  - `src/UI/MultiMeasureMacroDialog.cpp`
  - `.orchestra/reports/T051b-fix-multispl-and-macro-dialogs.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/DSP/MultiChannelSplMonitor.h`
  - `src/Automation/SplWebViewerServer.h`
  - `src/DSP/MultiMeasurementManager.h`
  - `src/Core/TimerMacroRunner.h`
  - `src/UI/Theme.h`, `src/UI/Buttons.h`
- 制約:
  - **このタスク内では `cmake` / `make` / `ninja` を実行しないこと**。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使用すること。
  - `MultiSplWebDialogContent::show` と `MultiMeasureMacroDialogContent::show` のシグネチャを変更しないこと。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T051b-fix-multispl-and-macro-dialogs.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T051b-fix-multispl-and-macro-dialogs.md` を作成して終了すること。
