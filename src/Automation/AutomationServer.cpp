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
    : juce::Thread ("EEA automation"),
      alive (std::make_shared<std::atomic<bool>> (true))
{
}

AutomationServer::~AutomationServer()
{
    // デストラクタでは running の状態にかかわらず、予約済みの callAsync ラムダに
    // 破棄を通知する（ハンドラや this へアクセスさせない）。
    if (alive != nullptr)
        alive->store (false, std::memory_order_relaxed);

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

    // 再 start() 用に新しい寿命トークンを作る。前回のラムダは古いトークンを
    // 参照しているため、ここで true に戻しても再び有効にはならない。
    alive = std::make_shared<std::atomic<bool>> (true);

    port.store (listener.getBoundPort(), std::memory_order_relaxed);
    running.store (true, std::memory_order_relaxed);
    startThread (juce::Thread::Priority::normal);
    return port.load (std::memory_order_relaxed);
}

void AutomationServer::stop()
{
    if (! running.exchange (false, std::memory_order_relaxed))
        return;

    // 予約済みの callAsync ラムダに「破棄される」ことを知らせる。
    if (alive != nullptr)
        alive->store (false, std::memory_order_relaxed);

    listener.close();
    stopThread (2000);

    // 再 start() 時に古いポートが残らないようにリセットする。
    port.store (0, std::memory_order_relaxed);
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

    // 改行が来ないまま巨大データを送られ続けてもメモリが増え続けないよう上限を設ける。
    constexpr int maxBufferedLength = 1024 * 1024; // 1 MiB（UTF-16 単位）

    while (! threadShouldExit() && running.load (std::memory_order_relaxed))
    {
        // 200 ms ごとに停止要求を確認する。読み取り可能になったら読む
        if (client.waitUntilReady (true, 200) <= 0)
            continue;

        const auto n = client.read (chunk, (int) sizeof (chunk), false);

        if (n <= 0)
            return; // 相手が切った

        buffer += juce::String::fromUTF8 (chunk, n);

        if (buffer.length() > maxBufferedLength)
        {
            // 上限超過: エラーを返して切断する（改行が来ない巨大データ対策）
            auto* object = new juce::DynamicObject();
            object->setProperty ("ok", false);
            object->setProperty ("error", juce::String (u8"リクエストが大きすぎます"));
            const auto response = juce::JSON::toString (juce::var (object), true) + "\n";
            const auto bytes = response.toRawUTF8();
            client.write (bytes, (int) std::strlen (bytes));
            return;
        }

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

    // this の生ポインタではなく、寿命トークンとハンドラのコピーを値で保持する。
    // これにより stop() / デストラクタ後にラムダが発火しても、破棄済みの
    // オブジェクトやメンバへアクセスしない。
    auto aliveToken = alive;
    auto handlerCopy = handler;

    juce::MessageManager::callAsync ([aliveToken, job, handlerCopy, command, parsed]
    {
        // サーバが停止・破棄済みならハンドラには触らず、待機側を起こして終わらせる。
        if (aliveToken != nullptr && ! aliveToken->load (std::memory_order_relaxed))
        {
            job->done.signal();
            return;
        }

        try
        {
            job->result = handlerCopy (command, parsed);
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

    // 10 秒を待つ間も停止要求を短い間隔で確認し、stop() から 500 ms 以内に抜ける。
    constexpr int totalTimeoutMs = 10000;
    constexpr int sliceMs = 50;
    int elapsedMs = 0;

    while (! job->done.wait (sliceMs))
    {
        elapsedMs += sliceMs;

        if (! running.load (std::memory_order_relaxed) || threadShouldExit())
            return makeError (u8"停止しました");

        if (elapsedMs >= totalTimeoutMs)
            return makeError (u8"処理がタイムアウトしました（メッセージスレッドが応答しません）");
    }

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
