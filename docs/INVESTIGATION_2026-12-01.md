# 実測ログ・動作解析レポート（2026-12-01）

## 1. 調査の目的と背景

音響特性が良好で測定条件（S/N・音源）も十分な部屋で実測したにもかかわらず、以下の現象が発生したため、ログ・保存プロジェクト・最終測定フレームおよびソースコードを突き合わせて原因を調査した。

1. **1 回の測定で EQ が決まりきらず、提案 EQ 適用後にも ±5 dB 級の追加提案が出る**
2. **1〜5 kHz 帯域のコヒーレンス（$\gamma^2$）が低下する**
3. **位相特性が激しく暴れて見える（測定・EQ への影響有無）**

---

## 2. 調査対象データ

| データ種別 | パス / 取得元 |
|---|---|
| アプリ動作ログ | `~/Library/Logs/EasyEQAssistant/eeq.log` |
| 保存プロジェクト（最新） | `~/Library/EasyEQAssistant/last_project.eea` |
| 保存プロジェクト（16:22 時点） | `~/Library/EasyEQAssistant/backups/last_project_20261201_162220.eea` |
| 最終測定フレーム（16:22 時点） | `tools/eea_ctl.py` 経由で `frame --curve`（512 点）を取得 |
| アプリ設定 | `~/Library/Application Support/EasyEQAssistant/EasyEQAssistant.xml` |

---

## 3. ログから読み取れる測定セッションの時系列

- **デバイス構成**: 入力 `MR18`（クロック基準） + 出力 `外部ヘッドフォン` の集約デバイス（48,000 Hz / 512 samples、内部参照 `refChannel = -2`、計測入力 `measChannel = 0`）
- **SPL 校正**: `16:14:05` に騒音計 `79.0 dB` と突き合わせてオフセット `+112.86 dB` を保存
- **クロックドリフト**:
  - `16:13:06` に `13.0 ppm` で一時補正開始 → `16:13:08` に停止
  - 最終状態: `estimatedDriftPpm ≈ +0.96 ppm`（しきい値 `ClockDriftCompensator::engagePpm = 2.0 ppm` 未満のため無補正運用）
- **遅延補償と EQ 記録の履歴**:

| 時刻 | 操作・イベント | 内容 |
|---|---|---|
| `16:14:24` | 測定開始・自動遅延適用 | `2613.02 samples`（`54.44 ms`）→ 整数丸めで `2613 samples` を適用 |
| `16:15:16` | EQ 記録（1 回目） | `4 bands`（`"全体（合成）"`） |
| `16:16:35` | EQ 記録（2 回目） | `6 bands`（`"全体（合成）"`） |
| `16:20:28` | EQ 記録（3 回目） | `5 bands`: `65.3 Hz (-5.29 dB, Q 2.75)`, `97.7 Hz (+2.39 dB, Q 4.98)`, `130.3 Hz (+0.68 dB, Q 3.04)`, `389.4 Hz (+0.42 dB, Q 10.0)`, `12346 Hz (+3.00 dB, Q 0.50)` |
| `16:22:13` | EQ 記録（4 回目） | `6 bands`: `43.6 Hz (-1.15 dB, Q 10.0)`, `65.3 Hz (-4.40 dB, Q 2.81)`, `97.7 Hz (+2.04 dB, Q 4.81)`, `130.3 Hz (+1.17 dB, Q 3.02)`, `462.8 Hz (-0.73 dB, Q 10.0)`, `12346 Hz (+3.00 dB, Q 0.50)` |
| `16:22:23` | IR クリックで遅延変更 | `54.879 ms`（`2634 samples`、自動検出より `+21 samples = +0.44 ms` 遅い位置） |

### 最終測定フレーム（単一 FFT 16384 点・平均 16 回・`refDelay = 2613`）の帯域別サマリー

| 中心周波数 | 63 Hz | 125 Hz | 250 Hz | 500 Hz | 1 kHz | 2 kHz | 4 kHz | 8 kHz |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| レベル (dB) | -7.8 | -11.8 | -10.2 | -10.7 | -12.8 | -17.5 | -15.7 | -16.2 |
| コヒーレンス $\gamma^2$ | 0.703 | 0.780 | 0.813 | 0.823 | **0.776** | **0.754** | 0.881 | 0.881 |

- 100 Hz〜10 kHz の全体平均コヒーレンス: `0.852`

---

## 4. 原因解析

### 4.1 なぜ 1〜5 kHz のコヒーレンスが落ちるのか

**結論: S/N 不足ではなく、「MTW（Multi-Time-Window）の短窓による残響打ち切りバイアス」と「1〜5 kHz 内の深いディップ」の相乗効果が原因。**

1. **MTW の窓長が短く、部屋の残響がすべて無相関成分として $\gamma^2$ を下げる**
   - `MeasurementPanel` の既定値では MTW（[src/DSP/MultiTimeWindow.h](../src/DSP/MultiTimeWindow.h)）が有効になっており、48 kHz 時は以下の窓長でクロスオーバーする（`resolutionRatio = 30.0`）：
     - `〜176 Hz`: メイン FFT `16384` 点（341.3 ms）
     - `176〜703 Hz`: `8192` 点（170.7 ms）
     - **`703〜2812 Hz`: `2048` 点（42.7 ms、Hann 実効幅 ≈ 21 ms）**
     - **`2812 Hz〜`: `512` 点（10.7 ms、Hann 実効幅 ≈ 5.3 ms）**
   - Welch 法のコヒーレンス $\gamma^2$ は、**分析窓より長い時間差のエネルギー（反射音・残響尾）をすべて「無相関ノイズ」とみなす**性質がある。そのため部屋にその音しか出ておらず S/N が無限大でも、窓長が縮むと $\gamma^2$ は必ず低下する。
   - 良好な部屋（$RT_{60} = 0.4\text{ s}$、直接音/残響比 $+3\text{ dB}$、ノイズゼロ）を仮定した Parseval 検算では、平均 $\gamma^2$ の理論上限は以下の通りとなる：
     - `16384` 点: **0.950**
     - `8192` 点: **0.882**
     - `2048` 点（703〜2812 Hz）: **0.702**（$-12\text{ dB}$ ノッチ部では **0.185**）
     - `512` 点（2812 Hz〜）: **0.569**（$-12\text{ dB}$ ノッチ部では **0.095**）
   - 4〜8 kHz 以上は吸音・空気吸収・スピーカーの指向性により直接音比率が上がるため $\gamma^2$ が回復するが（実測 4k/8k Hz で `0.881`、10〜20 kHz で `0.94〜0.97`）、**1〜5 kHz は残響エネルギーがまだ多いまま窓長が 42.7 ms → 10.7 ms へ急減する帯域**であるため、構造的に $\gamma^2$ が低く出やすい。

2. **1〜5 kHz の深いディップで局所的に D/R 比が下がっている**
   - 単一 FFT フレームの 1〜5 kHz 帯で振幅（dB）と $\gamma^2$ の相関係数を算出すると **$r = 0.744$** の強い正の相関がある。
     - 振幅 $> -16\text{ dB}$（$N=34$）: 平均 $\gamma^2 = \mathbf{0.921}$（最小 `0.608`）
     - 振幅 $< -22\text{ dB}$（$N=16$）: 平均 $\gamma^2 = \mathbf{0.453}$（最小 `0.108`）
   - 1597 Hz（-25.5 dB / $\gamma^2=0.12$）、2112〜2206 Hz（-31.8〜-34.9 dB / $\gamma^2=0.15\text{–}0.17$）、3003 Hz（-36.3 dB / $\gamma^2=0.11$）、4269 Hz（-27.7 dB / $\gamma^2=0.18$）などの深いディップ（クロスオーバー干渉や初期反射／ステレオ合成のコムフィルタ）で直接音が打ち消され、残響だけが残っている。
   - さらに [src/DSP/OctaveSmoother.h](../src/DSP/OctaveSmoother.h) の `smoothToLogGrid()` が 1/6 oct 内の全 bin の $\gamma^2$ を単純平均するため、ディップが 1〜2 点含まれるだけで帯域全体がしきい値（`0.8`）未満に落ちる（実測 1〜5 kHz の 1/6 oct グリッド 28 点中 **12 点（42.9%）** が `0.8` 未満）。

---

### 4.2 なぜ 1 回で EQ が決まらず、適用後にも 5 dB 級の追加提案が出るのか

**結論: `EQProposer` と `EQTab` に 5 つのバグ・設計上の欠陥があり、100% 理想的な EQ をかけても 1 回で収束しない構造になっている。**

実際に今回の実測カーブを用いて「提案 EQ を完璧に適用 → 再測定 → 再提案」をシミュレーションしたところ、**Pass 2 でも `-3.25 dB`、Pass 3 でも `+1.69 dB` の提案が残り、収束（Pass 4）まで 4 回**を要した。

1. **【バグ】`maxPlaceable` 収束判定の条件漏れによる無意味な高 Q バンド生成**（[src/DSP/EQProposer.cpp](../src/DSP/EQProposer.cpp#L253-L270)）
   - `12346 Hz` が `+3.0 dB` 上限で取りきれず残差 $> 1.5\text{ dB}$ のまま残ると、次の反復では `tooClose`（`1/3 oct` 以内）によりその位置には置けない。
   - しかし `maxPlaceable` を探すループで **`tooClose` チェックが抜けている**ため「まだ置ける点に 1.5 dB 超の残差がある」と誤認し、許容誤差（$\pm 1.5\text{ dB}$）未満の点へ無理やりバンドを置く。
   - 保存データの `389.4 Hz +0.42 dB (Q 10.0)` や `462.8 Hz -0.73 dB (Q 10.0)` はこのバグによって生成されたもの。

2. **`boostScale = 0.7` と `boostLimitDb = +3.0 dB` による強制的な取り残し**（[src/DSP/EQProposer.h](../src/DSP/EQProposer.h#L25-L36), [src/DSP/EQProposer.cpp](../src/DSP/EQProposer.cpp#L282-L310)）
   - ブースト方向は毎回誤差の **70%** しか補正せず、かつ **+3.0 dB でクリップ**される。
   - 3 回目・4 回目とも `12346 Hz +3.00 dB (Q 0.50)` に張り付いており、1 回で取りきれない残差がそのまま次回へ持ち越される。既定ターゲットがフラット（`0 dB/oct`）であることも高域の飽和を助長している。

3. **ターゲットの全体レベル合わせ（加重中央値）が毎回シフトする**（[src/DSP/EQProposer.cpp](../src/DSP/EQProposer.cpp#L80-L124)）
   - `estimateLevelOffset()` は反復開始前に 1 回だけ「測定 − ターゲット」の加重中央値を計算する。
   - 1 回目の EQ（大きなカットや `Q=0.5` の広帯域ブースト）を適用して再測定すると、カーブ全体の中央値自体が 0.5〜2 dB 変化するため、前回合わせた帯域が再びターゲットからズレて見える。

4. **Greedy 反復法＋同時最適化なしによるバンド間干渉の持ち越し**（[src/DSP/EQProposer.cpp](../src/DSP/EQProposer.cpp#L208-L326)）
   - 最大誤差点に 1 バンドずつ置いて固定し、既存バンドの `(freq, gain, Q)` を後から再調整しない。
   - 広い Q のバンドと近接バンドの裾が重なって新たな 3〜5 dB の凹凸ができても、1 回目は `minSpacingOctaves = 1/3 oct` に阻まれて修正できず、EQ 適用後の 2 回目（既設バンドがリセットされた状態）で一気に新規提案として噴き出す。

5. **コヒーレンス `0.8` の 0/1 ハードゲートによる帯域の突然の出現・消失**（[src/UI/EQTab.cpp](../src/UI/EQTab.cpp#L584)）
   - `point.coherence >= 0.8 ? 1.0 : 0.0` の二値判定のため、今回の実測のように 1〜5 kHz が `0.75〜0.85` 付近にあると、3・4 回目の提案では **500 Hz〜12 kHz の全域がまるごとスキップ**された。
   - 次回の測定で $\gamma^2$ がわずかに `0.79 → 0.81` へ振れた瞬間に、それまで無視されていた帯域が突然 `weight = 1.0` で有効化され、いきなり 5 dB 級の補正が提案される。

---

### 4.3 位相がぐちゃぐちゃに見えるのは大丈夫か

- **EQ 提案への影響**: [src/UI/EQTab.cpp](../src/UI/EQTab.cpp#L581) および [src/DSP/OctaveSmoother.h](../src/DSP/OctaveSmoother.h#L143) の通り、EQ 提案はパワー平均振幅（`|point.h|`）のみを参照しているため、**位相の暴れが EQ の振幅計算を壊すことはない**。また実空間ではクロスオーバーや非最小位相の反射により位相が回転・うねること自体は自然である。
- **ただし、位相表示・システム間位相合わせ（align）の信頼性を損なうソフト側の問題が 3 点存在する**:
  1. **低コヒーレンス bin での位相アンラップ破綻**（[src/DSP/OctaveSmoother.h](../src/DSP/OctaveSmoother.h#L115-L147)）
     - `smoothToLogGrid()` は帯域内の全 bin を先頭から局所アンラップして算術平均するが、`coherence` による重み付けや低信頼 bin の除外を行っていない。ノッチ（$\gamma^2 \approx 0.1$）で位相がランダムに跳ぶ bin が 1 つでも混ざるとアンラップが $\pm 360^\circ$ ずれ、平滑化後の位相が暴れる（1〜5 kHz で隣接 1/6 oct 点間に $90^\circ$ 超の位相ジャンプが 3 箇所発生）。
  2. **IR クリックによる遅延設定にピークスナップがない**（[src/UI/DelayIrTab.cpp](../src/UI/DelayIrTab.cpp#L1122-L1133)）
     - IR グラフ上のクリック座標をそのまま ms として設定するため、数ピクセルの誤差で 0.4 ms 程度ずれる。実測フレームでも自動検出の `2613 samples` では 2〜5 kHz の位相の円一貫性 $R = 0.702$ だったのに対し、`16:22:23` に IR クリックで設定した `2634 samples`（`+0.44 ms`）では 2〜5 kHz が $R = 0.333$、5〜10 kHz が $R = 0.149$ まで崩壊する（10 kHz で $1575^\circ = 4.4$ 回転の傾きが乗る）。
  3. **MTW クロスフェードが複素数の単純線形加算**（[src/DSP/MultiTimeWindow.h](../src/DSP/MultiTimeWindow.h#L188-L203)）
     - 単一窓内の補間（`interpolateTransfer`）は振幅と位相を分離して補間しているが、`compose()` で窓同士を混ぜる際は `h += hi * s` と複素加算しているため、窓間で位相がずれているとクロスフェード帯域で位相の乱れ・偽ノッチが生じる。

---

## 5. 改善方針（優先度順）

1. **EQProposer の収束性・1 パス完結性の改善（最優先）**
   - `maxPlaceable` の `tooClose` 除外漏れバグを修正する。
   - 初期配置後に全バンドの `(freq, gain, Q)` と `levelOffsetDb` を同時最適化（Joint optimization）し、バンド間干渉と中央値ドリフトを 1 回の提案内で解消する。
   - コヒーレンス重みを 0/1 ハードゲートから連続重み（例: $\gamma^2 \le 0.5 \to 0$、$0.5\text{–}0.8$ を滑らかに $0 \to 1$）へ変更し、境界付近での提案の急変をなくす。
   - `boostScale = 0.7` の係数削りを改め（カット優先は探索・コスト重み側で担保し、採用したバンドは 1 回でターゲットに寄せる）、必要に応じて広帯域補正用の Shelf フィルタも候補に入れる。

2. **MTW のコヒーレンス設計とクロスフェード修正**
   - 短い窓（特に 512 点）の残響打ち切りによる $\gamma^2$ 低下が EQ ゲートを阻害しないよう、EQ 用のコヒーレンス判定には長窓（または窓長の影響を受けにくい指標）を用いるか、MTW の最短窓長を見直す。
   - `MultiTimeWindow::compose()` の窓間クロスフェードを振幅・位相分離補間に統一する。

3. **位相平滑化と IR 遅延設定の改善**
   - `smoothToLogGrid()` の位相計算をコヒーレンス（およびパワー）重み付きとし、低信頼 bin に引きずられないようにする。
   - `DelayIrTab` の IR クリック遅延設定に、クリック近傍の最大ピーク（サブサンプル補間済み）へのスナップを追加する。

---

## 6. 検証の妥当性評価（2026-12-01 追記レビュー）

本文 §1〜§5 の主張を、保存データ（`eeq.log`、16:22/16:30 の `.eea`）と現行コード（commit `ab51540`）で突き合わせた。**問題の所在は妥当だが、§4.1 の因果だけは本レポートのデータでは証明できていない**。以下、判定と根拠を示す。

### 6.1 総合判定

| 対象 | 判定 | 根拠 |
|---|---|---|
| §3 の時系列・記録値 | **妥当** | `eeq.log` L79–L100 と一致（2613→2634 samples、16:15:16=4帯域、16:16:35=6、16:20:28=5、16:22:13=6）。16:20 の帯域値は 16:22 のバックアップ、16:22 の帯域値は 16:30 のバックアップにある `systems[0].eqBands` と小数点まで一致 |
| §4.1 コヒーレンス低下の原因 | **一部のみ妥当** | 「短い窓ほど残響を無相関とみなす」という機序は正しい（合成IRで再現、§6.4）。しかし**解析に使ったフレームは MTW ではなく単一FFT**で、その数値を MTW のせいにはできない |
| §4.2 EQ が1パスで収束しない原因 | **概ね妥当（表現の修正が必要）** | 項目 1・3・4・5 はコードで確認。項目 2 は仕様どおりの意図（+3 dB 上限、ブースト係数 0.7）で「バグ」ではない |
| §4.3 位相 | **妥当** | 3点ともコードで確認。ただし R 値の算出方法・生データが残っておらず再計算不能 |
| 数値の再現性 | **不可** | `.eea` は 2.2 KB（会場・システム・帯域値のみ）で伝達関数フレームを含まない。`frame --curve` の出力も保存されていない |

**結論**: 「EQが1回で決まらない」「表示コヒーレンスが低い」「位相が暴れる」という現象把握と、EQProposer/OctaveSmoother/MTW の欠陥列挙は信頼できる。一方、**「MTW の短窓が 1〜5 kHz の γ² 低下の原因」という因果は、本レポートの数値からは導けない**。MTW と単一FFTを同じ測定で取り比べる検証が必要。

### 6.2 コードで確認できた記述

- MTW の窓長とクロスオーバー: `16384` メイン・48 kHz で `8192 / 2048 / 512` 点、`175.8 / 703.1 / 2812.5 Hz`（[MultiTimeWindow.h:38-55](../src/DSP/MultiTimeWindow.h#L38-L55)、[同:110-113](../src/DSP/MultiTimeWindow.h#L110-L113)）。本文の値と一致。
- MTW は既定で有効。遅延が 0.5 サンプル以上かつ `suspendReferenceDelay` でないとき、表示・スナップショット・EQ 案は MTW 合成フレームを使う（[MeasurementEngine.h:158](../src/DSP/MeasurementEngine.h#L158)、[UiContext.h:67-72](../src/UI/UiContext.h#L67-L72)、[EQTab.cpp:471](../src/UI/EQTab.cpp#L471)）。
- `smoothToLogGrid()` は帯域内の γ² を単純平均し、パワー重みもコヒーレンス重みも使わない（[OctaveSmoother.h:129-138](../src/DSP/OctaveSmoother.h#L129-L138)）。位相は局所アンラップ後の算術平均で、低コヒーレンス bin の除外も重み付けもない（[同:111-147](../src/DSP/OctaveSmoother.h#L111-L147)）。
- EQ 案の重みは `coherence >= しきい値 ? 1 : 0` の二値。既定しきい値は 0.8（[EQTab.cpp:137](../src/UI/EQTab.cpp#L137)、[EQTab.cpp:584](../src/UI/EQTab.cpp#L584)）。
- `boostScale = 0.7`、`boostLimitDb = +3.0`、`cutLimitDb = -12.0`、`allowValleyBoost = false`、`residualToleranceDb = 1.5`（[EQProposer.h:23-36](../src/DSP/EQProposer.h#L23-L36)）。EQ タブはブースト上限/係数を UI から変更できない（[EQTab.cpp:619-630](../src/UI/EQTab.cpp#L619-L630)）。
- `maxPlaceable` を求めるループに `tooClose` の判定がなく、`best < 0` で抜けた場合とは別経路で「置けない点の残差」を「置ける点の残差」と誤認する（[EQProposer.cpp:253-270](../src/DSP/EQProposer.cpp#L253-L270)）。§6.3/§6.4 参照。
- バンドの同時再調整はなく、最大誤差点に1本ずつ置いて固定する Greedy（[EQProposer.cpp:208-326](../src/DSP/EQProposer.cpp#L208-L326)）。レベル合わせの加重中央値は `proposeEQ()` の呼び出しごとに1回計算する（[EQProposer.cpp:156](../src/DSP/EQProposer.cpp#L156)）。
- IR クリックは座標をそのまま ms に変換し、ピークスナップがない（[DelayIrTab.cpp:1122-1132](../src/UI/DelayIrTab.cpp#L1122-L1132)）。MTW の窓間合成は複素加算（[MultiTimeWindow.h:188](../src/DSP/MultiTimeWindow.h#L188)）。

### 6.3 修正が必要な記述（重要度順）

1. **【最重要】フレーム種別の混同: 解析した γ² は MTW ではない**
   - 自動操作の `frame` コマンドは `measurement.getLatestFrame()`、つまり**単一FFT**を返す（[MainComponent.cpp:556](../src/MainComponent.cpp#L556)）。MTW 合成フレームは `getLatestMtwFrame()` / `latestDisplayFrame()` でのみ取得でき、`frame` コマンドには MTW を選ぶ引数がない。
   - したがって §3 の表（63 Hz–8 kHz の γ²、平均 0.852）と §4.1 の統計（r=0.744、0.921/0.453、12/28 点）は**すべて 16384 点単一窓の値**。本文も「単一 FFT 16384 点」と書いており、その直後に MTW の短窓を原因とするのは自己矛盾。
   - 一方、EQ 案が実際に使うのは MTW 合成フレーム。**本文に列挙された 16:20/16:22 の2枚では、提案帯域が 500 Hz–12 kHz に1本もなく、低域（43.6/65.3/97.7/130.3/389.4/462.8 Hz）と 12.3 kHz だけに現れる**。このパターンは窓長依存のゲート仮説と整合する（低域は長窓で γ² が高く、500 Hz–12 kHz は短窓で低い）。ただしこれは状況証拠で、MTW の実測 γ² ではない（16:16:35 の6帯域の内訳は本文に記載がなく、未確認）。
   - さらに、`snapshotSave` は `latestDisplayFrame()`（MTW）を保存する（[MainComponent.cpp:1171-1195](../src/MainComponent.cpp#L1171-L1195)）。同じ自動操作でも `frame` と `snapshot` が別フレームを返す状態なので、比較・記録の取り違えが起きやすい。
   - **対策**: `frame` に `kind: single | mtw | both` を追加し、同じ測定の両方を保存する。UI 表示（`latestDisplayFrame`）と自動操作の値が一致しているかをログに残す。

2. **理論上限の扱いが過大**
   - §4.1 の `0.569`（512点）は「RT60 0.4 s・D/R +3 dB を仮定したときの期待値」であり、上限ではない。実測 4 k/8 k Hz の `0.881` はこの値を上回るが、高域は空気吸収・指向性で D/R と RT60 が変わるため矛盾ではない。本文も直後にそう説明しているが、「理論上限」という表現は誤解を招く。「仮定した室での期待値」に改めるべき。
   - 同様に、合成IRでの再現（§6.4）でも MTW の γ² は室条件で 0.63〜0.86 と大きく動く。数値だけを一般解として引用しないこと。

3. **数値が再現できない（生データ未保存）**
   - 16:22 の `.eea` は 2,248 バイトで、トップレベルは `format/version/writtenByVersion/venues/currentVenueIndex` のみ。`venues[0]` に `systems`（EQ 帯域値）と `sessions`（フェーズ測定フラグ）はあるが、**伝達関数・γ²・位相のフレームは保存されていない**（16:30 の 2,454 バイトも同様）。
   - `frame --curve` の 512 点出力、`smoothToLogGrid` の 400 点、位相 R の計算スクリプトもリポジトリに残っていない。そのため `r=0.744`、`R=0.702/0.333/0.149`、`12/28` は再計算できない。なお `frame --curve` の 512 点は 8193 bin を `step = bins / points`（既定で約16）で間引いたもので、bin 単位の統計とは標本が異なる点にも注意。
   - **対策**: 調査時は 8193 bin の `transfer/coherence/refPowerDb/measPowerDb` を JSON/CSV で保存し、`fftSize/averages/window/smoothing/refDelay/MTW可否/SPLオフセット/マイク補正/commit` を同じファイルに記録する。1 MB 程度で済む。

4. **「バグ」の範囲: +3 dB 上限と 0.7 係数は仕様どおり**
   - 仕様書は「ブーストよりカットを優先するよう係数を掛ける」（[仕様書:220](<../Easy EQ assistant 仕様書.md#L220>)）、「ゲイン範囲 カット −12 dB / ブースト +3 dB」（[同:230](<../Easy EQ assistant 仕様書.md#L230>)）と明記している。§4.2 の項目 2 は**バグではなく仕様由来の制約**。
   - ただし「1パスで ±1.5 dB に収まらない」という帰結は正しい。深いディップが +4.5 dB 超を要求すると、係数 0.7 と +3 dB 上限で1パスでは届かない。修正するなら仕様変更（上限の引き上げ・Shelf 追加）か、UI で「上限に達した。適用後に再測定」と明示するのが筋。黙って係数を変えるべきではない。
   - また `allowValleyBoost=false` も仕様（[同:236](<../Easy EQ assistant 仕様書.md#L236>)）。狭い谷を除外した結果、残差が残っても不思議ではない。

5. **`maxPlaceable` の説明を正確に**
   - `best < 0` のときは先に `break` する（[EQProposer.cpp:247-248](../src/DSP/EQProposer.cpp#L247-L248)）。バグが起きるのは「置ける点はすべて ±1.5 dB 以内（`bestAbs <= 1.5`）だが、`maxPlaceable` が `tooClose` の点を含むため 1.5 dB 超と判定され、収束せずに**許容内の点 `best` にバンドを置く**」経路。本文の「置ける点に 1.5 dB 超の残差があると誤認」は結果としては同じだが、機序はこの通り。
   - §6.4(b) の再現では、許容内の点に +0.11/+0.08/+0.01/0.00 dB のバンドが並び、8 本の枠を浪費した。保存データの 389.4 Hz +0.42 dB Q10、462.8 Hz −0.73 dB Q10 はこのシグネチャと一致する（ただし実データでの確定には、当時のフレームが必要）。

6. **§4.2 のシミュレーション入力**
   - 「今回の実測カーブで Pass 2/3 を再現」とあるが、入力が単一FFTカーブなら、アプリが実際に使った MTW＋マイク補正＋システム補正の入力とは異なる。パス数・帯域値はそのまま実機に一般化できない。MTW フレームで再実行すべき。

### 6.4 追記で行った再現実験

環境: macOS arm64、commit `ab51540`。既存 Release ビルドのオブジェクトに、検証用 TU のみ `-O2`（または ASan 時 `-O0 -fsanitize=address,undefined`）で追加リンク。CI の全系 ASan ビルドは未実行。

#### (a) MTW と単一FFTの γ²（合成IR、17平均、メイン 16384）

直接音＋指数減衰雑音（指定 RT60、D/R）の室でピンクノイズを流し、`TransferFunctionAccumulator` と `MultiTimeWindow` に同じ信号を投入して比較した。

| 条件 | 窓 | 500 Hz | 1 kHz | 2 kHz | 4 kHz | 8 kHz |
|---|---|---:|---:|---:|---:|---:|
| RT60 0.40 s / D-R +3 dB | 単一 16384 | 0.950 | 0.951 | 0.989 | 0.940 | 0.942 |
| 同 | MTW 合成 | **0.825** | **0.689** | **0.843** | **0.632** | **0.694** |
| RT60 0.30 s / D-R +6 dB | 単一 16384 | 0.972 | 0.980 | 0.998 | 0.980 | 0.975 |
| 同 | MTW 合成 | **0.894** | **0.856** | **0.927** | **0.770** | **0.834** |

- **機序は確認できた**: 理想的な S/N でも、512/2048 点窓の MTW は 1–8 kHz の γ² を 0.63–0.93 まで下げる。室が乾くほど下げ幅は小さい。
- **ただし**: 単一FFTは 0.94–0.99 のまま。本文の 1 kHz `0.776` は単一FFTの値なので、MTW を原因とする説明の証拠にはならない。MTW の実測値を取る必要がある。

#### (b) EQProposer の `maxPlaceable` バグ再現

1/12 oct グリッド、フラットターゲット、重み1、既定リミット。提案バンドを「完璧に適用」して再提案するループ。

- 狭い +12 dB / Q=12 のピーク @1 kHz を入力:
  - Pass 1: **8 本で `converged=false`、最大残差 1.68 dB @ 1076 Hz**（1015.9 Hz のバンドと 1/3 oct 以内なので置けない）。
  - 生成された余剰バンド: `1356.1 Hz +0.11 dB Q2.43`、`806.3 Hz +0.08 dB Q3.75`、`604.1 Hz +0.01 dB`、`2873.5 Hz +0.00 dB`、`40.0 Hz +0.00 dB`、`1708.6 Hz −0.01 dB Q4.63`、`15342.7 Hz +0.00 dB`。
  - 許容誤差内の点にバンドを置いて枠を埋める、という §4.2 項目1の挙動を再現。フィールドの Q=10・微小ゲイン帯域と同型。
- 比較: 3帯域（1 kHz +6 Q4、250 Hz −5 Q2、4 kHz +4 Q3）では Pass 1 で 5 本・残差 1.23 dB・収束。**「常に4パス必要」ではなく、要求ブースト量と既設バンドとの近接で変わる**。

#### (c) SweepAnalysis の +10 dB 打ち切り（D-8）の副作用

直接音 1.0、床 −53 dB の平坦部、100 ms に 0.7 の反射、雑音区間 150–200 ms という合成 IR を `analyseBand` に渡した。

```
dynamic range=60.0 dB, C80=60.0 dB, EDC blocks=10
```

- 新しい +10 dB 判定（[SweepAnalysis.h:416-424](../src/DSP/SweepAnalysis.h#L416-L424)）が 10 ms で最初の交点を採用し、**100 ms の反射を Schroeder 積分から除外**した。C80 は 60 dB 上限に張り付き、EDC は 10 ブロックで終了。
- 旧 +5 dB 判定は「50 ms 先まで床付近が続くか」を確認するため、このケースでは継続し反射を含む。
- 実測室でこの形（早期に床近くまで落ちて後で反射）がどの程度起きるかは別途検証が必要だが、**単発の閾値交差で打ち切るのは揺らぎに弱い**。持続判定（ヒステリシス）か Lundeby 相当の反復推定に戻すべき。少なくとも「100 ms に反射がある IR で C80 が暴走しない」テストを追加すること。

---

## 7. 追加で見つかった問題（2026-12-01 レビュー）

### 7.1 [P1] 新 E2E テストが配列外を読み、CI の ASan ジョブを落とす

- [tests/EndToEndTests.cpp:368-373](../tests/EndToEndTests.cpp#L368-L373) と [482-491](../tests/EndToEndTests.cpp#L482-L491) で、`refStart` が範囲内かだけを確認し、そこから `n` サンプル読めるかを確認していない。最終ブロックで `refStart + n > ref.size()` になる。
- 再現（`EndToEndTests.cpp` と `TransferFunctionAccumulator.cpp` を `-fsanitize=address,undefined` でビルドし、既存テストにリンク）:

```
ERROR: AddressSanitizer: heap-buffer-overflow ... READ of size 4
  #0 TransferFunctionAccumulator::feedSamples ... TransferFunctionAccumulator.cpp:159
  #1 EndToEnd_Spec72...Test::TestBody() ... EndToEndTests.cpp:373
0x... is located 0 bytes after 11520000-byte region
```

- 11,520,000 バイト = 60 s × 48 kHz × 4 バイト（`ref` の領域）。Release で落ちないのは、範囲外がたまたま確保済みヒープ内で、かつ振幅のみを見ているため。
- **CI への影響**: `ab51540` で追加した `macos-debug-asan` は `ASAN_OPTIONS=halt_on_error=1` で全テストを実行する。このテストは決定的に abort するため、**HEAD の CI は赤になる**。
- 併せて、テストの「遅延補正」は符号が逆（`refStart = start + delay`。Meas が遅れているなら Ref は `start - delay`）で、末尾では `ref.data() + start` に黙ってフォールバックする。さらに補正後の `corrected` には遅延もノイズも入っておらず、[470 行のコメント「同じ遅延・同じノイズ条件」](../tests/EndToEndTests.cpp#L470)と一致しない。±1.5 dB 判定が仕様 7.2 より易しくなっている。
- 修正案: `start + n <= size` を満たす範囲だけ feed する。Ref は `start - delay` で読む（負なら 0 埋め）。`corrected` は初期 `meas` と同じ遅延・同じノイズを加えて作る。もしくは `MeasurementEngine` の `setReferenceDelaySamples()` 経由で実際の経路を使う。

### 7.2 [P1/P2] `ReferenceMode` が実運用に配線されておらず、校正が誤適用される

- `SystemCorrection` に `ReferenceMode` と `matches(frame, mode)` が追加されたが、**呼び出し側はすべて既定の `internal` のまま**:
  - 校正の保存: [DelayIrTab.cpp:1325](../src/UI/DelayIrTab.cpp#L1325)（mode なし）
  - 適用判定: [EQTab.cpp:553](../src/UI/EQTab.cpp#L553)、[TransferFunctionTab.cpp:1349](../src/UI/TransferFunctionTab.cpp#L1349)、[MainComponent.cpp:1199](../src/MainComponent.cpp#L1199)、[ReportDialog.cpp:953](../src/UI/ReportDialog.cpp#L953)、[StatusStrip.cpp:155](../src/UI/StatusStrip.cpp#L155)
  - プロジェクト復元: [ProjectStore.cpp:355](../src/Core/ProjectStore.cpp#L355)
  - `ReferenceMode::external` を設定する箇所はリポジトリ内に存在しない。
- `.eea` の保存形式は `delaySamples / measuredAt / frame / active` のみで、**mode を保存しない**（[ProjectStore.cpp:284-318](../src/Core/ProjectStore.cpp#L284-L318)）。復元は `setCorrection()` の既定で internal になる。アプリ設定側の `toVar()` には mode が入るが、プロジェクト側では失われる。
- `fromVar()` は `setCorrection()` の後で `referenceMode_` を**ロック外で**書き換える（[SystemCorrection.h:98](../src/Core/SystemCorrection.h#L98)）。generation を進めた後に読むと、新しい世代と古い mode の組み合わせが見える。
- 影響: 内部参照で測ったループバック補正が外部参照の測定にも適用され（逆も同様）、位相・EQ 案がずれる。D-7 は「API を足したが実質未修正」の状態。
- 修正案: 既定引数を廃止して全呼び出しで明示（コンパイルエラーで漏れを検出）。`ProjectStore` の形式に mode を追加し、`.eea` の version を上げる。`fromVar` は `setCorrection()` に mode を渡してロック内で一括設定する。`clear()` でも mode を既定へ戻す。

### 7.3 [P2] `ClockDriftCompensator::reset()` が未使用で、実機の切替経路が初期化されない

- `reset()`（[ClockDriftCompensator.h:164-181](../src/DSP/ClockDriftCompensator.h#L164-L181)）はテストからしか呼ばれない。`MeasurementEngine::configure()`（[MeasurementEngine.cpp:74-84](../src/DSP/MeasurementEngine.cpp#L74-L84)）やデバイス再起動では呼ばれず、サンプルレート変更後も推定 ppm・オフセット・遅延線が残る。D-9 は未達。
- さらに、補正中に `reset()` すると `resetTracking()` が立てた `alignmentChanged` をクリアしないため、次回 `consumeAlignmentChanged()` が古い変更を1回返す。
- 実運用に配線する際の注意: `MeasurementEngine::observeDrift()` は `now < nextDriftObservationAt` で間引く（[MeasurementEngine.cpp:213-220](../src/DSP/MeasurementEngine.cpp#L213-L220)）。`reset()` で `samplesProcessed=0` にすると、`nextDriftObservationAt` が大きいままで**次の観測が長時間止まる**。`nextDriftObservationAt` と公開用 atomic（`driftProcessed/driftIntercept/...`）も同時にリセットすること。

### 7.4 [P2] SweepAnalysis の早期打ち切り（§6.4(c) の再掲）

- 単発の +10 dB 交差で EDC を打ち切るため、包絡が雑音床近くまで落ちた後の反射を除外し得る。C80/T30 が上限・下限に張り付く。持続判定または Lundeby 反復に変更し、反射付き IR の回帰テストを追加する。
- 併せて、`deconvolveSweep()` の `wrapGuard` は `ref` の検出区間から算出する。実録音のプリロールに無音でない雑音が乗ると `sweepLength` が録音長全体に広がり、FFT サイズが一段大きくなってメモリ・時間が倍増し得る。しきい値は「ピーク比 −60 dB」かつ「連続長」で決めるなど、雑音に強くするのが望ましい。

### 7.5 [P2] 性能テストが並列実行で落ちる

- `ctest --test-dir build -j4` で `SweepAnalysis.TenSecondSweepAnalysesQuickly` が **3591 ms**（上限 3000 ms）で失敗。単独実行は 1347 ms で成功。
- ASan/O0 で `SweepAnalysisTests.cpp` のみビルドした実行は 1974 ms（JUCE は Release のまま）。CI の Debug+ASan は JUCE も計装されるため、さらに遅くなる可能性が高い。
- 対策: 時間上限を環境依存にしない（性能テストは `label` で分離、Sanitizer 時は skip、または上限を 10 s 程度に緩める）。CI の並列度を上げる場合は特に注意。

### 7.6 [P3] レポートと CI の不一致、軽微な点

- `.orchestra/reports/T018-wave3-e2e-and-ci.md` は `detect_leaks=1` と書いているが、実際の workflow は `detect_leaks=0`。macOS arm64 の制約で 0 にするなら、レポート側も合わせる。
- Windows Release ジョブの `-DCMAKE_BUILD_TYPE=Release` は既定のマルチコンフィグジェネレータでは無視される。`--config Release` でビルドしているので実害はないが、混乱を招く。
- §2 の「16:22 時点の保存プロジェクト」は 2.2 KB で、フレームを含まない。データソースとして挙げるなら「帯域値のみ」と注記する。

---

## 8. 追記を踏まえた優先順位（提案）

1. **CI を緑に戻す**: 7.1 の E2E 配列外と遅延符号・再測定条件を修正。ASan ジョブはこのままだと必ず落ちる。
2. **フレーム種別の取得口を整備**: `frame` に `single/mtw/both` を追加し、調査時は生フレームと設定を保存（6.3-1, 6.3-3）。そのうえで §4.1/§4.2 を MTW 入力で再評価する。
3. **EQProposer の修正**: `maxPlaceable` に `tooClose` を適用（7.1 の再現を回帰テスト化）。ゲートは 0/1 をやめ、連続重みまたは長窓の γ² で判定。ブースト上限は仕様判断として UI/文書で明示。
4. **ReferenceMode の配線とプロジェクト保存**（7.2）。
5. **ドリフト reset の配線**（7.3）、**スイープ打ち切りのヒステリシス**（7.4）、**性能テストの安定化**（7.5）。
