# タスク指示書: T010-wave1-tune-alignment-eq

- 担当ワーカー: `implementer`（並列ワーカー 2 / 3）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md`（必ず全文確認すること）
- **重要**: 他のワーカー（T009, T011）と同時並列で稼働するため、**`cmake` / `ninja` / ビルド / テストコマンドは一切実行しないこと**（コード編集と構文・整合性の目視確認のみを行い、完了報告を書いて終了する。結線と一括ビルドは T012 で行う）。

## 1. 目的と実装要件

1. **系統合わせ UI の `SystemAlignment` 直結 & 1100×700 崩壊解消（`src/UI/DelayIrTab.{h,cpp}`）**
   - 仕様 `DESIGN_PA_REDESIGN_2026-12.md §3.2` に従い、`DelayIrTab::updateCompare()` を刷新する：
     - 既存の未平滑・同一インデックス `k` のクロスオーバー推定と IR ピーク単独比較をやめ、`eeq::dsp::align::makePair`, `estimateCrossover`（コヒーレンスと有効レベルを考慮）, `alignByPhase`, `evaluateSum`, `assignDelays` を使用する。
     - クロスオーバー周波数入力欄（`venue.subCrossoverHz` と双方向同期）を系統比較カード内に直接配置し、会場タブへ往復不要にする。
     - 用途選択コンボ（`サブ×メイン` / `ディレイタワー` / `ステージ中音`）を追加し、22pt Bold の強調 1 行表示の見出しを「ディレイタワー：」固定から用途別文言（例: `SUB: +3.2 ms ＆ 極性反転`、`ディレイ: +42.3 ms (14.5 m)`）へ切り替える。
     - `evaluateSum()` の `worstDipDb / worstDipHz` をコムフィルタ谷の目安として表示する。
     - 合成予測カーブ（`dsp::align::computeTraces` 等）を主グラフへ渡せるよう、コールバックまたは共有データ（`std::function<void(...)>` または `getComparePrediction()`）を用意する。
     - 新しい比較結果が出たら `compareRecordButton` の文言を必ず「卓シートへ記録」へ戻す（「✓ 記録しました」が居座るバグ H-5 解消）。
   - **1100×700 崩壊根絶**: 右カラム（ループバック・系統・比較）や左下パネルが高さ不足で 0px にならないよう `juce::Viewport`（縦スクロール）または最小高さ保証のレイアウトへ改修する。
   - ループバック測定ボタン押下前に「出力→入力をケーブル直結したか」の安全確認（チェックボックスまたは確認ダイアログ）を追加。

2. **EQ タブの「スナップショット/空間平均対応」& 1100×700 崩壊解消（`src/UI/EQTab.{h,cpp}`）**
   - 仕様 `§3.2` に従い、対象トレース選択コンボ（`現在のライブ測定` ＋ `ctx.project.snapshots()` の全スナップショット・空間平均トレース）を追加し、測定停止後や空間平均後でも `runProposal()` で補正 EQ 案を作成できるようにする。
   - `EQTab::resized()` の右下 `bandCard` で 1100px 時に Q 欄・ON/OFF が見切れる／ボタン重複するバグを根絶する（`Viewport` または 2 段折返しレイアウトで全項目が完全に操作可能に）。
   - 新しい EQ 案を生成したら `recordButton` の文言を必ず元のラベルへ戻す（バグ H-5 解消）。
   - ターゲット CSV 補間（325–336, 450–463 行）の線形周波数補間＆低域外挿バグ（D-10）を **対数周波数補間＆端値クランプ** に修正する。

3. **伝達関数タブの 1100px 見切れ・ライトテーマ平均トレース消失・添字保存バグ修正（`src/UI/TransferFunctionTab.{h,cpp}`, `src/UI/FrequencyGraphView.{h,cpp}`）**
   - 1100×700 時にツールバーの `ピークにマーカー` や下部トレースカードの `削除` / `元に戻す(Undo)` が画面外へ消えないようレイアウトを修正する。
   - 平均トレース作成時（`TransferFunctionTab.cpp:1247` 付近）の固定白文字色保存をやめ、ライトテーマでも視認できる色（またはテーマ連動）にする。
   - `showSaveSnapshotDialog()` でマイクポイント未選択時に `"-"` ではなく空文字列 `""` を保存する（`RoomReport` の架空 `"-"` 点汚染防止）。
   - 非同期 CSV/REW 書出（415–465 行）で `selected` 添字ではなく `snapshot.id` を捕捉し、既定ファイル名に `juce::File::createLegalFileName` を適用する。
   - `FrequencyGraphView.cpp` の最小フォントサイズを `11.5f`（軸目盛り）/ `12.0f`（ラベル）以上に引き上げ、マーカー色をライトテーマでも視認可能な高コントラストへ調整する。

4. **卓シート（`src/UI/ApplyValues.{h,cpp}`）のレイアウト重複解消・レポート起動フック追加**
   - 1100px で `applySheetLead` と右上 3 ボタンが重なるバグを 2 行分離で解消する。
   - 上部アクションバーに「レポート作成 (PDF/PNG)」ボタン（`std::function<void()> onReportRequested;` コールバック）を追加する。
   - 系統カード側で系統名・出力 ch の編集および確認付き削除ができるようにする。
   - `ApplyValues.cpp:513` のファイル書き出しで `replaceWithText` の戻り値を検証し失敗時にエラー表示する。

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/UI/DelayIrTab.h`, `src/UI/DelayIrTab.cpp`
  - `src/UI/EQTab.h`, `src/UI/EQTab.cpp`
  - `src/UI/TransferFunctionTab.h`, `src/UI/TransferFunctionTab.cpp`
  - `src/UI/ApplyValues.h`, `src/UI/ApplyValues.cpp`
  - `src/UI/FrequencyGraphView.h`, `src/UI/FrequencyGraphView.cpp`
  - `.orchestra/reports/T010-wave1-tune-alignment-eq.md`
- **編集禁止**:
  - 上記以外のすべてのファイル（`MainComponent.*`, `Theme.h`, `Buttons.h`, `Strings.h`, 他タブは触らないこと。`Theme.h` の既存 `ColourId` だけを使うこと）
- **コマンド禁止**: `cmake`, `ninja`, `ctest`, `EasyEQTests` は実行しないこと。
