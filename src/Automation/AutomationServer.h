#pragma once

#include "Core/JuceModules.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>

namespace eeq::automation
{

// アプリを外部（同じ Mac 上のスクリプト・エージェント）から操作するための、
// ローカル（127.0.0.1）だけで待ち受ける JSON 行プロトコルのサーバ。
//
//   1 行 1 リクエスト:  {"cmd":"state"}                        （改行で区切る）
//   1 行 1 応答:        {"ok":true,"result":{...}}
//                       {"ok":false,"error":"..."}
//
// 画面・オーディオデバイスの操作はメッセージスレッドで行う（ハンドラを callAsync で呼ぶ）。
// 認証は任意: 設定に automationToken があれば、各リクエストの "token" と一致することを要求する。
// 現場で使うときはポートを固定（既定 47823）し、トークンはログに 1 度だけ書く。
class AutomationServer : private juce::Thread
{
public:
    /** コマンドを処理して結果を返す。エラーは {"error":"..."} を返す（サーバが ok:false にする） */
    using Handler = std::function<juce::var (const juce::String& command, const juce::var& args)>;

    AutomationServer();
    ~AutomationServer() override;

    /** 待ち受けを始める。port 0 なら OS が空きポートを選ぶ。戻り値は実際のポート（0 = 失敗） */
    int start (int port, Handler handler, juce::String token = {});
    void stop();

    bool isRunning() const noexcept { return running.load (std::memory_order_relaxed); }
    int getPort() const noexcept { return port.load (std::memory_order_relaxed); }

    /** 1 秒あたりの最大リクエスト数を設定する。既定は 60、0 以下なら無制限。 */
    void setRateLimitPerSecond (int maxRequestsPerSec) noexcept;

    /** 読み取り専用トークンを設定する。空文字列なら読み取り専用トークンは無効。 */
    void setReadOnlyToken (juce::String token);

    /** そのコマンドが読み取り専用トークンで実行してよいか（副作用が無いか）を判定する。 */
    static bool isReadOnlyCommand (const juce::String& command, const juce::var& request);

private:
    void run() override;
    void handleClient (juce::StreamingSocket& client);
    juce::String dispatch (const juce::String& line);

    Handler handler;
    juce::StreamingSocket listener;
    juce::String expectedToken;
    juce::String readOnlyToken;
    mutable std::mutex tokenMutex;
    std::atomic<bool> running { false };
    std::atomic<int> port { 0 };

    // レートリミット（スライディングウィンドウ）。直近 1000 ms の受付時刻を保持する。
    std::atomic<int> rateLimitPerSecond { 60 };
    std::mutex rateLimitMutex;
    std::deque<double> requestTimes;

    // dispatch() の callAsync ラムダが寿命をまたいで参照するための共有トークン。
    // stop() / デストラクタで false にし、破棄済みオブジェクトへは絶対に触らない。
    // start() のたびに新しいトークンへ差し替え、前回のラムダが再開後も有効にならないようにする。
    std::shared_ptr<std::atomic<bool>> alive;

    // run() の完了通知。run() を抜けるときのスコープガードが設定し、stop() が
    // メンバを破棄する前に待つ。JUCE の stopThread は sleep ポーリング待ちで、
    // listener.close() の一時接続で run() が先に抜けると待ち自体を行わないため、
    // mutex + condition_variable で run() の完全終了を待って happens-before を
    // 確実にする（CI macos-debug-tsan のデータレース対策）。
    std::mutex runCompletedMutex;
    std::condition_variable runCompletedCv;
    bool runCompleted = true; // スレッド未起動時は「完了」扱い

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutomationServer)
};

} // namespace eeq::automation
