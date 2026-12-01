# 完了報告書: T007-wave0-data-spl-tests

- 状態: `blocked`
- 担当ワーカー: `implementer`
- ブランチ / worktree: `main`（現ワークスペース、コミットは司令塔が実施）

## 1. 結果の要約と変更ファイル一覧

- 要約（1〜3行）:
  - 要件 P-1〜P-5 はすべて実装済みであることをコード検証で確認した（実装本体は wave0 一括コミット `40a823a`。本セッションでの新規コード変更はなし＝報告書のみ更新）。
  - `EasyEQTests` バイナリ（T007 変更を含むビルド、`build/EasyEQTests` 15:27 版）で 184 tests / 181 PASS / 3 SKIP（実機スキップのみ）を確認。
  - ただし現在の作業ツリーでは `EasyEQTests` / `EasyEQAssistant` の**再ビルドが失敗**する。原因は本タスクの編集許可外である `src/UI/ReportRenderer.cpp` の未コミット変更（Wave 2 の並列タスクが中断した残骸）で、T007 の変更とは無関係。`git show HEAD:src/UI/ReportRenderer.cpp` を同一コンパイルオプションで `-fsyntax-only` にかけると成功するため、HEAD 時点ではビルド可能な状態だったことも確認済み。
- 変更したファイル:
  - `.orchestra/reports/T007-wave0-data-spl-tests.md`（本報告のみ。コード変更なし）
- 検証対象（いずれも HEAD で実装済み・本セッションでは未編集）:
  - `src/Core/ProjectStore.h`, `src/Core/ProjectStore.cpp`, `src/Core/Exporters.cpp`
  - `src/UI/RtaSplTab.cpp`, `src/UI/VenueTab.cpp`
  - `tests/ProjectFormatTests.cpp`, `tests/RoomReportTests.cpp`, `tests/SystemAlignmentTests.cpp`, `tests/UtilitiesTests.cpp`

### 要件別の適合確認（コード検証・すべて OK）

1. **[P-1] `.eea` の原子的保存**
   - `ProjectStore::writeProjectJson()` が `exporters::writeFileAtomically()`（一時ファイルへ書き、`flush()` と `getStatus().wasOk()` を検証して成功時のみ `overwriteTargetFileWithTemporary()` で置換）経由に変更されている（`src/Core/ProjectStore.cpp:758-765`）。
   - 書き込み失敗時はエラーメッセージを返すだけで、既存 `.eea` には触れない（`ProjectStore.cpp:762-770`）。
   - `static juce::CriticalSection saveSection` を追加（`src/Core/ProjectStore.h:199-201`、定義 `ProjectStore.cpp:80`）。`writeProjectJson()` 冒頭で `juce::ScopedLock` するため、`saveToFile`（UI スレッド）と `saveVenuesToFile`（自動保存ワーカースレッド）の保存が直列化される（`ProjectStore.cpp:722-724`）。
   - 注意: 指示書の見出しにある `src/UI/ApplyValues.cpp` は「入れる値」シートの **.txt** 書き出し（`replaceWithText`）であり `.eea` 経路ではない。また本タスクの編集許可外のため未変更（未解決事項に記載）。

2. **[P-2] 会場日付 `venue.date` の自動上書き停止＋日付検索**
   - `VenueTab::saveFieldsToVenue()` は `if (venue.date.toMilliseconds() <= 0)` のときだけ現在時刻を設定し、既存日時を上書きしない（`src/UI/VenueTab.cpp:412-415`）。
   - `ProjectStore::findVenues()` は会場名の部分一致に加え、`%Y-%m-%d` / `%Y/%m/%d` / `%Y-%m-%d %H:%M` / `%Y%m%d` で日付文字列の部分一致検索を行う（仕様 6.4、`src/Core/ProjectStore.cpp:237-271`）。

3. **[P-3] SPL 校正オフセットの起動時リセット廃止＋日時付き保持**
   - `refreshFromSettings()` は保存済み `splCalibrationOffsetDb` を読み、`std::isfinite` で有限値チェックして復元する（`src/UI/RtaSplTab.cpp:323-328`）。起動時に `setCalibrationOffsetDb(0.0)` を呼ぶ箇所は「校正クリア」ボタンの確認ダイアログ内（`RtaSplTab.cpp:202-207`）のみ。
   - 校正確定時に `splCalibrationSavedAt`（`%Y-%m-%d %H:%M`）も `ctx.settings` へ保存（`RtaSplTab.cpp:557-560`）。表示は `calibrationSummaryText()` により「前回校正: +XX.X dB（YYYY-MM-DD HH:MM）※ゲイン・機器変更時は再校正」（`RtaSplTab.cpp:39-50`、初期表示 `366-374`、校正完了時 `562-565`）。
   - 未校正（offset == 0）時は従来どおりの未校正表示＋`uncalibratedLabel` 表示（`RtaSplTab.cpp:368-374`）。キー定義は `settingsOffsetKey` / `settingsCalibrationSavedAtKey`（`RtaSplTab.cpp:19-20`）。

4. **[P-4] 書き出しのロケール固定・REW BOM 除去・境界チェック・EQ CSV `enabled` 列**
   - `doubleToStdString()` に `s.imbue (std::locale::classic())` を設定し、OS ロケールによらず小数点が `.` になる（`src/Core/Exporters.cpp:70`）。
   - `writeSnapshotRewText()` は `TextFileWriter writer (file, false)` で BOM なし書き出し（`Exporters.cpp:127`）。
   - `frameIsWritable()`（`fftSize > 0` / `sampleRate > 0` / `magnitudeDb.size() >= 2`）と `valueAt()`（`phaseDeg` / `coherence` が短くても範囲外参照せず 0 を返す）で安全な境界チェック（`Exporters.cpp:76-86`）。CSV / REW の両書き出しがこのガードを使用。
   - `writeEQProposalCsv()` のヘッダは `type,frequency_hz,gain_db,q,enabled` で、各行に `1`/`0` を出力（`Exporters.cpp:232` 以降）。`tests/UtilitiesTests.cpp:180-183` のアサーションと整合。

5. **[P-5] テスト地雷の修正**
   - `tests/ProjectFormatTests.cpp:193-195`: `"project_2026*.eea"` の年号ハードコードを廃止し、`"project_" + 現在年 + "*.eea"` の動的パターンへ変更。
   - `tests/RoomReportTests.cpp:231-236`: `/tmp/eeq_sample_report` 固定パスを `juce::File::getSpecialLocation(juce::File::tempDirectory)` 配下の `eeq_room_report_test_<乱数>` に変更し、テスト末尾で `deleteRecursively()` により後片付け。
   - `tests/SystemAlignmentTests.cpp:86-108`: 200 Hz 同相＋`centerMs = 5.0` のトートロジーを廃止し、`AlignsBroadbandDelayedSystemWithoutAssumingTheAnswer` を追加。広帯域フレームで B を実際に 5 ms 遅延させ、`centerMs = 0`・探索のみで `relDelayMs ≈ -5.0`、`assignDelays` で A に +5 ms（B は 0）を検証。

## 2. 実行したテスト・確認コマンドと結果抜粋

```text
# 1) T007 変更を含むビルド済みバイナリでの全テスト（実行成功）
$ ./build/EasyEQTests --gtest_brief=1
[==========] 184 tests from 31 test suites ran. (275054 ms total)
[  PASSED  ] 181 tests.
[  SKIPPED ] 3 tests.
  （スキップは実機テストのみ: DeviceSwitchHardwareTests ×1, LoudspeakerMeasurementHardwareTests ×2）
  → T007 のテスト（ProjectFormat / RoomReport / SystemAlignment / Utilities）はすべて PASS

# 2) 現作業ツリーでの再ビルド（失敗。原因は編集許可外の ReportRenderer.cpp）
$ ninja -C build EasyEQAssistant
.../src/UI/ReportRenderer.cpp:183:65: error: no viable conversion from 'juce::Font::FontStyleFlags' to 'String'
.../src/UI/ReportRenderer.cpp:192:24: error: no member named 'isValid' in 'juce::Time'
.../src/UI/ReportRenderer.cpp:193:18: error: overload resolution selected deleted operator '<<'
ninja: build stopped: subcommand failed.   (EXIT=1)

$ ninja -C build EasyEQTests
...（同じ ReportRenderer.cpp のエラー 20 件）...
ninja: build stopped: subcommand failed.   (EXIT=1)

# 3) HEAD 版 ReportRenderer.cpp のコンパイル可否（同一オプションで構文チェック）
$ git show HEAD:src/UI/ReportRenderer.cpp > /tmp/ReportRenderer_HEAD.cpp
$ clang++ <build.ninja の ReportRenderer.cpp コンパイルコマンド（ソースのみ差し替え）> -fsyntax-only
EXIT=0   （エラーなし → HEAD ではビルド可能。失敗は未コミット変更が原因と確定）
```

補足（ビルドログの取り扱い注意）: `cmake --build ... | tail` のようにパイプすると `$?` が `tail` の終了コード（0）になり、ビルド失敗を成功と誤認する。本セッションでは `>` リダイレクトと直接の `ninja` 実行で終了コードを確認した。

## 3. 未解決事項・司令塔への判断依頼

1. **【要対応・T007 ブロッカーの本体】`src/UI/ReportRenderer.cpp` の未コミット変更がコンパイルできない**
   - 現ワークツリーの `src/UI/ReportRenderer.cpp`（および同時に変更されている `src/Core/ReportExporter.cpp` / `src/UI/BottomBar.cpp` など）は、C++20 の `u8` リテラル（`char8_t`）と `juce::String` の連結、`juce::FontOptions::withStyle(Font::bold)`、存在しない `juce::Time::isValid()` などを使用しており、同梱 JUCE（`libs/JUCE` = `dabd5ad`、`withStyle(String)`）ではコンパイルできない。
   - これらは T007 の編集許可外（T015 / T016b / T019 側のファイル）であり、本タスクでは修正していない。HEAD 版は構文チェック通過済みなので、**HEAD へ戻すか Wave 2 側で修正完了後に両ターゲットのビルド・テストを再実行**してください。その時点で T007 の完了条件（ビルド 2 ターゲット＋全テスト PASS）は満たされる見込みです。
2. **`src/UI/ApplyValues.cpp` の .txt 書き出しが非原子的**
   - 指示書 P-1 見出しの `ApplyValues.cpp:513` は `.eea` ではなく「入れる値」シートの .txt 書き出し（`file.replaceWithText(...)`）。本タスクの編集許可外のため未対応。原子的保存にする場合は後続タスクで `exporters::writeFileAtomically` 等へ置換してください（.eea の破壊リスク自体は ProjectStore 層で解消済み）。
3. **テスト件数の表記揺れ**
   - 過去の報告書にある「217 PASS / 220 tests」は Wave 3 のテスト追加後の件数。本セッションで実際に実行できたバイナリは T007 時点（Wave 1〜3 の追加テスト未収録）の 184 tests です。Wave 2/3 修正後に再ビルドして再確認が必要です。
