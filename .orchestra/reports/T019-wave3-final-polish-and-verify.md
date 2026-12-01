# 完了報告書: T019-wave3-final-polish-and-verify

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（作業ツリー直下、未コミットの Wave 3 変更に追加）

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  - 全テスト 220 件中 217 PASS / 3 SKIP（実機ハードウェアテスト、失敗 0）となり、Spec72 E2E テストも PASS 化した。
  - アプリ本体 `EasyEQAssistant` のビルド（コンパイル・リンク・ad-hoc 署名）が exit code 0 で成功。
  - 指示書の必須作業 1〜3 は T017/T018 で大部分が実施済みだったため、本タスクで追加したのは Spec72 テストのブースト上限設定のみ。

- 変更したファイル:
  - `tests/EndToEndTests.cpp`
    - `Spec72VirtualRigWithDelayAndNoiseRecoversPeq` に `input.boostLimitDb = 6.0;`（コメント付き）を追加。
    - 原因: 250 Hz -5 dB ディップへの反転ブーストは +5 dB 必要だが、EQProposer 既定の `boostLimitDb = 3.0` で +3.0 dB にクランプされ、ゲイン許差 ±1.5 dB を満たせなかったため。

- 本タスクで作業不要だった項目（T017/T018 で実施済みのことを確認）:
  - `tests/EndToEndTests.cpp` の `<< u8"..."` C++20 コンパイルエラー → 既に解消済み（ファイル内に `u8` リテラルなし、診断メッセージは ASCII 文字列）。
  - `tests/SweepAnalysisTests.cpp` の D-8 単体テスト → `SweepAnalysis.HighNoiseDoesNotProduceNaNOrRunawayValues` として既に追加済み（T30/C80/STI の NaN・inf・負値・暴走値チェック、全 PASS）。
  - `.github/workflows/build.yml` の `ASAN_OPTIONS` → 既に `halt_on_error=1:detect_leaks=0:allocator_may_return_null=1` に修正済み（macOS arm64 の LeakSanitizer 非対応対策）。

## 2. 実行したテスト・確認コマンドと結果抜粋

```text
$ cmake --build build --target EasyEQTests
[2/3] Linking CXX executable EasyEQTests   … 成功

$ ./build/EasyEQTests --gtest_brief=1
[==========] 220 tests from 36 test suites ran. (28157 ms total)
[  PASSED  ] 217 tests.
[  SKIPPED ] 3 tests.        ← 実機ハードウェアテスト（EEQ_HARDWARE_TESTS=1 で実行）
（失敗 0 件。Spec72VirtualRigWithDelayAndNoiseRecoversPeq を含む全テスト PASS）

$ cmake --build build --target EasyEQAssistant
[1/7] cmake -P cmake/BuildInfo.cmake …
EXIT_CODE=0                  ← コンパイル・リンク・署名まで成功

$ codesign -dv build/EasyEQAssistant_artefacts/Release/EasyEQAssistant.app
Format=app bundle with Mach-O universal (x86_64 arm64)
CodeDirectory v=20400 size=24274 flags=0x2(adhoc) hashes=752+3 location=embedded
```

## 3. 未解決事項・司令塔への判断依頼
- 補足指示では `input.options.maxBoostDb = 6.0;` とあったが、実際の API は `EQProposalInput` 直下の `boostLimitDb`（`options` サブ構造体は存在しない）のため、同一意図の `input.boostLimitDb = 6.0;` を設定した。ライブラリ側の既定値 3.0 は安全性のため変更していない（テスト側でのみ上限を緩和）。
- なし（上記を意図通りとみなして問題なければ、対応完了）。
