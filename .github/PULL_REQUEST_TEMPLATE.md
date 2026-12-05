## 概要 / Summary
この PR で何を変更・修正したかを簡潔に記述してください。

## 関連 Issue / Related Issues
- Closes #

## 変更内容 / Changes
- 

## 確認チェックリスト / Checklist
- [ ] `cmake --build build --target EasyEQTests && ctest --test-dir build --output-on-failure` がすべて PASS した
- [ ] UI の非 ASCII 文字列リテラルに `u8` プレフィックスを付けた
- [ ] オーディオスレッド内でメモリ確保・ロック・I/O を行っていない
- [ ] `libs/asio_sdk/` 等の再配布不可ファイルが含まれていない
