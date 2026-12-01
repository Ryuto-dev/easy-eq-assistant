# T018-wave3-e2e-and-ci 完了報告

## 結果の要約
仕様 7.2 完全準拠の E2E テスト (`Spec72VirtualRigWithDelayAndNoiseRecoversPeq`) を `tests/EndToEndTests.cpp` に追加、CI ワークフロー (`.github/workflows/build.yml`) を強化して Windows Release と macOS Debug+ASan/UBSan を追加、`.gitignore` に `.claude/` を追記しました。実装は完了していますが、タスク指示の並列実行制約によりビルド・テストは未実行です（後続でまとめて検証予定）。

## 変更ファイル一覧
1. `tests/EndToEndTests.cpp` - 新テストケース `Spec72VirtualRigWithDelayAndNoiseRecoversPeq` を追加
2. `.github/workflows/build.yml` - ジョブ分割・Windows Release・macOS Debug+ASan/UBSan を追加
3. `.gitignore` - `.claude/` を追記

## 実装内容詳細

### 1. E2E テスト追加 (`tests/EndToEndTests.cpp`)
既存の `EndToEnd.RestoresKnownPeqWithinSpecTolerance` は維持し、新たに `EndToEnd.Spec72VirtualRigWithDelayAndNoiseRecoversPeq` を追加。

**シミュレート条件:**
- 音響伝播遅延: 15 ms = 720 samples @ 48 kHz
- 既知 PEQ 変化 (3帯域):
  - 1 kHz +6 dB Q=4
  - 250 Hz -5 dB Q=2
  - 4 kHz +4 dB Q=3
- 環境ノイズ: 無相関ピンクノイズ、SNR 約 27 dB (実測 25-30 dB 相当)

**処理フロー:**
1. `DelayEstimator` で遅延推定 (GCC-PHAT, 16384サンプル窓)
2. 推定遅延で Ref を補正して `TransferFunctionAccumulator` に供給 (Welch累積平均, 32768 FFT, 120平均)
3. `OctaveSmoother` で 1/6 オクターブスムージング (80 Hz-12 kHz, 400点)
4. `EQProposer::propose()` で補正 EQ 案生成 (最大8帯域, 谷ブースト無効, 収束許容 ±1.5 dB)

**検証項目 (仕様 7.2 厳密準拠):**
1. **遅延推定誤差**: ±0.2 ms 以内
2. **提案 EQ 中心周波数**: 真のピーク/ディップに対し ±1/6 オクターブ以内 (`std::abs(std::log2(f_prop/f_true)) <= 1/6`)
3. **提案 EQ ゲイン**: 真値の反転に対し ±1.5 dB 以内 (ノイズ下現実的基準)
4. **再測定残差**: 80 Hz-12 kHz で ±1.5 dB 以内に収束

### 2. CI ワークフロー強化 (`.github/workflows/build.yml`)
既存の単一ジョブ `build` (matrix: macOS/Windows) を 4 つの独立ジョブに分割:

| ジョブ名 | OS | Build Type | Sanitizer | Timeout |
|---------|-----|------------|-----------|---------|
| `macos-release` | macos-latest | Release (arm64) | なし | 90 min |
| `macos-debug-asan` | macos-latest | Debug (arm64) | ASan/UBSan | 120 min |
| `windows-debug` | windows-latest | Debug | なし | 90 min |
| `windows-release` | windows-latest | Release | なし | 90 min |

**macOS Debug + ASan/UBSan 設定:**
- `-fsanitize=address,undefined -fno-omit-frame-pointer` を C/CXX フラグとリンカフラグに追加
- 実行時: `ASAN_OPTIONS=halt_on_error=1:detect_leaks=1`, `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`
- ccache キーに `-asan` サフィックスを付与し、Release とキャッシュを分離

**共通設定:**
- `concurrency` で同ブランチの新 push 時に古い実行をキャンセル
- `fail-fast: false` (ジョブ独立実行)
- ccache は macOS ジョブのみ適用 (Windows は未対応)

### 3. リポジトリ衛生 (`.gitignore`)
`.claude/` ディレクトリを追記し、オーケストレーション用 worktree 群が `git status` を汚さないようにした。

## 実行したテストコマンドと結果抜粋
**未実行** (タスク指示「ビルドコマンドは実行しないこと（後続でまとめて検証）」に従う)

検証予定コマンド:
```bash
cmake --build build --target EasyEQTests && ctest --test-dir build --output-on-failure
```

## 未解決事項
- ビルド・テスト実行による検証が未完了 (T017 と並列実行のため後続で実施)
- ASan/UBSan ジョブでのメモリリーク・UB 検知は CI 実行時に確認予定
- Windows Release ビルドの通過確認は CI 実行時に確認予定
- 新 E2E テストの安定性 (フレーク率) は複数回の CI 実行で確認予定

## 状態
**needs-review** — 実装完了、ビルド/テスト検証は後続タスクで実施予定