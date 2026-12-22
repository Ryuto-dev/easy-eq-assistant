# 完了報告: T047-wave2b2-ui-dialogs-part1

## 結果の要約
- `src/UI/AoipDialog.h` / `src/UI/AoipDialog.cpp` を新規作成し、`AoipDialogContent`（`juce::Component` + `juce::Timer`）を実装しました。TX/RX設定、SAP検出、リアルタイム統計（10 Hz）、適用/停止ボタンを備え、`static void show()` で非モーダル表示します。
- `src/UI/OutputRoutingDialog.h` / `src/UI/OutputRoutingDialog.cpp` を新規作成し、`OutputRoutingDialogContent` を実装しました。開いている出力チャンネル分のスクロール可能リスト（有効トグル・別名・トリムスライダー -24..+6 dB）、プリセットバー（保存/読込/削除/トリム初期化）、PropertiesFile への JSON 永続化を備えます。
- いずれも `namespace eeq::ui`、JUCE 8 API、C++20 `u8"..."` 日本語文字列、Theme/Buttons 共通スタイルに準拠しています。

## 変更ファイル一覧
- `src/UI/AoipDialog.h` (新規)
- `src/UI/AoipDialog.cpp` (新規)
- `src/UI/OutputRoutingDialog.h` (新規)
- `src/UI/OutputRoutingDialog.cpp` (新規)
- `.orchestra/reports/T047-wave2b2-ui-dialogs-part1.md` (新規)

## 実行したテストコマンドと結果抜粋
- 本タスクでは「cmake / make / ninja を実行しないこと」との制約があるため、ビルド・テストは実施していません（別工程で実施予定）。

## 未解決事項
- `AoipTransport.h` が未存在（T046 で並行作成中）。`AoipDialog.cpp` 内で `#include "Audio/AoipTransport.h"` としていますが、T046 完了まではビルドエラーになります。
- `AudioEngine::configureAoip()` 等の AoIP 関連 API が `AudioEngine.h` に未実装（別タスクで追加予定）。現状は前方宣言のみでコンパイル通過を想定しています。

## 状態
done


verdict: partial
cause: worker
