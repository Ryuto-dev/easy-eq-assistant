#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace eeq::core::idw
{

// 逆距離加重（IDW）補間（部屋レポートの平面図ヒートマップ。issue #99）。
// 測った点の値を、距離の power 乗の逆数で重み付けして平均する。測った点の上ではその値そのもの
struct Sample
{
    double x = 0.0, y = 0.0, value = 0.0;
};

/** (qx, qy) の値。有効な（有限の）点が無ければ NaN */
inline double interpolate (const std::vector<Sample>& samples, double qx, double qy, double power = 2.0)
{
    double numerator = 0.0, denominator = 0.0;

    for (const auto& s : samples)
    {
        if (! std::isfinite (s.value))
            continue;

        const auto dx = qx - s.x, dy = qy - s.y;
        const auto d2 = dx * dx + dy * dy;

        if (d2 < 1.0e-12)
            return s.value; // 測った点の上（重みが無限大になる）

        const auto w = 1.0 / std::pow (d2, power * 0.5);
        numerator += w * s.value;
        denominator += w;
    }

    return denominator > 0.0 ? numerator / denominator : std::numeric_limits<double>::quiet_NaN();
}

/** 長方形 [x0,x1]×[y0,y1] を cols×rows に分けたセル中心の値（行優先: index = row * cols + col） */
struct Grid
{
    int cols = 0, rows = 0;
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    std::vector<double> values;
};

inline Grid makeGrid (const std::vector<Sample>& samples, double x0, double y0, double x1, double y1,
                      int cols, int rows, double power = 2.0)
{
    Grid grid;
    grid.cols = std::max (1, cols);
    grid.rows = std::max (1, rows);
    grid.x0 = x0; grid.y0 = y0; grid.x1 = x1; grid.y1 = y1;
    grid.values.resize ((size_t) (grid.cols * grid.rows));

    const auto cw = (x1 - x0) / grid.cols, ch = (y1 - y0) / grid.rows;

    for (int r = 0; r < grid.rows; ++r)
        for (int c = 0; c < grid.cols; ++c)
            grid.values[(size_t) (r * grid.cols + c)] = interpolate (samples, x0 + (c + 0.5) * cw, y0 + (r + 0.5) * ch, power);

    return grid;
}

} // namespace eeq::core::idw
