<p align="center">
  <img src="docs/banner.jpg" alt="Easy EQ Assistant — Open-Source Dual-Channel Acoustic Measurement &amp; PA Tuning" width="100%">
</p>

<p align="center">
  <a href="https://github.com/Ryuto-dev/easy-eq-assistant/actions/workflows/build.yml"><img src="https://github.com/Ryuto-dev/easy-eq-assistant/actions/workflows/build.yml/badge.svg" alt="Build"></a>
  <a href="https://github.com/Ryuto-dev/easy-eq-assistant/wiki"><img src="https://img.shields.io/badge/Docs-Wiki-blue.svg" alt="Wiki"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-AGPLv3-blue.svg" alt="License: AGPL v3"></a>
  <img src="https://img.shields.io/badge/platform-macOS%2012%2B%20%7C%20Windows%2010%2F11-lightgrey" alt="macOS 12+ and Windows 10/11">
  <img src="https://img.shields.io/badge/C%2B%2B-20-blue" alt="C++20">
  <img src="https://img.shields.io/badge/JUCE-8-2ea44f" alt="JUCE 8">
  <a href="CONTRIBUTING.md"><img src="https://img.shields.io/badge/PRs-welcome-brightgreen.svg" alt="PRs welcome"></a>
</p>

> **English Summary:** Easy EQ Assistant is an open-source dual-channel acoustic measurement and PA tuning desktop application built with C++20 and JUCE 8 (macOS 12+ Universal Binary & Windows). It provides real-time transfer function (H1 / coherence / phase / Multi-Time-Window), delay & impulse response analysis, RTA/SPL monitoring, PEQ proposal & existing-EQ compensation, reverb/STI analysis, live show mode, Native Dante (`teodly/inferno`-compatible, 48/96 kHz) & AES67 AoIP support with userspace PTPv1/v2 synchronization and independent AoIP master clock operation, and PDF/PNG/HTML report export. Licensed under **GNU AGPLv3** (aligned with JUCE 8 open-source licensing).

PA・音響調整用のデュアルチャンネル伝達関数測定・チューニングソフト（C++20 + JUCE 8）です。
画面ごとの使い方・接続ガイドは [GitHub Wiki](https://github.com/Ryuto-dev/easy-eq-assistant/wiki)、詳細な仕様は [Easy EQ Assistant 仕様書.md](Easy%20EQ%20Assistant%20%E4%BB%95%E6%A7%98%E6%9B%B8.md)、開発経緯は [docs/PROGRESS.md](docs/PROGRESS.md) を参照してください。

---

## 主な機能

- **伝達関数測定（Dual-Channel FFT）**: H1 推定量・振幅/位相・コヒーレンス（$\gamma^2$）・Multi-Time-Window (MTW)・スナップショット比較
- **遅延・インパルス応答（IR）**: 2 段階ループバック校正（ハードウェア往復遅延・周波数特性補正）、相互相関/IR ピークによる自動遅延検出
- **EQ 提案・既存 EQ 補正**: ターゲット曲線（フラット / ハウスカーブ / CSV インポート）に沿った PEQ 提案と、既存 EQ 設定を考慮した追加最適化
- **スイープ測定・残響解析**: Log-sine sweep による FDW（周波数依存窓）伝達関数、T20/T30・EDT・C50/C80・STI 解析
- **RTA / SPL・限界試験**: 1/3 oct RTA、A/C/Z 重み SPL メーター、GainFinder、ステップ/熱圧縮上限測定
- **本番モード（Live Mode）**: SPL 履歴・ウォーターフォール表示・ログ記録
- **ネイティブレポート出力**: ブラウザ不要の PDF / PNG / HTML レポート生成（A4 ライブプレビュー付き）
- **Dante / AES67 ネットワークオーディオ（AoIP）**: ネイティブ Dante 互換（`teodly/inferno` 準拠、48 / 96 kHz、ARC/CMC/FlowsControl/ConMon/mDNS）、AES67 互換モード（48 kHz、PTPv2 + SAP/SDP）、ユーザースペース PTPv1/v2 スレーブ、独立 AoIP クロック駆動（ローカルオーディオ I/F 不要）、同一 PC 上の Dante Controller / DVS 共存（Alt ポート自動フォールバック）。Yamaha DM3 などの Dante 卓と IN/OUT 完結で接続可能（詳細は [Wiki: AoIP](https://github.com/Ryuto-dev/easy-eq-assistant/wiki/AoIP)）。

---

## 動作環境・技術スタック

- **言語 / フレームワーク**: C++20 + JUCE 8（`libs/JUCE` は git submodule で固定）
- **対応 OS**:
  - macOS 12 以降（Universal Binary: `arm64` + `x86_64`）
  - Windows 10 / 11（Visual Studio 2022、WASAPI / 任意の ASIO）
- **ビルドシステム / テスト**: CMake 3.22+ / GoogleTest (`ctest`)

---

## ビルド方法

`libs/JUCE` をサブモジュールとして含んでいるため、クローン時は `--recursive` を指定してください。

```sh
git clone --recursive https://github.com/Ryuto-dev/easy-eq-assistant.git
cd easy-eq-assistant
```

既に通常クローンした場合は以下でサブモジュールを取得します：

```sh
git submodule update --init --recursive
```

### macOS（コマンドライン / Ninja）

```sh
cmake -B build -G Ninja
cmake --build build
open "build/EasyEQAssistant_artefacts/EasyEQAssistant.app"
```

Xcode 本体をインストール済みの場合は `-G Xcode` で Xcode プロジェクトを生成してデバッグできます。

### Windows（Visual Studio 2022）

Visual Studio 2022（または Build Tools）同梱の CMake を使用します：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022"
cmake --build build --config Release
# 実行ファイル: build\EasyEQAssistant_artefacts\Release\EasyEQAssistant.exe
```

> **重要（日本語パスの回避）**: プロジェクトの配置パスに非 ASCII 文字（日本語フォルダ名など）が含まれると、JUCE のアイコン生成ツール（`juceaide`）が失敗して CMake Configure が通らない場合があります。その場合は `subst` 等で ASCII パスへ割り当ててビルドしてください：
>
> ```powershell
> subst X: "C:\path\to\easy-eq-assistant"
> cmake -S X:\ -B X:\build -G "Visual Studio 17 2022"
> cmake --build X:\build --config Release
> ```

---

## テストの実行

```sh
cmake --build build --target EasyEQTests
ctest --test-dir build --output-on-failure
```

実機オーディオデバイスを必要とするテスト（3 件）はデフォルトでスキップされます。実機接続下で実行する場合は環境変数 `EEQ_HARDWARE_TESTS=1` を設定してください。

---

## 開発・ビルド上の技術メモ

- **UI 文字列**: `src/UI/Strings.h` に集約します。非 ASCII を含むリテラルには必ず `u8` プレフィックスを付けてください（JUCE の `String(const char*)` は ASCII 前提のため文字化けします）。MSVC 向けに `CMakeLists.txt` で `/utf-8` を有効にしています。
- **アプリアイコン**: `tools/make_icon.swift`（CoreGraphics 描画）で生成します：`swift tools/make_icon.swift assets/icons/icon_1024.png`
- **macOS マイク権限・TCC**:
  - 実行ファイル名（`CFBundleExecutable` / `PRODUCT_NAME`）に空白を含めないでください（空白入りだと TCC の帰属処理が壊れ、マイク許可ダイアログが出ずに自動拒否されます。表示名は `cmake/display_name.plist` で `Easy EQ Assistant` を維持しています）。
  - マイク許可はデバイスオープン前に `AVAudioApplication`（macOS 14+）で要求します（`src/Core/MicPermission.mm`）。ロック画面中は TCC ダイアログを出せず約 1 秒で自動拒否される点に注意してください。
  - Apple フレームワーク（IOKit / AVFoundation 等）を include する際は **JUCE モジュールより必ず先に**読み込んでください（`MacTypes` の `Point` と `juce::Point` の衝突回避のため、`JuceHeader.h` は使わず `src/Core/JuceModules.h` を使用します）。
- **ASIO 対応（Windows・任意）**: Steinberg の ASIO SDK を `libs/asio_sdk/` に展開すると自動で有効になります（Steinberg のライセンス規約によりリポジトリへはコミットしないでください）。未配置の場合は WASAPI で動作します。
- **AoIP（Dante / AES67）ビルド・動作メモ**: `EEQ_ENABLE_INFERNO` は既定で `ON`（ネイティブ Dante + AES67 を標準搭載）。Windows では `ws2_32` / `iphlpapi` / `winmm` をリンクします。macOS では PTP の特権ポート（UDP 319/320）に非 root でバインドできない場合に自動でフリーラン動作へフォールバックし、ダイアログの診断パネルに案内を表示します。

---

## コントリビューション

バグ報告・機能提案・Pull Request を歓迎します。詳細は [CONTRIBUTING.md](CONTRIBUTING.md) をご覧ください。
セキュリティ上の問題を見つけた場合は [SECURITY.md](SECURITY.md) に従ってご報告ください。

---

## ライセンス

Copyright (C) 2026 Ryuto Asanuma (Ryuto-dev)

本プロジェクトは **GNU Affero General Public License v3.0 (AGPL-3.0)** のもとで公開されています（詳細は [LICENSE](LICENSE) を参照）。
本ソフトウェアは [JUCE 8](https://juce.com/) のオープンソース版（AGPLv3）および GoogleTest 等を利用しています。
ネイティブ Dante ワイヤープロトコル互換実装にあたり、[teodly/inferno](https://github.com/teodly/inferno)（GPL-3.0+/AGPL-3.0+）をプロトコル仕様の参照としています。
