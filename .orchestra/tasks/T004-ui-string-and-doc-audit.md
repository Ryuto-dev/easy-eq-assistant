# 調査指示書: T004-ui-string-and-doc-audit

- 担当ワーカー: `chore`（読み取り専用調査・ソース変更禁止）
- 作業ディレクトリ: 現ワークスペース

## 1. 目的と完了条件
`src/UI/` 全体と `docs/` 全体・`README.md` を調査し、以下を `.orchestra/reports/T004-ui-string-and-doc-audit.md` に簡潔にまとめること（ソースコード・ドキュメントの編集は禁止）：
1. `src/UI/Strings.h` を通さず直接コードにハードコードされている日本語 UI 文字列の主な箇所（ファイル名と件数・具体例）。
2. 複数のタブ・バーに重複配置されている操作コントロール一覧（例: 開始/停止、励起、遅延測定、スナップショット、校正、温度入力、系統選択など）。
3. `README.md`, `docs/PROGRESS.md`, `docs/ROADMAP_FIELD_READY.md`, `docs/VERIFICATION_CHECKLIST.md` に残っている古い情報や現在のコードと矛盾する記述。

## 2. 制約
- ソースコードや既存ドキュメントは一切編集しないこと。
- 報告書のみ `.orchestra/reports/T004-ui-string-and-doc-audit.md` に出力すること。
