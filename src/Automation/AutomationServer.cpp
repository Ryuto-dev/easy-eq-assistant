#include "AutomationServer.h"

#include <cstring>
#include <memory>

namespace eeq::automation
{

namespace
{
juce::var errorResult (const juce::String& message)
{
    auto* object = new juce::DynamicObject();
    object->setProperty ("error", message);
    return juce::var (object);
}
} // namespace

AutomationServer::AutomationServer()
    : juce::Thread ("EEA automation")
{
}

AutomationServer::~AutomationServer()
{
    stop();
}

int AutomationServer::start (int requestedPort, Handler newHandler, juce::String token)
{
    if (running.load (std::memory_order_relaxed))
        return port.load (std::memory_order_relaxed);

    handler = std::move (newHandler);
    expectedToken = token.trim();

    // ループバックだけに束縛する（同じ Mac の外からは繋がらない）
    if (! listener.createListener (requestedPort, "127.0.0.1"))
        return 0;

    port.store (listener.getBoundPort(), std::memory_order_relaxed);
    running.store (true, std::memory_order_relaxed);
    startThread (juce::Thread::Priority::normal);
    return port.load (std::memory_order_relaxed);
}

void AutomationServer::stop()
{
    if (! running.exchange (false, std::memory_order_relaxed))
        return;

    listener.close();
    stopThread (2000);
}

void AutomationServer::run()
{
    while (! threadShouldExit() && running.load (std::memory_order_relaxed))
    {
        // 接続待ちを短く区切る（停止要求にすぐ応答するため）
        if (listener.waitUntilReady (true, 200) <= 0)
            continue;

        if (auto* client = listener.waitForNextConnection())
        {
            std::unique_ptr<juce::StreamingSocket> connection (client);
            handleClient (*connection);
        }
    }
}

void AutomationServer::handleClient (juce::StreamingSocket& client)
{
    juce::String buffer;
    char chunk[4096];

    while (! threadShouldExit() && running.load (std::memory_order_relaxed))
    {
        // 200 ms ごとに停止要求を確認する。読み取り可能になったら読む
        if (client.waitUntilReady (true, 200) <= 0)
            continue;

        const auto n = client.read (chunk, (int) sizeof (chunk), false);

        if (n <= 0)
            return; // 相手が切った

        buffer += juce::String::fromUTF8 (chunk, n);

        // 改行で区切られた 1 行 = 1 リクエスト
        while (buffer.containsChar ('\n'))
        {
            const auto line = buffer.upToFirstOccurrenceOf ("\n", false, false).trim();
            buffer = buffer.fromFirstOccurrenceOf ("\n", false, false);

            if (line.isEmpty())
                continue;

            auto response = dispatch (line);
            response += "\n";
            const auto bytes = response.toRawUTF8();

            if (! client.write (bytes, (int) std::strlen (bytes)))
                return;
        }
    }
}

juce::String AutomationServer::dispatch (const juce::String& line)
{
    auto makeError = [] (const juce::String& message)
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("ok", false);
        object->setProperty ("error", message);
        return juce::JSON::toString (juce::var (object), true);
    };

    const auto parsed = juce::JSON::parse (line);
    auto* request = parsed.getDynamicObject();

    if (request == nullptr)
        return makeError (u8"リクエストが JSON オブジェクトではありません");

    const auto command = request->getProperty ("cmd").toString().trim();

    if (command.isEmpty())
        return makeError (u8"cmd がありません");

    if (expectedToken.isNotEmpty() && request->getProperty ("token").toString() != expectedToken)
        return makeError (u8"token が違います");

    if (handler == nullptr)
        return makeError (u8"ハンドラが設定されていません");

    // メッセージスレッドで実行し、結果を待つ（デバイス操作はメッセージスレッドが前提）
    struct Job
    {
        juce::var result;
        juce::WaitableEvent done;
    };

    auto job = std::make_shared<Job>();

    juce::MessageManager::callAsync ([this, job, command, parsed]
    {
        try
        {
            job->result = handler (command, parsed);
        }
        catch (const std::exception& e)
        {
            job->result = errorResult (juce::String (u8"例外: ") + e.what());
        }
        catch (...)
        {
            job->result = errorResult (u8"不明な例外");
        }

        job->done.signal();
    });

    if (! job->done.wait (10000))
        return makeError (u8"処理がタイムアウトしました（メッセージスレッドが応答しません）");

    auto* resultObject = job->result.getDynamicObject();
    const bool failed = resultObject != nullptr && resultObject->hasProperty ("error");

    auto* response = new juce::DynamicObject();
    response->setProperty ("ok", ! failed);

    if (failed)
        response->setProperty ("error", resultObject->getProperty ("error"));
    else
        response->setProperty ("result", job->result);

    return juce::JSON::toString (juce::var (response), true);
}

} // namespace eeq::automation
