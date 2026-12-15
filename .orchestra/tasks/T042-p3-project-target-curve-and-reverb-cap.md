# タスク指示書: T042-p3-project-target-curve-and-reverb-cap

- 担当ワーカー: `implementer`
- 使用モデル / 選定理由: `sakura/preview/GLM-5.3-Flash`（`~/.orchestra-eval/model-notes.md` より、単独 1 枠で ProjectStore 永続化・UI・DSP の整合性を高精度に実装するため選定）
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `#177`（項目 2: ターゲット曲線永続化 P2-4、項目 4: ReverbTab 8 s / 10 s 拡張）

## 1. 目的と完了条件
- 目的:
  1. **#177-2（P2-4）**: `Venue` にターゲット曲線設定（種別・傾斜・周波数範囲・CSV 点列）を保持し、`ProjectStore` の JSON 保存/読込（旧 `.eea` 互換含む）および `EQTab` と双方向同期する。
  2. **#177-4（Reverb 8 s / 10 s）**: `ReverbTab` の残響テール長コンボに `8 s` / `10 s` を追加し、サンプルレートや現在のスイープ長に応じて `MeasurementEngine::captureCapacity` に収まらない項目を無効化・ツールチップ明示する。また下流にあった `SweepAnalysis.h:551` の `8.0 s` ハードキャップと `ProjectStore.cpp:98` の `6.0 s` 保存キャップを `10.5 s` / `10.0 s` へ引き上げる。
- 完了条件:
  - [ ] `src/Core/ProjectStore.h`, `src/Core/ProjectStore.cpp`:
    - `TargetCurveConfig` 構造体を追加し `Venue` に `TargetCurveConfig targetCurve;` を持たせる：
      ```cpp
      struct TargetCurveConfig
      {
          int type = 0; // 0: flat, 1: tilt, 2: csv
          double tiltDbPerOct = -1.0;
          double minFreqHz = 40.0;
          double maxFreqHz = 16000.0;
          std::vector<std::pair<double, double>> csvPoints;
      };
      ```
    - `venueToVar()` と `venueFromVar()` で `"targetCurve"` オブジェクト（`type`, `tiltDbPerOct`, `minFreqHz`, `maxFreqHz`, `csvPoints` 各 `{freqHz, db}`）を保存・復元する。`"targetCurve"` が無い旧 `.eea` ファイルでは既定値のまま安全に読み込めること（`unknownProperties` へ漏れないことも維持）。
    - `ReverbRecord::fromResult()`（`ProjectStore.cpp:98`）の保存長上限 `6.0` を `10.0`（秒）へ引き上げる。
  - [ ] `src/UI/EQTab.h`, `src/UI/EQTab.cpp`:
    - `public` メソッド `void syncFromVenue();` を追加する（`ctx.project.currentVenue().targetCurve` から `targetCombo`・`tiltEditor`・`minFreqEditor`・`maxFreqEditor`・`csvTargetPoints` を復元し、`buildTargetPoints()` / `updateEqGraph()` / `updatePrediction()` を安全に反映する。呼び出し元の再入で値を上書きしないよう `dontSendNotification` + ガードフラグを使うこと）。
    - `EQTab` でターゲット設定（`targetCombo`, `tiltEditor`, `minFreqEditor`, `maxFreqEditor`, `loadTargetCsv()`）を変更した際、`ctx.project.currentVenue().targetCurve` にも書き戻す（`saveTargetToVenue()` ヘルパー）。
  - [ ] `src/DSP/SweepAnalysis.h`:
    - **L551 のみ**変更: `sampleRate * 8.0` → `sampleRate * 10.5`（10 s テールが残響解析で 8 s に切り詰められないようにする）。他行は触らないこと。
  - [ ] `src/UI/ReverbTab.h`, `src/UI/ReverbTab.cpp`:
    - `tailCombo` に `8 s（超大ホール）`（id 8）と `10 s（残響室・大聖堂）`（id 10）を追加する。
    - `updateTailOptionsForCapacity()` を実装し、現在の `ctx.engine.getCurrentSampleRate()` と選択中スイープ長 `lengthCombo.getSelectedId()`（および `0.3 s` プリロール）が `MeasurementEngine::captureCapacity` 内に収まる最大テール長 `availableTailSec` を計算し、収まらない項目を `tailCombo.setItemEnabled (id, false)` で無効化し、選択中が上限を超えていたら有効な最大項目へ自動クランプして `tailCombo.setTooltip(...)` / `statusLabel` 等で理由を明示する。`lengthCombo.onChange` と `timerTick()`（サンプルレート変化検知時）から呼ぶ。
  - [ ] テスト追加:
    - `tests/ProjectFormatTests.cpp`: `Venue::targetCurve`（Flat / Tilt / CSV 点列・周波数範囲）の保存→読込往復テスト、および `"targetCurve"` を含まない旧形式 JSON 読み込みの後方互換テストを追加する。
    - `tests/SweepAnalysisTests.cpp`: `9.5 s` 程度の長残響テール（`RT ≈ 4 s`）を `analyseBand()` / `analyseReverb()` が `8.0 s` で打ち切らず解析できることを検証するテストを追加する。
  - [ ] `.orchestra/reports/T042-p3-project-target-curve-and-reverb-cap.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `src/Core/ProjectStore.h`
  - `src/Core/ProjectStore.cpp`
  - `src/UI/EQTab.h`
  - `src/UI/EQTab.cpp`
  - `src/DSP/SweepAnalysis.h`（L551 の 8.0 → 10.5 のみ）
  - `src/UI/ReverbTab.h`
  - `src/UI/ReverbTab.cpp`
  - `tests/ProjectFormatTests.cpp`
  - `tests/SweepAnalysisTests.cpp`
  - `.orchestra/reports/T042-p3-project-target-curve-and-reverb-cap.md`
- 編集禁止:
  - 上記以外のすべてのファイル（`MainComponent.cpp` は統合タスクで触るため編集禁止）

## 3. 参考ファイル・制約
- 制約:
  - **重要（並列実行制約）**: 他タスクが並列で作業するため、**このタスク内では `cmake --build` や `ctest` を実行しないこと**。
  - 非 ASCII 文字列には必ず C++20 `u8"..."` を使うこと。
  - 既存コメント・docstring は変更に無関係な限り維持すること。

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/T042-p3-project-target-curve-and-reverb-cap.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T042-p3-project-target-curve-and-reverb-cap.md` を作成して終了すること。
