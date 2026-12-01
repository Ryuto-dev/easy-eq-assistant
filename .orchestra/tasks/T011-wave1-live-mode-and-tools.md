# タスク指示書: T011-wave1-live-mode-and-tools

- 担当ワーカー: `implementer`（並列ワーカー 3 / 3）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md`（必ず全文確認すること）
- **重要**: 他のワーカー（T009, T010）と同時並列で稼働するため、**`cmake` / `ninja` / ビルド / テストコマンドは一切実行しないこと**（コード編集と構文・整合性の目視確認のみを行い、完了報告を書いて終了する。結線と一括ビルドは T012 で行う）。

## 1. 目的と実装要件

1. **本番モードリデザイン（`src/UI/LiveModeOverlay.{h,cpp}`, `src/DSP/Waterfall.h`）**
   - 仕様 `DESIGN_PA_REDESIGN_2026-12.md §4` に従い、以下を実装する：
     - **出力中警告バッジの最優先保護**: ヘッダー内で `outputBadge` に最小幅 `200px` を優先確保し（1100px でも幅 2px に潰れない）、赤背景＋白文字（`juce::Colours::white` を直接保持してテーマ再適用でも黒にならないようにする）でソース名と dBFS を明示表示。
     - **`Fast/Slow` 切替 & `A/C/Z` 切替**: 本番モードのヘッダーから直接切り替えられるコンパクトなボタン／コンボを追加し、`ctx.engine.getSplAnalyzer()` へ反映する。
     - **しきい値誤操作防止**: 注意/上限しきい値コンボは既定ロック（`しきい値変更` トグルを押した時だけ有効）にして本番中の誤タッチを防ぐ。
     - **`戻る（長押し 0.8s）` の進捗バー**: 長押し中はボタン背景が左から右へ滑らかに塗りつぶされる視覚フィードバックを描画する。
     - **未校正時の安全表示**: `calibrationOffsetDb == 0.0`（未校正）のときは、レベルバー・60 分推移グラフのレンジを自動で dBFS（`-60〜0 dBFS`）へ切り替え、画面上部に `⚠ 未校正（相対 dBFS 表示）` バッジを明示する。
     - **最小フォント**: `9.0f` 等の極小文字を廃止し、最小 `11.5f–12.0f` 以上へ引き上げる。超過時は枠色だけでなく「⚠ 上限超過」テキストバッジを併記。
     - **ウォーターフォール整合（`src/DSP/Waterfall.h` & `LiveModeOverlay.cpp`）**: `LiveModeOverlay` が `waterfall.configure(3, ...)` を呼んで内部の `jlimit(6, 24, ...)` と食い違っていたバグを修正（`Waterfall::configure` で `3..24` を許容するか、`LiveModeOverlay` 側の帯域数を実際の RTA 帯域数に一致させる）。さらに仕様 5.4.1 に沿って横軸=時間・縦軸=対数周波数（または設定切替）で SPL 推移と時間軸を揃えて見やすくする。

2. **補助ツール画面の 1100×700 崩壊＆UI 欠陥修正**
   - **`src/UI/RtaSplTab.{h,cpp}`**:
     - 1100px 幅で左上の `configRow`（`bandsTitle` 消失）や右下の `gainRow1`（`gainStartButton` はみ出し）・スケール文字衝突が起きないようレイアウトを修正（右カラムは `Viewport` または適切な折り返し）。
     - 校正ボタンの文言が 1 kHz トーン選択時でも「ピンクノイズ開始」になっていた不具合を、選択中信号に応じた文言（例: `校正音を出す` / `校正音を止める`）へ修正。
     - 最小フォント `9.5f` を `11.5f–12.0f` 以上へ引き上げ、S/N 判定に色だけでなく文字（`良好` / `注意` / `不足`）を併記。
   - **`src/UI/LimitTestTab.cpp`**:
     - `ampGainEditor` / `speakerEditor` の高さが未制限で縦に巨大化（約 144px）していたレイアウトバグ（769–774 行付近）を高さ `28–32px` に修正。
     - テスト終了・停止時に `acknowledgeToggle` を未チェックへ戻す安全改善を追加。
   - **`src/UI/VenueTab.{h,cpp}`**:
     - `saveRow` が 1100px で右カラムをはみ出し「プロジェクトをクリア」ボタンが消えるバグを 2 行分割または折り返しで解消。
     - `micPointList` と `sessionList` の `paintListBoxItem()` で `rowIsSelected` に応じた選択ハイライトを描画する。
     - セッション一覧に「＋ 新規セッション」ボタンと選択切替コールバック（または `ProjectStore` 連動準備）を追加。

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/UI/LiveModeOverlay.h`, `src/UI/LiveModeOverlay.cpp`
  - `src/DSP/Waterfall.h`
  - `src/UI/RtaSplTab.h`, `src/UI/RtaSplTab.cpp`
  - `src/UI/LimitTestTab.cpp`
  - `src/UI/VenueTab.h`, `src/UI/VenueTab.cpp`
  - `.orchestra/reports/T011-wave1-live-mode-and-tools.md`
- **編集禁止**:
  - 上記以外のすべてのファイル（`MainComponent.*`, `Theme.h`, `Buttons.h`, `Strings.h`, 他タブは触らないこと。`Theme.h` の既存 `ColourId` だけを使うこと）
- **コマンド禁止**: `cmake`, `ninja`, `ctest`, `EasyEQTests` は実行しないこと。
