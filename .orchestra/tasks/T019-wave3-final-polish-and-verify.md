# タスク指示書: T019-wave3-final-polish-and-verify

- 担当ワーカー: `implementer`（Wave 3 最終仕上げ＆全テスト＋本体ビルド検証）

## 1. 目的と完了条件

T017・T018 の残仕上げを完了し、全テスト＆アプリ本体ビルドをグリーンにする。

### 必須作業
1. **`tests/EndToEndTests.cpp`**:
   - GoogleTest の `<< u8"..."` は C++20 で `basic_ostream << const char8_t*` が deleted のためコンパイルエラーになっている。`<<` の診断メッセージを ASCII 文字列（または `juce::String(u8"...")`）へ変更し、コンパイルを通すこと。
   - `Spec72VirtualRigWithDelayAndNoiseRecoversPeq` が実際に PASS することを確認（もし閾値や遅延補正・ウィンドウ長の微調整が必要なら仕様 7.2 準拠の範囲で正しく直すこと）。
2. **`tests/SweepAnalysisTests.cpp`**:
   - D-8（高ノイズ下でも T30 / C80 / STI が NaN・負値・暴走値にならず安全に計算または無効判定されること）を検証する単体テストを 1 件追加する。
3. **`.github/workflows/build.yml`**:
   - macOS arm64 (`macos-latest`) では LeakSanitizer (`detect_leaks=1`) が非対応で起動エラーになるため、macOS Debug+ASan/UBSan ジョブの `ASAN_OPTIONS` を `halt_on_error=1:detect_leaks=0:allocator_may_return_null=1` に修正する。
4. **必須検証コマンド**:
   - `cmake --build build --target EasyEQTests && ./build/EasyEQTests --gtest_brief=1` が全 PASS（実機スキップ 3 件除く）。
   - `cmake --build build --target EasyEQAssistant` がコンパイル＆リンク＆署名まで成功（exit code 0）。

## 2. 完了報告
- `.orchestra/reports/T019-wave3-final-polish-and-verify.md` に変更一覧・テスト件数（PASS/SKIP）・ビルド結果を記録すること。
