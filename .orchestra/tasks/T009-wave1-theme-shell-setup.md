# タスク指示書: T009-wave1-theme-shell-setup

- 担当ワーカー: `implementer`（並列ワーカー 1 / 3）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md`（必ず全文確認すること）
- **重要**: 他のワーカー（T010, T011）と同時並列で稼働するため、**`cmake` / `ninja` / ビルド / テストコマンドは一切実行しないこと**（コード編集と構文・整合性の目視確認のみを行い、完了報告を書いて終了する。結線と一括ビルドは T012 で行う）。

## 1. 目的と実装要件

1. **既定ウィンドウサイズ拡大（`src/Main.cpp`）**
   - 既定起動サイズを `1100 × 700` → **`1360 × 820`** へ変更（最小サイズは `1100 × 700` を維持）。
2. **テーマ・配色・ライトテーマ修正（`src/UI/Theme.h`, `src/UI/Buttons.h`）**
   - `Theme.h` に `ColourId::onDanger`（ダーク/ライト共通 `0xffffffff`）と `ColourId::averageTrace`（ダーク `0xffe2e8f0` / ライト `0xff1e293b`）を追加。
   - `Buttons.h` の `restyleTree()` が `onDanger` / `ok` / `warn` / `danger` / `textDim` 等の意味色ラベルを潰さないよう、ロールプロパティ（例: `"eeqColourRole"`）でテーマ切替時に色を正しく再解決する仕組みを追加し、`TextEditor` のプレースホルダ色（`setColour(TextEditor::textColourId, ...)` ＋ `applyColourToAllText` / `setTextToShowWhenEmpty` 対応）も更新する。
   - すべての最小フォントサイズを `12.0f` 以上へ引き上げる。
3. **左ナビの「コア 3 画面＋折りたたみ補助ツール引き出し」対応（`src/UI/SideNav.{h,cpp}`）**
   - 仕様 `DESIGN_PA_REDESIGN_2026-12.md §2.2` に従い、`stepNumber == 0` の道具項目群を **折りたたみ可能な「▸ 補助ツール / ▾ 補助ツール」ドロワー** に変更（既定は折りたたみ `toolsExpanded = false`、ヘッダクリックで開閉、選択中ページが道具なら自動展開）。
   - `preferredWidth` は `192`（`<1240px` では呼び出し側が `164` を渡しても綺麗に表示）。最小フォント `12.0f` 以上。既存の `setItems` / `setSelectedPage` / `setStepState` API 互換性を維持。
4. **上部ステータス帯の改善（`src/UI/StatusStrip.{h,cpp}`）**
   - 仕様 `§2.1` に従い、高さ `56px` 想定でレイアウト。
   - Tier 1 ピル（`CLIP`、`● 出力 ON` — ソース名＋dBFS＋ch、`ColourId::onDanger` 文字）を幅不足でも絶対に非表示にしない。
   - ループバック補正ピルは `ctx.correction.matches(latestFrame)` を確認し、失効時は `⚠ 補正要再測`（warn色＋文字付き）を表示。SPL 未校正時も `⚠ SPL未校正` と文字明記。
   - 左側の会場・系統表示をクリック可能にし、`std::function<void()> onSystemSwitchRequested`（または `juce::ComboBox` 系統セレクタと `onSystemSelected` コールバック）を追加（既存の `onNavigate` 等は維持）。
5. **下部トランスポートバーの改善（`src/UI/BottomBar.{h,cpp}`）**
   - 仕様 `§2.3` に従い、`levelSlider` の最小幅 `140 px` を 1100px ウィンドウ幅でも保証する（通知テキストを優先縮小）。
   - 発振ボタンのラベルに現在の励起ソース名（例: `ピンクノイズ N` / `1kHzトーン N` / `スイープ N`）を反映する。
   - `全停止 Esc` ボタンを右端固定・赤強調にする。
   - `overLimitConfirmed` を外部からリセットできる `void resetOverLimitConfirmation()` メソッドを公開する（デバイス・ソース切替・Esc 時に T012 から呼ぶため）。
6. **準備ページの 1100×700 崩壊解消（`src/UI/SetupPage.{h,cpp}`）**
   - 仕様 `§3.1` に従い、チェックリスト・I/O 設定全体を `juce::Viewport` 内に収め、1100×700 でも下 3 行が溢れたり `測定へ進む →` ボタンと重ならないようにする。
   - 準備完了 `isReady()` の判定から `isNoiseAudible()` 必須条件を外し、デバイス正常オープン＆入力確認（外部音楽ソース含む）で完了 ✓ になるようにする。

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/Main.cpp`
  - `src/UI/Theme.h`
  - `src/UI/Buttons.h`
  - `src/UI/SideNav.h`, `src/UI/SideNav.cpp`
  - `src/UI/StatusStrip.h`, `src/UI/StatusStrip.cpp`
  - `src/UI/BottomBar.h`, `src/UI/BottomBar.cpp`
  - `src/UI/SetupPage.h`, `src/UI/SetupPage.cpp`
  - `.orchestra/reports/T009-wave1-theme-shell-setup.md`
- **編集禁止**:
  - 上記以外のすべてのファイル（`MainComponent.*`, `Strings.h`, 他タブは触らないこと。必要な新規文字列はまず `u8"..."` または定数で安全に書き、T012 で `Strings.h` 整理可能にする）
- **コマンド禁止**: `cmake`, `ninja`, `ctest`, `EasyEQTests` は実行しないこと。
