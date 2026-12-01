# タスク指示書: T016b-wave2-build-fix

- 担当ワーカー: `implementer`（Wave 2 コンパイルエラー解消・全テスト＆アプリ本体ビルド検証）

## 1. 目的と完了条件

Wave 2（T013〜T016）で追加・変更した全ファイル（`ReportModel`, `ReportLayout`, `ReportPdfMac`, `ReportPdfRaster`, `ReportRenderer`, `ReportExporter`, `ReportDialog`, `MainComponent`, `VenueTab`, `ReportModelTests`, `ReportPdfTests`, `CMakeLists.txt`）のコンパイルエラー・テスト失敗をすべて解消する。

### 既知の主なエラー傾向（実ビルド出力で確認して全件修正すること）
- `g.reduceClipRegion(...)` は `juce::Rectangle<int>` を受け取る（`Rectangle<float>` は `.toNearestInt()` へ）。
- `juce::String::contains(...)` / `StringRef` は `const char8_t*` を直接受け取らないため、`juce::String (u8"...")` でラップする。
- `tests/ReportModelTests.cpp` 末尾の余分な `}` を確認・修正。

### 必須検証コマンド
1. `cmake --build build --target EasyEQTests && ./build/EasyEQTests --gtest_brief=1` が全 PASS（実機スキップ 3 件を除く。`ReportModelTests` と `ReportPdfTests` も全 PASS）。
2. `cmake --build build --target EasyEQAssistant` がコンパイル＆リンク＆署名まで成功（exit code 0）。

## 2. 完了報告
- `.orchestra/reports/T016b-wave2-build-fix.md` に修正内容・テスト実行結果（PASS/SKIP 件数）・`EasyEQAssistant` ビルド結果を記録すること。
