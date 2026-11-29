# 実機テスト計画（2026-11-30）

機材構成と、当日の確認項目。ビルド `0.3.0`（commit `c4e9035` 以降）を `/Applications/EasyEQAssistant.app` に入れてある。

## 機材構成（決めておくこと）

| 役割 | 機材 | 接続 |
|---|---|---|
| 卓 | Midas MR18 | Mac と USB |
| 入力（インターフェイス） | **MR18 の USB オーディオ**（だめなら BMG-22M） | ECM8000 → MR18 の Input 1 |
| 出力 | **Mac のヘッドホン端子** | MR18 の Line In などへ |
| 測定マイク | Behringer ECM8000（**校正ファイル無し** → アプリは「マイク補正なし」を選ぶ） | MR18 からファンタム +48 V |
| FOH | YAMAHA CHR12（PX5） | MR18 の AUX/バス出力 |
| SUB | YAMAHA CXS15XLF（PX10） | 同上 |
| Surround | Pioneer CS-V19（PX3） | 同上 |

### 入力と出力が別デバイスであることの意味

- 入力 = MR18（USB）、出力 = Mac ヘッドホン端子は**クロックが別**。アプリは自動で macOS の集約デバイスを作って 1 つのデバイスとして開く（ログに `aggregate device: created ...` が出る）。残ったわずかなドリフトは `MeasurementEngine` の `ClockDriftCompensator` が補正する（`state` の `estimatedDriftPpm` / `compensatedDriftPpm` で確認できる）。
- 集約デバイスのマスタークロックは入力側（MR18）に寄せてある。ヘッドホン出力側がドリフト補償される向きになる。
- **Esc キーでいつでも無音**にできる（緊急停止）。出力上限（`outputCeilingDb`）も設定できる。

### 当日決める入出力チャンネル

- アプリの出力 ch → Mac ヘッドホン → MR18 のどの Line In に刺すかを決め、MR18 側で FOH / SUB / Surround の 3 系統に振る（M-AIR アプリでルーティング）。
- アプリ側は `outputChannel`（0 始まり）と `routingMask` で系統ごとに出す先を変える。MR18 は入力 8 ch 開くので、Ref/Meas は `refChannel` / `measChannel`（0 始まり）で選ぶ。
- 測定の順番は「SUB 単体 → FOH 単体 → 合成 → Surround」。

## 朝いちばんの起動確認

1. `/Applications/EasyEQAssistant.app` を起動。スプラッシュにバージョンと commit が出る。
2. 準備ページで入力 = MR18（ECM8000 の刺った ch）、出力 = MacBook Pro のヘッドホン を選ぶ。
3. ゲイン調整: ピンクノイズを出して Ref/Meas のメーターがクリップしない範囲に。ECM8000 は感度が低いので MR18 のゲインを上げ気味に。
4. `Delay Finder`（D キー）で遅延検出 → 適用。Ref と Meas の時間差が埋まることを確認。
5. 測定開始（Space）→ 伝達関数が描ける。コヒーレンスが上がるまで待つ。

## 検証項目（音場計算が物理どおりか）

- **遅延⇄距離**: 気温を入れると 343 m/s 基準の換算に変わるか。マイクを既知の距離だけ動かして、遅延の増分が `Δd / (331.5 + 0.6T)` と一致するか（例: 1 m で約 2.9 ms @22 ℃）。
- **音速の温度依存**: 遅延値が気温入力で変わること（issue #136 の換算）。
- **SPL**: 同じ音源で RTA/SPL の値が上下し、Leq が積算されるか。絶対値は校正器が無いので**相対確認**まで。
- **コヒーレンス**: S/N が悪い帯域で γ² が下がり、平均を重ねると上がること。
- **ループバック補正**: 測定チェーン自身の色が除去されているか（準備ページの校正）。
- **系統合わせ（align）**: SUB と FOH を別々に測ってスナップショット保存 → 下の自動操作で合成を予測 → 指示どおりディレイ/レベル/極性を入れて、合成が `ideal` に近づくか。
- **残響（B-8）**: スイープ測定から T20/T30/C50/C80/STI が出るか。

## 検証項目（作業フロー・使いやすさ・デザイン）

1. 準備 → 測定 → 遅延・位相 → EQ → 入れる値 の 5 ページの流れで止まらずに進めるか。
2. スナップショット保存（S）/ 読み込み / 重ね描き / A−B 差分。
3. 本番モード（LiveModeOverlay）の見やすさ。
4. レポート: 会場タブで部屋の大きさ・マイクポイントの座標を入れてから **「A4 1枚レポート (HTML)」**。ブラウザが開くので ⌘P → PDF として保存。1 枚に収まるか、3D 図・平面ヒートマップ・指標表が読めるか。
5. キーボード操作（Esc / Space / D / S）がどのページでも効くか。

## 自動操作（私がアプリを操作する用）

アプリが 127.0.0.1:47823 で JSON 行プロトコルのサーバを立てる。トークンは `~/Library/Logs/EasyEQAssistant/eeq.log` の `automation server:` 行。クライアントは `tools/eea_ctl.py`（トークンを自動で読む）。

```
python3 tools/eea_ctl.py state                       # 状態（デバイス/平均数/遅延/ドリフト/SPL）
python3 tools/eea_ctl.py devices                     # 使えるデバイス一覧
python3 tools/eea_ctl.py raw '{"cmd":"setDevices","input":"MR18 USB","output":"MacBook Proのスピーカー"}'
python3 tools/eea_ctl.py measurement start
python3 tools/eea_ctl.py noise start --level -30
python3 tools/eea_ctl.py frame --curve               # 最新フレーム（Octave 帯域レベル付き）
python3 tools/eea_ctl.py snapshots                   # スナップショット一覧
python3 tools/eea_ctl.py raw '{"cmd":"align","a":"FOH 測定","b":"SUB 測定"}'
python3 tools/eea_ctl.py delay --ms 12.5
python3 tools/eea_ctl.py raw '{"cmd":"channel","output":1,"ref":0,"meas":1}'
python3 tools/eea_ctl.py raw '{"cmd":"temperature","c":22}'
python3 tools/eea_ctl.py report                      # A4 レポート書き出し
python3 tools/eea_ctl.py log --lines 100
```

- `align` の読み方: `arrivalDiffMs` は B が A より何 ms 遅く着くか。`relDelayMs` は「B に入れる遅延 − A に入れる遅延」なので、**B が遅いときは負**（A を遅らせる）。`delays.delayAMs / delayBMs` がそのまま入れる値。`invertB: true` なら B を極性反転。`quality.efficiency`（1 に近いほどそろっている）と `worstDipDb`（打ち消しの深さ）で判断する。
- コマンドはメッセージスレッドで実行され、10 秒でタイムアウトする。設定 `automationServer=false` で無効化できる。

## 当日使う物

- メジャー（部屋の寸法・マイク位置の座標を測る → レポートの 3D 図とヒートマップに必要）
- マイクスタンド、XLR、ヘッドホン用のケーブル（TRS→TS の変換があると安心）
- 音響校正器があれば SPL の絶対値も確認できる（無ければ相対のみ）

## 翌日に残っている作業（実機テストの結果で優先度を決める）

- 系統合わせの画面（`SystemAlignView`）: 計算エンジンと自動操作は入れたが、画面は未実装。当日は私が `align` コマンドで代行する。
- スピーカー系統の座標入力（レポートの 3D 図に出すため。マイクポイントは入力できるが、系統は未対応）
- SPL ログへの校正情報の記録（worktree `agent-af33194` に途中の実装あり）
- ワークツリー `.claude/worktrees/agent-*` 3 件の整理（使える部分の取り込みが終わったら削除）
