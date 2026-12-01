# タスク指示書: T007-wave0-data-spl-tests

- 担当ワーカー: `implementer`
- 作業ディレクトリ / ブランチ: 現ワークスペース（`main`）
- 期限目安: 15分以内

## 1. 目的と完了条件

### 目的
データ破壊・SPL 校正リセット・書き出し不具合・テスト地雷（ゼロトラスト監査 P-1〜P-5）を一括修正する。

### 修正要件（すべて必須）

1. **[P-1] `src/Core/ProjectStore.cpp`（699–735 行付近）& `src/UI/ApplyValues.cpp`（513 行付近）— `.eea` の真の原子的保存化**
   - `ProjectStore::writeProjectJson()` で `file.replaceWithText(...)` を使っている箇所を、`exporters::writeFileAtomically`（`stream->flush()` と `getStatus().wasOk()` を検証して一時ファイルから置換する既存関数、`src/Core/Exporters.h` 参照）または同等の検証付き一時ファイル書込へ置き換え、書込失敗時に元の `.eea` を絶対に破壊しないようにすること。
   - `MainComponent` 側の終了時自動保存待機（`MainComponent.cpp:1233-1241`）は今回の許可範囲外のため、代わりに `ProjectStore::saveToFile` / `saveVenuesToFile` 内で保存処理同士の衝突を防ぐ `juce::CriticalSection`（または `std::mutex`）を `ProjectStore` に追加してスレッドセーフ化すること。

2. **[P-2] `src/UI/VenueTab.cpp`（405–420 行付近）— 会場日付 `venue.date` の自動上書き破壊を停止**
   - `VenueTab::saveFieldsToVenue()` が編集や書き出しのたびに `venue.date = juce::Time::getCurrentTime()` で過去会場の測定日を破壊している。
   - `venue.date` が未設定（`venue.date == juce::Time()`）のときだけ現在時刻を入れ、既に日時が入っている場合は勝手に上書きしないこと。
   - また、`ProjectStore::findVenues()`（`ProjectStore.cpp:234-245`）で会場名だけでなく日付文字列（`%Y-%m-%d` 等）でも検索ヒットするよう仕様 6.4 に対応すること。

3. **[P-3] `src/UI/RtaSplTab.cpp`（306–310 行付近）— SPL 校正オフセットの起動時リセット廃止＆日時付き保持**
   - 起動時に強制的に `setCalibrationOffsetDb(0.0)` で消去している処理を削除し、保存済みの `settingsOffsetKey`（有限値チェック付き）を復元すること。
   - 校正を保存するときに校正日時（例: `splCalibrationSavedAt`）も `ctx.settings` へ保存し、起動時や画面表示に「前回校正: +XX.X dB（YYYY-MM-DD HH:MM）※ゲイン・機器変更時は再校正」と分かりやすく表示すること（未校正 `offset == 0.0` のときは従来通り未校正表示）。

4. **[P-4] `src/Core/Exporters.cpp`（28–125, 197–227 行付近）— 書き出しのロケール固定・REW BOM 除去・EQ CSV `enabled` 列追加**
   - `doubleToStdString()` に `oss.imbue(std::locale::classic());` を設定し、OS ロケールによらず小数点が必ず `.` になるようにすること。
   - `writeSnapshotRewText()` は UTF-8 BOM を付けずに書き出すこと（REW の `*` コメント行読み込み阻害を防ぐ）。
   - `writeSnapshotCsv()` / `writeSnapshotRewText()` で `frame.fftSize <= 0` や `phaseDeg`/`coherence` サイズ不足に対する安全な境界チェックを入れること。
   - `writeEQProposalCsv()` に `有効`（または `enabled`、`1`/`0`）列を追加し、OFF の帯域と有効帯域を判別できるようにすること（既存の `UtilitiesTests.cpp` 等のアサーションと整合させること）。

5. **[P-5] テスト地雷の即時修正**
   - `tests/ProjectFormatTests.cpp:192`: `"project_2026*.eea"` の年号ハードコードを、現在の年または `"project_*.eea"`（バックアップ形式に一致する動的パターン）へ修正し、2027 年以降も壊れないようにすること。
   - `tests/RoomReportTests.cpp:231`: `/tmp/eeq_sample_report` 固定パスを `juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("eeq_room_report_test_" + ...)` に変更し、テスト末尾で必ず `deleteRecursively()` で後片付けすること。
   - `tests/SystemAlignmentTests.cpp:63-78`: 200 Hz 同相の同一信号へ `centerMs = 5.0` を渡すトートロジーを修正し、実際に B を 5 ms 遅延させた広帯域フレームで `alignByPhase` が `relDelayMs ≈ -5.0 ms`（B を進める＝A を 5 ms 遅らせる、符号規約に従う）を正しく推定することを検証すること。

### 完了条件
- [ ] 要件 1〜5 がすべて実装されていること
- [ ] `cmake --build build --target EasyEQTests` と `cmake --build build --target EasyEQAssistant` がエラーなく成功すること
- [ ] `./build/EasyEQTests --gtest_brief=1` がすべて PASS すること（実機スキップ 3 件除く）
- [ ] `.orchestra/reports/T007-wave0-data-spl-tests.md` に完了報告が書かれていること

## 2. 触ってよい範囲・触ってはいけない範囲
- **編集許可**:
  - `src/Core/ProjectStore.h`
  - `src/Core/ProjectStore.cpp`
  - `src/Core/Exporters.cpp`
  - `src/UI/RtaSplTab.cpp`
  - `src/UI/VenueTab.cpp`
  - `tests/ProjectFormatTests.cpp`
  - `tests/RoomReportTests.cpp`
  - `tests/SystemAlignmentTests.cpp`
  - `tests/UtilitiesTests.cpp`（EQ CSV 列変更に伴う調整が必要な場合のみ）
  - `.orchestra/reports/T007-wave0-data-spl-tests.md`
- **編集禁止**:
  - 上記以外のすべてのファイル

## 3. 制約
- 非 ASCII 文字列には必ず `u8` プレフィックスを付けること。
