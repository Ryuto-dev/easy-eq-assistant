# レビュー指示書: T003-zero-trust-audit

- 担当ワーカー: `reviewer`（読み取り専用・別系統モデルによるクロスチェック監査）
- 作業ディレクトリ: 現ワークスペース（ソースコードの変更は一切禁止）

## 1. 目的と完了条件
「Easy EQ assistant」の原点である `Easy EQ assistant 仕様書.md`（ライブ PA/SR システム調整補助ソフト）を基準に、すべての既存コード・ドキュメントをゼロトラストで独立監査し、以下の 4 点についてレポートを `.orchestra/reports/T003-zero-trust-audit.md` に出力すること（ファイル書き込み権限がない場合は標準出力に同じ内容を出してよい）。

1. **目的・UX のブレ（肥大化・混乱の根本原因）**:
   - `src/MainComponent.cpp`, `src/UI/SideNav.*`, `src/UI/Strings.h`, `src/UI/SetupPage.cpp`, `src/UI/TransferFunctionTab.cpp`, `src/UI/DelayIrTab.cpp`, `src/UI/EQTab.cpp`, `src/UI/ApplyValues.cpp`, `src/UI/VenueTab.cpp` を確認し、ライブ PA エンジニアが「何の画面で何をすべきか分からなくなる」構造的要因・重複 UI・仕様との食い違いを指摘する。
2. **ライブ PA 現場で致命的なバグ・安全上の懸念**:
   - `src/Audio/AudioEngine.cpp`, `src/UI/LimitTestTab.cpp`, `src/MainComponent.cpp`（ショートカット・自動化コマンド・出力制御）を監査し、意図しない爆音・フェード漏れ・状態不整合・計算バグがあれば具体的な `file:line` と確度（`[確]`/`[導]`/`[推]`）付きで挙げる。
3. **レポート書き出し機能の現状と課題**:
   - `src/UI/VenueTab.cpp`（PNG レポート & HTML レポート）と `src/Core/RoomReport.{h,cpp}`、`src/Core/Exporters.{h,cpp}` を確認し、Web ブラウザ起動に依存している問題点・カスタマイズ不能な箇所・ライブ PA 調整控え（仕様 6.4）とのズレを指摘する。
4. **ライブ PA 調整補助ソフトとして次にやるべき優先事項 & Enhancement 提案**（上位 5〜8 項目）。

## 2. 制約
- **ソースコードは一切変更禁止**（読み取り専用監査のみ）。
- 実装は行わず、事実ベース（`file:line` 引用）の指摘と方針提案のみを行うこと。
