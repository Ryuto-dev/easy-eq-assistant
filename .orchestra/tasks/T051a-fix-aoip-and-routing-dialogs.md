# タスク指示書: T051a-fix-aoip-and-routing-dialogs

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `opencode/deepseek-v4.1-flash-free`（`~/.orchestra-eval/model-notes.md` より、既存 4 ファイルの正確な C++ / JUCE 8 API 修正で低手戻りのため選定。枠切れ時は自動フォールバック）
- ブランチ / worktree: `feat/issue-fixes-wave1-2b2`（直下作業ツリー）
- 関連 Issue: `#188`, `#181` Part 3 (`#77`)

## 1. 目的と完了条件
- 目的:
  `T047` で作成した `AoipDialog` と `OutputRoutingDialog` のコンパイルエラーおよび UI レイアウト／イベント未結線バグを修正する。
- 完了条件:
  - [ ] `src/UI/AoipDialog.h` & `src/UI/AoipDialog.cpp`:
    - `AoipDialog.h` 内の重複した `AoipSampleFormat` / `AoipStreamInfo` / `AoipTxConfig` / `AoipRxConfig` / `AoipStats` / `struct AudioEngine` の再定義を削除し、代わりに `#include "Audio/AoipTransport.h"` と `namespace eeq::audio { class AudioEngine; }` の前方宣言を使うこと。
    - 存在しない基底クラス `private juce::ToggleButton::Listener` を削除すること（`ToggleButton` は `juce::Button::Listener` で処理する）。`buttonStateChanged` も不要なら削除すること。
    - `resized()` 内でスタック上に作られて即破棄されていた `juce::Label l;` をすべてメンバ変数（または `juce::OwnedArray<juce::Label>`）に置き換え、`buildUI()` で `addAndMakeVisible` し、`resized()` で配置すること。
    - `applyButton`, `stopButton`, `sapApplyToRxButton` に `addListener (this)` または `onClick` を接続し、`sapDiscoveredStreamsCombo` に `addListener (this)` を接続して確実に動作させること。
    - `sapApplyToRxButton` で選択中の `AoipStreamInfo` を反映する際、RX フォーマットやチャンネル数・IP・ポートを整合させて反映し、統計ラベルの文字切れが起きないよう `resized()` の座標配分を `640×560` に収めること。
    - `txChannelsEditor` / `rxLoopChannelEditor` / `rxMeasChannelEditor` の現在値が仕様範囲内（TX ch `1..8`、RX Loop/Meas ch `0..7` あるいは UI 上 `1..8` 表示と整合）で `configureAoip` へ正しく渡ること。
  - [ ] `src/UI/OutputRoutingDialog.h` & `src/UI/OutputRoutingDialog.cpp`:
    - JUCE `Component`（`ToggleButton`, `Label`, `TextEditor`, `Slider`）はコピー不可・ムーブ不可のため、`std::vector<ChannelRow> channelRows;` を `juce::OwnedArray<ChannelRow> channelRows;`（または `std::vector<std::unique_ptr<ChannelRow>>`）へ変更すること。
    - JUCE の `ComboBox::addItem` は ID `0` を禁止（`jassert (newItemId != 0)`）しているため、`presetCombo.addItem (u8"--- プリセット選択 ---", 0)` を ID `1` に直し、プリセット項目の ID を `2..N+1` にずらす（または `setTextWhenNothingSelected` を使いプリセット ID を `1..N` にする）こと。`loadPreset` / `deleteSelectedPreset` のインデックス計算も一致させること。
    - `savePresetButton`, `loadPresetButton`, `deletePresetButton`, `resetTrimsButton`, `presetCombo` に `addListener (this)` または `onClick`/`onChange` を確実に接続すること。
    - `resized()`（および `rebuildChannelRows()` 末尾）で、`channelListContent` 内の各 `ChannelRow` の `enabledToggle`, `channelLabel`, `nameEditor`, `trimSlider`, `trimValueLabel` の `setBounds(...)` を 1 行 36px で配置し、スクロール表示・操作が完全に機能するようにすること。
    - `enabledToggle.onClick` / `nameEditor.onTextChange` のラムダで無効インデックス参照しないよう安全性も確認すること。
  - [ ] `.orchestra/reports/T051a-fix-aoip-and-routing-dialogs.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/UI/AoipDialog.h`
  - `src/UI/AoipDialog.cpp`
  - `src/UI/OutputRoutingDialog.h`
  - `src/UI/OutputRoutingDialog.cpp`
  - `.orchestra/reports/T051a-fix-aoip-and-routing-dialogs.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/Audio/AoipTransport.h`
  - `src/Audio/AudioEngine.h`
  - `src/UI/Theme.h`, `src/UI/Buttons.h`
- 制約:
  - **このタスク内では `cmake` / `make` / `ninja` を実行しないこと**。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使用すること。
  - `AoipDialogContent::show` と `OutputRoutingDialogContent::show` のシグネチャは変更しないこと（`MainComponent` / `TopBar` から呼ばれているため）。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T051a-fix-aoip-and-routing-dialogs.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T051a-fix-aoip-and-routing-dialogs.md` を作成して終了すること。
