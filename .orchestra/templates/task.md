# タスク指示書: <T00X>-<slug>

- 担当ワーカー: `implementer` / `reviewer` / `chore`
- 使用モデル / 選定理由: `<provider/model>`（`~/.orchestra-eval/model-notes.md` に基づく選定理由を 1 行）
- ブランチ / worktree: `<branch-name>`（例: `.worktrees/T001-<slug>`）
- 期限目安: <目安時間・回数>

## 1. 目的と完了条件
- 目的:
- 完了条件（検証可能な形で記述）:
  - [ ] ...
  - [ ] 関連テストがパスすること（例: `cmake --build build --target EasyEQTests && ctest --test-dir build --output-on-failure`）

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `...`
- 編集禁止:
  - 上記以外のすべてのファイル（特に共有設定・別タスクの作業範囲）

## 3. 参考ファイル・制約
- 参考ファイル:
  - `...`
- 制約:
  - 勝手な依存追加・仕様外の設計変更は禁止
  - ビルド・テストの実行手順は `README.md` / `docs/PROGRESS.md` に従うこと

## 4. 詰まったときの扱い
- 推測で進めず、状態を `blocked` にして `.orchestra/reports/<T00X>-<slug>.md` に未解決事項を報告すること。
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/<T00X>-<slug>.md` を作成して終了すること。
