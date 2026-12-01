# タスク指示書: T002-phase-checkmark-completeness

- 担当ワーカー: `implementer`
- 作業ディレクトリ / ブランチ: 現ワークスペース（`main`）
- 期限目安: 10分以内

## 1. 目的と完了条件

### 目的
サイドナビの「3 遅延・位相（`pageDelay`）」の完了チェックマーク（`Session::phaseMeasured`）の更新漏れを完全に塞ぎ、単体テストで確認する。

### 背景（現状の確認結果）
- `HEAD`（`f77c2e38`）では `MainComponent::timerCallback()` に `sideNav.setStepState (pageDelay, ...)` 自体が抜けていた。
- 現在のワークツリーには `Session::phaseMeasured` / `Session::notePhaseFrame()` と `sideNav.setStepState (pageDelay, session.phaseMeasured, false)` がすでに追加されているが、以下の経路に更新漏れがある：
  1. `DelayIrTab::finishLoopbackMeasurement()`（ループバック校正の測定完了時）で `ctx.project.currentSession().notePhaseFrame (frame)` が呼ばれていない。
  2. `DelayIrTab::applyDelay()`（測定済み推定遅延の適用時）および `DelayIrTab::setAppliedDelayMs()`（IR グラフクリック等の遅延適用時、ただし実測 IR/推定がある場合）で `phaseMeasured` を確実に立てておく必要がある（`applyDelay()` は `lastEstimate.valid` チェック後なので `ctx.project.currentSession().phaseMeasured = true;` を設定してよい。`mouseDown` の IR クリック経由の `setAppliedDelayMs` は測定済み IR が描画されている状態でのみ呼ばれるため、IR クリック適用時にも `phaseMeasured = true;` にする）。
  3. `MainComponent::timerCallback()`（1544 行付近）:
     - 既存の `if (! session.phaseMeasured && engine.getMeasurement().isMeasuring() && engine.getMeasurement().getAverages() > 0)` に加え、`MTW` モード有効時（`engine.getMeasurement().isMtwEnabled()`）でも `getLatestMtwFrame()` または `getLatestFrame()` の有効フレームを確実に拾うこと。
     - また、`MainComponent.cpp:1530-1531` のコメント（作業ナビの完了マーク一覧）に「遅延・位相 = 遅延または位相を測定済み」を追記すること。
     - ※ 注意: `isMeasuring()` を無条件に外すと「新セッション切替直後に停止済みの古い `publishedFrame` で勝手に `phaseMeasured = true` になる」ため、セッション越しの誤点灯を起こさないこと（`ProjectFormat.PhaseMeasurementSurvivesStopAndReloadOnlyInItsSession` の意図を維持すること）。
  4. `tests/ProjectFormatTests.cpp` に、`Session::notePhaseFrame` の境界条件テスト（空フレーム・NaN/Inf 複素応答で false のまま、有限の非ゼロ複素応答で true になること、またスナップショット付きプロジェクト読込で `phaseMeasured` 未保存の旧形式 `.eea` でもスナップショットから復元されること）を追加または拡充すること。

### 完了条件
- [ ] 上記 1〜4 がすべて実装されていること
- [ ] `cmake --build build --target EasyEQTests` が警告・エラーなく成功すること
- [ ] `./build/EasyEQTests --gtest_filter='ProjectFormat.*' --gtest_brief=1` および全テスト `./build/EasyEQTests --gtest_brief=1` が PASS すること（実機スキップ 3 件を除く）
- [ ] `.orchestra/reports/T002-phase-checkmark-completeness.md` に完了報告が書かれていること

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/UI/DelayIrTab.cpp`
  - `src/MainComponent.cpp`
  - `tests/ProjectFormatTests.cpp`
  - `.orchestra/reports/T002-phase-checkmark-completeness.md`
- **編集禁止**:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/UI/DelayIrTab.cpp`（1040〜1070 行、1140〜1170 行、1218〜1265 行）
  - `src/MainComponent.cpp`（1530〜1555 行）
  - `src/Core/ProjectStore.h`, `src/Core/ProjectStore.cpp`（202〜218 行）
  - `tests/ProjectFormatTests.cpp`
- 制約:
  - 非 ASCII 文字列リテラルには必ず `u8` プレフィックスを付けること。
  - 既存の未コミット変更を壊さないこと（必要な箇所だけ最小限に編集）。

## 4. 詰まったときの扱い
- 推測で範囲外を触らず、状態を `blocked` として `.orchestra/reports/T002-phase-checkmark-completeness.md` に報告すること。
- 完了・ブロックいずれの場合も `.orchestra/templates/report.md` 準拠で `.orchestra/reports/T002-phase-checkmark-completeness.md` を作成すること。
