# レビュー指示書: T001-review

- 担当ワーカー: `reviewer`（読み取り専用）
- 対象タスク指示書: `.orchestra/tasks/T001-automation-server-safety.md`
- 対象完了報告: `.orchestra/reports/T001-automation-server-safety.md`

## 1. 目的と完了条件
`T001-automation-server-safety` の変更内容（`src/Automation/AutomationServer.h`, `src/Automation/AutomationServer.cpp`, `tests/AutomationServerTests.cpp`, `CMakeLists.txt`）を読み取り専用で検査し、レビュー結果を `.orchestra/reports/T001-review.md` に記載すること（もしファイル作成権限がない場合は、標準出力に同じフォーマットでレビュー結果を出力すること）。

## 2. 検査観点
1. `T001-automation-server-safety.md` の要件 1〜4 をすべて満たしているか。
2. 許可されたファイル以外を変更していないか（`git diff --name-only` 等で確認）。
3. C++ の寿命管理・スレッド安全性・エッジケース（`alive` トークンのデータ競合、JSON 生成、エンコーディング、テストの安定性など）に問題がないか。
4. 完了報告書の記述と実際のコード・テスト結果に食い違いがないか。

## 3. 出力形式
- 判定: `approve` または `changes-requested`
- 指摘一覧（重大度順: Critical / High / Medium / Low、具体的なファイル名・行番号・理由・改善案）
