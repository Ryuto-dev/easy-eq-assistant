#include "Log.h"

namespace eeq::log
{
namespace
{
    juce::CriticalSection mutex;
    std::unique_ptr<juce::FileLogger> logger;
    juce::File logFile;

    void ensureLogger()
    {
        if (logger != nullptr)
            return;

        // アプリ以外（単体テストなど）から呼ばれたときは、本番のログを汚さないよう一時フォルダへ書く。
        // 本番ログは 4 MB で古い行から消えるため、テストの出力で現場の記録が押し出されるのを防ぐ。
        // EEQ_LOG_FILE 環境変数があればそのファイルに書く
        const auto overridePath = juce::SystemStats::getEnvironmentVariable ("EEQ_LOG_FILE", {});

        if (overridePath.isNotEmpty())
        {
            logFile = juce::File (overridePath);
            logger = std::make_unique<juce::FileLogger> (logFile, "Easy EQ assistant log", 1024 * 1024);
        }
        else if (juce::JUCEApplicationBase::getInstance() == nullptr)
        {
            logFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("EasyEQAssistant-tests").getChildFile ("eeq-test.log");
            logger = std::make_unique<juce::FileLogger> (logFile, "Easy EQ assistant test log", 1024 * 1024);
        }
        else
        {
            logFile = juce::FileLogger::getSystemLogFileFolder()
                          .getChildFile ("EasyEQAssistant").getChildFile ("eeq.log");
            logger.reset (juce::FileLogger::createDefaultAppLogger ("EasyEQAssistant", "eeq.log",
                                                                    "Easy EQ assistant log", 4 * 1024 * 1024));
        }
    }
}

void write (const juce::String& line)
{
    const juce::ScopedLock lock (mutex);
    ensureLogger();

    if (logger != nullptr)
        logger->logMessage (juce::Time::getCurrentTime().toString (true, true, true, true) + "  " + line);
}

juce::File currentLogFile()
{
    const juce::ScopedLock lock (mutex);
    ensureLogger();
    return logFile;
}

} // namespace eeq::log
