#!/usr/bin/env python3
"""OpenCode ワーカーを仕様書のフォールバック順で実行するラッパー。"""

import argparse
import json
import os
import signal
import subprocess
import sys
from pathlib import Path

RETRYABLE_PATTERNS = (
    "429",
    "rate limit",
    "too many requests",
    "quota",
    "502",
    "503",
    "504",
    "overloaded",
    "timeout",
    "timed out",
    "403",
    "model not found",
)


def load_models(models_path: Path, role: str) -> list[str]:
    data = json.loads(models_path.read_text(encoding="utf-8"))
    roles = data.get("roles", {})
    if role not in roles:
        raise KeyError(f"Unknown role '{role}'. Available: {', '.join(roles.keys())}")
    return list(roles[role].get("models", []))


def is_retryable(output: str) -> bool:
    lower = output.lower()
    return any(pat in lower for pat in RETRYABLE_PATTERNS)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run OpenCode worker with fallback models.")
    parser.add_argument("role", choices=["implementer", "reviewer", "chore", "ui-reviewer"])
    parser.add_argument("task_file", help="Path to .orchestra/tasks/Txxx.md")
    parser.add_argument("--model", help="Override model list with a single provider/model")
    parser.add_argument("--timeout", type=int, default=600, help="Per-attempt timeout in seconds")
    parser.add_argument("--prompt", help="Optional extra instruction appended after task brief notice")
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    models_path = repo_root / ".orchestra" / "models.json"
    models = [args.model] if args.model else load_models(models_path, args.role)

    task_rel = args.task_file
    report_rel = task_rel.replace("tasks/", "reports/")
    prompt_text = (
        f"{task_rel} を読み、指示書に従って作業してください。"
        f"完了またはブロック時は {report_rel} に報告を書き、"
        "状態（done / blocked / needs-review）を明記してください。"
    )
    if args.prompt:
        prompt_text += f"\n\n補足: {args.prompt}"

    report_path = repo_root / report_rel
    report_mtime_before = report_path.stat().st_mtime if report_path.exists() else 0.0

    for idx, model in enumerate(models, start=1):
        print(f"[run_worker] ({idx}/{len(models)}) role={args.role} model={model}", flush=True)
        cmd = ["opencode", "run", "--standalone", "--auto", "--agent", args.role, "--model", model, prompt_text]
        proc = subprocess.Popen(cmd, cwd=repo_root, start_new_session=True)
        try:
            rc = proc.wait(timeout=args.timeout)
        except subprocess.TimeoutExpired:
            try:
                os.killpg(proc.pid, signal.SIGTERM)
                proc.wait(timeout=5)
            except Exception:
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except Exception:
                    pass
            if report_path.exists() and report_path.stat().st_mtime > report_mtime_before:
                print(
                    f"[run_worker] timeout ({args.timeout}s) on {model}, but {report_rel} was written; treating as done.",
                    file=sys.stderr,
                    flush=True,
                )
                return 0
            print(f"[run_worker] timeout ({args.timeout}s) on {model}, trying next fallback...", file=sys.stderr, flush=True)
            continue

        if rc == 0:
            return 0

        print(f"[run_worker] failed (rc={rc}) on {model}", file=sys.stderr, flush=True)
        if idx < len(models):
            print("[run_worker] falling back to next model...", file=sys.stderr, flush=True)
            continue
        return rc or 1

    print("[run_worker] all fallback models exhausted.", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
