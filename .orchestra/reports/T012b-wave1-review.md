# T012b-wave1-review — コードレビュー報告書

**判定: `request_changes`** （Critical/High が複数存在するため）

---

## Critical（即時修正必須）

### C-1: `BottomBar::applyExcitationSource()` — `FileChooser::launchAsync` ラムダで `this` を直接キャプチャ
**ファイル**: `src/UI/BottomBar.cpp` 行 172, 194  
**再現条件**: WAV ファイル選択ダイアログで「開く」を押し、読み込みスレッド完了後に `safeThis` が `nullptr` になっている場合  
**理由**: `juce::Component::SafePointer<BottomBar> safeThis (this);` は正しいが、**外側のラムダ** `[this, chooser]` で `this` を値キャプチャしており、コンポーネント破棄後にダングリングになる。内側のスレッドラムダは `safeThis` を使っているが、外側の `launchAsync` コールバックは `this` 経由で `excitationCombo` にアクセスしている。  
**修正案**:
```cpp
// 外側も SafePointer で包む
juce::Component::SafePointer<BottomBar> safeThis { this };
chooser->launchAsync (..., [safeThis, chooser] (const juce::FileChooser& fc) {
    if (safeThis == nullptr) return;
    // 以降 safeThis->excitationCombo 等を使用
});
```

---

### C-2: `TransferFunctionTab::showSaveSnapshotDialog()` / `showSnapshotEditDialog()` — `AlertWindow` の `SafePointer` 管理に競合
**ファイル**: `src/UI/TransferFunctionTab.cpp` 行 1280–1298, 1451–1506  
**再現条件**: ダイアログ表示中にタブ切替・アプリ終了で `TransferFunctionTab` が破棄される  
**理由**: `std::make_shared<juce::Component::SafePointer<juce::AlertWindow>>` と `juce::Component::SafePointer<TransferFunctionTab> safeThis { this };` の2重管理だが、コールバック内で `safeWindowPtr->getComponent()` と `safeThis->ctx` を別々にチェックしており、**どちらか片方だけ生きている状態**でクラッシュする可能性がある。また `deleteWhenDismissed = true` による自動破棄と `SafePointer` のライフタイムが競合する。  
**修正案**: `juce::Component::SafePointer` だけでなく `std::shared_ptr` あるいは `juce::WeakReference` で `this` を管理し、コールバック冒頭で両方をチェックする。または `juce::AlertWindow::showOkCancelBox` 等の static 版を使い、ラムダ内で `SafePointer<TransferFunctionTab>` だけを参照する設計に統一。

---

### C-3: `MainComponent::keyPressed()` — モーダル中の `Esc` 誤爆防止で **Shift+Esc** 緊急停止を導入しているが、2つのオーバーロードで重複実装・不整合
**ファイル**: `src/MainComponent.cpp` 行 1762–1789, 1872–1903  
**再現条件**: モーダルダイアログ（`AlertWindow` 等）表示中に `Esc` キーを押す  
**理由**: 
1. `keyPressed(const KeyPress&)` と `keyPressed(const KeyPress&, Component*)` の両方に同じロジックがコピペされており、**修正漏れ・挙動差異**の温床。
2. `Component* originatingComponent` 版では `liveOverlay.isVisible()` チェックが抜けており、本番モード中のモーダルで `Esc` が緊急停止にならない。
3. `Shift+Esc` 判定で `key.getModifiers().isShiftDown()` を使っているが、JUCE の `KeyPress` は修飾キー単独押下を `getModifiers()` に反映しないことがある（`key.getTextCharacter() == 0` 等で別途判定が必要）。  
**修正案**: 共通ヘルパー `bool handleEscapeKey(const KeyPress&)` を `private` に作り、両オーバーロードから呼ぶ。本番モードチェック・モーダルチェック・Shift 判定を一元化する。

---

### C-4: `DelayIrTab::measureLoopback()` — `confirmThen` 内ラムダで `this` を直接キャプチャ
**ファイル**: `src/UI/DelayIrTab.cpp` 行 1263–1266  
**再現条件**: ループバック確認ダイアログ表示中にタブ切替で `DelayIrTab` が破棄される  
**理由**: `[this] { startLoopbackMeasurement(); }` で `this` を値キャプチャ。`confirmThen` が `juce::ModalCallbackFunction::create` を使っており、ダイアログ破棄後にコールバックが走ると UAF。  
**修正案**: `juce::Component::SafePointer<DelayIrTab> safeThis { this };` を外側で作り、ラムダでは `if (safeThis) safeThis->startLoopbackMeasurement();` とする。

---

### C-5: `StatusStrip::update()` — `engine.getOutputChannel()` が存在しない / コンパイルエラーの可能性
**ファイル**: `src/UI/StatusStrip.cpp` 行 95  
**再現条件**: `AudioEngine` に `getOutputChannel()` メソッドがない場合  
**理由**: コメントに `// 実装に合わせて調整` とあるが、そのまま `engine.getOutputChannel()` を呼んでいる。`AudioEngine` 側に同名メソッドがなければリンクエラーまたは実行時未定義動作。  
**修正案**: `AudioEngine` に `getOutputChannel()` を追加するか、既存の `engine.getOutputChannel()` 相当のゲッター（`outputChannel` メンバ等）を正しく呼ぶ。

---

## High（早期修正推奨）

### H-1: `BottomBar::resized()` — 1100px 幅で `statusLabel` 幅計算時に `statusLabel.getWidth()` が 0 のまま使われる
**ファイル**: `src/UI/BottomBar.cpp` 行 367–369  
**再現条件**: 初回レイアウト時、`statusLabel` がまだレイアウトされておらず `getWidth() == 0`  
**理由**: `availableForSlider = row.getWidth() - ... - statusLabel.getWidth();` で `statusLabel` の幅を引いているが、この時点で `statusLabel` は `setBounds` されていないため 0。結果として `availableForSlider` が過大評価され、スライダー幅が狭まるか、逆に `minSliderWidth` チェックが効かなくなる。  
**修正案**: `statusLabel` の推定幅（文字数×フォント幅）を使うか、先に `statusLabel.setBounds(row)` してから幅を取る、または `row.getWidth()` の固定割合で予約する。

---

### H-2: `SetupPage::resized()` / `paint()` — `ChecklistContent` の高さ計算で `checks.size()` が 0 のとき `jlimit(36, 52, ...)` の分母が 0 になる
**ファイル**: `src/UI/SetupPage.cpp` 行 374, 407  
**再現条件**: `checks` ベクターが空の状態で `resized()` が呼ばれる（初期化順序やエラー時）  
**理由**: `juce::jmax(1, (int)checks.size())` で分母を 1 にしているが、`checks.size() == 0` のとき `contentHeight = 40 + 0 * rowHeight + 20 = 60` となり、行描画ループ `for (int i = 0; i < actionButtons.size(); ++i)` と `checks.size()` が一致しない可能性がある。また `paint()` で `rows.removeFromTop(rowHeight)` を `checks.size()` 回回すが、`actionButtons` と `checks` のサイズ不一致で OOB アクセスの恐れ。  
**修正案**: `checks` と `actionButtons` は常に同サイズであることを `jassert` で保証し、`checks.empty()` 時は早期リターンまたはダミー 1 行確保する。

---

### H-3: `RtaSplTab::processCalibrationPending()` — `calibrationOffsetPending` フラグと `calibrationApplyButton.setEnabled(false/true)` が非同期で競合
**ファイル**: `src/UI/RtaSplTab.cpp` 行 519–587  
**再現条件**: 校正測定中にユーザーが別タブへ移動し、バックグラウンド `timerTickBackground()` とフォアグラウンド `timerTick()` が同時に `processCalibrationPending()` を呼ぶ  
**理由**: `calibrationOffsetPending` は `bool`（非 atomic）で、メッセージスレッドからのみアクセスされる前提だが、**非表示タブの `timerTickBackground()` もメッセージスレッドで動く**ため競合しない。しかし `calibrationApplyButton.setEnabled()` が複数回呼ばれ UI がチラつく。  
**修正案**: `calibrationOffsetPending` を `std::atomic<bool>` にするか、処理中ガード (`if (calibrationOffsetPending) return;`) を関数冒頭に置く。

---

### H-4: `LiveModeOverlay::timerTick()` — `spectrumLogActive` と `loggingActive` が書き込み失敗時に `false` になるが、**再開手段がない**
**ファイル**: `src/UI/LiveModeOverlay.cpp` 行 443–459  
**再現条件**: ディスク満杯・権限エラーで CSV 書き込みが 1 回失敗する  
**理由**: 失敗時にフラグを落とすだけで、ユーザーへの通知（`hintLabel` 等）や再開ボタンがない。本番モード中にログが止まっていることに気づけない。  
**修正案**: 失敗時に `hintLabel` へ「ログ書き込み失敗：ディスク容量確認」等を表示し、フッターの記録状態を「● 書き込みエラー」に変える。再開は本番モード再開時または専用ボタンで。

---

### H-5: `StatusStrip::resized()` — `contextArea` 幅計算で `juce::jlimit(160, 300, area.getWidth() / 4)` が 1100px 時 `area.getWidth() ≈ 800` → `200` になるが、`paint()` で `venueName` / `systemName` が 2 行で描画され、**高さ 56px に収まらない可能性**
**ファイル**: `src/UI/StatusStrip.cpp` 行 287, 360–368  
**再現条件**: 会場名が長い・系統名が長い、かつウィンドウ幅 1100px  
**理由**: `contextArea` の高さは `getHeight() == 56` 固定だが、`r.removeFromTop(getHeight() / 2)` で 28px ずつ分割し、フォント 11pt/13.5pt Bold で 2 行描画するとベースラインが溢れる。  
**修正案**: `contextArea` の高さを `getHeight()` ではなく `getHeight() - 4` 等にし、フォントサイズを 10.5pt / 12.5pt に落とす、または `juce::Justification::centredLeft` に `singleLine` フラグを渡してクリッピングさせる。

---

### H-6: `TransferFunctionTab::resized()` — ツールバー 2 段レイアウト時、`coherenceThresholdCombo` が `row1` の残り幅全部を使うため **狭い幅でラベルが潰れる**
**ファイル**: `src/UI/TransferFunctionTab.cpp` 行 1549–1553  
**再現条件**: ツールバー幅 `< 900px`  
**理由**: `coherenceThresholdCombo.setBounds(row1);` で残り全幅を割り当てているが、最小幅チェックがない。`row1` が 100px 以下になると ComboBox のポップアップが機能しない。  
**修正案**: `juce::jmin(90, row1.getWidth())` 等で最小幅を保証し、足りない場合は 3 段レイアウトへフォールバックする。

---

### H-7: `EQTab::runProposal()` — `csvTargetPoints` が空のとき `targetId == 3` 分岐で `ctx.state.targetPoints` がクリアされず、前回のターゲットが残る
**ファイル**: `src/UI/EQTab.cpp` 行 399–411  
**再現条件**: CSV ターゲットを選択（ID=3）→ CSV 未読み込み/空 → 「EQ 案作成」を押す  
**理由**: `if (targetId == 3 && !csvTargetPoints.empty())` の `else` 分岐がなく、フラット/傾斜分岐（`targetId == 2` / `else`）にも入らないため `ctx.state.targetPoints` が前回値のままになる。  
**修正案**: `targetId == 3` かつ `csvTargetPoints.empty()` ならフラット扱いにフォールバックする `else` を追加。

---

### H-8: `SideNav::mouseUp()` — ツールヘッダクリック判定で `-2` を返すが、`itemAt()` の戻り値が `int` で `size_t` 比較時に符号拡張バグの温床
**ファイル**: `src/UI/SideNav.cpp` 行 247–250, 82–87  
**再現条件**: 64bit 環境で `itemAt` 戻り値 `-2` を `size_t` と比較すると巨大な正数になる  
**理由**: 現状 `mouseUp` 内で `index == -2` と `int` 比較しているため安全だが、将来 `itemAt` 戻り値を `size_t` に変えたり `std::optional` にしたりしたときにバグる。  
**修正案**: `enum class HitTest { None = -1, ToolHeader = -2, ItemBase = 0 };` 等の `enum class` で明示的に定義し、`int` キャストを一箇所に集約。

---

## Medium（改善提案）

### M-1: `MainComponent::timerCallback()` — `setupPage.timerTick()` を非表示時にも毎フレーム呼んでいるが、判定ロジックのみなら `30Hz` は過剰
**ファイル**: `src/MainComponent.cpp` 行 1628–1629  
**提案**: `setupPage` の判定は `evaluate()` が呼ばれるタイミング（デバイス変更・入力確認・チェックリスト変更）で十分。`timerTick()` 内を空にし、必要なときだけ `evaluate()` を明示呼び出しする。

---

### M-2: `DelayIrTab::timerTickBackground()` — `trackDelayStep()` / `autoDelayStep()` を非表示でも呼んでいるが、トラック追従は「伝達関数タブを見ながら使う」仕様のため、**非表示時は止めるべき**
**ファイル**: `src/UI/DelayIrTab.cpp` 行 1414–1423  
**提案**: `trackDelayStep()` は `timerTick()`（表示時）のみで呼び、バックグラウンドでは `processLoopbackRanging()` / `autoDelayStep()` のみにする。コメントと実装が食い違っている。

---

### M-3: `Theme.h` — `averageTrace` 色（ダーク: `0xffe2e8f0` / ライト: `0xff1e293b`）が **ダークで薄すぎる（白に近い）** ため、グラフ背景 `0xff0f1317` 上で視認性が低い
**ファイル**: `src/UI/Theme.h` 行 85, 121  
**提案**: ダーク側を `0xff94a3b8` (slate-400) 程度の濃さに上げ、ライト側は `0xff334155` (slate-700) 程度にする。または `accent` と同系色で明度だけ変える。

---

### M-4: `ApplyValues.cpp` — `SystemCard::paint()` で `eqArea` の帯域描画に `g.setFont(13.0f)` 固定だが、**行高 20px に対してフォント 13pt はベースラインが下にはみ出す**
**ファイル**: `src/UI/ApplyValues.cpp` 行 464–477  
**提案**: `juce::FontOptions(11.0f)` 程度に落とすか、行高を 24px に増やす。

---

### M-5: `StatusStrip::layoutPills()` — `widthOf()` で `GlyphArrangement::getStringWidth` を毎回呼んでいるが、**フォントオブジェクトをラムダ外で作って再利用すべき**（現状は毎回 `FontOptions` から `Font` を構築している）
**ファイル**: `src/UI/StatusStrip.cpp` 行 296–303  
**提案**: `const juce::Font titleFont(...), valueFont(...);` を関数ローカルで一度だけ作る（現状でもそう見えるが、ラムダ捕獲でコピーされていないか確認）。

---

### M-6: 全般 — `juce::String(u8"...")` で `u8` プレフィックスを付けているが、**C++20 では `char8_t` 型になるため `juce::String` コンストラクタで暗黙変換されず警告が出る可能性**
**対象**: `Strings.h`, 各種 `.cpp`  
**提案**: `juce::CharPointer_UTF8` 明示キャスト、または `JuCe` の `String::fromUTF8()` / `CharPointer_UTF8` を使う。またはコンパイラオプション `-Wno-c++20-compat` で抑制（推奨しない）。

---

## Low（微細・将来的）

### L-1: `LiveModeOverlay` の `waterfall` 設定で `configure(3, ...)` の第1引数（バンド分解能）がマジックナンバー
**提案**: `constexpr int waterfallBandsPerOctave = 3;` 等で定数化。

### L-2: `RtaSplTab::refreshFromSettings()` で `settingsFloorKey + "Units"` というキー名連結を文字列リテラルで行っている
**提案**: `constexpr auto settingsFloorUnitsKey = "splNoiseFloorDbUnits";` 等で一元管理。

### L-3: `DelayIrTab::updateCompare()` で `dsp::align::makePair(..., 30.0, 600.0)` の帯域制限がハードコード
**提案**: `constexpr double alignmentBandLoHz = 30.0, alignmentBandHiHz = 600.0;` で定数化。

### L-4: `MainComponent` の `automationServer` トークンファイル作成で `::chmod(..., 0600)` を POSIX 直接呼び出し
**提案**: `juce::File::setPermissions()` 等のクロスプラットフォーム API を使う（Windows では無視されるが意図が明確）。

---

## 総評

Wave 1（T009〜T12）の UI/UX 刷新は**機能面では仕様をおおむね満たしている**が、**ライフタイム安全性（SafePointer 漏れ・ダングリング `this` キャプチャ）が 4 箇所で Critical**、**1100×700 レイアウト崩壊リスクが 3 箇所で High** 残っており、現状マージは **`request_changes`** とする。

修正優先順位：
1. C-1〜C-5（クラッシュ・UB 直結）
2. H-1〜H-8（レイアウト崩れ・機能不全）
3. M-1〜M-6（保守性・視認性）
4. L-1〜L-4（コード品質）

すべての Critical / High を解消した時点で再レビューを推奨する。
