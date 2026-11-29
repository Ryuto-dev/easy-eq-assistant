#include "Core/JuceModules.h"

#include "Core/Log.h"

#include "MainComponent.h"
#include "UI/SplashWindow.h"

#include <BuildInfo.h>

#if JUCE_WINDOWS
// 予期しない終了の際に、例外コードと発生アドレスをログへ残す（仕様 6.3 のログ収集）。
// 現場で「落ちた」報告だけだと原因が追えないため
static LONG WINAPI eeqCrashHandler (EXCEPTION_POINTERS* info)
{
    if (info != nullptr && info->ExceptionRecord != nullptr)
    {
        const auto code = info->ExceptionRecord->ExceptionCode;
        const auto address = reinterpret_cast<unsigned long long> (info->ExceptionRecord->ExceptionAddress);
        eeq::log::write ("CRASH: code=0x" + juce::String::toHexString ((juce::int64) code)
                             + " address=0x" + juce::String::toHexString ((juce::int64) address));
    }

    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

class EasyEQAssistantApplication : public juce::JUCEApplication
{
public:
    EasyEQAssistantApplication() = default;

    const juce::String getApplicationName() override    { return eeq::strings::appName; }
    const juce::String getApplicationVersion() override { return eeq::buildinfo::version; }
    bool moreThanOneInstanceAllowed() override          { return true; }

    void initialise (const juce::String& commandLine) override
    {
       #if JUCE_WINDOWS
        SetUnhandledExceptionFilter (eeqCrashHandler);
       #endif
        const auto args = juce::StringArray::fromTokens (commandLine, true);
        const bool headless = args.contains ("--screenshot") || args.contains ("--no-splash");

        if (! headless)
            eeq::ui::SplashWindow::show();

        mainWindow = std::make_unique<MainWindow> (getApplicationName());

        // メインウィンドウ（とデバイスを開く処理）が一巡してからスプラッシュを閉じる
        juce::MessageManager::callAsync ([] { eeq::ui::SplashWindow::finish(); });

        // 画面の確認用: --screenshot <png> [--page N] [--size WxH] [--light] [--live] [--measure] [--sweep]
        // 起動して数秒後に画面を PNG に保存して終了する（UI のゴールデン確認・資料用。ロードマップ A-5）
        if (const auto index = args.indexOf ("--screenshot"); index >= 0 && index + 1 < args.size())
            scheduleScreenshot (args, juce::File (args[index + 1].unquoted()));
    }

    void scheduleScreenshot (const juce::StringArray& args, juce::File target)
    {
        auto argAfter = [&args] (const char* name) { const auto i = args.indexOf (name); return i >= 0 && i + 1 < args.size() ? args[i + 1] : juce::String(); };

        if (const auto size = argAfter ("--size"); size.containsChar ('x'))
            mainWindow->setSize (size.upToFirstOccurrenceOf ("x", false, false).getIntValue(),
                                 size.fromFirstOccurrenceOf ("x", false, false).getIntValue());

        auto* content = dynamic_cast<MainComponent*> (mainWindow->getContentComponent());
        if (content != nullptr)
            content->prepareScreenshot (argAfter ("--page").isNotEmpty() ? argAfter ("--page").getIntValue() : -1,
                                        args.contains ("--light"), args.contains ("--live"), args.contains ("--measure"),
                                        args.contains ("--sweep"));

        // --sweep: 5 秒スイープを鳴らし、残響待ちと解析が終わってから撮る
        juce::Timer::callAfterDelay (args.contains ("--sweep") ? 12000 : args.contains ("--measure") ? 10000 : 4000, [this, target]
        {
            if (mainWindow != nullptr)
                if (auto* c = mainWindow->getContentComponent())
                {
                    const auto image = c->createComponentSnapshot (c->getLocalBounds(), true, 2.0f);
                    juce::FileOutputStream out (target);
                    if (out.openedOk())
                    {
                        out.setPosition (0);
                        out.truncate();
                        juce::PNGImageFormat().writeImageToStream (image, out);
                    }
                }
            systemRequestedQuit();
        });
    }

    void shutdown() override                            { mainWindow = nullptr; }
    void systemRequestedQuit() override                 { quit(); }
    void anotherInstanceStarted (const juce::String&) override {}

    class MainWindow : public juce::DocumentWindow
    {
    public:
        explicit MainWindow (const juce::String& name)
            : DocumentWindow (name,
                              juce::Desktop::getInstance()
                                  .getDefaultLookAndFeel()
                                  .findColour (juce::ResizableWindow::backgroundColourId),
                              DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainComponent(), true);
            setResizable (true, false);
            // 各タブのレイアウトは 1100x700 を前提に組まれているため、それ未満に
            // 縮めると操作部品が潰れたり画面外に出たりする
            setResizeLimits (1100, 700, 8192, 8192);
            centreWithSize (1100, 700);
            setVisible (true);
        }

        void closeButtonPressed() override
        {
            JUCEApplication::getInstance()->systemRequestedQuit();
        }

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
    };

private:
    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION (EasyEQAssistantApplication)
