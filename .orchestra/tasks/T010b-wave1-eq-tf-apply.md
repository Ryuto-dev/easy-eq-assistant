# タスク指示書: T010b-wave1-eq-tf-apply

- 担当ワーカー: `implementer`（小粒度並列タスク）
- **ビルド禁止**: 並列稼働中のため `cmake` / `ninja` / テスト実行は一切行わないこと。編集と目視確認のみして報告書を書いて終了。

## 1. 実装要件
1. **`src/UI/EQTab.{h,cpp}`**:
   - 対象トレース選択コンボ（`現在のライブ測定` ＋ `ctx.project.snapshots()` の全スナップショット・空間平均トレース）を追加し、測定停止後や空間平均後でも `runProposal()` で補正 EQ 案を作成可能にする。
   - 右下 `bandCard` の 1100px 見切れ（Q 欄・ON/OFF 消失、ボタン重複）を 2 段折り返しまたは `Viewport` で根絶する。
   - 新しい EQ 案を生成したら `recordButton` の文言を必ず元ラベルへ戻す（H-5 解消）。
   - ターゲット CSV 補間（325–336, 450–463 行付近）を **対数周波数補間＆端値クランプ** に修正する。
2. **`src/UI/TransferFunctionTab.{h,cpp}` & `src/UI/FrequencyGraphView.{h,cpp}`**:
   - 1100×700 時にツールバーの `ピークにマーカー` や下部トレースカードの `削除` / `元に戻す(Undo)` が画面外へ消えないようレイアウト修正。
   - 平均トレース作成時（`TransferFunctionTab.cpp:1247` 付近）の色に固定白文字色ではなくライトテーマでも視認できる色（例: `juce::Colour(0xff64748b)` またはテーマ配慮色）を使う。
   - `showSaveSnapshotDialog()` でマイクポイント未選択時に `"-"` ではなく空文字 `""` を保存。
   - 非同期 CSV/REW 書出で `selected` 添字ではなく `snapshot.id` を捕捉し、`juce::File::createLegalFileName` を適用。
   - `FrequencyGraphView.cpp` の最小フォントを `11.5f–12.0f` 以上に引き上げ、マーカー色をライトテーマでも見やすく調整。
3. **`src/UI/ApplyValues.{h,cpp}`**:
   - 1100px で `applySheetLead` と右上ボタンが重なるバグを 2 行分離で解消。
   - 上部アクションバーに「レポート作成 (PDF/PNG)」ボタン（`std::function<void()> onReportRequested;`）を追加。
   - 系統カード側で系統名・出力 ch 編集および確認付き削除ができるようにする。
   - `ApplyValues.cpp:513` のファイル書き出しで戻り値を確認し失敗時にエラー表示する。

## 2. 編集許可範囲
- `src/UI/EQTab.{h,cpp}`, `src/UI/TransferFunctionTab.{h,cpp}`, `src/UI/FrequencyGraphView.{h,cpp}`, `src/UI/ApplyValues.{h,cpp}`, `.orchestra/reports/T010b-wave1-eq-tf-apply.md` のみ。他ファイル編集禁止・ビルド禁止。
