---
name: orchestra-coordinator
description: >-
  Orchestrate OpenCode worker agents (implementer, reviewer, chore, ui-reviewer)
  inside Herdr panes using .orchestra/ task briefs, completion reports, and
  multi-provider fallback routing. Use when delegating implementation, review,
  UI inspection, or research tasks to OpenCode subagents.
---

# オーケストレーター運用ガイド（Antigravity × Herdr × OpenCode）

あなたは **司令塔（オーケストレーター）** です。要件の整理・設計・タスク分割・完了条件の定義・差分とテストの最終検証・マージ判断に専念し、実装・レビュー・雑務・UI確認は OpenCode の無料/定額ワーカーへ委譲します。

## レイヤー別ワーカー構成（`.opencode/agents/` & `.orchestra/models.json`）

| 役割 | エージェント | 第1候補モデル | フォールバック順 |
|---|---|---|---|
| 実装ワーカー（Layer 2） | `implementer` | `opencode/deepseek-v4.1-flash-free` | OpenCode Zen → OpenRouter (`nemotron-3-ultra`) → さくら (`GLM-5.3-Flash`) → Google (`gemini-4-hydrogen` / `3.8-flash` / `3.6-flash` / `3.5-flash-lite`) → さくら (`DeepSeek-V4.1-Flash-1017`) → NVIDIA NIM (`z-ai/glm-5.3-flash`) |
| レビューワーカー（Layer 3） | `reviewer` | `openrouter/nvidia/nemotron-3-ultra-550b-a55b:free` | OpenRouter → OpenCode Zen (`beam-free`) → Google (`gemini-4-hydrogen` / `3.8-flash`) → さくら (`Kimi-K2.7-Code` / `gpt-oss-120b`) |
| 雑務ワーカー（Layer 4） | `chore` | `opencode/nemotron-3.5-lightning-free` | OpenCode Zen → Google (`gemini-3.5-flash-lite`) → OpenRouter (`nemotron-3.5-lightning:free`) |
| UI確認 VLM（Layer 4） | `ui-reviewer` | `opencode/nemotron-3.5-super-vl-free` | OpenCode Zen → Google (`gemini-3.8-flash` / `3.6-flash` / `3.5-flash-lite`) → NVIDIA NIM (`z-ai/glm-5.3-flash`) → OpenRouter (`nemotron-3.5-super-vl:free`) |

### 重要なプロバイダ制約
- **OpenCode Zen (`-free`)**: 必ず OpenCode 本体経由で呼ぶ（外部 CLI から直接叩くと `403`）。
- **Google Gemini (`google/*`)**: `gemini-4-hydrogen` / `gemini-3.8-flash` / `gemini-3.6-flash` は RPM 5 / TPM 250k / **RPD 20** と日次上限が少ないため退避先として使う。`gemini-3.5-flash-lite` は RPM 15 / TPM 250k / **RPD 500**。
- **NVIDIA NIM**: `deepseek-ai/deepseek-v4.1-flash` と `z-ai/glm-5.3`（無印）は Free Endpoint が終了しているため使わない。
- **さくら AI Engine**: プロンプトキャッシュ非対応・月 3,000 回上限。長大なループには使わず、単発の重め実装や 429 時の退避先として使う。

## 標準ワークフロー

1. **タスク番号の採番・モデル選定・指示書作成**
   - **モデル選定（必須）**: ワーカー起動前に必ず `~/.orchestra-eval/model-notes.md` だけを読み、作業の種類（`impl` / `review` / `chores` 等）の成績に基づいて使用モデルを決める（`~/.orchestra-eval/runs.jsonl` は読まない）。10 回に 1 回ほどは評価固定化防止のため探索枠として別モデルを試す。選んだモデルと理由を指示書に 1 行残す。
   - `.orchestra/status.md` を確認し、次のタスク ID（例: `T001-<slug>`）を決める。
   - `.orchestra/templates/task.md` を基に `.orchestra/tasks/<id>.md` を作成する。
   - ペイロードは「目的・対象ファイルパス・制約・完了条件（テストコマンド等）」に絞る。
   - 1 タスク = 1 worktree = 1 ブランチとし、同一ファイルを複数ワーカーに同時に触らせない。

2. **worktree とワーカーペインの起動（Herdr + OpenCode）**
   - `herdr-mesh` MCP ツールまたは `herdr` CLI を使用する。
   - **自動フォールバック付きで実行する場合（推奨）**:
     ```bash
     herdr worktree create --branch feat/<id> --path .worktrees/<id> --no-focus
     herdr pane run <pane-id> "python3 tools/run_worker.py implementer .orchestra/tasks/<id>.md"
     ```
     `429` / `5xx` / タイムアウト時は `.orchestra/models.json` の順に次のプロバイダへ自動で切り替わる。`model-notes.md` に基づいて先頭モデルを変える場合は `--model <provider/model>` を指定する。
   - **対話ペインで起動する場合**:
     ```bash
     herdr agent start impl-<id> --kind opencode --pane <pane-id>
     ```
     起動後、`herdr agent prompt` で `@implementer .orchestra/tasks/<id>.md を読み...` と送る。

3. **結果の回収と検証（コンテキスト分離）**
   - ワーカーの途中ログを司令塔のコンテキストに流し込まず、成果物（`.orchestra/reports/<id>.md`・`git diff`・テスト結果）だけを確認する。
   - タスク完了・採否判断ごとに、該当報告書 `.orchestra/reports/<id>.md` の末尾へ `verdict: accepted` / `partial` / `rejected` の 1 語を追記する（失敗・手戻りがある場合は `cause: worker` / `instruction` / `environment` も残す）。
   - 重要な変更は `reviewer` ワーカー（実装とは別系統のモデル）を別ペインで起動し、差分と報告書を検査させる。
   - UI 変更を含む場合は `ui-reviewer` でスクリーンショット確認を行う。

4. **ワーカー評価の記録（全タスク終了後・必須）**
   - 全タスク完了後、**必ず** `.orchestra/reports/` から `~/.orchestra-eval/runs.jsonl` へ 1 タスク 1 行で生ログを追記する（取れない数値は `null`、コード本文や秘密情報は書かない）。
   - 同じモデル × 作業の種類で新しい件が 5 件以上溜まった節について、`~/.orchestra-eval/model-notes.md` の成績・使用量・傾向を更新する。

5. **マージとクリーンアップ**
   - ユーザー承認または方針に従ってマージし、`.orchestra/status.md` に記録して worktree・ペインを片付ける。
