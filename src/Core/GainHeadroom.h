#pragma once

#include <algorithm>

namespace eeq::gain
{
// 騒音計で確認した基準レベルと同じスペクトル・クレストファクターの場合の推定。
inline double expectedRiseDb (double referenceSpl, double showSpl)
{
    return std::max (0.0, showSpl - referenceSpl);
}

inline double permittedGainIncrease (double peakDb, double rmsDb, double riseDb)
{
    return std::max (0.0, std::min (-6.0 - peakDb - riseDb, -21.0 - rmsDb - riseDb));
}
}
