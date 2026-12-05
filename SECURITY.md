# Security Policy

## Supported Versions

現在は開発中の最新 `main` ブランチ（v0.3.x 系）に対してセキュリティ修正を行っています。

## Reporting a Vulnerability

セキュリティ上の脆弱性を発見した場合は、公開 Issue には直接詳細を書かず、以下のいずれかの方法でご連絡ください：

1. **GitHub Security Advisories（推奨）**: リポジトリの「Security」タブ →「Advisories」→「Report a vulnerability」から非公開で報告してください。
2. 連絡がつきにくい場合は、機密情報や再現手順の核心を伏せた状態で Issue からご連絡ください。

## セキュリティ設計に関する補足

- **Automation Server (`src/Automation/AutomationServer.*`)**:
  - 自動化用の HTTP/TCP サーバーはローカルホスト（`127.0.0.1`）のみにバインドされます。
  - 認証トークンは設定ファイル（`EasyEQAssistant.xml`）ではなく専用の `automation.token` ファイルに保存され、macOS / Linux / BSD ではパーミッション `0600` が設定されます（Windows での ACL 強化は Issue #179 で追跡中）。
  - 外部ネットワークに公開する用途では設計されていません。
