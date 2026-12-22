#include "SplWebViewerServer.h"

#include <cstring>
#include <memory>
#include <string>

namespace eeq::automation
{

namespace
{
void sendHttpResponse (juce::StreamingSocket& sock, int statusCode, const char* statusText,
                       const char* contentType, const std::string& body)
{
    std::string header = "HTTP/1.1 " + std::to_string (statusCode) + " " + statusText + "\r\n"
                       + "Content-Type: " + contentType + "\r\n"
                       + "Content-Length: " + std::to_string (body.size()) + "\r\n"
                       + "Cache-Control: no-store\r\n"
                       + "X-Content-Type-Options: nosniff\r\n"
                       + "Connection: close\r\n\r\n";
    sock.write (header.data(), (int) header.size());
    if (! body.empty())
        sock.write (body.data(), (int) body.size());
}

bool constantTimeEquals (const juce::String& a, const juce::String& b) noexcept
{
    const auto utfA = a.toRawUTF8();
    const auto utfB = b.toRawUTF8();
    const size_t lenA = std::strlen (utfA);
    const size_t lenB = std::strlen (utfB);
    unsigned diff = (unsigned) (lenA != lenB);
    const size_t n = std::min (lenA, lenB);
    for (size_t i = 0; i < n; ++i)
        diff |= (unsigned char) (utfA[i] ^ utfB[i]);
    return diff == 0;
}

std::string buildViewerHtml()
{
    return R"HTML(<!doctype html>
<html lang="ja">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Easy EQ Assistant - Live SPL Viewer (Read-Only)</title>
<style>
  body { font-family: system-ui, sans-serif; background: #0b0e14; color: #e6edf3; margin: 20px; }
  h1 { font-size: 18px; color: #3fc9d2; margin-bottom: 12px; }
  .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(260px, 1fr)); gap: 12px; }
  .card { background: #141923; border: 1px solid #263042; border-radius: 8px; padding: 12px; }
  .big { font-size: 32px; font-weight: 700; margin: 4px 0; }
  .alarm { border-color: #ef4444; }
  .muted { color: #8b949e; font-size: 12px; }
</style>
</head>
<body>
<h1>Easy EQ Assistant — Live SPL Monitor (Read-Only)</h1>
<div id="status" class="muted">Connecting...</div>
<div id="grid" class="grid"></div>
<script>
const params = new URLSearchParams(location.search);
const tok = params.get('token');
const apiUrl = tok ? ('/api/spl?token=' + encodeURIComponent(tok)) : '/api/spl';
async function poll() {
  try {
    const r = await fetch(apiUrl, { cache: 'no-store' });
    if (!r.ok) { document.getElementById('status').textContent = 'HTTP ' + r.status; return; }
    const data = await r.json();
    const list = Array.isArray(data.channels) ? data.channels : [data];
    document.getElementById('status').textContent = 'Read-Only Live Feed (' + list.length + ' ch)';
    document.getElementById('grid').innerHTML = list.map(ch => `
      <div class="card ${ch.alarmActive ? 'alarm' : ''}">
        <div><strong>${ch.label || 'SPL'}</strong></div>
        <div class="big">${typeof ch.currentDb === 'number' && ch.currentDb > -200 ? ch.currentDb.toFixed(1) + ' dB' : '--'}</div>
        <div class="muted">Leq 1m: ${(ch.leq1minDb ?? -300) > -200 ? ch.leq1minDb.toFixed(1) : '--'} / Peak: ${(ch.peakDb ?? -300) > -200 ? ch.peakDb.toFixed(1) : '--'}</div>
        <div class="muted">L10/L50/L90: ${(ch.l10Db ?? -300) > -200 ? ch.l10Db.toFixed(1) : '--'} / ${(ch.l50Db ?? -300) > -200 ? ch.l50Db.toFixed(1) : '--'} / ${(ch.l90Db ?? -300) > -200 ? ch.l90Db.toFixed(1) : '--'}</div>
      </div>`).join('');
  } catch (e) { document.getElementById('status').textContent = 'Disconnected'; }
}
poll(); setInterval(poll, 1000);
</script>
</body>
</html>
)HTML";
}
} // namespace

SplWebViewerServer::SplWebViewerServer()
    : juce::Thread ("EEA SPL WebViewer")
{
}

SplWebViewerServer::~SplWebViewerServer()
{
    stop();
}

int SplWebViewerServer::start (int requestedPort, SnapshotProvider newProvider,
                               juce::String accessToken, juce::String bindAddress)
{
    if (running.load (std::memory_order_acquire))
        return boundPort.load (std::memory_order_acquire);

    if (newProvider == nullptr)
        return 0;

    {
        const std::lock_guard<std::mutex> sl (stateMutex);
        provider = std::move (newProvider);
        expectedToken = accessToken.trim();
    }

    if (! listener.createListener (requestedPort, bindAddress))
        return 0;

    boundPort.store (listener.getBoundPort(), std::memory_order_release);

    {
        const std::lock_guard<std::mutex> lk (runCompletedMutex);
        runCompleted = false;
    }

    running.store (true, std::memory_order_release);

    if (! startThread (juce::Thread::Priority::normal))
    {
        // スレッド起動に失敗したら stop() が run() 完了を待ち続けないよう戻す
        running.store (false, std::memory_order_release);
        listener.close();
        boundPort.store (0, std::memory_order_release);

        {
            const std::lock_guard<std::mutex> lk (runCompletedMutex);
            runCompleted = true;
        }

        return 0;
    }

    return boundPort.load (std::memory_order_acquire);
}

void SplWebViewerServer::stop()
{
    if (! running.exchange (false, std::memory_order_acq_rel))
        return;

    signalThreadShouldExit();
    listener.close();

    // run() の完了を mutex + condition_variable で必ず待つ。JUCE の stopThread は
    // sleep ポーリングで、listener.close() の一時接続で run() が先に抜けると待ちを
    // 行わないため、TSan 上でスレッド終了と次処理の happens-before にならない
    // （CI macos-debug-tsan で次テストのスタック再利用とレース判定された）。
    {
        std::unique_lock<std::mutex> lk (runCompletedMutex);
        runCompletedCv.wait (lk, [this] { return runCompleted; });
    }

    if (isThreadRunning())
        stopThread (-1); // スレッドハンドルを回収（run() は既に終了済みなので即座に戻る）

    boundPort.store (0, std::memory_order_release);
}

void SplWebViewerServer::run()
{
    // run() を抜けるどの経路でも（例外を含む）stop() へ完了を知らせる。
    // stop() はこれを待ってからメンバを破棄する。
    struct CompletionGuard
    {
        SplWebViewerServer& server;

        ~CompletionGuard()
        {
            {
                const std::lock_guard<std::mutex> lk (server.runCompletedMutex);
                server.runCompleted = true;
            }
            server.runCompletedCv.notify_all();
        }
    } completionGuard { *this };

    while (! threadShouldExit() && running.load (std::memory_order_acquire))
    {
        std::unique_ptr<juce::StreamingSocket> client (listener.waitForNextConnection());
        if (client == nullptr)
        {
            if (threadShouldExit() || ! running.load (std::memory_order_acquire))
                break;
            wait (20);
            continue;
        }

        handleClient (*client);
        client->close();
    }
}

void SplWebViewerServer::handleClient (juce::StreamingSocket& client)
{
    std::string raw;
    raw.reserve (2048);
    char chunk[1024];

    for (int iter = 0; iter < 16; ++iter)
    {
        if (client.waitUntilReady (true, 250) != 1)
            break;

        const int got = client.read (chunk, (int) sizeof (chunk), false);
        if (got <= 0)
            break;

        raw.append (chunk, (size_t) got);
        if (raw.find ("\r\n\r\n") != std::string::npos || raw.size() > 16384)
            break;
    }

    if (raw.empty() || raw.size() > 16384)
        return;

    const juce::String reqText (juce::CharPointer_UTF8 (raw.c_str()), raw.size());
    const auto lines = juce::StringArray::fromLines (reqText);
    if (lines.isEmpty())
        return;

    const auto requestParts = juce::StringArray::fromTokens (lines[0], " ", "");
    if (requestParts.size() < 2)
        return;

    const auto method = requestParts[0].toUpperCase();
    const auto fullTarget = requestParts[1];

    if (method != "GET")
    {
        sendHttpResponse (client, 405, "Method Not Allowed", "application/json", "{\"error\":\"read-only\"}");
        return;
    }

    const int qIdx = fullTarget.indexOfChar ('?');
    const juce::String path = qIdx >= 0 ? fullTarget.substring (0, qIdx) : fullTarget;
    const juce::String query = qIdx >= 0 ? fullTarget.substring (qIdx + 1) : juce::String();

    juce::String providedToken;
    for (const auto& param : juce::StringArray::fromTokens (query, "&", ""))
    {
        if (param.startsWith ("token="))
            providedToken = juce::URL::removeEscapeChars (param.substring (6));
    }

    for (int i = 1; i < lines.size(); ++i)
    {
        const auto& hdr = lines[i];
        if (hdr.startsWithIgnoreCase ("X-EEQ-Token:"))
            providedToken = hdr.substring (12).trim();
        else if (hdr.startsWithIgnoreCase ("Authorization:"))
        {
            const auto val = hdr.substring (14).trim();
            if (val.startsWithIgnoreCase ("Bearer "))
                providedToken = val.substring (7).trim();
        }
    }

    SnapshotProvider localProvider;
    juce::String tokenRequired;
    {
        const std::lock_guard<std::mutex> sl (stateMutex);
        localProvider = provider;
        tokenRequired = expectedToken;
    }

    if (tokenRequired.isNotEmpty() && ! constantTimeEquals (providedToken, tokenRequired))
    {
        sendHttpResponse (client, 401, "Unauthorized", "application/json", "{\"error\":\"unauthorized\"}");
        return;
    }

    if (path == "/" || path == "/index.html")
    {
        sendHttpResponse (client, 200, "OK", "text/html; charset=utf-8", buildViewerHtml());
        return;
    }

    if (path == "/api/spl")
    {
        const juce::var payload = localProvider != nullptr ? localProvider() : juce::var (new juce::DynamicObject());
        sendHttpResponse (client, 200, "OK", "application/json; charset=utf-8",
                          juce::JSON::toString (payload, true).toStdString());
        return;
    }

    sendHttpResponse (client, 404, "Not Found", "application/json", "{\"error\":\"not found\"}");
}

} // namespace eeq::automation
