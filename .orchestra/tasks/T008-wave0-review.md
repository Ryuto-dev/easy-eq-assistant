# レビュー指示書: T008-wave0-review

- 担当ワーカー: `reviewer`（読み取り専用・別系統モデルによる検証）
- 対象タスク: `T005-wave0-dsp-critical` および `T006-wave0-pa-safety`

## 1. 目的と完了条件
`T005`（DSP 重大バグ 5 件）と `T006`（PA 安全・緊急停止・Automation 折衷ガード）の `git diff` と報告書（`.orchestra/reports/T005-wave0-dsp-critical.md`, `.orchestra/reports/T006-wave0-pa-safety.md`）を読み取り専用でクロスチェックし、`.orchestra/reports/T008-wave0-review.md` へ出力すること。

## 2. 重点検査観点
1. `T005`: D-1/D-2/D-4/D-5/D-6 の数式・境界条件・既存テストへの副作用（特に `ImpulseResponseBuilder` の循環シフト、MTW 補間、EQProposer の `maxPlaceable` ガード）。
2. `T006`: `AudioEngine` オーディオスレッドの RT 安全性（ロック/ヒープ確保が増えていないか）、`emergencyStop()` の単調減少保証、`LimitTestTab` の遅延復元タイミング、`MainComponent` 自動操作コマンドの抜け穴有無。
3. 判定（`approve` / `changes-requested`）と重大度順の指摘一覧。

## 3. 制約
- ソースコードの編集禁止。ビルドコマンドは実行しないこと（並行稼働中の T007 と `build/` が競合するため）。
