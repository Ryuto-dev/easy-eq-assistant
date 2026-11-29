#pragma once

#include "Core/JuceModules.h"

// エラーとデバイス情報をローカルのログファイルに保存する（仕様 6.3）。
// macOS: ~/Library/Logs/EasyEQAssistant/eeq.log（4 MB を超えると古い行から消える）
// Windows: %APPDATA%\EasyEQAssistant\eeq.log
// 単体テストなどアプリ以外から呼ばれたときは一時フォルダの EasyEQAssistant-tests/eeq-test.log に書く。
// 環境変数 EEQ_LOG_FILE を指定すると、そのファイルに書く

namespace eeq::log
{

/** ログに1行追記する（未初期化なら最初の呼び出しでファイルを作る） */
void write (const juce::String& line);

/** 現在のログファイル（自動操作サーバの log コマンドで読む） */
juce::File currentLogFile();

} // namespace eeq::log
