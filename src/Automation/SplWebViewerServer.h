#pragma once

#include "Core/JuceModules.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>

namespace eeq::automation
{

/** LAN 上のブラウザーから現在値・Leq・ピーク・履歴を読み取り専用で閲覧できる HTTP サーバー（既定無効。Issue #76） */
class SplWebViewerServer final : private juce::Thread
{
public:
    using SnapshotProvider = std::function<juce::var()>;

    SplWebViewerServer();
    ~SplWebViewerServer() override;

    /** 明示的に有効化したときだけ待受を開始する。port=0 で OS 空きポート。失敗時は 0 */
    int start (int port, SnapshotProvider provider, juce::String accessToken = {}, juce::String bindAddress = "127.0.0.1");
    void stop();

    [[nodiscard]] bool isRunning() const noexcept { return running.load (std::memory_order_acquire); }
    [[nodiscard]] int getPort() const noexcept { return boundPort.load (std::memory_order_acquire); }

private:
    void run() override;
    void handleClient (juce::StreamingSocket& client);

    SnapshotProvider provider;
    juce::StreamingSocket listener;
    juce::String expectedToken;
    mutable std::mutex stateMutex;
    std::atomic<bool> running { false };
    std::atomic<int> boundPort { 0 };

    // run() の完了通知。run() を抜けるときのスコープガードが設定し、stop() が
    // メンバを破棄する前に待つ。JUCE の stopThread は sleep ポーリング待ちで、
    // listener.close() の一時接続で run() が先に抜けると待ち自体を行わないため、
    // mutex + condition_variable で run() の完全終了を待って happens-before を
    // 確実にする（CI macos-debug-tsan のデータレース対策）。
    std::mutex runCompletedMutex;
    std::condition_variable runCompletedCv;
    bool runCompleted = true; // スレッド未起動時は「完了」扱い

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SplWebViewerServer)
};

} // namespace eeq::automation
