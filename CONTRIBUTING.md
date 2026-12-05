# Contributing to Easy EQ assistant

Easy EQ assistant へのコントリビューションありがとうございます！
バグ報告、機能要望、ドキュメント改善、Pull Request いずれも歓迎します。

---

## 1. 開発環境のセットアップ

```sh
git clone --recursive https://github.com/Ryuto-dev/easy-eq-assistant.git
cd easy-eq-assistant
cmake -B build -G Ninja
cmake --build build --target EasyEQTests
ctest --test-dir build --output-on-failure
```

詳細は [README.md](README.md) のビルド手順を参照してください。

---

## 2. コーディング・実装規約

PR を作成する際は以下のプロジェクト固有ルールにご注意ください：

1. **日本語文字列リテラルには `u8` プレフィックスを付ける**
   - `juce::String` に渡す非 ASCII 文字列リテラルは必ず `u8"..."` を使用してください。
   - UI 表示文字列は可能な限り `src/UI/Strings.h` に集約してください。
2. **JUCE のインクルードルール**
   - `JuceHeader.h` は使用せず、`src/Core/JuceModules.h` をインクルードしてください。
   - macOS で Apple フレームワーク（`AVFoundation`, `IOKit`, `CoreAudio` 等）をインクルードする場合は、必ず `JuceModules.h` より先に記述してください。
3. **オーディオスレッドのリアルタイム安全性**
   - `AudioEngine` 等のオーディオスレッド処理内でメモリ確保（`malloc`/`new`/動的コンテナ拡張）、ロック、ファイル I/O を行わないでください。
4. **ASIO SDK をコミットしない**
   - Steinberg ASIO SDK（`libs/asio_sdk/`）は再配布不可のため、絶対にコミットに含めないでください（`.gitignore` で除外済みです）。

---

## 3. Pull Request の手順

1. `main` から作業用ブランチを作成してください。
2. 変更内容に対応する単体テストを `tests/` に追加・更新し、`ctest --test-dir build --output-on-failure` がすべて PASS することを確認してください。
3. 既存のコメント・仕様意図を尊重し、変更範囲を明確にして PR を作成してください。
4. GitHub Actions（macOS Release / macOS Debug ASan+UBSan / Windows Debug / Windows Release）がすべて成功することを確認してください。

---

## 4. ライセンス同意

本リポジトリへのコントリビューションは、プロジェクトのライセンスである **GNU Affero General Public License v3.0 (AGPL-3.0)** のもとで提供されることに同意したものとみなされます。
