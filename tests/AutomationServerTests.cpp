#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "Automation/AutomationServer.h"
#include "Core/FilePermissions.h"

namespace
{

juce::var echoHandler (const juce::String& command, const juce::var&)
{
    auto* object = new juce::DynamicObject();
    object->setProperty ("echo", command);
    return juce::var (object);
}

// 既存の開いた TCP 接続上で 1 行送って 1 行の応答を受け取る（連続送信テストで接続遅延による flaky を防ぐ）。
juce::String sendLineOnSocketAndReadReply (juce::StreamingSocket& socket, const juce::String& line)
{
    const auto payload = line + "\n";
    const auto payloadBytes = payload.toRawUTF8();

    if (! socket.write (payloadBytes, (int) std::strlen (payloadBytes)))
        return {};

    std::string replyBytes;
    char buffer[4096];
    const auto deadline = juce::Time::getMillisecondCounter() + 5000;

    while (juce::Time::getMillisecondCounter() < deadline)
    {
        if (socket.waitUntilReady (true, 100) <= 0)
            continue;

        const auto n = socket.read (buffer, (int) sizeof (buffer), false);

        if (n <= 0)
            break;

        replyBytes.append (buffer, (size_t) n);

        if (replyBytes.find ('\n') != std::string::npos)
            break;
    }

    return juce::String::fromUTF8 (replyBytes.data(), (int) replyBytes.size()).trim();
}

// 1 行送って 1 行の応答を受け取る。応答が来なければ空文字列を返す。
juce::String sendLineAndReadReply (int port, const juce::String& line)
{
    juce::StreamingSocket socket;

    if (! socket.connect ("127.0.0.1", port, 2000))
        return {};

    auto reply = sendLineOnSocketAndReadReply (socket, line);
    socket.close();
    return reply;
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

    // 単一持続 TCP 接続上で連続送信し、TCP 再接続の遅延で 1 秒窓を跨いで flaky になるのを防ぐ（#179）。
    juce::StreamingSocket socket;
    ASSERT_TRUE (socket.connect ("127.0.0.1", port, 2000));

    // 1 件目は上限内なのでレート制限では弾かれない。
    const auto firstReply = parseJson (sendLineOnSocketAndReadReply (socket, "{\"cmd\":\"ping\"}"));
    auto* firstObject = firstReply.getDynamicObject();
    ASSERT_NE (firstObject, nullptr) << "reply: " << firstReply.toString();
    EXPECT_NE (firstObject->getProperty ("error").toString(),
               juce::String (u8"レート制限を超えました"));

    // 直後に送った 2 件目以降の 3 件はすべて同秒窓内で上限超過になる。
    int rateLimited = 0;
    for (int i = 0; i < 3; ++i)
    {
        const auto reply = parseJson (sendLineOnSocketAndReadReply (socket, "{\"cmd\":\"ping\"}"));
        auto* object = reply.getDynamicObject();
        ASSERT_NE (object, nullptr) << "reply: " << reply.toString();

        if (object->getProperty ("error").toString() == juce::String (u8"レート制限を超えました"))
            ++rateLimited;
    }

    socket.close();
    EXPECT_EQ (rateLimited, 3);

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

// #179: expectedToken と readOnlyToken の両方を同時に設定したときのフォールバック挙動を検証する。
TEST (AutomationServer, FullAndReadOnlyTokensWorkTogether)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const eeq::automation::AutomationServer::Handler noHandler;
    const int port = server.start (0, noHandler, "admin-secret");
    ASSERT_GT (port, 0);
    server.setReadOnlyToken ("ro-secret");

    // 1. admin トークンは書き込み系も認証を通過する（ハンドラ無しエラーに到達、認証拒否されない）
    {
        const auto reply = parseJson (sendLineAndReadReply (port, "{\"cmd\":\"noise\",\"action\":\"start\",\"token\":\"admin-secret\"}"));
        auto* obj = reply.getDynamicObject();
        ASSERT_NE (obj, nullptr);
        EXPECT_NE (obj->getProperty ("error").toString(), juce::String (u8"token が違います"));
        EXPECT_NE (obj->getProperty ("error").toString(), juce::String (u8"読み取り専用トークンではこのコマンドを実行できません"));
    }

    // 2. readOnly トークンは読み取り系のみ認証通過・書き込み系は拒否
    {
        const auto readParsed = parseJson (sendLineAndReadReply (port, "{\"cmd\":\"state\",\"token\":\"ro-secret\"}"));
        auto* readObj = readParsed.getDynamicObject();
        ASSERT_NE (readObj, nullptr);
        EXPECT_NE (readObj->getProperty ("error").toString(), juce::String (u8"token が違います"));
        EXPECT_NE (readObj->getProperty ("error").toString(), juce::String (u8"読み取り専用トークンではこのコマンドを実行できません"));

        const auto writeParsed = parseJson (sendLineAndReadReply (port, "{\"cmd\":\"noise\",\"action\":\"start\",\"token\":\"ro-secret\"}"));
        auto* writeObj = writeParsed.getDynamicObject();
        ASSERT_NE (writeObj, nullptr);
        EXPECT_EQ (writeObj->getProperty ("error").toString(), juce::String (u8"読み取り専用トークンではこのコマンドを実行できません"));
    }

    // 3. 空トークンおよび不正トークンは拒否
    {
        const auto emptyParsed = parseJson (sendLineAndReadReply (port, "{\"cmd\":\"state\"}"));
        auto* emptyObj = emptyParsed.getDynamicObject();
        ASSERT_NE (emptyObj, nullptr);
        EXPECT_EQ (emptyObj->getProperty ("error").toString(), juce::String (u8"token が違います"));

        const auto badParsed = parseJson (sendLineAndReadReply (port, "{\"cmd\":\"state\",\"token\":\"wrong\"}"));
        auto* badObj = badParsed.getDynamicObject();
        ASSERT_NE (badObj, nullptr);
        EXPECT_EQ (badObj->getProperty ("error").toString(), juce::String (u8"token が違います"));
    }

    server.stop();
}

// #178-3: 4096 バイト読み取り境界を跨ぐマルチバイト UTF-8 行が文字化けせず処理されること、
// および 1 MiB 超過の改行無しペイロードがエラーで拒否されること。
TEST (AutomationServer, HandlesSplitMultibyteUtf8AndRejectsOversizedRawPayload)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    eeq::automation::AutomationServer server;

    const eeq::automation::AutomationServer::Handler noHandler;
    const int port = server.start (0, noHandler, "tok");
    ASSERT_GT (port, 0);

    // 1. 4096B チャンク境界を跨ぐマルチバイト UTF-8 JSON（先頭に 4094 文字の 'x' を置き、3B 文字 "あ" を境界に配置）
    {
        const std::string prefix = "{\"cmd\":\"state\",\"token\":\"tok\",\"pad\":\"";
        const std::string padding (4095 - prefix.size(), 'x');
        const std::string line = prefix + padding + reinterpret_cast<const char*> (u8"あいうえお") + "\"}\n";
        juce::StreamingSocket socket;
        ASSERT_TRUE (socket.connect ("127.0.0.1", port, 2000));
        ASSERT_TRUE (socket.write (line.data(), (int) line.size()));

        std::string replyBytes;
        char buf[4096];
        const auto deadline = juce::Time::getMillisecondCounter() + 5000;
        while (juce::Time::getMillisecondCounter() < deadline)
        {
            if (socket.waitUntilReady (true, 100) <= 0) continue;
            const int n = socket.read (buf, (int) sizeof (buf), false);
            if (n <= 0) break;
            replyBytes.append (buf, (size_t) n);
            if (replyBytes.find ('\n') != std::string::npos) break;
        }
        socket.close();
        const auto replyStr = juce::String::fromUTF8 (replyBytes.data(), (int) replyBytes.size()).trim();
        const auto parsed = parseJson (replyStr);
        auto* obj = parsed.getDynamicObject();
        ASSERT_NE (obj, nullptr) << "reply: " << replyStr;
        // JSON パースエラーやトークン不一致にならず、ハンドラ未設定エラーに到達していること
        EXPECT_NE (obj->getProperty ("error").toString(), juce::String (u8"リクエストが JSON オブジェクトではありません"));
    }

    // 2. 1 MiB 超の改行無しデータは即座に「リクエストが大きすぎます」を返して切断する
    {
        juce::StreamingSocket socket;
        ASSERT_TRUE (socket.connect ("127.0.0.1", port, 2000));
        const std::string chunk (16384, 'a');
        for (int i = 0; i < 70; ++i) // > 1 MiB
        {
            if (socket.write (chunk.data(), (int) chunk.size()) <= 0)
                break;
        }
        std::string replyBytes;
        char buf[4096];
        const auto deadline = juce::Time::getMillisecondCounter() + 5000;
        while (juce::Time::getMillisecondCounter() < deadline)
        {
            if (socket.waitUntilReady (true, 100) <= 0) continue;
            const int n = socket.read (buf, (int) sizeof (buf), false);
            if (n <= 0) break;
            replyBytes.append (buf, (size_t) n);
            if (replyBytes.find ('\n') != std::string::npos) break;
        }
        socket.close();
        const auto replyStr = juce::String::fromUTF8 (replyBytes.data(), (int) replyBytes.size()).trim();
        const auto parsed = parseJson (replyStr);
        auto* obj = parsed.getDynamicObject();
        ASSERT_NE (obj, nullptr) << "reply: " << replyStr;
        EXPECT_FALSE ((bool) obj->getProperty ("ok"));
        EXPECT_EQ (obj->getProperty ("error").toString(), juce::String (u8"リクエストが大きすぎます"));
    }

    server.stop();
}

// #179: restrictFileToOwner が存在しないファイルで false、作成済みファイルで true を返すこと
TEST (FilePermissions, RestrictsCreatedTokenFileToOwner)
{
    const auto tempFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getChildFile ("eeq_perm_test_" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()) + ".token");
    tempFile.deleteFile();

    EXPECT_FALSE (eeq::core::restrictFileToOwner (tempFile));

    ASSERT_TRUE (tempFile.replaceWithText ("secret-token-value"));
    juce::String err;
    EXPECT_TRUE (eeq::core::restrictFileToOwner (tempFile, &err)) << err.toStdString();
    EXPECT_EQ (tempFile.loadFileAsString(), "secret-token-value");

    tempFile.deleteFile();
}
