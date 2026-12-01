# タスク指示書: T012b-wave1-review

- 担当ワーカー: `reviewer`（Wave 1 UI/UX 刷新のコードレビュー・読み取り専用）
- デザイン正本: `docs/DESIGN_PA_REDESIGN_2026-12.md`
- 制約: 読み取り専用。ビルドコマンド実行禁止。ソースファイル編集禁止（レポート作成のみ）。

## 1. レビュー対象
`git diff -- src/` の全差分（Wave 1: T009〜T012）。
具体的には以下を重点的にチェックすること:
1. **ダングリングポインタ・ライフタイム安全性**: `SafePointer` / `async` / `ModalCallbackFunction` / `FileChooser::launchAsync` のラムダキャプチャ安全性。
2. **1100×700 時のレイアウト崩壊・クリッピング**: `resized()` の高さ・幅計算で負値や 0px 潰れ・ボタン重なりが発生しないか（特に `StatusStrip`・`BottomBar`・`SetupPage`・`DelayIrTab`・`EQTab`・`TransferFunctionTab`・`ApplyValues`・`LiveModeOverlay`・`RtaSplTab`・`VenueTab`・`MainComponent`）。
3. **テーマ切替・ダーク/ライト視認性**: `onDanger` 赤バッジ白文字、`averageTrace`、`restyleTree` のロール保持。
4. **PA 安全・導線結線**: `StatusStrip` 系統切替と `setOutputRoutingMask` 同期、`BottomBar::resetOverLimitConfirmation()`、モーダル中 `Esc` 誤爆防止、`L` キー本番モードトグル、`RtaSplTab` 校正トーン停止時のピンクノイズ復帰。
5. **仕様違反・日本語 `u8` 漏れ・C++20 UB**: 未初期化メンバ、ゼロ除算、`NaN` ガード漏れ。

## 2. 出力形式
`.orchestra/reports/T012b-wave1-review.md` に以下を記録すること:
- 判定: `approve` / `request_changes`
- Critical / High の指摘（ファイル名・行番号・再現条件・具体修正案）
- Medium / Low の改善提案（任意）
