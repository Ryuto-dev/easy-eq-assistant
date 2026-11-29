// アプリアイコン（1024×1024 PNG）を CoreGraphics で描画するスクリプト。
// 使い方:  swift tools/make_icon.swift assets/icons/icon_1024.png [--no-frame]
//   --no-frame: スクエークルの背景を描かず、透明地にモノグラムだけを描く（スプラッシュ用）
// 生成された PNG を CMake の ICON_BIG に渡すと、juceaide が macOS 用 .icns を作る。
//
// デザイン: 「EEA」のモノグラム。
//   - E の横棒は RTA のバー（周波数ごとのレベル）に見立て、長さをわずかに変えて並べる
//   - A は PEQ のベル型カーブそのもの。横棒は −3 dB の帯域幅（Q）を示すマーカー
//   - 3 文字は 0 dB の基準線の上に立ち、背景は対数周波数のグリッド

import CoreGraphics
import CoreText
import Foundation
import ImageIO
import UniformTypeIdentifiers

let arguments = CommandLine.arguments
guard arguments.count >= 2 else {
    fputs("usage: swift make_icon.swift <output.png> [--no-frame]\n", stderr)
    exit(2)
}
let drawFrame = !arguments.contains("--no-frame")

let size = 1024
guard let colorSpace = CGColorSpace(name: CGColorSpace.sRGB),
      let ctx = CGContext(
          data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0,
          space: colorSpace, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
else {
    fputs("failed to create CGContext\n", stderr)
    exit(1)
}

// 上原点の座標系で描く
ctx.translateBy(x: 0, y: CGFloat(size))
ctx.scaleBy(x: 1, y: -1)
ctx.clear(CGRect(x: 0, y: 0, width: size, height: size))

func rgb(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255,
            blue: CGFloat(hex & 0xFF) / 255, alpha: a)
}

func linearGradient(_ colors: [CGColor], _ from: CGPoint, _ to: CGPoint) {
    let g = CGGradient(colorsSpace: colorSpace, colors: colors as CFArray, locations: nil)!
    ctx.drawLinearGradient(g, start: from, end: to, options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
}

// --- 背景（スクエークル） ---------------------------------------------------------
let inset: CGFloat = 100
let frame = CGRect(x: inset, y: inset, width: CGFloat(size) - 2 * inset, height: CGFloat(size) - 2 * inset)
let squircle = CGPath(roundedRect: frame, cornerWidth: 185, cornerHeight: 185, transform: nil)

// 文字の配置
let baseY: CGFloat = 640          // 0 dB 基準線
let capH: CGFloat = 300           // 文字の高さ
let topY = baseY - capH
let stroke: CGFloat = 50

if drawFrame {
    // 落ち影
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: 14), blur: 30, color: rgb(0x000000, 0.45))
    ctx.addPath(squircle)
    ctx.setFillColor(rgb(0x0B111B))
    ctx.fillPath()
    ctx.restoreGState()

    ctx.saveGState()
    ctx.addPath(squircle)
    ctx.clip()
    linearGradient([rgb(0x1D2C42), rgb(0x0A0F18)], CGPoint(x: 300, y: 100), CGPoint(x: 724, y: 924))

    // 上部からのやわらかい光
    let glow = CGGradient(colorsSpace: colorSpace, colors: [rgb(0x38D5FF, 0.18), rgb(0x38D5FF, 0)] as CFArray, locations: nil)!
    ctx.drawRadialGradient(glow, startCenter: CGPoint(x: 512, y: 300), startRadius: 0,
                           endCenter: CGPoint(x: 512, y: 300), endRadius: 520, options: [])

    // 対数周波数グリッド（20 Hz〜20 kHz の 3 デケード）
    let x0 = frame.minX + 40, x1 = frame.maxX - 40
    ctx.setLineWidth(2)
    for decade in 0..<3 {
        for k in 1...9 {
            let f = log10(Double(k)) + Double(decade)
            let x = x0 + (x1 - x0) * CGFloat(f / 3.0)
            ctx.setStrokeColor(rgb(0xFFFFFF, k == 1 ? 0.10 : 0.035))
            ctx.move(to: CGPoint(x: x, y: frame.minY))
            ctx.addLine(to: CGPoint(x: x, y: frame.maxY))
            ctx.strokePath()
        }
    }
    for y in stride(from: topY, through: baseY + 150, by: 75) {
        ctx.setStrokeColor(rgb(0xFFFFFF, 0.04))
        ctx.move(to: CGPoint(x: frame.minX, y: y))
        ctx.addLine(to: CGPoint(x: frame.maxX, y: y))
        ctx.strokePath()
    }
    ctx.restoreGState()
}

// --- 0 dB 基準線 ---------------------------------------------------------------------
let letterLeft: CGFloat = 170, letterRight: CGFloat = 854
ctx.saveGState()
ctx.setLineCap(.round)
ctx.setLineWidth(6)
ctx.setStrokeColor(rgb(0x7FA6C8, 0.55))
ctx.move(to: CGPoint(x: letterLeft - 20, y: baseY + stroke / 2 + 22))
ctx.addLine(to: CGPoint(x: letterRight + 20, y: baseY + stroke / 2 + 22))
ctx.strokePath()
ctx.restoreGState()

// --- E（RTA バー） --------------------------------------------------------------------
func roundedBar(_ r: CGRect) -> CGPath {
    CGPath(roundedRect: r, cornerWidth: min(r.width, r.height) / 2, cornerHeight: min(r.width, r.height) / 2, transform: nil)
}

func drawE(at x: CGFloat, width: CGFloat, arms: [CGFloat]) {
    let path = CGMutablePath()
    path.addPath(roundedBar(CGRect(x: x, y: topY - stroke / 2, width: stroke, height: capH + stroke)))
    let ys = [topY - stroke / 2, baseY - capH / 2 - stroke / 2, baseY - stroke / 2]
    for (i, y) in ys.enumerated() {
        path.addPath(roundedBar(CGRect(x: x, y: y, width: width * arms[i], height: stroke)))
    }
    ctx.saveGState()
    ctx.setShadow(offset: .zero, blur: 26, color: rgb(0x9BE7FF, 0.35))
    ctx.addPath(path)
    ctx.setFillColor(rgb(0xEAF6FF))
    ctx.fillPath()
    ctx.restoreGState()

    // 上が明るく下がわずかに暗いグラデーションを重ねる
    ctx.saveGState()
    ctx.addPath(path)
    ctx.clip()
    linearGradient([rgb(0xFFFFFF), rgb(0xBFD9EE)], CGPoint(x: 0, y: topY), CGPoint(x: 0, y: baseY + stroke))
    ctx.restoreGState()
}

let eWidth: CGFloat = 168
drawE(at: letterLeft, width: eWidth, arms: [1.0, 0.78, 1.0])
drawE(at: letterLeft + eWidth + 46, width: eWidth, arms: [1.0, 0.92, 0.86])

// --- A（PEQ ベル） --------------------------------------------------------------------
let aLeft = letterLeft + 2 * (eWidth + 46) - 6
let aRight = letterRight
let aCentre = (aLeft + aRight) / 2
let sigma: CGFloat = 62
let bell = CGMutablePath()
var first = true
for i in 0...200 {
    let x = aLeft + (aRight - aLeft) * CGFloat(i) / 200
    let u = (x - aCentre) / sigma
    let y = baseY - capH * exp(-u * u)
    if first { bell.move(to: CGPoint(x: x, y: y)); first = false } else { bell.addLine(to: CGPoint(x: x, y: y)) }
}
let bellStroke = bell.copy(strokingWithWidth: stroke, lineCap: .round, lineJoin: .round, miterLimit: 10)

ctx.saveGState()
ctx.setShadow(offset: .zero, blur: 40, color: rgb(0x38D5FF, 0.75))
ctx.addPath(bellStroke)
ctx.setFillColor(rgb(0x38D5FF))
ctx.fillPath()
ctx.restoreGState()

ctx.saveGState()
ctx.addPath(bellStroke)
ctx.clip()
linearGradient([rgb(0x5BF0FF), rgb(0x3B8BFF), rgb(0x8A5CFF)], CGPoint(x: aLeft, y: topY), CGPoint(x: aRight, y: baseY))
ctx.restoreGState()

// 横棒: 半値（−3 dB 相当）での帯域幅マーカー（琥珀色、両端に目盛り）
let halfY = baseY - capH / 2
let halfDx = sigma * CGFloat(sqrt(log(2.0)))
let barL = aCentre - halfDx - 16, barR = aCentre + halfDx + 16
ctx.saveGState()
ctx.setShadow(offset: .zero, blur: 18, color: rgb(0xFFB547, 0.8))
ctx.setStrokeColor(rgb(0xFFC45C))
ctx.setLineCap(.round)
ctx.setLineWidth(20)
ctx.move(to: CGPoint(x: barL, y: halfY))
ctx.addLine(to: CGPoint(x: barR, y: halfY))
ctx.strokePath()
ctx.setLineWidth(12)
for x in [barL - 4, barR + 4] {
    ctx.move(to: CGPoint(x: x, y: halfY - 28))
    ctx.addLine(to: CGPoint(x: x, y: halfY + 28))
}
ctx.strokePath()
ctx.restoreGState()

// --- 下部のワードマーク ----------------------------------------------------------------
if drawFrame {
    let font = CTFontCreateWithName("SFProRounded-Semibold" as CFString, 40, nil)
    let attrs: [NSAttributedString.Key: Any] = [
        NSAttributedString.Key(kCTFontAttributeName as String): font,
        NSAttributedString.Key(kCTForegroundColorAttributeName as String): rgb(0x8FB0CC),
        NSAttributedString.Key(kCTKernAttributeName as String): 9.0,
    ]
    let line = CTLineCreateWithAttributedString(NSAttributedString(string: "EASY EQ ASSISTANT", attributes: attrs))
    let w = CTLineGetTypographicBounds(line, nil, nil, nil)
    ctx.saveGState()
    ctx.textMatrix = CGAffineTransform(scaleX: 1, y: -1)
    ctx.textPosition = CGPoint(x: 512 - CGFloat(w) / 2 + 4.5, y: 800)
    CTLineDraw(line, ctx)
    ctx.restoreGState()

    // 縁の細いハイライト
    ctx.saveGState()
    ctx.addPath(squircle)
    ctx.setLineWidth(3)
    ctx.setStrokeColor(rgb(0xFFFFFF, 0.09))
    ctx.strokePath()
    ctx.restoreGState()
}

// --- 書き出し --------------------------------------------------------------------------
guard let image = ctx.makeImage(),
      let dest = CGImageDestinationCreateWithURL(URL(fileURLWithPath: arguments[1]) as CFURL,
                                                 UTType.png.identifier as CFString, 1, nil)
else {
    fputs("failed to write image\n", stderr)
    exit(1)
}
CGImageDestinationAddImage(dest, image, nil)
guard CGImageDestinationFinalize(dest) else { exit(1) }
print("wrote \(arguments[1])")
