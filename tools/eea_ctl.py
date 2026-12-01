#!/usr/bin/env python3
"""Easy EQ assistant の自動操作サーバ（127.0.0.1:47823）にコマンドを送る。

使い方:
    python3 tools/eea_ctl.py state
    python3 tools/eea_ctl.py devices
    python3 tools/eea_ctl.py frame --curve
    python3 tools/eea_ctl.py measurement start
    python3 tools/eea_ctl.py noise start --level -30
    python3 tools/eea_ctl.py delay --ms 12.5
    python3 tools/eea_ctl.py raw '{"cmd":"channel","output":2}'

トークンは既定でアプリ設定ディレクトリの automation.token
(~/Library/Application Support/EasyEQAssistant/automation.token) から読む。
後方互換として、旧版が ~/Library/Logs/EasyEQAssistant/eeq.log に残した
"automation server: ... token <token>" もフォールバックで読む。
環境変数 EEA_TOKEN で上書きできる。
"""
import argparse
import json
import os
import re
import socket
import sys
from pathlib import Path

HOST = "127.0.0.1"
PORT = int(os.environ.get("EEA_PORT", "47823"))
TOKEN_FILE = Path.home() / "Library/Application Support/EasyEQAssistant/automation.token"
LOG = Path.home() / "Library/Logs/EasyEQAssistant/eeq.log"


def read_token() -> str:
    if os.environ.get("EEA_TOKEN"):
        return os.environ["EEA_TOKEN"]
    try:
        token = TOKEN_FILE.read_text(encoding="utf-8").strip()
        if token:
            return token
    except OSError:
        pass
    # 後方互換: 旧版はログに平文トークンを残していた。新規ログには出さない
    try:
        text = LOG.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""
    matches = re.findall(r"automation server: .*?token (\S+)", text)
    return matches[-1] if matches else ""


def call(request: dict, token: str) -> dict:
    if token:
        request.setdefault("token", token)
    with socket.create_connection((HOST, PORT), timeout=10) as sock:
        sock.sendall((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        line = sock.makefile("rb").readline()
    if not line:
        raise RuntimeError("サーバから応答がありません（アプリは起動していますか？）")
    return json.loads(line.decode("utf-8"))


def main() -> int:
    parser = argparse.ArgumentParser(description="Easy EQ assistant 自動操作クライアント")
    parser.add_argument("command", help="ping/state/devices/measurement/noise/frame/spl/delay/channel/temperature/log/report/ui/raw")
    parser.add_argument("action", nargs="?", default="", help="start / stop など")
    parser.add_argument("--level", type=float, help="noise のレベル (dBFS)")
    parser.add_argument("--ms", type=float, help="delay の ms")
    parser.add_argument("--samples", type=int, help="delay の サンプル数")
    parser.add_argument("--curve", action="store_true", help="frame で周波数カーブも取得")
    parser.add_argument("--lines", type=int, default=80, help="log の行数")
    parser.add_argument("--page", help="ui で切り替えるページ")
    parser.add_argument("--raw", action="store_true", help="結果をそのまま JSON で出す")
    args = parser.parse_args()

    token = read_token()

    if args.command == "raw":
        if not args.action:
            parser.error("raw には JSON が必要です")
        request = json.loads(args.action)
    else:
        request = {"cmd": args.command}
        if args.action:
            request["action"] = args.action
        if args.level is not None:
            request["levelDb"] = args.level
        if args.ms is not None:
            request["ms"] = args.ms
        if args.samples is not None:
            request["samples"] = args.samples
        if args.curve:
            request["curve"] = True
        if args.lines:
            request["lines"] = args.lines
        if args.page:
            request["page"] = args.page

    try:
        response = call(request, token)
    except Exception as error:  # noqa: BLE001 - CLI はエラーをそのまま見せる
        print(f"接続できません: {error}", file=sys.stderr)
        return 2

    print(json.dumps(response, ensure_ascii=False, indent=2))
    return 0 if response.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())
