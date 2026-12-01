# タスク指示書: T012c-wave1-review-fixes

- 担当ワーカー: `implementer`（Wave 1 レビュー指摘の精査・修正）
- 参照: `.orchestra/reports/T012b-wave1-review.md`
- 並列実行注意: T013・T014（`src/Core/Report*`）と同時実行中。`src/Core/`・`CMakeLists.txt` は一切触らないこと。ビルドコマンドも実行禁止（後続でまとめて検証する）。

## 1. 修正対象（実コードを確認し、該当する実バグのみ確実に修正する）
1. **C-1 (`src/UI/BottomBar.cpp`)**: `FileChooser::launchAsync` の外側コールバックが `this` を直接キャプチャしていたら `juce::Component::SafePointer<BottomBar> safeThis { this };` へ変更し、冒頭で `if (safeThis == nullptr) return;` でガードする。
2. **C-2 (`src/UI/TransferFunctionTab.cpp`)**: `showSaveSnapshotDialog` / `showSnapshotEditDialog` の `AlertWindow` コールバックで `safeThis == nullptr || safeWindow == nullptr` を冒頭で一括チェックし、破棄競合による UAF を防ぐ。
3. **C-3 (`src/MainComponent.h`, `src/MainComponent.cpp`)**: `keyPressed (const juce::KeyPress&)` と `keyPressed (const juce::KeyPress&, juce::Component*)` で重複している `Esc` / `Shift+Esc` / モーダル判定 / 本番モード判定を共通ヘルパー `bool handleEscapeKey (const juce::KeyPress& key)` に一元化し、両オーバーロードの挙動を完全一致させる。
4. **H-1 (`src/UI/BottomBar.cpp`)**: `resized()` で `statusLabel.getWidth()`（レイアウト前の古い値／0）を幅計算に使っていたら修正し、推定幅または固定最小予約幅でスライダー最小幅 `140px` を確実に確保する。
5. **H-5 (`src/UI/StatusStrip.cpp`)**: `contextArea`（高さ 56px）内の 2 行テキスト（会場名・系統名）が上下にはみ出さないようパディング・フォントサイズ・単一行省略（`true`）を調整する。
6. **H-6 (`src/UI/TransferFunctionTab.cpp`)**: 1100px / 狭幅ツールバー時に `coherenceThresholdCombo` が潰れないよう最小幅（例: 80px 以上）を確保する。
7. **H-7 (`src/UI/EQTab.cpp`)**: `runProposal()` で `targetId == 3`（CSV ターゲット）かつ `csvTargetPoints.empty()` の場合に前回ターゲットが残らないよう、明示的にフラット（空または 0 dB）へフォールバックする。
8. **M-4 (`src/UI/ApplyValues.cpp`)**: `SystemCard` の EQ 帯域一覧行が 13pt フォントに対して窮屈なら行高を 22–24px（カード高さ計算と同期）または 12pt へ調整する。

※ C-5（`getOutputChannel()`）は既にビルド通過済みのため誤検知。M-6（`u8`）はプロジェクト規約のため変更禁止。

## 2. 完了報告
- `.orchestra/reports/T012c-wave1-review-fixes.md` に各項目（修正した／実コード確認の結果不要だった）と変更ファイルを簡潔に記録すること。
