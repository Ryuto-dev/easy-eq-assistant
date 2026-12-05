#include "RoomReport.h"

#include "Exporters.h"
#include "Idw.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace eeq::core::report
{

namespace
{
constexpr double nan = std::numeric_limits<double>::quiet_NaN();

bool finite (double v) { return std::isfinite (v); }

juce::String escape (const juce::String& s)
{
    return s.replace ("&", "&amp;").replace ("<", "&lt;").replace (">", "&gt;").replace ("\"", "&quot;").replace ("'", "&#39;");
}

juce::String dash() { return juce::String (u8"—"); }

juce::String num (double v, int decimals, bool sign = false)
{
    if (! finite (v))
        return dash();
    return (sign && v > 0.0 ? "+" : "") + juce::String (v, decimals);
}

juce::String bandLabel (double hz)
{
    if (hz <= 0.0)
        return juce::String (u8"全帯域");
    return hz >= 1000.0 ? juce::String (hz / 1000.0, 0) + "k" : juce::String (juce::roundToInt (hz));
}

juce::String colourHex (juce::Colour c) { return "#" + c.toDisplayString (false).toLowerCase(); }

// ポイントの色（周波数特性の重ね描きと凡例。色の見分けやすい 10 色）
juce::String pointColour (int index)
{
    static const char* palette[] = { "#1f77b4", "#d62728", "#2ca02c", "#9467bd", "#ff7f0e",
                                     "#17becf", "#8c564b", "#e377c2", "#7f7f7f", "#bcbd22" };
    return palette[index % 10];
}

const eeq::dsp::ReverbBand* findBand (const ReverbRecord& record, double hz)
{
    for (const auto& band : record.result.bands)
        if ((hz <= 0.0 && band.centreHz <= 0.0) || (hz > 0.0 && std::abs (band.centreHz - hz) < hz * 0.05))
            return &band;
    return nullptr;
}

double positive (double v) { return v > 0.0 ? v : nan; }

juce::String bandTypeName (eeq::dsp::peq::Band::Type type)
{
    using T = eeq::dsp::peq::Band::Type;
    switch (type)
    {
        case T::bell:      return "PEQ";
        case T::lowShelf:  return "LS";
        case T::highShelf: return "HS";
        case T::lowPass:   return "LPF";
        case T::highPass:  return "HPF";
    }
    return "PEQ";
}

juce::String formatTime (juce::Time t) { return t.toMilliseconds() > 0 ? t.formatted ("%Y-%m-%d %H:%M") : dash(); }

juce::String positionText (bool set, double x, double y, double z)
{
    return set ? juce::String (x, 1) + ", " + juce::String (y, 1) + ", " + juce::String (z, 1) : dash();
}

juce::var numberOrNull (double v, int decimals = 2)
{
    if (! finite (v))
        return {};
    const auto scale = std::pow (10.0, decimals);
    return std::round (v * scale) / scale;
}

juce::var positionVar (bool set, double x, double y, double z)
{
    if (! set)
        return {};
    juce::Array<juce::var> p { numberOrNull (x), numberOrNull (y), numberOrNull (z) };
    return p;
}

struct Bounds
{
    double x0 = 0, y0 = 0, x1 = 10, y1 = 10, h = 3;
    bool fromRoom = false;
};

// 平面図・3D 図の範囲: 部屋の大きさがあればそれ、無ければ点とスピーカーを囲む範囲＋1 m
Bounds boundsFor (const ReportData& data)
{
    Bounds b;
    double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9, maxZ = 0.0;
    auto add = [&] (double x, double y, double z)
    {
        minX = std::min (minX, x); maxX = std::max (maxX, x);
        minY = std::min (minY, y); maxY = std::max (maxY, y);
        maxZ = std::max (maxZ, z);
    };
    for (const auto& p : data.points)
        if (p.hasPosition) add (p.x, p.y, p.z);
    for (const auto& s : data.systems)
        if (s.hasPosition) add (s.x, s.y, s.z);

    if (data.roomWidthM > 0.0 && data.roomDepthM > 0.0)
    {
        b.x0 = 0.0; b.y0 = 0.0; b.x1 = data.roomWidthM; b.y1 = data.roomDepthM;
        // 部屋の外に置いた点（ステージ上のスピーカーなど）も入るように広げる
        if (maxX >= minX)
        {
            b.x0 = std::min (b.x0, minX); b.x1 = std::max (b.x1, maxX);
            b.y0 = std::min (b.y0, minY); b.y1 = std::max (b.y1, maxY);
        }
        b.fromRoom = true;
    }
    else if (maxX >= minX)
    {
        b.x0 = minX - 1.0; b.x1 = maxX + 1.0; b.y0 = minY - 1.0; b.y1 = maxY + 1.0;
    }

    b.h = data.roomHeightM > 0.0 ? std::max (data.roomHeightM, maxZ) : std::max (3.0, maxZ + 1.0);
    return b;
}

juce::var dataJson (const ReportData& data)
{
    auto* root = new juce::DynamicObject();
    juce::var rootVar (root);

    const auto b = boundsFor (data);
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("x0", numberOrNull (b.x0)); o->setProperty ("y0", numberOrNull (b.y0));
        o->setProperty ("x1", numberOrNull (b.x1)); o->setProperty ("y1", numberOrNull (b.y1));
        o->setProperty ("h", numberOrNull (b.h));
        o->setProperty ("fromRoom", b.fromRoom);
        root->setProperty ("bounds", juce::var (o));
    }

    {
        juce::Array<juce::var> bands;
        for (const auto hz : octaveBandsHz)
            bands.add (hz);
        root->setProperty ("bands", bands);
    }

    {
        juce::Array<juce::var> list;
        for (const auto& m : metrics())
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("key", m.key);
            o->setProperty ("label", m.label);
            o->setProperty ("unit", m.unit);
            o->setProperty ("diverging", m.diverging);
            list.add (juce::var (o));
        }
        root->setProperty ("metrics", list);
    }

    {
        juce::Array<juce::var> list;
        for (const auto& s : data.systems)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", s.name);
            o->setProperty ("colour", colourHex (s.colour));
            o->setProperty ("pos", positionVar (s.hasPosition, s.x, s.y, s.z));
            list.add (juce::var (o));
        }
        root->setProperty ("systems", list);
    }

    {
        juce::Array<juce::var> list;
        int index = 0;
        for (const auto& p : data.points)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", p.name);
            o->setProperty ("colour", pointColour (index++));
            o->setProperty ("pos", positionVar (p.hasPosition, p.x, p.y, p.z));

            auto* mo = new juce::DynamicObject();
            for (const auto& m : metrics())
                mo->setProperty (m.key, numberOrNull (metricValue (p, m)));
            o->setProperty ("metrics", juce::var (mo));

            juce::Array<juce::var> curve;
            for (const auto& [hz, db] : p.curve)
                curve.add (juce::Array<juce::var> { numberOrNull (hz, 1), numberOrNull (db, 2) });
            o->setProperty ("curve", curve);

            auto* rt = new juce::DynamicObject();
            for (const auto* which : { "edt", "t20", "t30" })
            {
                juce::Array<juce::var> values;
                for (const auto hz : octaveBandsHz)
                {
                    const auto* band = p.reverb ? findBand (*p.reverb, hz) : nullptr;
                    const auto v = band == nullptr ? nan
                                 : positive (juce::String (which) == "edt" ? band->edt : juce::String (which) == "t20" ? band->t20 : band->t30);
                    values.add (numberOrNull (v));
                }
                rt->setProperty (which, values);
            }
            o->setProperty ("rt", juce::var (rt));
            list.add (juce::var (o));
        }
        root->setProperty ("points", list);
    }

    // 平面図のヒートマップ（IDW）。指標ごとに、座標のある点の値から補間しておく
    {
        auto* heat = new juce::DynamicObject();
        const auto w = b.x1 - b.x0, d = b.y1 - b.y0;
        const int cols = 48;
        const int rows = juce::jlimit (8, 72, juce::roundToInt (cols * d / std::max (0.1, w)));

        for (const auto& m : metrics())
        {
            std::vector<idw::Sample> samples;
            for (const auto& p : data.points)
                if (p.hasPosition)
                    if (const auto v = metricValue (p, m); finite (v))
                        samples.push_back ({ p.x, p.y, v });

            if (samples.empty())
                continue;

            const auto grid = idw::makeGrid (samples, b.x0, b.y0, b.x1, b.y1, cols, rows);
            auto* g = new juce::DynamicObject();
            g->setProperty ("cols", grid.cols);
            g->setProperty ("rows", grid.rows);
            juce::Array<juce::var> values;
            for (const auto v : grid.values)
                values.add (numberOrNull (v, 3));
            g->setProperty ("values", values);
            heat->setProperty (m.key, juce::var (g));
        }
        root->setProperty ("heat", juce::var (heat));
    }

    {
        auto* t = new juce::DynamicObject();
        t->setProperty ("noData", juce::String (u8"データなし"));
        t->setProperty ("axisX", juce::String (u8"x 左右"));
        t->setProperty ("axisY", juce::String (u8"y 前後"));
        t->setProperty ("axisZ", juce::String (u8"z 高さ"));
        t->setProperty ("stage", juce::String (u8"ステージ"));
        t->setProperty ("stageSide", juce::String (u8"ステージ側（y = 0）"));
        t->setProperty ("estimated", juce::String (u8"部屋の大きさが未入力のため、点の範囲から描いています"));
        t->setProperty ("seconds", juce::String (u8"秒"));
        t->setProperty ("noCurves", juce::String (u8"周波数特性のあるポイントがありません"));
        t->setProperty ("noRt", juce::String (u8"残響の記録のあるポイントがありません"));
        t->setProperty ("noPosition", juce::String (u8"座標の入ったポイントがありません（会場ページで x, y, z を入れてください）"));
        root->setProperty ("text", juce::var (t));
    }

    return rootVar;
}

const char* css = R"CSS(
:root { --ink:#1a1d21; --dim:#5d6670; --line:#d5dae0; --panel:#f5f7f9; --accent:#0f7c8c; }
* { box-sizing: border-box; }
body { margin: 0; background: #ffffff; color: var(--ink); font: 14px/1.5 -apple-system, "Hiragino Sans", "Hiragino Kaku Gothic ProN", "Yu Gothic", "Segoe UI", sans-serif; }
main { max-width: 900px; margin: 0 auto; padding: 24px 16px 48px; }
h1 { font-size: 24px; margin: 0 0 4px; }
h2 { font-size: 18px; margin: 28px 0 8px; padding-bottom: 4px; border-bottom: 2px solid var(--accent); }
h3 { font-size: 15px; margin: 16px 0 6px; }
p.note, .note { color: var(--dim); font-size: 12px; }
table { border-collapse: collapse; width: 100%; margin: 6px 0 10px; font-size: 12.5px; }
th, td { border: 1px solid var(--line); padding: 3px 6px; text-align: left; vertical-align: top; }
th { background: var(--panel); font-weight: 600; }
td.n, th.n { text-align: right; font-variant-numeric: tabular-nums; white-space: nowrap; }
table.meta td:first-child { width: 160px; color: var(--dim); }
.controls { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; margin: 6px 0; }
.controls button, .controls select { font: inherit; padding: 3px 8px; }
.viewbox { border: 1px solid var(--line); border-radius: 8px; background: #fbfcfd; width: 100%; height: auto; display: block; }
#view3d { cursor: grab; touch-action: none; }
#view3d:active { cursor: grabbing; }
.legend-row { display: flex; flex-wrap: wrap; gap: 4px 14px; font-size: 12px; margin: 4px 0; }
.swatch { display: inline-block; width: 12px; height: 12px; border-radius: 2px; margin-right: 4px; vertical-align: -1px; }
.pdf-hint { background: #eef7f8; border: 1px solid #b9dfe4; border-radius: 6px; padding: 6px 10px; font-size: 12.5px; }
.summary-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; align-items: start; }
.summary-grid section { margin: 0; }
.summary-grid h2 { font-size: 15px; margin: 0 0 4px; }
.summary .meta td { padding: 2px 6px; }
.summary table { font-size: 11px; }
.summary h1 { font-size: 20px; }
section { break-inside: avoid-page; }
.pt { white-space: nowrap; }
@page { size: A4; margin: 12mm; }
@media print {
  body { font-size: 10.5pt; -webkit-print-color-adjust: exact; print-color-adjust: exact; }
  main { max-width: none; padding: 0; }
  .no-print { display: none !important; }
  h2 { break-after: avoid-page; }
  table, svg, .figure { break-inside: avoid-page; }
  .page-break { break-before: page; }
  .viewbox { border-color: #ccc; }
  .summary-grid { grid-template-columns: 1fr 1fr; }
}
)CSS";

// MSVC (VS 2022) は単一文字列リテラルが 16,380 バイトを超えると C2026 になるため分割する
const char* const scriptParts[] = {
    R"JS(
(function () {
  'use strict';
  var D = JSON.parse(document.getElementById('eeq-data').textContent);
  var T = D.text, B = D.bounds, NS = 'http://www.w3.org/2000/svg';

  function el(tag, attrs, parent) {
    var e = document.createElementNS(NS, tag);
    for (var k in attrs) e.setAttribute(k, attrs[k]);
    if (parent) parent.appendChild(e);
    return e;
  }
  function text(parent, x, y, s, attrs) {
    var a = attrs || {}; a.x = x; a.y = y;
    var t = el('text', a, parent); t.textContent = s; return t;
  }
  function clear(svg) { while (svg.firstChild) svg.removeChild(svg.firstChild); }
  function fin(v) { return typeof v === 'number' && isFinite(v); }
  function fmt(v, m) {
    if (!fin(v)) return '—';
    var dp = (m && (m.unit === 's' || m.key === 'sti' || m.key === 'coh')) ? 2 : 1;
    var s = v.toFixed(dp);
    return (m && m.diverging && v > 0) ? '+' + s : s;
  }
  function niceStep(span, target) {
    var raw = span / target, p = Math.pow(10, Math.floor(Math.log(raw) / Math.LN10));
    var steps = [1, 2, 5, 10];
    for (var i = 0; i < steps.length; i++) if (raw <= steps[i] * p) return steps[i] * p;
    return 10 * p;
  }

  // ---- 色 ----
  var SEQ = [[68, 1, 84], [59, 82, 139], [33, 145, 140], [94, 201, 98], [253, 231, 37]];
  var DIV = [[33, 102, 172], [146, 197, 222], [247, 247, 247], [244, 165, 130], [178, 24, 43]];
  function hex(c) {
    return '#' + c.map(function (v) {
      var h = Math.round(Math.max(0, Math.min(255, v))).toString(16);
      return h.length < 2 ? '0' + h : h;
    }).join('');
  }
  function ramp(stops, t) {
    t = Math.max(0, Math.min(1, t));
    var x = t * (stops.length - 1), i = Math.min(stops.length - 2, Math.floor(x)), f = x - i;
    return hex([0, 1, 2].map(function (k) { return stops[i][k] + (stops[i + 1][k] - stops[i][k]) * f; }));
  }
  function valuesOf(m) {
    return D.points.map(function (p) { return p.metrics[m.key]; }).filter(fin);
  }
  function scaleFor(m) {
    var vs = valuesOf(m);
    if (m.diverging) {
      var a = 3; vs.forEach(function (v) { a = Math.max(a, Math.abs(v)); });
      a = Math.ceil(a); return { min: -a, max: a, stops: DIV };
    }
    if (!vs.length) return { min: 0, max: 1, stops: SEQ };
    var lo = Math.min.apply(null, vs), hi = Math.max.apply(null, vs);
    if (hi - lo < 1e-6) { var pad = m.unit === 's' ? 0.05 : 0.5; lo -= pad; hi += pad; }
    return { min: lo, max: hi, stops: SEQ };
  }
  function colourOf(sc, v) { return fin(v) ? ramp(sc.stops, (v - sc.min) / (sc.max - sc.min)) : '#c4c8cc'; }

  // ---- 指標の選択（3D と平面図で共通）----
  var metricSel = document.getElementById('metric');
  var firstWithData = -1;
  D.metrics.forEach(function (m, i) {
    var o = document.createElement('option');
    o.value = String(i);
    var n = valuesOf(m).length;
    o.textContent = m.label + (m.unit ? ' [' + m.unit + ']' : '') + (n ? '' : ' (' + T.noData + ')');
    metricSel.appendChild(o);
    if (n && firstWithData < 0) firstWithData = i;
  });
  metricSel.value = String(Math.max(0, firstWithData));
  function currentMetric() { return D.metrics[parseInt(metricSel.value, 10) || 0]; }

  function renderLegend(svgId, m, sc) {
    var svg = document.getElementById(svgId); if (!svg) return; clear(svg);
    var id = 'grad-' + svgId;
    var defs = el('defs', {}, svg), g = el('linearGradient', { id: id, x1: '0', x2: '1', y1: '0', y2: '0' }, defs);
    for (var i = 0; i <= 10; i++) el('stop', { offset: (i * 10) + '%', 'stop-color': ramp(sc.stops, i / 10) }, g);
    el('rect', { x: 120, y: 6, width: 480, height: 12, fill: 'url(#' + id + ')', stroke: '#999', 'stroke-width': 0.5 }, svg);
    text(svg, 112, 17, fmt(sc.min, m), { 'text-anchor': 'end', 'font-size': 12 });
    text(svg, 608, 17, fmt(sc.max, m), { 'font-size': 12 });
    if (m.diverging) text(svg, 360, 32, '0', { 'text-anchor': 'middle', 'font-size': 11, fill: '#555' });
    text(svg, 0, 17, m.unit || '', { 'font-size': 12, fill: '#555' });
    el('rect', { x: 640, y: 6, width: 12, height: 12, fill: '#c4c8cc' }, svg);
    text(svg, 658, 17, T.noData, { 'font-size': 12, fill: '#555' });
  }

  // ---- 3D 図 ----
  var svg3 = document.getElementById('view3d');
  var W3 = 820, H3 = 520;
  var view = { yaw: Math.PI + 0.55, pitch: 0.55, zoom: 1 };
  var cx = (B.x0 + B.x1) / 2, cy = (B.y0 + B.y1) / 2, cz = B.h / 2;
  var diag = Math.sqrt(Math.pow(B.x1 - B.x0, 2) + Math.pow(B.y1 - B.y0, 2) + B.h * B.h) || 1;

  function project(p) {
    var x = p[0] - cx, y = p[1] - cy, z = p[2] - cz;
    var cyw = Math.cos(view.yaw), syw = Math.sin(view.yaw);
    var x1 = x * cyw - y * syw, y1 = x * syw + y * cyw;
    var cp = Math.cos(view.pitch), sp = Math.sin(view.pitch);
    var depth = y1 * cp - z * sp, up = z * cp + y1 * sp;
    var cam = diag * 1.9, s = cam / (cam + depth);
    var k = 0.82 * Math.min(W3, H3) / diag * view.zoom;
    // x は客席からステージを見て右が + なので、画面では左右を反転して描く
    return { x: W3 / 2 - x1 * s * k, y: H3 / 2 - up * s * k, s: s, d: depth };
  }
  function line3(parent, a, b, attrs) {
    var p = project(a), q = project(b);
    attrs.x1 = p.x.toFixed(1); attrs.y1 = p.y.toFixed(1); attrs.x2 = q.x.toFixed(1); attrs.y2 = q.y.toFixed(1);
    return el('line', attrs, parent);
  }

  function render3d() {
    if (!svg3) return;
    clear(svg3);
    var m = currentMetric(), sc = scaleFor(m);
    el('rect', { x: 0, y: 0, width: W3, height: H3, fill: '#fbfcfd' }, svg3);

    // 床のグリッド
    var step = niceStep(Math.max(B.x1 - B.x0, B.y1 - B.y0), 10);
    var grid = el('g', { stroke: '#e3e7eb', 'stroke-width': 1 }, svg3);
    for (var gx = Math.ceil(B.x0 / step) * step; gx <= B.x1 + 1e-9; gx += step) line3(grid, [gx, B.y0, 0], [gx, B.y1, 0], {});
    for (var gy = Math.ceil(B.y0 / step) * step; gy <= B.y1 + 1e-9; gy += step) line3(grid, [B.x0, gy, 0], [B.x1, gy, 0], {});

    // ステージ側の壁（y = 0）
    if (B.y0 <= 0 && B.y1 >= 0) {
      var c = [[B.x0, 0, 0], [B.x1, 0, 0], [B.x1, 0, B.h], [B.x0, 0, B.h]].map(project);
      el('polygon', { points: c.map(function (p) { return p.x.toFixed(1) + ',' + p.y.toFixed(1); }).join(' '), fill: 'rgba(15,124,140,0.07)', stroke: 'none' }, svg3);
      var sp = project([cx, 0, B.h * 0.5]);
      text(svg3, sp.x, sp.y, T.stage, { 'text-anchor': 'middle', 'font-size': 13, fill: '#0f7c8c' });
    }

    // 部屋の枠
    var X = [B.x0, B.x1], Y = [B.y0, B.y1], Z = [0, B.h];
    var frame = el('g', { stroke: '#7b8794', 'stroke-width': 1.3, 'stroke-dasharray': B.fromRoom ? 'none' : '5 4' }, svg3);
    for (var i = 0; i < 2; i++) for (var j = 0; j < 2; j++) {
      line3(frame, [X[0], Y[i], Z[j]], [X[1], Y[i], Z[j]], {});
      line3(frame, [X[i], Y[0], Z[j]], [X[i], Y[1], Z[j]], {});
      line3(frame, [X[i], Y[j], Z[0]], [X[i], Y[j], Z[1]], {});
    }

    // 軸（原点から）
    var axLen = Math.max(1, step * 2);
    var axes = [[[axLen, 0, 0], T.axisX, '#c0392b'], [[0, axLen, 0], T.axisY, '#27864a'], [[0, 0, axLen], T.axisZ, '#2c5aa0']];
    axes.forEach(function (a) {
      line3(svg3, [0, 0, 0], a[0], { stroke: a[2], 'stroke-width': 2 });
      var e = project(a[0]);
      text(svg3, e.x + 4, e.y - 4, a[1], { 'font-size': 12, fill: a[2] });
    });

    // スピーカーとマイクポイント（奥から描く）
    var items = [];
    D.systems.forEach(function (s) { if (s.pos) items.push({ kind: 'spk', s: s, p: project(s.pos), pos: s.pos }); });
    D.points.forEach(function (pt) { if (pt.pos) items.push({ kind: 'pt', s: pt, p: project(pt.pos), pos: pt.pos }); });
    items.sort(function (a, b) { return b.p.d - a.p.d; });
    items.forEach(function (it) {
      var p = it.p, foot = project([it.pos[0], it.pos[1], 0]);
      el('line', { x1: p.x, y1: p.y, x2: foot.x, y2: foot.y, stroke: '#9aa5b1', 'stroke-width': 1, 'stroke-dasharray': '2 3' }, svg3);
      el('ellipse', { cx: foot.x, cy: foot.y, rx: 5 * foot.s, ry: 2.2 * foot.s, fill: 'rgba(0,0,0,0.15)' }, svg3);
      var g = el('g', {}, svg3), tip = el('title', {}, g);
      if (it.kind === 'spk') {
        var r = 8 * p.s;
        el('rect', { x: p.x - r, y: p.y - r, width: 2 * r, height: 2 * r, rx: 2, fill: it.s.colour, stroke: '#222', 'stroke-width': 1 }, g);
        text(g, p.x + r + 3, p.y + 4, it.s.name, { 'font-size': 12, fill: '#333' });
        tip.textContent = it.s.name;
      } else {
        var v = it.s.metrics[m.key], rr = 10 * p.s;
        el('circle', { cx: p.x, cy: p.y, r: rr, fill: colourOf(sc, v), stroke: '#1a1d21', 'stroke-width': 1.2 }, g);
        text(g, p.x + rr + 3, p.y - 2, it.s.name, { 'font-size': 12.5, 'font-weight': 600, fill: '#1a1d21' });
        text(g, p.x + rr + 3, p.y + 12, fmt(v, m), { 'font-size': 11.5, fill: '#444' });
        tip.textContent = it.s.name + ': ' + fmt(v, m) + ' ' + (m.unit || '');
      }
    });

    if (!items.some(function (it) { return it.kind === 'pt'; }))
      text(svg3, W3 / 2, 24, T.noPosition, { 'text-anchor': 'middle', 'font-size': 13, fill: '#a33' });
    else if (!B.fromRoom)
      text(svg3, 10, H3 - 10, T.estimated, { 'font-size': 11, fill: '#777' });
  }

  if (svg3) {
    var drag = null;
    svg3.addEventListener('pointerdown', function (e) { drag = { x: e.clientX, y: e.clientY }; svg3.setPointerCapture(e.pointerId); });
    svg3.addEventListener('pointermove', function (e) {
      if (!drag) return;
      view.yaw -= (e.clientX - drag.x) * 0.01;
      view.pitch = Math.max(-0.15, Math.min(1.5, view.pitch + (e.clientY - drag.y) * 0.01));
      drag = { x: e.clientX, y: e.clientY };
      render3d();
    });
    svg3.addEventListener('pointerup', function () { drag = null; });
    svg3.addEventListener('pointercancel', function () { drag = null; });
    svg3.addEventListener('wheel', function (e) {
      e.preventDefault();
      view.zoom = Math.max(0.4, Math.min(5, view.zoom * Math.exp(-e.deltaY * 0.0015)));
      render3d();
    }, { passive: false });
  }
  function setView(yaw, pitch) { view.yaw = yaw; view.pitch = pitch; view.zoom = 1; render3d(); }
  var vb = document.getElementById('view-reset'); if (vb) vb.onclick = function () { setView(Math.PI + 0.55, 0.55); };
  vb = document.getElementById('view-top'); if (vb) vb.onclick = function () { setView(Math.PI, 1.5); };
  vb = document.getElementById('view-front'); if (vb) vb.onclick = function () { setView(Math.PI, 0.05); };
  vb = document.getElementById('view-side'); if (vb) vb.onclick = function () { setView(Math.PI * 1.5, 0.15); };
)JS",
    R"JS(
  // ---- 平面図（上から。ステージ側が上）----
  function renderPlan() {
    var svg = document.getElementById('plan'); if (!svg) return; clear(svg);
    var m = currentMetric(), sc = scaleFor(m);
    var Wp = 820, pad = 44, pw = Math.max(0.1, B.x1 - B.x0), pd = Math.max(0.1, B.y1 - B.y0);
    var k = Math.min((Wp - 2 * pad) / pw, 560 / pd), Hp = pd * k + 2 * pad, ox = (Wp - pw * k) / 2;
    svg.setAttribute('viewBox', '0 0 ' + Wp + ' ' + Hp.toFixed(0));
    function P(x, y) { return [ox + (x - B.x0) * k, pad + (y - B.y0) * k]; }

    var heat = D.heat[m.key];
    if (heat) {
      var cw = pw / heat.cols, ch = pd / heat.rows, g = el('g', {}, svg);
      for (var r = 0; r < heat.rows; r++) for (var c = 0; c < heat.cols; c++) {
        var v = heat.values[r * heat.cols + c]; if (!fin(v)) continue;
        var q = P(B.x0 + c * cw, B.y0 + r * ch);
        el('rect', { x: q[0].toFixed(1), y: q[1].toFixed(1), width: (cw * k + 0.6).toFixed(1), height: (ch * k + 0.6).toFixed(1), fill: colourOf(sc, v), opacity: 0.85 }, g);
      }
    }
    var step = niceStep(Math.max(pw, pd), 10), grid = el('g', { stroke: 'rgba(0,0,0,0.12)', 'stroke-width': 1 }, svg);
    for (var gx = Math.ceil(B.x0 / step) * step; gx <= B.x1 + 1e-9; gx += step) {
      var a = P(gx, B.y0), b = P(gx, B.y1);
      el('line', { x1: a[0], y1: a[1], x2: b[0], y2: b[1] }, grid);
      text(svg, a[0], pad - 6, gx.toFixed(step < 1 ? 1 : 0), { 'text-anchor': 'middle', 'font-size': 10, fill: '#666' });
    }
    for (var gy = Math.ceil(B.y0 / step) * step; gy <= B.y1 + 1e-9; gy += step) {
      var a2 = P(B.x0, gy), b2 = P(B.x1, gy);
      el('line', { x1: a2[0], y1: a2[1], x2: b2[0], y2: b2[1] }, grid);
      text(svg, a2[0] - 4, a2[1] + 3, gy.toFixed(step < 1 ? 1 : 0), { 'text-anchor': 'end', 'font-size': 10, fill: '#666' });
    }
    var tl = P(B.x0, B.y0);
    el('rect', { x: tl[0], y: tl[1], width: pw * k, height: pd * k, fill: 'none', stroke: '#55606b', 'stroke-width': 1.5, 'stroke-dasharray': B.fromRoom ? 'none' : '5 4' }, svg);
    if (B.y0 <= 0 && B.y1 >= 0) {
      var s0 = P(B.x0, 0), s1 = P(B.x1, 0);
      el('line', { x1: s0[0], y1: s0[1], x2: s1[0], y2: s1[1], stroke: '#0f7c8c', 'stroke-width': 4 }, svg);
      text(svg, (s0[0] + s1[0]) / 2, s0[1] - 18, T.stageSide, { 'text-anchor': 'middle', 'font-size': 12, fill: '#0f7c8c' });
    }
    text(svg, Wp - pad, Hp - 10, T.axisX + ' →   ' + T.axisY + ' ↓  (m)', { 'text-anchor': 'end', 'font-size': 11, fill: '#555' });

    D.systems.forEach(function (s) {
      if (!s.pos) return; var q = P(s.pos[0], s.pos[1]);
      el('rect', { x: q[0] - 7, y: q[1] - 7, width: 14, height: 14, rx: 2, fill: s.colour, stroke: '#222' }, svg);
      text(svg, q[0] + 10, q[1] + 4, s.name, { 'font-size': 11.5, fill: '#222' });
    });
    var any = false;
    D.points.forEach(function (p) {
      if (!p.pos) return; any = true;
      var q = P(p.pos[0], p.pos[1]), v = p.metrics[m.key];
      el('circle', { cx: q[0], cy: q[1], r: 8, fill: colourOf(sc, v), stroke: '#111', 'stroke-width': 1.5 }, svg);
      var label = text(svg, q[0] + 11, q[1] - 1, p.name, { 'font-size': 12, 'font-weight': 600, fill: '#111', 'paint-order': 'stroke', stroke: '#fff', 'stroke-width': 3 });
      text(svg, q[0] + 11, q[1] + 12, fmt(v, m), { 'font-size': 11, fill: '#222', 'paint-order': 'stroke', stroke: '#fff', 'stroke-width': 3 });
    });
    if (!any) text(svg, Wp / 2, Hp / 2, T.noPosition, { 'text-anchor': 'middle', 'font-size': 13, fill: '#a33' });
  }

  // ---- 周波数特性の重ね描き ----
  function logX(f, l, w) { return l + (Math.log(f / 20) / Math.log(1000)) * w; }
  function renderFreq() {
    var svg = document.getElementById('freq'); if (!svg) return; clear(svg);
    var norm = document.getElementById('norm1k'), doNorm = norm && norm.checked;
    var L = 48, R = 16, Tp = 12, Bt = 36, W = 820, H = 380, pw = W - L - R, ph = H - Tp - Bt;
    var curves = [], lo = 1e9, hi = -1e9;
    D.points.forEach(function (p) {
      if (!p.curve || !p.curve.length) return;
      var off = 0;
      if (doNorm) {
        var best = null;
        p.curve.forEach(function (c) { if (!best || Math.abs(Math.log(c[0] / 1000)) < Math.abs(Math.log(best[0] / 1000))) best = c; });
        off = best ? -best[1] : 0;
      }
      var pts = p.curve.filter(function (c) { return fin(c[1]); }).map(function (c) { return [c[0], c[1] + off]; });
      pts.forEach(function (c) { lo = Math.min(lo, c[1]); hi = Math.max(hi, c[1]); });
      curves.push({ p: p, pts: pts });
    });
    var legend = document.getElementById('freq-legend'); if (legend) legend.innerHTML = '';
    if (!curves.length) { text(svg, W / 2, H / 2, T.noCurves, { 'text-anchor': 'middle', 'font-size': 13, fill: '#777' }); return; }
    lo = Math.floor(lo / 6) * 6; hi = Math.ceil(hi / 6) * 6; if (hi - lo < 24) { var mid = (hi + lo) / 2; lo = Math.floor((mid - 12) / 6) * 6; hi = lo + 24; }
    function Y(db) { return Tp + (hi - db) / (hi - lo) * ph; }
    var g = el('g', { 'font-size': 10.5, fill: '#666' }, svg);
    [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000].forEach(function (f) {
      var x = logX(f, L, pw);
      el('line', { x1: x, y1: Tp, x2: x, y2: Tp + ph, stroke: '#e3e7eb' }, svg);
      text(g, x, H - Bt + 16, f >= 1000 ? (f / 1000) + 'k' : String(f), { 'text-anchor': 'middle' });
    });
    var dbStep = (hi - lo) > 48 ? 12 : 6;
    for (var db = lo; db <= hi; db += dbStep) {
      el('line', { x1: L, y1: Y(db), x2: L + pw, y2: Y(db), stroke: '#e3e7eb' }, svg);
      text(g, L - 6, Y(db) + 3, String(db), { 'text-anchor': 'end' });
    }
    text(g, L + pw, H - 4, 'Hz', { 'text-anchor': 'end' });
    text(g, 4, Tp + 8, 'dB', {});
    el('rect', { x: L, y: Tp, width: pw, height: ph, fill: 'none', stroke: '#b8c0c8' }, svg);
    curves.forEach(function (c) {
      var d = c.pts.map(function (q, i) { return (i ? 'L' : 'M') + logX(q[0], L, pw).toFixed(1) + ' ' + Y(q[1]).toFixed(1); }).join('');
      el('path', { d: d, fill: 'none', stroke: c.p.colour, 'stroke-width': 1.6 }, svg);
      if (legend) {
        var span = document.createElement('span');
        span.innerHTML = '<i class="swatch" style="background:' + c.p.colour + '"></i>';
        span.appendChild(document.createTextNode(c.p.name));
        legend.appendChild(span);
      }
    });
  }

  // ---- 残響時間（帯域ごと、ポイントごと）----
  function renderRt() {
    var svg = document.getElementById('rtchart'); if (!svg) return; clear(svg);
    var sel = document.getElementById('rt-metric'), key = sel ? sel.value : 't30';
    var L = 48, R = 16, Tp = 12, Bt = 36, W = 820, H = 320, pw = W - L - R, ph = H - Tp - Bt, n = D.bands.length;
    var series = [], hi = 0.2;
    D.points.forEach(function (p) {
      var vs = (p.rt && p.rt[key]) || [];
      if (!vs.some(fin)) return;
      vs.forEach(function (v) { if (fin(v)) hi = Math.max(hi, v); });
      series.push({ p: p, vs: vs });
    });
    var legend = document.getElementById('rt-legend'); if (legend) legend.innerHTML = '';
    if (!series.length) { text(svg, W / 2, H / 2, T.noRt, { 'text-anchor': 'middle', 'font-size': 13, fill: '#777' }); return; }
    var step = niceStep(hi, 5); hi = Math.ceil(hi / step - 1e-9) * step;
    function X(i) { return L + (i + 0.5) / n * pw; }
    function Y(v) { return Tp + (1 - v / hi) * ph; }
    var g = el('g', { 'font-size': 10.5, fill: '#666' }, svg);
    for (var v = 0; v <= hi + 1e-9; v += step) {
      el('line', { x1: L, y1: Y(v), x2: L + pw, y2: Y(v), stroke: '#e3e7eb' }, svg);
      text(g, L - 6, Y(v) + 3, v.toFixed(step < 0.1 ? 2 : 1), { 'text-anchor': 'end' });
    }
    D.bands.forEach(function (b, i) { text(g, X(i), H - Bt + 16, b >= 1000 ? (b / 1000) + 'k' : String(b), { 'text-anchor': 'middle' }); });
    text(g, L + pw, H - 4, 'Hz', { 'text-anchor': 'end' });
    text(g, 4, Tp + 8, T.seconds, {});
    el('rect', { x: L, y: Tp, width: pw, height: ph, fill: 'none', stroke: '#b8c0c8' }, svg);
    series.forEach(function (s) {
      var d = '', pen = false;
      s.vs.forEach(function (v, i) {
        if (!fin(v)) { pen = false; return; }
        d += (pen ? 'L' : 'M') + X(i).toFixed(1) + ' ' + Y(v).toFixed(1); pen = true;
        el('circle', { cx: X(i), cy: Y(v), r: 3, fill: s.p.colour }, svg);
      });
      el('path', { d: d, fill: 'none', stroke: s.p.colour, 'stroke-width': 1.8 }, svg);
      if (legend) {
        var span = document.createElement('span');
        span.innerHTML = '<i class="swatch" style="background:' + s.p.colour + '"></i>';
        span.appendChild(document.createTextNode(s.p.name));
        legend.appendChild(span);
      }
    });
  }

  function renderMetricViews() {
    var m = currentMetric(), sc = scaleFor(m);
    render3d(); renderPlan(); renderLegend('legend3d', m, sc); renderLegend('legendplan', m, sc);
  }
  metricSel.addEventListener('change', renderMetricViews);
  var nb = document.getElementById('norm1k'); if (nb) nb.addEventListener('change', renderFreq);
  var rs = document.getElementById('rt-metric'); if (rs) rs.addEventListener('change', renderRt);
  renderMetricViews(); renderFreq(); renderRt();
})();
)JS"
};

} // namespace

//==============================================================================

const std::vector<MetricDef>& metrics()
{
    static const std::vector<MetricDef> list {
        { "dev125",  juce::String (u8"125 Hz の偏差（空間平均との差）"), "dB", true },
        { "dev500",  juce::String (u8"500 Hz の偏差（空間平均との差）"), "dB", true },
        { "dev1k",   juce::String (u8"1 kHz の偏差（空間平均との差）"), "dB", true },
        { "dev4k",   juce::String (u8"4 kHz の偏差（空間平均との差）"), "dB", true },
        { "t30_500", juce::String (u8"T30 500 Hz"), "s", false },
        { "t30_1k",  juce::String (u8"T30 1 kHz"), "s", false },
        { "t20_500", juce::String (u8"T20 500 Hz"), "s", false },
        { "t20_1k",  juce::String (u8"T20 1 kHz"), "s", false },
        { "edt_500", juce::String (u8"EDT 500 Hz"), "s", false },
        { "edt_1k",  juce::String (u8"EDT 1 kHz"), "s", false },
        { "c80_1k",  juce::String (u8"C80 1 kHz（音楽の明瞭度）"), "dB", false },
        { "c50_1k",  juce::String (u8"C50 1 kHz（話声の明瞭度）"), "dB", false },
        { "sti",     juce::String (u8"STI（簡易法）"), "", false },
        { "coh",     juce::String (u8"コヒーレンス平均（100 Hz–10 kHz）"), "", false },
    };
    return list;
}

double metricValue (const PointData& point, const MetricDef& metric)
{
    const juce::String key (metric.key);

    auto deviation = [&] (double hz)
    {
        for (int i = 0; i < numOctaveBands; ++i)
            if (octaveBandsHz[i] == hz && (size_t) i < point.bandDeviationDb.size())
                return point.bandDeviationDb[(size_t) i];
        return nan;
    };
    auto reverbValue = [&] (double hz, auto getter)
    {
        if (! point.reverb)
            return nan;
        const auto* band = findBand (*point.reverb, hz);
        return band == nullptr ? nan : getter (*band);
    };

    if (key == "dev125") return deviation (125.0);
    if (key == "dev500") return deviation (500.0);
    if (key == "dev1k")  return deviation (1000.0);
    if (key == "dev4k")  return deviation (4000.0);
    if (key == "t30_500") return reverbValue (500.0, [] (const auto& b) { return positive (b.t30); });
    if (key == "t30_1k")  return reverbValue (1000.0, [] (const auto& b) { return positive (b.t30); });
    if (key == "t20_500") return reverbValue (500.0, [] (const auto& b) { return positive (b.t20); });
    if (key == "t20_1k")  return reverbValue (1000.0, [] (const auto& b) { return positive (b.t20); });
    if (key == "edt_500") return reverbValue (500.0, [] (const auto& b) { return positive (b.edt); });
    if (key == "edt_1k")  return reverbValue (1000.0, [] (const auto& b) { return positive (b.edt); });
    if (key == "c80_1k")  return reverbValue (1000.0, [] (const auto& b) { return b.hasClarity ? b.c80 : nan; });
    if (key == "c50_1k")  return reverbValue (1000.0, [] (const auto& b) { return b.hasClarity ? b.c50 : nan; });
    if (key == "sti")     return point.reverb && point.reverb->result.sti >= 0.0 ? point.reverb->result.sti : nan;
    if (key == "coh")     return point.coherenceMean;
    return nan;
}

std::vector<double> octaveBandLevels (const eeq::dsp::SpectrumFrame& frame)
{
    std::vector<double> levels ((size_t) numOctaveBands, nan);

    if (frame.fftSize <= 0 || frame.magnitudeDb.empty() || frame.sampleRate <= 0.0)
        return levels;

    const auto binHz = frame.sampleRate / frame.fftSize;

    for (int b = 0; b < numOctaveBands; ++b)
    {
        const auto lo = octaveBandsHz[b] / std::sqrt (2.0), hi = octaveBandsHz[b] * std::sqrt (2.0);
        double sum = 0.0;
        int count = 0;

        for (int k = std::max (1, (int) std::ceil (lo / binHz)); k <= (int) std::floor (hi / binHz) && k < (int) frame.magnitudeDb.size(); ++k)
        {
            const auto db = (double) frame.magnitudeDb[(size_t) k];
            if (std::isfinite (db))
            {
                sum += std::pow (10.0, db / 10.0);
                ++count;
            }
        }

        if (count > 0 && sum > 0.0)
            levels[(size_t) b] = 10.0 * std::log10 (sum / count);
    }

    return levels;
}

namespace
{
std::vector<std::pair<double, double>> smoothedCurve (const eeq::dsp::SpectrumFrame& frame)
{
    std::vector<std::pair<double, double>> curve;

    if (frame.fftSize <= 0 || frame.magnitudeDb.empty())
        return curve;

    const auto binHz = frame.sampleRate / frame.fftSize;
    const auto nyquist = frame.sampleRate * 0.5;

    // 1/12 oct ごとに、1/6 oct 幅のパワー平均
    for (int n = -68; n <= 48; ++n)
    {
        const auto fc = 1000.0 * std::pow (2.0, n / 12.0);
        if (fc > std::min (20000.0, nyquist * 0.95))
            break;

        const auto lo = fc * std::pow (2.0, -1.0 / 12.0), hi = fc * std::pow (2.0, 1.0 / 12.0);
        double sum = 0.0;
        int count = 0;

        for (int k = std::max (1, (int) std::ceil (lo / binHz)); k <= (int) std::floor (hi / binHz) && k < (int) frame.magnitudeDb.size(); ++k)
            if (const auto db = (double) frame.magnitudeDb[(size_t) k]; std::isfinite (db))
            {
                sum += std::pow (10.0, db / 10.0);
                ++count;
            }

        if (count > 0 && sum > 0.0)
            curve.emplace_back (fc, 10.0 * std::log10 (sum / count));
    }

    return curve;
}

double coherenceMean (const eeq::dsp::SpectrumFrame& frame)
{
    if (! frame.hasReliableCoherence() || frame.coherence.empty() || frame.fftSize <= 0)
        return nan;

    const auto binHz = frame.sampleRate / frame.fftSize;
    double sum = 0.0;
    int count = 0;

    for (int k = (int) std::ceil (100.0 / binHz); k <= (int) std::floor (10000.0 / binHz) && k < (int) frame.coherence.size(); ++k)
    {
        sum += frame.coherence[(size_t) k];
        ++count;
    }

    return count > 0 ? sum / count : nan;
}
} // namespace

void computeDeviations (std::vector<PointData>& points)
{
    for (int b = 0; b < numOctaveBands; ++b)
    {
        double sum = 0.0;
        int count = 0;

        for (const auto& p : points)
            if ((size_t) b < p.bandLevelDb.size() && finite (p.bandLevelDb[(size_t) b]))
            {
                sum += p.bandLevelDb[(size_t) b];
                ++count;
            }

        const auto mean = count > 0 ? sum / count : nan;

        for (auto& p : points)
        {
            p.bandDeviationDb.resize ((size_t) numOctaveBands, nan);
            p.bandDeviationDb[(size_t) b] = (size_t) b < p.bandLevelDb.size() && finite (p.bandLevelDb[(size_t) b])
                                                ? p.bandLevelDb[(size_t) b] - mean : nan;
        }
    }
}

ReportData collect (const Venue& venue, const juce::String& appVersion, const juce::String& commit)
{
    ReportData data;
    data.venueName = venue.name;
    data.notes = venue.notes;
    data.equipment = venue.equipment;
    data.venueDate = venue.date;
    data.generatedAt = juce::Time::getCurrentTime();
    data.temperatureC = venue.temperatureC;
    data.humidityPercent = venue.humidityPercent;
    data.appVersion = appVersion;
    data.commit = commit;
    data.roomWidthM = venue.roomWidthM;
    data.roomDepthM = venue.roomDepthM;
    data.roomHeightM = venue.roomHeightM;

    for (const auto& s : venue.systems)
    {
        SystemData sd;
        sd.name = s.name;
        sd.outputChannel = s.outputChannel;
        sd.colour = s.colour;
        sd.delaySet = s.delaySet;
        sd.delayMs = s.delayMs;
        sd.polaritySet = s.polaritySet;
        sd.invertPolarity = s.invertPolarity;
        sd.eqSet = s.eqSet;
        sd.eqBands = s.eqBands;
        sd.entered = s.entered;
        sd.note = s.tuningNote;
        sd.hasPosition = s.positionSet;
        sd.x = s.x; sd.y = s.y; sd.z = s.z;
        data.systems.push_back (sd);
    }

    // ポイント: 登録順。スナップショット・残響の記録にだけ出てくる名前も（座標なしで）足す
    for (const auto& mp : venue.micPoints)
    {
        PointData p;
        p.name = mp.name;
        p.description = mp.description;
        p.hasPosition = mp.positionSet;
        p.x = mp.x; p.y = mp.y; p.z = mp.z;
        data.points.push_back (p);
    }

    auto findPoint = [&data] (const juce::String& name) -> PointData*
    {
        for (auto& p : data.points)
            if (p.name == name)
                return &p;
        return nullptr;
    };
    auto ensurePoint = [&] (const juce::String& name) -> PointData*
    {
        if (name.trim().isEmpty())
            return nullptr;
        if (auto* p = findPoint (name))
            return p;
        PointData p;
        p.name = name;
        data.points.push_back (p);
        return &data.points.back();
    };

    // 最新のスナップショット（フレームのあるもの）
    std::map<juce::String, const Snapshot*> latestSnapshot;
    for (const auto& session : venue.sessions)
        for (const auto& snapshot : session.snapshots)
        {
            if (snapshot.micPoint.trim().isEmpty() || snapshot.frame.fftSize <= 0)
                continue;
            ensurePoint (snapshot.micPoint);
            auto& slot = latestSnapshot[snapshot.micPoint];
            if (slot == nullptr || snapshot.timestamp >= slot->timestamp)
                slot = &snapshot;
        }

    std::map<juce::String, const ReverbRecord*> latestReverb;
    for (const auto& record : venue.reverbRecords)
    {
        if (record.micPoint.trim().isEmpty())
            continue;
        ensurePoint (record.micPoint);
        auto& slot = latestReverb[record.micPoint];
        if (slot == nullptr || record.timestamp >= slot->timestamp)
            slot = &record;
    }

    for (auto& p : data.points)
    {
        p.bandLevelDb.assign ((size_t) numOctaveBands, nan);

        if (const auto it = latestSnapshot.find (p.name); it != latestSnapshot.end())
        {
            const auto& snapshot = *it->second;
            p.hasTf = true;
            p.snapshotName = snapshot.name;
            p.systemName = snapshot.systemName;
            p.tfTime = snapshot.timestamp;
            p.bandLevelDb = octaveBandLevels (snapshot.frame);
            p.coherenceMean = coherenceMean (snapshot.frame);
            p.curve = smoothedCurve (snapshot.frame);
        }

        if (const auto it = latestReverb.find (p.name); it != latestReverb.end())
            p.reverb = *it->second;
    }

    computeDeviations (data.points);

    // CSV 用の全記録（曲線は要らない）
    for (const auto& record : venue.reverbRecords)
    {
        auto copy = record;
        for (auto& band : copy.result.bands)
        {
            band.edcDb.clear();
            band.envelopeDb.clear();
        }
        data.reverbRecords.push_back (std::move (copy));
    }

    return data;
}

//==============================================================================

juce::String buildHtml (const ReportData& data, bool summary)
{
    juce::String h;
    h.preallocateBytes (200000);

    const auto title = juce::String (u8"部屋レポート — ") + data.venueName;

    h << "<!DOCTYPE html>\n<html lang=\"ja\">\n<head>\n<meta charset=\"utf-8\">\n"
      << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
      << "<title>" << escape (title) << "</title>\n<style>" << css << "</style>\n</head>\n<body class=\""
      << (summary ? "summary" : "full") << "\">\n<main>\n";

    // ---- 見出しと会場情報 ----
    h << "<header>\n<h1>" << escape (title) << "</h1>\n";
    h << "<p class=\"pdf-hint no-print\">"
      << (summary ? juce::String (u8"A4 1 枚に収まる要約版です。ブラウザの「プリント」（⌘P）から「PDF として保存」を選んでください。3D 図はドラッグで回転、ホイールで拡大縮小できます。")
                  : juce::String (u8"PDF にするには、ブラウザの「プリント」（⌘P）から「PDF として保存」を選んでください（A4 縦に収まるように組んであります）。3D 図はドラッグで回転、ホイールで拡大縮小できます。"))
      << "</p>\n";
    if (summary)
        h << "<p class=\"pdf-hint no-print\"><a href=\"report.html\">" << juce::String (u8"詳細レポート（系統・周波数特性・残響の全ページ）を開く") << "</a></p>\n";
    h << "<table class=\"meta\">\n";
    auto metaRow = [&h] (const juce::String& key, const juce::String& value)
    {
        h << "<tr><td>" << escape (key) << "</td><td>" << escape (value) << "</td></tr>\n";
    };
    metaRow (u8"会場", data.venueName);
    metaRow (u8"日付", formatTime (data.venueDate));
    metaRow (u8"気温 / 湿度", juce::String (data.temperatureC, 1) + juce::String (u8" ℃ / ")
                                  + (data.humidityPercent > 0.0 ? juce::String (juce::roundToInt (data.humidityPercent)) + " %" : dash()));
    metaRow (u8"部屋の大きさ（幅 × 奥行き × 高さ）",
             data.roomWidthM > 0.0 || data.roomDepthM > 0.0
                 ? num (data.roomWidthM > 0 ? data.roomWidthM : nan, 1) + juce::String (u8" × ") + num (data.roomDepthM > 0 ? data.roomDepthM : nan, 1)
                       + juce::String (u8" × ") + num (data.roomHeightM > 0 ? data.roomHeightM : nan, 1) + " m"
                 : juce::String (u8"未入力"));
    if (data.equipment.isNotEmpty())
        metaRow (u8"使用機材", data.equipment);
    if (data.notes.isNotEmpty())
        metaRow (u8"メモ", data.notes);
    metaRow (u8"作成", formatTime (data.generatedAt) + "  /  Easy EQ assistant " + data.appVersion
                           + (data.commit.isNotEmpty() ? " (" + data.commit + ")" : juce::String()));
    h << "</table>\n";
    h << "<p class=\"note\">" << juce::String (u8"座標: 原点 = ステージ側の壁の左隅（客席からステージを見て左）の床。x = 左右（右へ +）、y = 前後（ステージ = 0、後方へ +）、z = 高さ（床 = 0）。単位 m。") << "</p>\n";
    h << "</header>\n";

    // ---- 系統（要約版では省く。系統は 3D 図と指標の表に出る） ----
    if (! summary)
    {
    h << "<section id=\"systems\">\n<h2>" << juce::String (u8"系統と入れた値") << "</h2>\n";
    if (data.systems.empty())
        h << "<p class=\"note\">" << juce::String (u8"系統が登録されていません") << "</p>\n";
    else
    {
        h << "<table>\n<tr><th>" << juce::String (u8"系統") << "</th><th class=\"n\">" << juce::String (u8"出力 ch")
          << "</th><th class=\"n\">" << juce::String (u8"ディレイ") << "</th><th>" << juce::String (u8"極性")
          << "</th><th>EQ</th><th>" << juce::String (u8"位置 x, y, z (m)") << "</th><th>" << juce::String (u8"入力済み") << "</th></tr>\n";
        for (const auto& s : data.systems)
        {
            juce::String eq;
            if (s.eqSet)
            {
                for (const auto& band : s.eqBands)
                {
                    if (! band.enabled)
                        continue;
                    eq << bandTypeName (band.type) << " " << (band.frequency >= 1000.0 ? juce::String (band.frequency / 1000.0, 2) + "k" : juce::String (juce::roundToInt (band.frequency)))
                       << " Hz";
                    using T = eeq::dsp::peq::Band::Type;
                    if (band.type == T::bell || band.type == T::lowShelf || band.type == T::highShelf)
                        eq << " " << num (band.gainDb, 1, true) << " dB";
                    eq << " Q" << juce::String (band.q, 2) << "<br>";
                }
                if (eq.isEmpty())
                    eq = juce::String (u8"（フラット）");
            }
            else
                eq = dash();

            h << "<tr><td class=\"pt\"><i class=\"swatch\" style=\"background:" << colourHex (s.colour) << "\"></i>" << escape (s.name)
              << "</td><td class=\"n\">" << juce::String (s.outputChannel + 1)
              << "</td><td class=\"n\">" << (s.delaySet ? juce::String (s.delayMs, 2) + " ms" : dash())
              << "</td><td>" << (s.polaritySet ? juce::String (s.invertPolarity ? u8"反転" : u8"正相") : dash())
              << "</td><td>" << eq   // eq は自前で組んだもの（数値と <br> だけ）
              << "</td><td class=\"n\">" << positionText (s.hasPosition, s.x, s.y, s.z)
              << "</td><td>" << (s.entered ? juce::String (u8"✓") : juce::String()) << "</td></tr>\n";
            if (s.note.isNotEmpty())
                h << "<tr><td></td><td colspan=\"6\" class=\"note\">" << escape (s.note) << "</td></tr>\n";
        }
        h << "</table>\n";
    }
    h << "</section>\n";
    }

    // ---- 3D 図 ----
    if (summary)
        h << "<div class=\"summary-grid\">\n";
    h << "<section id=\"room3d\" class=\"figure\">\n<h2>" << juce::String (u8"部屋の 3D 図") << "</h2>\n";
    h << "<div class=\"controls\"><label>" << juce::String (u8"色分け: ") << "<select id=\"metric\"></select></label>"
      << "<span class=\"no-print\"><button id=\"view-reset\" type=\"button\">" << juce::String (u8"斜め") << "</button> "
      << "<button id=\"view-top\" type=\"button\">" << juce::String (u8"上から") << "</button> "
      << "<button id=\"view-front\" type=\"button\">" << juce::String (u8"客席から") << "</button> "
      << "<button id=\"view-side\" type=\"button\">" << juce::String (u8"横から") << "</button></span></div>\n";
    h << "<svg id=\"view3d\" class=\"viewbox\" viewBox=\"0 0 820 520\" xmlns=\"http://www.w3.org/2000/svg\" role=\"img\"></svg>\n";
    h << "<svg id=\"legend3d\" viewBox=\"0 0 820 36\" width=\"100%\" xmlns=\"http://www.w3.org/2000/svg\"></svg>\n";
    h << "<p class=\"note\">" << juce::String (u8"●: マイクポイント（色 = 選んだ指標）　■: スピーカー（系統）。ドラッグで回転、ホイールで拡大縮小。") << "</p>\n</section>\n";

    // ---- 平面図 ----
    h << "<section id=\"plan-view\" class=\"figure\">\n<h2>" << juce::String (u8"平面図（上から見たヒートマップ）") << "</h2>\n";
    h << "<svg id=\"plan\" class=\"viewbox\" viewBox=\"0 0 820 520\" xmlns=\"http://www.w3.org/2000/svg\" role=\"img\"></svg>\n";
    h << "<svg id=\"legendplan\" viewBox=\"0 0 820 36\" width=\"100%\" xmlns=\"http://www.w3.org/2000/svg\"></svg>\n";
    h << "<p class=\"note\">" << juce::String (u8"点と点の間は逆距離加重（IDW、距離の 2 乗）で補間した目安です。測っていない場所の実際の値ではありません。") << "</p>\n</section>\n";
    if (summary)
        h << "</div>\n";

    // ---- 指標の一覧 ----
    h << "<section id=\"metrics\">\n<h2>" << juce::String (u8"ポイントごとの指標") << "</h2>\n<table>\n<tr><th>" << juce::String (u8"ポイント") << "</th>";
    for (const auto& m : metrics())
        h << "<th class=\"n\" title=\"" << escape (m.label) << "\">" << escape (juce::String (m.key)) << "</th>";
    h << "</tr>\n";
    int pointIndex = 0;
    for (const auto& p : data.points)
    {
        h << "<tr><td class=\"pt\"><i class=\"swatch\" style=\"background:" << pointColour (pointIndex++) << "\"></i>" << escape (p.name) << "</td>";
        for (const auto& m : metrics())
        {
            const auto v = metricValue (p, m);
            const auto decimals = (juce::String (m.unit) == "s" || juce::String (m.key) == "sti" || juce::String (m.key) == "coh") ? 2 : 1;
            h << "<td class=\"n\">" << num (v, decimals, m.diverging) << "</td>";
        }
        h << "</tr>\n";
    }
    if (data.points.empty())
        h << "<tr><td colspan=\"" << juce::String ((int) metrics().size() + 1) << "\">" << juce::String (u8"マイクポイントがありません") << "</td></tr>\n";
    h << "</table>\n<p class=\"note\">";
    for (const auto& m : metrics())
        h << escape (juce::String (m.key)) << " = " << escape (m.label) << (juce::String (m.unit).isNotEmpty() ? " [" + escape (m.unit) + "]" : juce::String()) << juce::String (u8"　");
    h << "</p>\n</section>\n";

    // ---- 周波数特性（要約版では省く） ----
    if (! summary)
    {
    h << "<section id=\"frequency\" class=\"figure page-break\">\n<h2>" << juce::String (u8"ポイントごとの周波数特性") << "</h2>\n";
    h << "<div class=\"controls\"><label><input type=\"checkbox\" id=\"norm1k\"> " << juce::String (u8"1 kHz で揃える") << "</label></div>\n";
    h << "<svg id=\"freq\" class=\"viewbox\" viewBox=\"0 0 820 380\" xmlns=\"http://www.w3.org/2000/svg\" role=\"img\"></svg>\n";
    h << "<div id=\"freq-legend\" class=\"legend-row\"></div>\n";
    h << "<p class=\"note\">" << juce::String (u8"各ポイントの最新の伝達関数スナップショット（|H|、1/6 oct 平滑）。") << "</p>\n</section>\n";
    }

    // ---- 帯域偏差の表 ----
    h << "<section id=\"deviation\">\n<h3>" << juce::String (u8"オクターブ帯域の偏差（dB、全ポイントの平均との差）") << "</h3>\n<table>\n<tr><th>"
      << juce::String (u8"ポイント") << "</th><th>" << juce::String (u8"位置 x, y, z") << "</th><th>" << juce::String (u8"スナップショット")
      << "</th><th class=\"n\">" << juce::String (u8"γ²") << "</th>";
    for (const auto hz : octaveBandsHz)
        h << "<th class=\"n\">" << bandLabel (hz) << "</th>";
    h << "</tr>\n";
    for (const auto& p : data.points)
    {
        h << "<tr><td class=\"pt\">" << escape (p.name) << (p.description.isNotEmpty() ? "<br><span class=\"note\">" + escape (p.description) + "</span>" : juce::String())
          << "</td><td class=\"n\">" << positionText (p.hasPosition, p.x, p.y, p.z) << "</td><td>"
          << (p.hasTf ? escape (p.snapshotName) + (p.systemName.isNotEmpty() ? " / " + escape (p.systemName) : juce::String()) + "<br><span class=\"note\">" + formatTime (p.tfTime) + "</span>"
                      : dash())
          << "</td><td class=\"n\">" << num (p.coherenceMean, 2) << "</td>";
        for (int b = 0; b < numOctaveBands; ++b)
            h << "<td class=\"n\">" << num ((size_t) b < p.bandDeviationDb.size() ? p.bandDeviationDb[(size_t) b] : nan, 1, true) << "</td>";
        h << "</tr>\n";
    }
    h << "</table>\n<p class=\"note\">" << juce::String (u8"帯域レベル = 帯域内の |H|² の平均。偏差は、その帯域にデータのあるポイントの平均（dB）との差。＋ はほかの場所より大きい。") << "</p>\n</section>\n";

    // ---- 残響（要約版では省く。T30・C80・STI は指標の表に出る） ----
    if (! summary)
    {
    h << "<section id=\"reverb\" class=\"figure page-break\">\n<h2>" << juce::String (u8"残響") << "</h2>\n";
    h << "<div class=\"controls\"><label>" << juce::String (u8"表示: ") << "<select id=\"rt-metric\"><option value=\"t30\">T30</option><option value=\"t20\">T20</option><option value=\"edt\">EDT</option></select></label></div>\n";
    h << "<svg id=\"rtchart\" class=\"viewbox\" viewBox=\"0 0 820 320\" xmlns=\"http://www.w3.org/2000/svg\" role=\"img\"></svg>\n";
    h << "<div id=\"rt-legend\" class=\"legend-row\"></div>\n</section>\n";

    bool anyReverb = false;
    for (const auto& p : data.points)
    {
        if (! p.reverb)
            continue;
        anyReverb = true;
        const auto& r = *p.reverb;
        h << "<section class=\"reverb-point\">\n<h3>" << escape (p.name) << juce::String (u8"　") << "<span class=\"note\">" << formatTime (r.timestamp)
          << (r.sampleRate > 0 ? "  " + juce::String (r.sampleRate / 1000.0, 1) + " kHz" : juce::String())
          << "  STI " << (r.result.sti >= 0.0 ? juce::String (r.result.sti, 2) : dash()) << "</span></h3>\n<table>\n<tr><th>Hz</th>";
        for (const auto& band : r.result.bands)
            h << "<th class=\"n\">" << bandLabel (band.centreHz) << "</th>";
        h << "</tr>\n";
        auto row = [&] (const juce::String& name, auto getter)
        {
            h << "<tr><th>" << name << "</th>";
            for (const auto& band : r.result.bands)
                h << "<td class=\"n\">" << getter (band) << "</td>";
            h << "</tr>\n";
        };
        row ("EDT [s]", [] (const eeq::dsp::ReverbBand& b) { return num (positive (b.edt), 2); });
        row ("T20 [s]", [] (const eeq::dsp::ReverbBand& b) { return num (positive (b.t20), 2); });
        row ("T30 [s]", [] (const eeq::dsp::ReverbBand& b) { return num (positive (b.t30), 2); });
        row ("C50 [dB]", [] (const eeq::dsp::ReverbBand& b) { return b.hasClarity ? num (b.c50, 1) : dash(); });
        row ("C80 [dB]", [] (const eeq::dsp::ReverbBand& b) { return b.hasClarity ? num (b.c80, 1) : dash(); });
        row ("D50 [%]", [] (const eeq::dsp::ReverbBand& b) { return b.hasClarity ? num (b.d50 * 100.0, 0) : dash(); });
        row ("Ts [ms]", [] (const eeq::dsp::ReverbBand& b) { return b.hasClarity ? num (b.centreTimeMs, 0) : dash(); });
        row ("S/N [dB]", [] (const eeq::dsp::ReverbBand& b) { return num (b.dynamicRangeDb > 0 ? b.dynamicRangeDb : nan, 0); });
        h << "</table>\n</section>\n";
    }
    if (! anyReverb)
        h << "<p class=\"note\">" << juce::String (u8"マイクポイントを付けた残響の記録がありません（残響ページで測定点を選んでから測ってください）") << "</p>\n";
    h << "<p class=\"note\">" << juce::String (u8"— は測れなかった値（T20 は S/N 35 dB、T30 は 45 dB、C50/C80/D50 と STI は 30 dB 以上のときだけ出します）。STI は IR からの簡易法で、背景雑音の補正を含みません。") << "</p>\n";
    }

    // ---- データと描画 ----
    auto json = juce::JSON::toString (dataJson (data), true);
    json = json.replace ("</", "<\\/"); // </script> で切れないように
    h << "<script type=\"application/json\" id=\"eeq-data\">" << json << "</script>\n";
    h << "<script>";
    for (const auto* part : scriptParts)
        h << part;
    h << "</script>\n";
    h << "</main>\n</body>\n</html>\n";
    return h;
}

//==============================================================================

juce::String pointsCsv (const ReportData& data)
{
    juce::String csv;
    csv << "point,description,x_m,y_m,z_m,snapshot,system,measured_at,coherence_mean";
    for (const auto hz : octaveBandsHz)
        csv << ",level_" << juce::roundToInt (hz) << "_dB";
    for (const auto hz : octaveBandsHz)
        csv << ",dev_" << juce::roundToInt (hz) << "_dB";
    csv << "\n";

    auto field = [] (const juce::String& s)
    {
        return s.containsAnyOf (",\"\n") ? "\"" + s.replace ("\"", "\"\"") + "\"" : s;
    };
    auto value = [] (double v, int decimals) { return finite (v) ? juce::String (v, decimals) : juce::String(); };

    for (const auto& p : data.points)
    {
        csv << field (p.name) << "," << field (p.description) << ","
            << (p.hasPosition ? juce::String (p.x, 2) + "," + juce::String (p.y, 2) + "," + juce::String (p.z, 2) : juce::String (",,")) << ","
            << field (p.snapshotName) << "," << field (p.systemName) << "," << (p.hasTf ? p.tfTime.formatted ("%Y-%m-%d %H:%M:%S") : juce::String()) << ","
            << value (p.coherenceMean, 3);
        for (int b = 0; b < numOctaveBands; ++b)
            csv << "," << value ((size_t) b < p.bandLevelDb.size() ? p.bandLevelDb[(size_t) b] : nan, 2);
        for (int b = 0; b < numOctaveBands; ++b)
            csv << "," << value ((size_t) b < p.bandDeviationDb.size() ? p.bandDeviationDb[(size_t) b] : nan, 2);
        csv << "\n";
    }
    return csv;
}

juce::String reverbCsv (const std::vector<ReverbRecord>& records)
{
    juce::String csv;
    csv << "record_id,point,measured_at,sample_rate_hz,band_hz,EDT_s,T20_s,T30_s,C50_dB,C80_dB,D50_percent,Ts_ms,SN_dB,STI\n";

    auto field = [] (const juce::String& s)
    {
        return s.containsAnyOf (",\"\n") ? "\"" + s.replace ("\"", "\"\"") + "\"" : s;
    };
    auto value = [] (double v, int decimals) { return finite (v) ? juce::String (v, decimals) : juce::String(); };

    for (const auto& r : records)
        for (const auto& b : r.result.bands)
        {
            csv << field (r.id) << "," << field (r.micPoint) << "," << r.timestamp.formatted ("%Y-%m-%d %H:%M:%S") << ","
                << juce::roundToInt (r.sampleRate) << "," << (b.centreHz > 0 ? juce::String (juce::roundToInt (b.centreHz)) : juce::String ("broadband")) << ","
                << value (positive (b.edt), 3) << "," << value (positive (b.t20), 3) << "," << value (positive (b.t30), 3) << ","
                << (b.hasClarity ? value (b.c50, 2) : juce::String()) << "," << (b.hasClarity ? value (b.c80, 2) : juce::String()) << ","
                << (b.hasClarity ? value (b.d50 * 100.0, 1) : juce::String()) << "," << (b.hasClarity ? value (b.centreTimeMs, 1) : juce::String()) << ","
                << value (b.dynamicRangeDb > 0 ? b.dynamicRangeDb : nan, 1) << ","
                << (b.centreHz <= 0.0 && r.result.sti >= 0.0 ? juce::String (r.result.sti, 3) : juce::String()) << "\n";
        }
    return csv;
}

juce::File defaultReportBase()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("EasyEQAssistant").getChildFile ("reports");
}

juce::File reportDirectory (const juce::File& base, const juce::String& venueName, juce::Time when)
{
    auto name = juce::File::createLegalFileName (venueName.trim()).replaceCharacters (" /:", "___");
    if (name.isEmpty())
        name = "venue";
    return base.getChildFile (name + "_" + when.formatted ("%Y%m%d_%H%M"));
}

juce::String writeCsv (const juce::String& text, const juce::File& file)
{
    return eeq::core::exporters::writeFileAtomically (file, [&text] (juce::OutputStream& out)
    {
        const unsigned char bom[] = { 0xEF, 0xBB, 0xBF };
        return out.write (bom, 3) && out.writeText (text, false, false, "\n");
    });
}

juce::String writeReport (const ReportData& data, const juce::File& dir)
{
    if (! dir.isDirectory() && ! dir.createDirectory())
        return juce::String (u8"フォルダを作れませんでした: ") + dir.getFullPathName();

    const auto html = buildHtml (data);
    auto error = eeq::core::exporters::writeFileAtomically (dir.getChildFile ("report.html"), [&html] (juce::OutputStream& out)
    {
        return out.writeText (html, false, false, "\n");
    });
    if (error.isEmpty())
    {
        const auto summary = buildHtml (data, true);
        error = eeq::core::exporters::writeFileAtomically (dir.getChildFile ("summary.html"), [&summary] (juce::OutputStream& out)
        {
            return out.writeText (summary, false, false, "\n");
        });
    }
    if (error.isEmpty())
        error = writeCsv (pointsCsv (data), dir.getChildFile ("points.csv"));
    if (error.isEmpty())
        error = writeCsv (reverbCsv (data.reverbRecords), dir.getChildFile ("reverb.csv"));
    return error;
}

} // namespace eeq::core::report
