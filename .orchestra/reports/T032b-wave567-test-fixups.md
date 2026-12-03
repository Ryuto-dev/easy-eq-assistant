# 完了報告書: T032b-wave567-test-fixups

- 状態: `done`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`

## 1. 結果の要約と変更ファイル一覧
- 要約（1〜3行）:
  - T032 で判明していた 2 件のテスト失敗を解消し、全テストパス・アプリビルド成功を確認。
  - `src/Audio/AudioEngine.cpp`: `isVirtualSilentDeviceName()` のパターン `"esharesaudio"` → `"eshareaudio"` 修正（`"EShareAudio"` が正しく一致するように）。
  - `src/DSP/SweepAnalysis.h`: `frameFromSweep()` で `out.coherenceIsSnrProxy = true;` を `useFdw` チェックより前に配置（スイープ由来は FDW 無効時も S/N 擬似コヒーレンスを生成するため）。
  - `tests/SweepAnalysisTests.cpp`: `FdwReducesHighFreqPhaseWrapInReverberantRoom` に `EXPECT_TRUE (rectangular.coherenceIsSnrProxy);` 追加、残響振幅を `0.015f` → `0.025f` に調整（矩形窓で高域位相が十分折り返す条件に）。
- 変更したファイル:
  - `src/Audio/AudioEngine.cpp`
  - `src/DSP/SweepAnalysis.h`
  - `tests/SweepAnalysisTests.cpp`
  - `.orchestra/status.md`
  - `.orchestra/reports/T032b-wave567-test-fixups.md`

## 2. 実行したテスト・確認コマンドと結果抜粋
```text
# 1) テストターゲットのビルド
$ cmake --build build --target EasyEQTests
BUILD_TESTS_EXIT=0

# 2) 全テスト実行
$ ./build/EasyEQTests --gtest_brief=1
[==========] 258 tests from 39 test suites ran. (21271 ms total)
[  PASSED  ] 255 tests.
[  SKIPPED ] 3 tests.
EXIT=0

# 3) アプリ本体のビルド
$ cmake --build build --target EasyEQAssistant
BUILD_APP_EXIT=0
[39/40] Linking CXX executable EasyEQAssistant_artefacts/Release/EasyEQAssistant.app/Contents/MacOS/EasyEQAssistant
```

## 3. 未解決事項・司令塔への判断依頼
- なし


verdict: accepted
