# T016c-wave2-review レビュー報告

**判定: `approve`** （Critical/High の実バグなし）

---

## 検査サマリ

対象コミット `2d621e1`（Wave 2: ネイティブ PDF/PNG レポート + A4 ライブプレビュー）の全変更ファイルを読み取り専用で検査。指示書の 5 重点チェック項目すべてにおいて **致命的・重大バグは検出されず**。軽微な改善余地（Medium/Low）のみ。

---

## 1. メモリ／CoreGraphics リーク・RAII 漏れ（`ReportPdfMac.mm`）

| 観点 | 結果 | 備考 |
|------|------|------|
| `CGPDFContextCreateWithURL` 成功時の解放 | ✅ 正常 | `PdfContextGuard` デストラクタで `CGPDFContextClose` → `CGContextRelease` を確実実行 |
| 失敗パス（`nullptr` 返却時） | ✅ 正常 | ガード構築前に早期リターン。未作成オブジェクトなし |
| `CFURL`/`CFString`/`CFDictionary` | ✅ 正常 | すべて `juce::CFUniquePtr` でラップ、スコープ脱出で自動解放 |
| `juce::TemporaryFile` 原子的置換 | ✅ 正常 | `overwriteTargetFileWithTemporary()` 使用。失敗時エラー返却のみ |

**懸念（Low）**: `PdfContextGuard` コメントに「CoreGraphicsContext が 1 度 retain/release するため所有カウントがちょうど 0 になる」とあるが、実態は `CGPDFContextCreateWithURL` が +1 所有権を返し、`CGPDFContextClose` は所有権を放さない。`juce::CoreGraphicsContext` がページごとに retain/release するため、トータルでバランスするが、コメントは誤解を招くため将来的に整理推奨。

---

## 2. `ReportDialog` ライフタイム安全性

| 観点 | 結果 | 備考 |
|------|------|------|
| `FileChooser::launchAsync` コールバック | ✅ 正常 | `juce::Component::SafePointer<ReportDialogComponent> safeThis` をメンバ保持し、ラムダ捕獲で `if (safeThisPtr == nullptr) return;` ガード |
| `DialogWindow` 閉じ時の破棄順序 | ✅ 正常 | `DocumentWindow::setContentOwned(dialog.release(), true)` でウィンドウが所有。`window.release()` 後は JUCE 内部管理 |
| `revealButton` のファイル捕獲 | ✅ 正常 | `[file = destinationFile]` 値捕獲。`juce::File` は値型で安全 |
| `exportButton` 無効化→再有効化 | ✅ 正常 | 書き出し中は `exportButton.setEnabled(false)`、完了時に `true` に戻す |

**懸念なし**。非モーダル独立ウィンドウとして正しく実装されている。

---

## 3. `ReportPdfRaster.cpp` PDF 1.4 構文・xref・ロケール非依存

| 観点 | 結果 | 備考 |
|------|------|------|
| `%PDF-1.4` ヘッダ + バイナリマーカー | ✅ 正常 | `%\xE2\xE3\xCF\xD3` 含む |
| `xref` 10桁ゼロパディング | ✅ 正常 | `while (offsetStr.length() < 10) offsetStr = "0" + offsetStr;` |
| `trailer` / `startxref` / `%%EOF` | ✅ 正常 | すべて順序正しく出力 |
| ロケール非依存（小数点 `.` 固定） | ✅ 正常 | `juce::String(val, 2)` は C ロケール使用。`fmt()` 関数で末尾 0 除去も実装 |

**改善余地（Medium）**: `/Length 0` プレースホルダ置換が `dict.replace("/Length 0", ...)` に依存。辞書文字列を自前構築しているため現状安全だが、将来的に辞書生成ロジックが変わると壊れる可能性あり。`std::ostringstream` 等で長さ確定後に辞書を組む実装への移行を推奨。

---

## 4. `ReportModel` 異系統混在防止・必須注記・空データ耐性

| 観点 | 結果 | 備考 |
|------|------|------|
| 系統フィルタ（`selectedSystems`） | ✅ 正常 | `collectReportData` で `systems` / `curves` / `points` すべてフィルタ適用 |
| セッション選択（`sessionIndex`） | ✅ 正常 | `resolveReportSession` で startedAt 昇順解釈。`-1` で最新。範囲外は最新にフォールバック |
| スナップショット ID フィルタ | ✅ 正常 | `selectedSnapshotIds` 空なら自動採用、指定ありなら厳密一致 |
| 必須注記自動生成 | ✅ 正常 | `generateNotices` でループバック/マイク補正/SPL校正/±1.5dB精度/バージョンを必ず出力 |
| 0 系統 / 0 セッション / 0 スナップショット / 0 残響 | ✅ 正常 | `ReportLayout::computeLayout` は空セクションでも 1 ページ返す。`ReportRenderer` 各 `draw*` は `.empty()` チェック → `drawEmptyState` で安全描画 |

**テスト確認**: `ReportModelTests.cpp` に `EmptySectionsReturnsSingleEmptyPage` / `CollectReportDataFiltersBySystem` / `CollectReportDataNoticesAlwaysIncludeRequiredItems` 等が存在し、CI で PASS している。

---

## 5. ブラウザ自動起動の残存確認

| ファイル | 該当行 | 判定 |
|----------|--------|------|
| `VenueTab.cpp:671-672` | `// html.revealToUser(); // 必要ならフォルダ表示のみ行う` | ✅ コメントアウト済み。`revealToUser()` はフォルダ表示のみでブラウザ起動ではない |
| `ReportDialog.cpp:1031` | `file.getParentDirectory().revealToUser();` | ✅ 同左 |
| その他全ファイル | `grep -r launchBrowser\|openBrowser\|startBrowser\|openURLInDefaultBrowser` | ✅ ヒットなし |

**仕様 §6.2「ブラウザ非依存」を完全遵守**。

---

## その他の軽微指摘（Low）

1. **`ReportLayout.cpp:180-191` fitOnePage スケーリングロジック**  
   `totalHeight > contentHeight` かつ `contentHeight <= minTotalHeight` の場合 `scale = 1.0f` に戻すため、「1 ページに収める」設定でも溢れる可能性がある。コメント「2ページ目へ送られる可能性」とあるが `fitOnePage=true` 時は改ページロジックに入らないため、実質的に「縮小諦めでクリップ」になる。仕様上許容か要確認。

2. **`ReportExporter.cpp:161-191` HTML 書き出しが旧 `RoomReport` 経由**  
   新 `ReportConfig` の系統/スナップショット/セクションフィルタが効かない。HTML はレガシー互換として残すなら現状許容だが、将来的には統一フィルタ適用を検討。

3. **`ReportPdfMac.mm:112-121` `PdfContextGuard` コメントの誤解を招く記述**  
   所有権カウントの説明が不正確。実害なしだが、保守性のため修正推奨。

---

## 結論

**Critical / High レベルのバグはゼロ**。Wave 2 実装は仕様（`DESIGN_PA_REDESIGN_2026-12.md` §6）を概ね忠実に実現しており、メモリ安全性・ライフタイム・PDF 構文・データ整合性・ブラウザ非依存すべてで合格ラインを満たす。

`approve` 判定とする。
