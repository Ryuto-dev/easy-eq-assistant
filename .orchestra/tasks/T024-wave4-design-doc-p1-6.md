# タスク指示書: T024-wave4-design-doc-p1-6

- 担当ワーカー: `chore`
- ブランチ / worktree: `main`（直下作業ツリー・他タスクと非重複ファイル分割）
- 関連 Issue: `P1-6` (`docs/DESIGN_PA_REDESIGN_2026-12.md` を現行 5 ステップ構成へ整合)

## 1. 目的と完了条件
- 目的:
  - 2026-12-03 の設計確定（現行の「作業の流れ 1〜5＋折りたたみ補助ツール（道具）＋測定系ページ 2〜4 の右インスペクタ」を維持し、3 画面統合にはしない方針）に合わせ、`docs/DESIGN_PA_REDESIGN_2026-12.md` の §1.1、§2、§2.2、§3 を現行実装と整合する記述へ更新する。
- 完了条件:
  - [ ] `docs/DESIGN_PA_REDESIGN_2026-12.md` に 2026-12-03 の確定方針注記を追加し、§1.1・§2 アスキー図・§2.2 (`SideNav` 5 ステップ `1 準備 / 2 測定 / 3 遅延・位相 / 4 EQ / 5 入れる値` + ショートカット `1`〜`5` + 右インスペクタのページ 2〜4 文脈表示 + 折りたたみ `補助ツール`)・§3 の画面構成見出しを現行構成に合わせて更新すること。
  - [ ] §2.1 (`StatusStrip`)、§2.3 (`TransportBar`)、§4 (`LiveModeOverlay`)、§5 (テーマ/タイポグラフィ)、§6 (Report v2) の仕様は損なわず維持すること。
  - [ ] `.orchestra/reports/T024-wave4-design-doc-p1-6.md` を作成し、状態 `done` を記録すること。

## 2. 触ってよい範囲・触ってはいけない範囲
- 編集許可:
  - `docs/DESIGN_PA_REDESIGN_2026-12.md`
  - `.orchestra/reports/T024-wave4-design-doc-p1-6.md`
- 編集禁止:
  - 上記以外のすべてのファイル

## 3. 参考ファイル・制約
- 参考ファイル:
  - `src/MainComponent.cpp:71-85, 1483-1528, 1931-1937`（読み取りのみ）
  - `src/UI/SideNav.cpp`（読み取りのみ）
  - `ISSUE_ANALYSIS.md` (`P1-6`)
  - `.orchestra/templates/report.md`
- 制約:
  - ソースコードやビルド成果物は一切変更・実行しないこと。

## 4. 詰まったときの扱い
- 完了・ブロックいずれの場合も、必ず `.orchestra/reports/T024-wave4-design-doc-p1-6.md` を作成して終了すること。
