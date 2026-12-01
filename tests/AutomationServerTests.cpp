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
