#include <gtest/gtest.h>

#include <cstring>

#include "Automation/AutomationServer.h"

namespace
{

juce::var echoHandler (const juce::String& command, const juce::var&)
{
    auto* object = new juce::DynamicObject();
    object->setProperty ("echo", command);
    return juce::var (object);
}

// 1 行送って 1 行の応答を受け取る。応答が来なければ空文字列を返す。
juce::String sendLineAndReadReply (int port, const juce::String& line)
{
    juce::StreamingSocket socket;

    if (! socket.connect ("127.0.0.1", port, 2000))
        return {};

    const auto payload = line + "\n";
    const auto payloadBytes = payload.toRawUTF8();

    if (! socket.write (payloadBytes, (int) std::strlen (payloadBytes)))
        return {};

    juce::String reply;
    char buffer[4096];
    const auto deadline = juce::Time::getMillisecondCounter() + 5000;

    while (juce::Time::getMillisecondCounter() < deadline)
    {
        if (socket.waitUntilReady (true, 100) <= 0)
            continue;

        const auto n = socket.read (buffer, (int) sizeof (buffer), false);

        if (n <= 0)
            break;

        reply += juce::String::fromUTF8 (buffer, n);

        if (reply.containsChar ('\n'))
            break;
    }

    socket.close();
    return reply.trim();
}

juce::var parseJson (const juce::String& text)
{
    return juce::JSON::parse (text);
}

} // namespace

// start(0, ...) で空きポートが割り当てられ、stop() で状態がリセットされること。
TEST (AutomationServer, StartAssignsPortAndStopResets)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const int port = server.start (0, echoHandler);

    ASSERT_GT (port, 0);
    EXPECT_TRUE (server.isRunning());
    EXPECT_EQ (server.getPort(), port);

    server.stop();

    EXPECT_FALSE (server.isRunning());
    EXPECT_EQ (server.getPort(), 0);
}

// 認証トークン不一致はメッセージスレッドを待たずに ok:false を返すこと。
TEST (AutomationServer, RejectsMismatchedToken)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const int port = server.start (0, echoHandler, "secret");
    ASSERT_GT (port, 0);

    const auto reply = sendLineAndReadReply (port, "{\"cmd\":\"ping\",\"token\":\"wrong\"}");
    const auto parsed = parseJson (reply);
    auto* object = parsed.getDynamicObject();

    ASSERT_NE (object, nullptr) << "reply: " << reply;
    EXPECT_FALSE ((bool) object->getProperty ("ok"));
    EXPECT_TRUE (object->hasProperty ("error"));

    server.stop();
}

// 不正な JSON はメッセージスレッドを待たずに ok:false を返すこと。
TEST (AutomationServer, RejectsInvalidJson)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const int port = server.start (0, echoHandler);
    ASSERT_GT (port, 0);

    const auto reply = sendLineAndReadReply (port, "this is not json");
    const auto parsed = parseJson (reply);
    auto* object = parsed.getDynamicObject();

    ASSERT_NE (object, nullptr) << "reply: " << reply;
    EXPECT_FALSE ((bool) object->getProperty ("ok"));
    EXPECT_TRUE (object->hasProperty ("error"));

    server.stop();
}

// cmd 欠落はメッセージスレッドを待たずに ok:false を返すこと。
TEST (AutomationServer, RejectsMissingCommand)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const int port = server.start (0, echoHandler);
    ASSERT_GT (port, 0);

    const auto reply = sendLineAndReadReply (port, "{\"token\":\"\"}");
    const auto parsed = parseJson (reply);
    auto* object = parsed.getDynamicObject();

    ASSERT_NE (object, nullptr) << "reply: " << reply;
    EXPECT_FALSE ((bool) object->getProperty ("ok"));
    EXPECT_TRUE (object->hasProperty ("error"));

    server.stop();
}

// メッセージループが回っていない状態で有効なコマンドを送った直後に stop() しても、
// 1 秒以内にクリーンに停止し、クラッシュ・ハングしないこと。
TEST (AutomationServer, StopReturnsQuicklyWithPendingRequest)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const int port = server.start (0, echoHandler);
    ASSERT_GT (port, 0);

    juce::StreamingSocket socket;
    ASSERT_TRUE (socket.connect ("127.0.0.1", port, 2000));

    const char* request = "{\"cmd\":\"ping\"}\n";
    ASSERT_TRUE (socket.write (request, (int) std::strlen (request)));

    // サーバスレッドが接続を受け付け、dispatch() の待機に入るのを待つ
    juce::Thread::sleep (150);

    const auto started = juce::Time::getMillisecondCounter();
    server.stop();
    const auto elapsed = juce::Time::getMillisecondCounter() - started;

    EXPECT_LT (elapsed, 1000u);
    EXPECT_FALSE (server.isRunning());
    EXPECT_EQ (server.getPort(), 0);

    socket.close();
}

// 上限を超えたリクエストは、ハンドラを呼ばずにレート制限エラーで拒否されること。
// メッセージループを回さないテストのためハンドラは未設定にし、認証・レートリミット判定だけを検証する。
TEST (AutomationServer, RateLimitRejectsExcessiveRequests)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const eeq::automation::AutomationServer::Handler noHandler;
    const int port = server.start (0, noHandler);
    ASSERT_GT (port, 0);

    server.setRateLimitPerSecond (1);

    // 1 件目は上限内なのでレート制限では弾かれない。
    const auto firstReply = parseJson (sendLineAndReadReply (port, "{\"cmd\":\"ping\"}"));
    auto* firstObject = firstReply.getDynamicObject();
    ASSERT_NE (firstObject, nullptr) << "reply: " << firstReply.toString();
    EXPECT_NE (firstObject->getProperty ("error").toString(),
               juce::String (u8"レート制限を超えました"));

    // 直後に送った 2 件目以降は上限超過になる。
    int rateLimited = 0;
    for (int i = 0; i < 3; ++i)
    {
        const auto reply = parseJson (sendLineAndReadReply (port, "{\"cmd\":\"ping\"}"));
        auto* object = reply.getDynamicObject();
        ASSERT_NE (object, nullptr) << "reply: " << reply.toString();

        if (object->getProperty ("error").toString() == juce::String (u8"レート制限を超えました"))
            ++rateLimited;
    }

    EXPECT_GE (rateLimited, 1);

    server.stop();
}

// 読み取り専用トークンは読み取り系だけを許可し、書き込み系は拒否すること。
TEST (AutomationServer, ReadOnlyTokenAllowsReadAndBlocksWrite)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const eeq::automation::AutomationServer::Handler noHandler;
    const int port = server.start (0, noHandler);
    ASSERT_GT (port, 0);

    server.setReadOnlyToken ("readonly");

    // 書き込み系コマンドは読み取り専用トークンでは拒否される。
    const auto writeReply = parseJson (
        sendLineAndReadReply (port, "{\"cmd\":\"noise\",\"action\":\"start\",\"token\":\"readonly\"}"));
    auto* writeObject = writeReply.getDynamicObject();
    ASSERT_NE (writeObject, nullptr) << "reply: " << writeReply.toString();
    EXPECT_FALSE ((bool) writeObject->getProperty ("ok"));
    EXPECT_EQ (writeObject->getProperty ("error").toString(),
               juce::String (u8"読み取り専用トークンではこのコマンドを実行できません"));

    // 読み取り系コマンドは認証を通過する（認証エラーにならない）。
    const auto readReply = parseJson (
        sendLineAndReadReply (port, "{\"cmd\":\"state\",\"token\":\"readonly\"}"));
    auto* readObject = readReply.getDynamicObject();
    ASSERT_NE (readObject, nullptr) << "reply: " << readReply.toString();
    EXPECT_NE (readObject->getProperty ("error").toString(),
               juce::String (u8"読み取り専用トークンではこのコマンドを実行できません"));
    EXPECT_NE (readObject->getProperty ("error").toString(), juce::String (u8"token が違います"));

    // どちらのトークンにも一致しない場合は token エラーになる。
    const auto badTokenReply = parseJson (
        sendLineAndReadReply (port, "{\"cmd\":\"ping\",\"token\":\"nope\"}"));
    auto* badObject = badTokenReply.getDynamicObject();
    ASSERT_NE (badObject, nullptr) << "reply: " << badTokenReply.toString();
    EXPECT_EQ (badObject->getProperty ("error").toString(), juce::String (u8"token が違います"));

    // スコープ判定の細かい条件（sweep / mtw / venue）も確認する。
    using Server = eeq::automation::AutomationServer;
    auto request = [] (const char* json) { return juce::JSON::parse (json); };

    EXPECT_TRUE (Server::isReadOnlyCommand ("ping", request ("{\"cmd\":\"ping\"}")));
    EXPECT_TRUE (Server::isReadOnlyCommand ("sweep", request ("{\"cmd\":\"sweep\"}")));
    EXPECT_TRUE (Server::isReadOnlyCommand ("sweep", request ("{\"cmd\":\"sweep\",\"action\":\"status\"}")));
    EXPECT_FALSE (Server::isReadOnlyCommand ("sweep", request ("{\"cmd\":\"sweep\",\"action\":\"start\"}")));
    EXPECT_TRUE (Server::isReadOnlyCommand ("mtw", request ("{\"cmd\":\"mtw\"}")));
    EXPECT_FALSE (Server::isReadOnlyCommand ("mtw", request ("{\"cmd\":\"mtw\",\"enabled\":false}")));
    EXPECT_TRUE (Server::isReadOnlyCommand ("venue", request ("{\"cmd\":\"venue\"}")));
    EXPECT_FALSE (Server::isReadOnlyCommand ("venue", request ("{\"cmd\":\"venue\",\"name\":\"hall\"}")));
    EXPECT_FALSE (Server::isReadOnlyCommand ("venue", request ("{\"cmd\":\"venue\",\"micPointName\":\"P1\"}")));
    EXPECT_FALSE (Server::isReadOnlyCommand ("noise", request ("{\"cmd\":\"noise\",\"action\":\"start\"}")));
    EXPECT_FALSE (Server::isReadOnlyCommand ("unknown", request ("{\"cmd\":\"unknown\"}")));

    server.stop();
}
