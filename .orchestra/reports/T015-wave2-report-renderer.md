# 完了報告: T015-wave2-report-renderer

## 結果の要約

`ReportRenderer.cpp`（純 JUCE 描画層）と `ReportExporter.h/cpp`（統合エクスポータ）を作成しました。`ReportModel.h` / `ReportLayout.h` / `ReportPdfBackend.h` と接続し、プレビューと PDF/PNG 出力で **完全に同じ描画結果（WYSIWYG）** を生成します。

## 作成ファイル一覧

1. **`src/UI/ReportRenderer.cpp`** — `eeq::ui::report_v2::ReportRenderer` 実装
2. **`src/Core/ReportExporter.h`** — 統合エクスポータ インターフェース
3. **`src/Core/ReportExporter.cpp`** — 統合エクスポータ 実装

## 描画仕様（ReportRenderer）

### パレット (`RenderPalette`)
- **lightPrint**: 背景 `#FFFFFF`, カード `#F8FAFC`, 枠 `#CBD5E1`, 文字 `#0F172A`, 補助 `#475569`, 強調 `#0369A1`, 警告 `#B45309`, 危険 `#B91C1C`
- **darkScreen**: 背景 `#0F172A`, カード `#1E293B`, 枠 `#334155`, 文字 `#F1F5F9`, 補助 `#94A3B8`, 強調 `#38BDF8`, 警告 `#FBBF24`, 危険 `#F87171`

### 座標系・変換
- A4 ポイント座標系（1pt = 1/72 inch）、原点 = ページ左上
- `paintPage()` 受け取り `targetBounds` に対して `(w/pageW, h/pageH)` のスケーリング＋中央配置平行移動を適用
- プレビュー UI でも PDF/PNG でも同一描画コードを使用（WYSIWYG）

### ヘッダ帯（各ページ上部 46pt）
- タイトル: `Easy EQ assistant — PA 調整レポート`
- 会場名・日付・気温/湿度・クロスオーバー
- ページ番号 `1 / N`

### フッタ＆必須注記帯（各ページ下部 34pt）
- `doc.notices` を連結表示（補正状態・マイク補正・SPL 未校正警告・±1.5 dB 精度注記）
- 右側: `doc.footerMemo` と生成日時

### 7 セクション描画（すべてクリップ保護・重なりゼロ・見切れゼロ）

| 種別 | 内容 |
|------|------|
| **venueInfo** | 会場名・日付・温湿度・部屋寸法・機材・自由メモ（TextLayout 折り返し） |
| **systemsAndEq** | 系統一覧テーブル（色チップ・ch・ディレイ・極性・EQ・入力済）＋各系統の 5 列 EQ 表 |
| **transferCurves** | 対数周波数軸（20 Hz〜20 kHz）振幅グラフ（±18 dB）＋コヒーレンス γ²（0..1）＋位相（±180°）＋凡例 |
| **delayAndAlignment** | 系統ごとのディレイ値・極性・到達差一覧＋系統間比較バー＋クロスオーバー周波数注記 |
| **multiPointHeatmap** | 座標あり 2 点以上かつ部屋寸法ありなら IDW で 1 kHz 偏差ヒートマップ＋オクターブ偏差表（±dB 色分け） |
| **reverbSummary** | 残響テーブル（ポイント・T30 125Hz〜4kHz・C80・STI） |
| **liveSplSummary** | 校正状態警告・Leq/Max/Peak/超過回数カード＋履歴折れ線グラフ |

### 共通ユーティリティ
- `drawCard`, `drawTableHeader/Row`, `drawSectionTitle`, `drawEmptyState`
- `drawLogFreqAxis`（主要目盛 20/50/100/200/500/1k/2k/5k/10k/20k）
- `getDeviationColour`（青→白→赤 ダイバージング ±6 dB）
- `getSystemColour`（系統色取得）

## 統合エクスポータ仕様（ReportExporter）

### `ExportResult exportReport(...)`
- **PDF**: `collectReportData` → `computeLayout` → `ReportRenderer` → `report_pdf::writePdf`（ブラウザ不使用）
- **PNG**: 同上 → `report_pdf::writePngPages(..., 300.0f)`
- **HTML**: `report::collect` + `buildHtml` → `exporters::writeFileAtomically`（**`startAsProcess` 絶対呼ばない**）

### `juce::String suggestedFileName(...)`
- 形式: `市民ホール_PAレポート_20261201_1400.pdf`
- `createLegalFileName` 相当のサニタイズ（`/ \ : * ? " < > |` → `_`、連続 `_` 圧縮、前後 `_` 除去）

## 制約・注意点

- 日本語リテラルはすべて `u8` プレフィクス付与
- `JuceHeader.h` 不使用、`Core/JuceModules.h` のみ include
- `juce::Font(juce::FontOptions(...))` 使用（JUCE 8 非推奨警告回避）
- `CMakeLists.txt` および既存ファイルは一切未変更
- ビルドコマンド未実行（指示通り）
- `ReportRenderer.h` / `ReportPdfBackend.h` は別タスクで作成済みのため読み取り尊重

## 未解決事項

なし。仕様書（`.orchestra/tasks/T015-wave2-report-renderer.md`）の全要件を実装済み。

## 状態

**done**