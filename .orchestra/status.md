# Orchestra Status

最終更新: 2026-12-03
司令塔: Antigravity (Orchestrator)
ワーカー実行基盤: OpenCode 複数並列（`--standalone`・非重複ファイル分割・多層無料フォールバック）

## 完了済みタスク（Wave 0 完了）

| ID | タイトル | 担当ワーカー | 状態 | 指示書 | 報告書 |
|---|---|---|---|---|---|
| T001 | AutomationServer 終了時安全性・単体テスト追加 | `implementer` → `reviewer` | `done` | [T001](tasks/T001-automation-server-safety.md) | [T001](reports/T001-automation-server-safety.md) / [Review](reports/T001-review.md) |
| T002 | 位相・遅延ページの完了チェックマーク更新漏れ修正 | `implementer` | `done` | [T002](tasks/T002-phase-checkmark-completeness.md) | [T002](reports/T002-phase-checkmark-completeness.md) |
| T003 | ゼロトラスト独立クロスチェック監査 | `reviewer` | `done` | [T003](tasks/T003-zero-trust-audit.md) | [T003](reports/T003-zero-trust-audit.md) |
| T004 | UI ハードコード文字列・重複コントロール・ドキュメント棚卸し | `chore` | `done` | [T004](tasks/T004-ui-string-and-doc-audit.md) | [T004](reports/T004-ui-string-and-doc-audit.md) |
| T005 | Wave 0-A: DSP 重大バグ 5 件修正＋回帰テスト | `implementer` → `reviewer` | `done` | [T005](tasks/T005-wave0-dsp-critical.md) | [T005](reports/T005-wave0-dsp-critical.md) / [Review](reports/T008-wave0-review.md) |
| T006 | Wave 0-B: PA 安全・緊急停止・Automation 折衷ガード | `implementer` → `reviewer` | `done` | [T006](tasks/T006-wave0-pa-safety.md) | [T006](reports/T006-wave0-pa-safety.md) / [Review](reports/T008-wave0-review.md) |
| T007 | Wave 0-C: データ原子的保存・SPL 校正保持・テスト地雷修正 | `implementer` | `done` | [T007](tasks/T007-wave0-data-spl-tests.md) | ビルド・181 PASS 確認済 |

## 進行中タスク（Wave 1: UI/UX デザイン刷新 — 3本並列）

デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md`

| ID | タイトル | 担当ワーカー | 状態 | 指示書 | 報告書 |
|---|---|---|---|---|---|
| T009 | Wave 1-A: テーマ・シェル・準備ページ刷新 | `implementer` (並列1) | `in-progress` | [T009](tasks/T009-wave1-theme-shell-setup.md) | [T009](reports/T009-wave1-theme-shell-setup.md) |
| T010 | Wave 1-B: チューニング・系統合わせ・EQ・卓シート刷新 | `implementer` (並列2) | `in-progress` | [T010](tasks/T010-wave1-tune-alignment-eq.md) | [T010](reports/T010-wave1-tune-alignment-eq.md) |
| T011 | Wave 1-C: 本番モード・補助ツール崩壊修正 | `implementer` (並列3) | `in-progress` | [T011](tasks/T011-wave1-live-mode-and-tools.md) | [T011](reports/T011-wave1-live-mode-and-tools.md) |
| T012 | Wave 1-D: MainComponent/Strings 結線・一括ビルド＆テスト | `implementer` (統合) | `pending` | — | — |

## 完了済みタスク（Wave 4: 安全・サービス統合・最終検証）

| ID | タイトル | 担当ワーカー | 状態 | 指示書 | 報告書 |
|---|---|---|---|---|---|
| T020 | Wave 4-A: 安全天井・動的クレスト・デバイスエラー同期 | `implementer` | `done` | [T020](tasks/T020-wave4-safety-ceiling-audio.md) | [T020](reports/T020-wave4-safety-ceiling-audio.md) |
| T021 | Wave 4-B: DelayService 単一化・H-1/H-4/P1-5 UI | `implementer` | `done` | [T021](tasks/T021-wave4-delay-service-and-ui.md) | [T021](reports/T021-wave4-delay-service-and-ui.md) |
| T022 | Wave 4-C: 完全な生位相・Ref 無音猶予・EQ 重み残点 | `implementer` | `done` | [T022](tasks/T022-wave4-tf-rawphase-refnotice-eq.md) | [T022](reports/T022-wave4-tf-rawphase-refnotice-eq.md) |
| T023 | Wave 4-D: AutomationServer レートリミット・読み取り専用トークン | `implementer` | `done` | [T023](tasks/T023-wave4-automation-server-guards.md) | [T023](reports/T023-wave4-automation-server-guards.md) |
| T024 | Wave 4-E: 設計仕様書の UI 方針確定（P1-6） | `chore` | `done` | — | [T024](reports/T024-wave4-design-doc-p1-6.md) |
| T025 | Wave 4-F: MainComponent/CMake 結線・M-2/P0-1/M-3/H-2・最終検証 | `implementer` | `done` | [T025](tasks/T025-wave4-main-wiring-and-verify.md) | [T025](reports/T025-wave4-main-wiring-and-verify.md) |

## Wave 5〜7: 機能拡張・統合検証

| ID | タイトル | 担当ワーカー | 状態 | 指示書 | 報告書 |
|---|---|---|---|---|---|
| T027 | Wave 5-A: 音声 Watchdog・スイープ・ホットプラグ | `implementer` | `done` | [T027](tasks/T027-wave5-audio-watchdog-sweep-hotplug.md) | [T027](reports/T027-wave5-audio-watchdog-sweep-hotplug.md) |
| T028 | Wave 5-B〜7-B: SPL 校正・LiveMode・平均化時間 | `implementer` | `done` | [T028](tasks/T028-wave5-spl-cal-and-live-mode.md) | [T028](reports/T028-wave5-spl-cal-and-live-mode.md) |
| T029 | Wave 5-C: スイープ FDW・IR・残響 | `implementer` | `done` | [T029](tasks/T029-wave5-sweep-fdw-ir-reverb.md) | [T029](reports/T029-wave5-sweep-fdw-ir-reverb.md) |
| T030 | Wave 6-A: 既存 EQ を考慮した EQ 提案 | `implementer` | `done` | [T030](tasks/T030-wave6-eq-proposer-existing.md) | [T030](reports/T030-wave6-eq-proposer-existing.md) |
| T031 | Wave 6-B: 遅延・IR・伝達関数 UI | `implementer` | `done` | [T031](tasks/T031-wave6-delay-ir-and-tf-ui.md) | [T031](reports/T031-wave6-delay-ir-and-tf-ui.md) |
| T032 | Wave 5〜7 統合: MainComponent 結線・最終検証 | `implementer` | `done` | [T032](tasks/T032-wave567-main-wiring-and-verify.md) | [T032](reports/T032-wave567-main-wiring-and-verify.md) |
| T032b | Wave 5〜7: テスト失敗 2 件の修正 | `implementer` | `done` | [T032b](tasks/T032b-wave567-test-fixups.md) | [T032b](reports/T032b-wave567-test-fixups.md) |
| T033 | Wave 5〜7 独立コードレビュー | `reviewer` | `done` | [T033](tasks/T033-wave567-review.md) | [T033](reports/T033-wave567-review.md) |
| T034 | Wave 5〜7 レビュー指摘修正（H-1/H-2・ループバック合算） | `implementer` | `done` | [T034](tasks/T034-wave567-review-fixes.md) | [T034](reports/T034-wave567-review-fixes.md) |

- T032 の結線・ビルド・テスト全件パス完了。`T032b` でテスト失敗 2 件を解消（`eshareaudio` タイポ修正、`coherenceIsSnrProxy` 設定位置修正、FDW テスト条件・期待値調整）。`EasyEQTests` 255 PASS / 3 SKIP、`EasyEQAssistant` ビルド成功。
- T033 の独立レビューで High 2 件（`temporaryOutputCeilingDb` のメモリオーダリング、`appliedSourceAtomic` の release/acquire 不一致）を指摘。T034 で release/acquire へ統一し、`DelayIrTab::finishLoopbackMeasurement()` の往復遅延合算から負小数切り捨て（`std::max (0.0, …)`）を除去。`EasyEQTests` 255 PASS / 3 SKIP、`EasyEQAssistant` ビルド成功。
