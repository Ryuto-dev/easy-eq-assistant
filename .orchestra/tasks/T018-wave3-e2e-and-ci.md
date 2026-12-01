# タスク指示書: T018-wave3-e2e-and-ci

- 担当ワーカー: `implementer`（Wave 3 — 仕様 7.2 総合 E2E テスト強化・CI 強化・リポジトリ衛生）
- 並列実行注意: T017（DSP/Core ハードニング）と同時実行するため、自分の対象ファイルのみ編集し、ビルドコマンドは実行しないこと（後続でまとめて検証）。

## 1. 目的と完了条件

1. **仕様 7.2 完全準拠 E2E テスト追加 (`tests/EndToEndTests.cpp`)**:
   - 既存の `EndToEnd` テストは残しつつ、新たに `TEST (EndToEnd, Spec72VirtualRigWithDelayAndNoiseRecoversPeq)` を追加する。
   - 実際のライブ測定条件に近い条件を再現:
     - 音響伝播遅延（例: 15 ms = 720 サンプル @ 48 kHz）＋既知の PEQ 変化（例: `1 kHz +6 dB Q=4`, `250 Hz -5 dB Q=2`, `4 kHz +4 dB Q=3`）＋環境ノイズ（SNR ~25–30 dB 相当の無相関ピンク/ホワイトノイズ）を `Meas` 側へ印加。
     - `DelayEstimator` で遅延推定 → 遅延補正（`refDelaySamples` または `MeasurementEngine`）→ `TransferFunctionAccumulator` でデュアル FFT 測定 → `OctaveSmoother` → `EQProposer::propose()` で補正 EQ 案を生成。
     - **仕様 7.2 の厳密検証**:
       1. 推定された遅延誤差が `±0.2 ms` 以内であること。
       2. 提案された補正 EQ の中心周波数が真のピーク/ディップに対し **±1/6 オクターブ以内**（`std::abs(std::log2(f_prop / f_true)) <= 1.0 / 6.0`）、ゲインが真値の反転に対し **±1.5 dB 以内**（ノイズ下のため現実的かつ厳密に `±1.5 dB`、無ノイズ基準テストでは `±1.0 dB`）であること。
       3. 提案 EQ を適用して再測定した残差特性が、対象帯域（80 Hz〜12 kHz）で **±1.5 dB 以内** へ収束すること。
2. **CI ワークフロー強化 (`.github/workflows/build.yml`)**:
   - 既存の macOS Release (arm64) + Windows Debug に加え、以下を追加する:
     - **Windows Release** ビルド＆テスト（マトリクスまたはステップ追加で Debug / Release 両方を検証）。
     - **macOS Debug + ASan / UBSan** ジョブ（`-DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"` で `EasyEQTests` をビルド＆実行し、メモリ破壊・UB を CI で自動検知）。
     - タイムアウト・ccache は既存方針を尊重する。
3. **リポジトリ衛生 (`.gitignore`)**:
   - `.claude/` を `.gitignore` へ追記し、過去の作業用 worktree 群が `git status` を汚さないようにする。

## 2. 規約・制約
- `src/` および `CMakeLists.txt` は触らないこと。ビルドコマンド実行禁止。
- 日本語文字列リテラルには必ず `u8` プレフィックスを付ける。

## 3. 完了報告
- `.orchestra/reports/T018-wave3-e2e-and-ci.md` に変更一覧・テスト検証基準・CI ジョブ構成を記録すること。
