# タスク指示書: T010a-wave1-delay-alignment

- 担当ワーカー: `implementer`（小粒度並列タスク）
- **ビルド禁止**: 並列稼働中のため `cmake` / `ninja` / テスト実行は一切行わないこと。編集と目視確認のみして報告書を書いて終了。

## 1. 実装要件（対象は `src/UI/DelayIrTab.h` / `src/UI/DelayIrTab.cpp` のみ）
1. **系統合わせの `SystemAlignment` 直結**:
   - `DelayIrTab::updateCompare()` で、既存の未平滑・同一インデックス `k` クロスオーバー推定と IR ピーク単独比較をやめ、`eeq::dsp::align::makePair`, `estimateCrossover`, `alignByPhase`, `evaluateSum`, `assignDelays` を使う。
   - クロスオーバー周波数入力欄（`venue.subCrossoverHz` と双方向同期）を系統比較カード内に直接配置。
   - 用途選択コンボ（`サブ×メイン` / `ディレイタワー` / `ステージ中音`）を追加し、22pt Bold の強調 1 行表示を「ディレイタワー：」固定から用途別文言へ切替。
   - `evaluateSum()` の `worstDipDb / worstDipHz`（コムフィルタ谷の目安）を表示。
   - 新しい比較結果が出たら `compareRecordButton` の文言を必ず元のラベル（「入れる値へ記録」）へ戻す（H-5 解消）。
2. **1100×700 崩壊根絶 & 安全確認**:
   - 右カラム（ループバック・系統・比較）を `juce::Viewport` に入れて縦スクロール可能にし、1100×700 で `compareTowerLabel` / `compareResultLabel` が高さ 0px にならないようにする。
   - ループバック測定ボタン押下時に「出力→入力をケーブル直結していますか？」の安全確認（`juce::AlertWindow` 確認または直結確認トグル）を入れる。
   - 最小フォント `11.5f–12.0f` 以上。

## 2. 編集許可範囲
- `src/UI/DelayIrTab.h`, `src/UI/DelayIrTab.cpp`, `.orchestra/reports/T010a-wave1-delay-alignment.md` のみ。他ファイル編集禁止・ビルド禁止。
