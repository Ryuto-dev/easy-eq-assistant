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
    {
        const std::lock_guard<std::mutex> lock (tokenMutex);
        expectedToken = token.trim();
    }

    // ループバックだけに束縛する（同じ Mac の外からは繋がらない）
    if (! listener.createListener (requestedPort, "127.0.0.1"))
        return 0;

    // 再 start() 時に前回のレートリミット履歴が残らないようにクリアする。
    {
        const std::lock_guard<std::mutex> lock (rateLimitMutex);
        requestTimes.clear();
    }

    // 再 start() 用に新しい寿命トークンを作る。前回のラムダは古いトークンを
    // 参照しているため、ここで true に戻しても再び有効にはならない。
    alive = std::make_shared<std::atomic<bool>> (true);

    port.store (listener.getBoundPort(), std::memory_order_relaxed);

    {
        const std::lock_guard<std::mutex> lock (runCompletedMutex);
        runCompleted = false;
    }

    running.store (true, std::memory_order_relaxed);

    if (! startThread (juce::Thread::Priority::normal))
    {
        // スレッド起動に失敗したら stop() が run() 完了を待ち続けないよう戻す
        running.store (false, std::memory_order_relaxed);
        listener.close();
        port.store (0, std::memory_order_relaxed);

        {
            const std::lock_guard<std::mutex> lock (runCompletedMutex);
            runCompleted = true;
        }

        return 0;
    }

    return port.load (std::memory_order_relaxed);
}

void AutomationServer::stop()
{
    if (! running.exchange (false, std::memory_order_relaxed))
        return;

    // 予約済みの callAsync ラムダに「破棄される」ことを知らせる。
    if (alive != nullptr)
        alive->store (false, std::memory_order_relaxed);

    signalThreadShouldExit();
    listener.close();

    // run() の完了を mutex + condition_variable で必ず待つ。JUCE の stopThread は
    // sleep ポーリングで、listener.close() の一時接続で run() が先に抜けると待ちを
    // 行わないため、TSan 上でスレッド終了と次処理の happens-before にならない
    // （CI macos-debug-tsan のデータレース対策）。
    {
        std::unique_lock<std::mutex> lk (runCompletedMutex);
        runCompletedCv.wait (lk, [this] { return runCompleted; });
    }

    if (isThreadRunning())
        stopThread (-1); // スレッドハンドルを回収（run() は既に終了済みなので即座に戻る）

    // 再 start() 時に古いポートが残らないようにリセットする。
    port.store (0, std::memory_order_relaxed);
}

void AutomationServer::setRateLimitPerSecond (int maxRequestsPerSec) noexcept
{
    // 0 以下は「無制限」を表す。実体は dispatch() 側で判定する。
    rateLimitPerSecond.store (maxRequestsPerSec, std::memory_order_relaxed);
}

void AutomationServer::setReadOnlyToken (juce::String token)
{
    const std::lock_guard<std::mutex> lock (tokenMutex);
    readOnlyToken = token.trim();
}

bool AutomationServer::isReadOnlyCommand (const juce::String& command, const juce::var& request)
{
    // 状態を読むだけのコマンドは読み取り専用トークンでも許可する。
    if (command == "ping" || command == "help" || command == "state" || command == "devices"
        || command == "frame" || command == "spl" || command == "log"
        || command == "snapshots" || command == "rta" || command == "align")
        return true;

    auto* object = request.getDynamicObject();

    auto hasProperty = [object] (const char* name)
    {
        return object != nullptr && object->hasProperty (name);
    };

    // sweep は action が空（既定で status）または "status" のときだけ読み取り。
    if (command == "sweep")
    {
        const auto action = object != nullptr
                                ? object->getProperty ("action").toString().trim().toLowerCase()
                                : juce::String();

        return action.isEmpty() || action == "status";
    }

    // mtw は enabled を指定しない（現在値の取得のみ）なら読み取り。
    if (command == "mtw")
        return ! hasProperty ("enabled");

    // venue は書き込み系プロパティが 1 つも無ければ現在値の取得とみなす。
    if (command == "venue")
    {
        static const char* const writeProperties[] = {
            "name", "temperatureC", "humidityPercent", "subCrossoverHz",
            "roomWidthM", "roomDepthM", "roomHeightM", "systemName",
            "micPointName", "micPointDescription", "x", "y", "z",
            "systemX", "systemY", "systemZ"
        };

        for (auto* name : writeProperties)
            if (hasProperty (name))
                return false;

        return true;
    }

    // noise / channel / setDevices / measurement / delay / delayDetect / temperature /
    // report / ui / snapshotSave / snapshotDelete / systemAdd など、および未知コマンドは不可。
    return false;
}

void AutomationServer::run()
{
    // run() を抜けるどの経路でも（例外を含む）stop() へ完了を知らせる。
    // stop() はこれを待ってからメンバを破棄する。
    struct CompletionGuard
    {
        AutomationServer& server;

        ~CompletionGuard()
        {
            {
                const std::lock_guard<std::mutex> lk (server.runCompletedMutex);
                server.runCompleted = true;
            }
            server.runCompletedCv.notify_all();
        }
    } completionGuard { *this };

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
    std::string buffer;
    char chunk[4096];

    // 改行が来ないまま巨大データを送られ続けてもメモリが増え続けないよう生 UTF-8 バイト数で上限を設ける（#178-3）。
    // チャンク境界でマルチバイト UTF-8 が分断されても、改行までの生バイト列を蓄積してから一括デコードするため文字化けしない。
    constexpr size_t maxBufferedBytes = 1024 * 1024; // 1 MiB

    while (! threadShouldExit() && running.load (std::memory_order_relaxed))
    {
        // 200 ms ごとに停止要求を確認する。読み取り可能になったら読む
        if (client.waitUntilReady (true, 200) <= 0)
            continue;

        const auto n = client.read (chunk, (int) sizeof (chunk), false);

        if (n <= 0)
            return; // 相手が切った

        buffer.append (chunk, (size_t) n);

        if (buffer.size() > maxBufferedBytes)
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
        for (;;)
        {
            const auto nl = buffer.find ('\n');
            if (nl == std::string::npos)
                break;

            const auto line = juce::String::fromUTF8 (buffer.data(), (int) nl).trim();
            buffer.erase (0, nl + 1);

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

    // 認証とスコープ判定。両方のトークンが空なら従来通りトークン不要（後方互換）。
    juce::String expectedTokenCopy;
    juce::String readOnlyTokenCopy;

    {
        const std::lock_guard<std::mutex> lock (tokenMutex);
        expectedTokenCopy = expectedToken;
        readOnlyTokenCopy = readOnlyToken;
    }

    if (expectedTokenCopy.isNotEmpty() || readOnlyTokenCopy.isNotEmpty())
    {
        const auto suppliedToken = request->getProperty ("token").toString();
        const bool fullAccess = expectedTokenCopy.isNotEmpty() && suppliedToken == expectedTokenCopy;

        if (! fullAccess)
        {
            if (readOnlyTokenCopy.isNotEmpty() && suppliedToken == readOnlyTokenCopy)
            {
                if (! isReadOnlyCommand (command, parsed))
                    return makeError (u8"読み取り専用トークンではこのコマンドを実行できません");
            }
            else
            {
                return makeError (u8"token が違います");
            }
        }
    }

    // レートリミット（スライディングウィンドウ）。認証通過後、ハンドラ実行（callAsync）前に判定する。
    if (const int limit = rateLimitPerSecond.load (std::memory_order_relaxed); limit > 0)
    {
        const auto nowMs = juce::Time::getMillisecondCounterHiRes();
        bool exceeded = false;

        {
            const std::lock_guard<std::mutex> lock (rateLimitMutex);

            while (! requestTimes.empty() && nowMs - requestTimes.front() >= 1000.0)
                requestTimes.pop_front();

            if ((int) requestTimes.size() >= limit)
                exceeded = true;
            else
                requestTimes.push_back (nowMs);
        }

        if (exceeded)
            return makeError (u8"レート制限を超えました");
    }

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
