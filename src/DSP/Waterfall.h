#pragma once

#include <cmath>
#include <deque>
#include <vector>

namespace eeq::dsp
{

// 本番モードのウォーターフォール表示用データ（仕様 5.4.1）。
// 横軸=時間、縦軸=周波数（対数）、色=レベル。持続する狭帯域のピーク（ハウリングの
// 始まりなど）が帯として見えるように、一定間隔で 1/N オクターブ帯域のレベルを溜める。
class Waterfall
{
public:
    enum class ColourMap : int
    {
        classic = 0,
        thermal = 1,
        viridis = 2
    };

    void configure (int newBandsPerOctave, double newLengthSeconds, double newMinDb, double newMaxDb)
    {
        // 1/1〜1/24 oct を許容する（本番モードの LiveModeOverlay は RTA と同じ 1/3 oct を
        // 積むため 3 を渡す。従来の jlimit(6, 24, ...) だと黙って 6 に丸められていた）
        newBandsPerOctave = juce::jlimit (1, 24, newBandsPerOctave);
        lengthSeconds = juce::jlimit (10.0, 600.0, newLengthSeconds);
        minDb = newMinDb;
        maxDb = juce::jmax (minDb + 10.0, newMaxDb);

        if (newBandsPerOctave != bandsPerOctave)
        {
            bandsPerOctave = newBandsPerOctave;
            rows.clear();
        }

        updateMaxColumns();
    }

    /** 表示する dB レンジ（色の対応。現在のレベルに合わせて随時更新できる） */
    void setDbRange (double newMinDb, double newMaxDb)
    {
        minDb = newMinDb;
        maxDb = juce::jmax (minDb + 10.0, newMaxDb);
    }

    /** RTAのバンドレベル（dB）を1列ぶん追加する。newColumnSeconds は列間の時間間隔 */
    void push (const std::vector<float>& bandLevelsDb, double newColumnSeconds)
    {
        if (bandLevelsDb.empty())
            return;

        // 保持列数は「保持時間 ÷ 実際の列間隔」で決める。列間隔が変わったら
        // 上限を再計算する（間隔を無視すると保持時間が設定の数倍になる）
        if (newColumnSeconds > 0.0 && std::abs (newColumnSeconds - columnSeconds) > 1.0e-9)
        {
            columnSeconds = newColumnSeconds;
            updateMaxColumns();
        }

        rows.push_back (bandLevelsDb);

        while ((int) rows.size() > maxColumns)
            rows.pop_front();
    }

    /** row=古い順（0=最も古い） */
    const std::vector<float>& row (int index) const { return rows[(size_t) index]; }
    int numRows() const noexcept { return (int) rows.size(); }
    int numBands() const noexcept { return rows.empty() ? 0 : (int) rows.front().size(); }
    int getBandsPerOctave() const noexcept { return bandsPerOctave; }
    double getLengthSeconds() const noexcept { return lengthSeconds; }
    double getMinDb() const noexcept { return minDb; }
    double getMaxDb() const noexcept { return maxDb; }

    [[nodiscard]] static juce::Colour colourFor (float normalized, ColourMap map) noexcept
    {
        const float n = juce::jlimit (0.0f, 1.0f, normalized);
        switch (map)
        {
            case ColourMap::thermal:
            {
                // 黒紫 → 赤 → 橙 → 黄白
                if (n < 0.35f)
                    return juce::Colour::fromFloatRGBA (n / 0.35f * 0.45f, 0.02f, 0.15f + (n / 0.35f) * 0.25f, 1.0f);
                if (n < 0.7f)
                {
                    const float t = (n - 0.35f) / 0.35f;
                    return juce::Colour::fromFloatRGBA (0.45f + 0.55f * t, 0.02f + 0.38f * t, 0.40f * (1.0f - t), 1.0f);
                }
                const float t = (n - 0.7f) / 0.3f;
                return juce::Colour::fromFloatRGBA (1.0f, 0.40f + 0.58f * t, 0.75f * t, 1.0f);
            }
            case ColourMap::viridis:
            {
                // 濃藍 → ティール → 緑 → 明黄
                if (n < 0.5f)
                {
                    const float t = n / 0.5f;
                    return juce::Colour::fromFloatRGBA (0.26f * (1.0f - t) + 0.12f * t,
                                                        0.01f + 0.52f * t,
                                                        0.33f + 0.22f * t, 1.0f);
                }
                const float t = (n - 0.5f) / 0.5f;
                return juce::Colour::fromFloatRGBA (0.12f + 0.86f * t,
                                                    0.53f + 0.38f * t,
                                                    0.55f * (1.0f - t) + 0.14f * t, 1.0f);
            }
            case ColourMap::classic:
            default:
            {
                if (n < 0.5f)
                {
                    const auto t = n / 0.5f;
                    return juce::Colour::fromHSV (0.6f - 0.1f * t, 0.85f, 0.12f + 0.5f * t, 1.0f);
                }
                const auto t = (n - 0.5f) / 0.5f;
                return juce::Colour::fromHSV (0.1f - 0.1f * t, 0.85f - 0.6f * t, 0.62f + 0.38f * t, 1.0f);
            }
        }
    }

    void clear() { rows.clear(); }

private:
    void updateMaxColumns()
    {
        maxColumns = (int) juce::jlimit (60.0, 2000.0, lengthSeconds / columnSeconds);
    }

    std::deque<std::vector<float>> rows;
    int bandsPerOctave = 6;
    int maxColumns = 600;
    double columnSeconds = 0.1;
    double lengthSeconds = 60.0;
    double minDb = -80.0;
    double maxDb = -20.0;
};

} // namespace eeq::dsp
