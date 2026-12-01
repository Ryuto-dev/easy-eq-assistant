// ラスタ PDF 1.4 および PNG 書き出し（全プラットフォーム共通）。
// macOS では CoreGraphics ベクタ PDF が優先されるが、単体テスト目的で公開しておく。
// 非 macOS では writePdf がこの実装へ委譲する。
//
// 仕様（DESIGN_PA_REDESIGN_2026-12.md §6.4）:
// - 各ページを juce::Image へ 300 DPI (PNG) / 200 DPI (PDF) で描画
// - ラスタ PDF 1.4: JPEG 圧縮 (DCTDecode, quality 0.90) で Image XObject 埋め込み
// - xref / trailer / startxref / %%EOF を正確に出力
// - exporters::writeFileAtomically で原子的に保存
// - ロケール非依存（juce::String(val, 2) 等で小数点を . に固定）

#include "ReportPdfBackend.h"

#include "Exporters.h"

#include <juce_core/juce_core.h>
#include <juce_graphics/juce_graphics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <sstream>
#include <vector>

namespace eeq::core::report_pdf
{

namespace
{

// 小数点を必ず '.' にするためのロケール非依存フォーマッタ。
// 整数値は "612.00" ではなく "612" のように出す（PDF の数値としてはどちらも有効だが、
// 可読性と出力サイズの点で小数を削る）
juce::String fmt (float value, int decimals = 2)
{
    auto s = juce::String (value, decimals);
    if (s.containsChar ('.'))
    {
        s = s.trimCharactersAtEnd (juce::String (u8"0."));
        if (s.isEmpty() || s == juce::String (u8"-"))
            s = juce::String (u8"0");
    }
    return s;
}
juce::String fmt (double value, int decimals = 2)
{
    auto s = juce::String (value, decimals);
    if (s.containsChar ('.'))
    {
        s = s.trimCharactersAtEnd (juce::String (u8"0."));
        if (s.isEmpty() || s == juce::String (u8"-"))
            s = juce::String (u8"0");
    }
    return s;
}

// JPEG エンコード (quality 0.90)。メモリへ書き出す。
bool encodeJpeg (const juce::Image& image, std::vector<std::uint8_t>& outData, float quality = 0.90f)
{
    juce::MemoryOutputStream memOut;
    juce::JPEGImageFormat jpeg;
    jpeg.setQuality (quality);
    if (! jpeg.writeImageToStream (image, memOut))
        return false;
    
    const auto* data = memOut.getData();
    const auto size = memOut.getDataSize();
    outData.assign (static_cast<const std::uint8_t*> (data), static_cast<const std::uint8_t*> (data) + size);
    return true;
}

// PDF 1.4 ラスタページを描画する
bool renderPageToImage (const PageSpec& spec,
                        const PagePainter& paintPage,
                        int pageIndex,
                        float dpi,
                        juce::Image& outImage,
                        bool argb = false)
{
    const int widthPx  = juce::roundToInt (spec.widthPt * dpi / 72.0f);
    const int heightPx = juce::roundToInt (spec.heightPt * dpi / 72.0f);

    if (widthPx <= 0 || heightPx <= 0)
        return false;

    outImage = juce::Image (argb ? juce::Image::ARGB : juce::Image::RGB, widthPx, heightPx, true);

    juce::Graphics g (outImage);
    g.addTransform (juce::AffineTransform::scale (dpi / 72.0f));
    paintPage (g, pageIndex, { 0.0f, 0.0f, spec.widthPt, spec.heightPt });

    return true;
}

// PDF オブジェクト構造を構築するヘルパ
struct PdfObject
{
    int number = 0;                 // オブジェクト番号 (1-origin)
    juce::String content;           // オブジェクト本体（ストリーム以外）
    std::vector<std::uint8_t> streamData; // ストリームデータ（あれば）
    bool hasStream = false;
};

using ObjectList = std::vector<PdfObject>;

// PDF ヘッダ
static const juce::String pdfHeader = juce::String (u8"%PDF-1.4\n%\xE2\xE3\xCF\xD3\n"); // PDF 1.4 + バイナリマーカー

// オブジェクト番号の割り当て
// 1: Catalog
// 2: Pages
// 3..: Page objects (pageCount 個)
// 以降: Content stream + Image XObject ページごとに 2 つずつ

ObjectList buildPdfObjects (const PageSpec& spec,
                            const PagePainter& paintPage,
                            float dpi)
{
    const int pageCount = spec.pageCount;
    const int widthPx  = juce::roundToInt (spec.widthPt * dpi / 72.0f);
    const int heightPx = juce::roundToInt (spec.heightPt * dpi / 72.0f);

    ObjectList objects;
    objects.reserve (3 + pageCount * 3);

    // --- 1: Catalog ---
    PdfObject catalog;
    catalog.number = 1;
    catalog.content = u8"<< /Type /Catalog /Pages 2 0 R >>";
    objects.push_back (std::move (catalog));

    // --- 2: Pages (kids を後で埋めるため一旦プレースホルダ) ---
    PdfObject pages;
    pages.number = 2;
    // /Kids 配列は後で組み立て
    pages.content = u8""; // 後で上書き
    objects.push_back (std::move (pages));

    // ページごとのオブジェクト番号を計算
    // Page i: 3 + i*3 (Page obj), 4 + i*3 (Content stream), 5 + i*3 (Image XObject)
    std::vector<int> pageObjNumbers (pageCount);
    std::vector<int> contentObjNumbers (pageCount);
    std::vector<int> imageObjNumbers (pageCount);

    for (int i = 0; i < pageCount; ++i)
    {
        pageObjNumbers[i]     = 3 + i * 3;
        contentObjNumbers[i]  = 4 + i * 3;
        imageObjNumbers[i]    = 5 + i * 3;
    }

    // --- Pages /Kids 配列を作成 ---
    juce::String kidsArray = juce::String (u8"[ ");
    for (int i = 0; i < pageCount; ++i)
    {
        kidsArray << pageObjNumbers[i] << juce::String (u8" 0 R ");
    }
    kidsArray << juce::String (u8"]");

    objects[1].content = juce::String (u8"<< /Type /Pages /Kids ") + kidsArray
                       + juce::String (u8" /Count ") + juce::String (pageCount)
                       + juce::String (u8" >>");

    // --- 各ページ: Page obj / Content stream / Image XObject ---
    for (int i = 0; i < pageCount; ++i)
    {
        // ページを描画して JPEG エンコード
        juce::Image pageImage;
        if (! renderPageToImage (spec, paintPage, i, dpi, pageImage, false))
            continue;

        std::vector<std::uint8_t> jpegData;
        if (! encodeJpeg (pageImage, jpegData, 0.90f))
            continue;

        // Page object
        PdfObject pageObj;
        pageObj.number = pageObjNumbers[i];
        pageObj.content = juce::String (u8"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ")
                       + fmt (spec.widthPt) + juce::String (u8" ") + fmt (spec.heightPt) + juce::String (u8"]")
                       + juce::String (u8" /Resources << /XObject << /Im0 ") + juce::String (imageObjNumbers[i]) + juce::String (u8" 0 R >> >>")
                       + juce::String (u8" /Contents ") + juce::String (contentObjNumbers[i]) + juce::String (u8" 0 R >>");
        objects.push_back (std::move (pageObj));

        // Content stream: q W 0 0 H 0 0 cm /Im0 Do Q
        // 注意: PDF 座標系は左下原点。画像は上下反転しているので height を負にするか cm で反転させる。
        // ここでは scale(1, -1) + translate(0, -heightPt) で下原点に合わせる
        PdfObject contentObj;
        contentObj.number = contentObjNumbers[i];
        contentObj.hasStream = true;
        contentObj.content = juce::String (u8"<< /Length 0 >>"); // Length は streamData サイズで後から計算
        contentObj.streamData.clear();
        {
            juce::MemoryOutputStream memOut;
            // q
            memOut.writeString (juce::String (u8"q\n"));
            // W = widthPt, H = heightPt を cm 行列で指定: [W 0 0 H 0 0]
            // 画像は上原点（JUCE描画）で作っているため、Y 軸反転が必要
            // cm: a b c d e f  ->  [a b 0] [c d 0] [e f 1]
            // ここでは [widthPt 0 0 -heightPt 0 heightPt] とする
            memOut.writeString (fmt (spec.widthPt) + juce::String (u8" 0 0 ") + fmt (-spec.heightPt) + juce::String (u8" 0 ") + fmt (spec.heightPt) + juce::String (u8" cm\n"));
            memOut.writeString (juce::String (u8"/Im0 Do\n"));
            memOut.writeString (juce::String (u8"Q\n"));
            
            const auto* data = memOut.getData();
            const auto size = memOut.getDataSize();
            contentObj.streamData.assign (static_cast<const std::uint8_t*> (data), static_cast<const std::uint8_t*> (data) + size);
        }
        objects.push_back (std::move (contentObj));

        // Image XObject
        PdfObject imageObj;
        imageObj.number = imageObjNumbers[i];
        imageObj.hasStream = true;
        imageObj.content = juce::String (u8"<< /Type /XObject /Subtype /Image /Width ")
                       + juce::String (widthPx)
                       + juce::String (u8" /Height ") + juce::String (heightPx)
                       + juce::String (u8" /ColorSpace /DeviceRGB /BitsPerComponent 8")
                       + juce::String (u8" /Filter /DCTDecode /Length 0 >>"); // Length は後で更新
        imageObj.streamData = std::move (jpegData);
        objects.push_back (std::move (imageObj));
    }

    return objects;
}

// PDF バイト列を書き出す（xref / trailer 含む）
bool writePdfToStream (const ObjectList& objects, juce::OutputStream& out)
{
    std::vector<std::int64_t> offsets; // 各オブジェクトのファイルオフセット
    offsets.resize (objects.size() + 1); // 1-origin

    // ヘッダ
    if (! out.writeString (pdfHeader))
        return false;

    // 各オブジェクトを書き出し、オフセットを記録
    for (size_t idx = 0; idx < objects.size(); ++idx)
    {
        const auto& obj = objects[idx];
        offsets[idx + 1] = out.getPosition();

        // "obj番号 0 obj\n"
        juce::String objHeader = juce::String (obj.number) + juce::String (u8" 0 obj\n");
        if (! out.writeString (objHeader))
            return false;

        // オブジェクト辞書
        juce::String dict = obj.content;

        // /Length が "0" のプレースホルダなら実サイズで置換
        if (obj.hasStream)
        {
            const auto len = juce::String ((int64_t) obj.streamData.size());
            // 単純に "/Length 0" を置換（/Length は必ず 1 回だけ出現する想定）
            dict = dict.replace (juce::String (u8"/Length 0"), juce::String (u8"/Length ") + len);
        }

        if (! out.writeString (dict + juce::String (u8"\n")))
            return false;

        if (obj.hasStream)
        {
            if (! out.writeString (juce::String (u8"stream\n")))
                return false;
            if (obj.streamData.size() > 0)
            {
                if (! out.write (obj.streamData.data(), obj.streamData.size()))
                    return false;
            }
            if (! out.writeString (juce::String (u8"\nendstream\n")))
                return false;
        }

        if (! out.writeString (juce::String (u8"endobj\n")))
            return false;
    }

    // xref テーブル
    const auto xrefStart = out.getPosition();
    if (! out.writeString (juce::String (u8"xref\n")))
        return false;
    if (! out.writeString (juce::String (0) + juce::String (u8" ") + juce::String ((int) objects.size() + 1) + juce::String (u8"\n")))
        return false;

    // オブジェクト 0 (free object)
    if (! out.writeString (juce::String (u8"0000000000 65535 f \n")))
        return false;

    // オブジェクト 1..N
    for (size_t i = 1; i < offsets.size(); ++i)
    {
        // 10桁オフセット + ' ' + 5桁世代番号(0) + ' n \n'
        juce::String offsetStr = juce::String (offsets[i]);
        // 左詰めで 10 文字
        while (offsetStr.length() < 10)
            offsetStr = juce::String (u8"0") + offsetStr;
        if (! out.writeString (offsetStr + juce::String (u8" 00000 n \n")))
            return false;
    }

    // trailer
    if (! out.writeString (juce::String (u8"trailer\n")))
        return false;
    juce::String trailerDict = juce::String (u8"<< /Size ") + juce::String ((int) objects.size() + 1)
                             + juce::String (u8" /Root 1 0 R >>");
    if (! out.writeString (trailerDict + juce::String (u8"\n")))
        return false;

    // startxref
    if (! out.writeString (juce::String (u8"startxref\n")))
        return false;
    if (! out.writeString (juce::String (xrefStart) + juce::String (u8"\n")))
        return false;

    // %%EOF
    if (! out.writeString (juce::String (u8"%%EOF\n")))
        return false;

    return true;
}

} // namespace

// ============================================================================
// writeRasterPdf
// ============================================================================
juce::String writeRasterPdf (const juce::File& destinationFile,
                             const PageSpec& spec,
                             const PagePainter& paintPage,
                             float dpi)
{
    // バリデーション
    if (spec.pageCount <= 0)
        return juce::String (u8"ページ数が無効です: ") + juce::String (spec.pageCount);

    if (! std::isfinite (spec.widthPt) || ! std::isfinite (spec.heightPt)
        || spec.widthPt <= 0.0f || spec.heightPt <= 0.0f)
        return juce::String (u8"ページサイズが無効です");

    if (spec.widthPt > 14400.0f || spec.heightPt > 14400.0f)
        return juce::String (u8"ページサイズが大きすぎます（PDF は各辺 14400 pt まで）");

    if (! paintPage)
        return juce::String (u8"ページ描画コールバックが設定されていません");

    if (destinationFile.getFullPathName().isEmpty())
        return juce::String (u8"保存先ファイル名が空です");

    if (dpi <= 0.0f || ! std::isfinite (dpi))
        return juce::String (u8"DPI が無効です");

    // PDF オブジェクト構築
    const ObjectList objects = buildPdfObjects (spec, paintPage, dpi);

    // 原子的に書き出し
    return exporters::writeFileAtomically (destinationFile,
        [&objects] (juce::OutputStream& out) -> bool
        {
            return writePdfToStream (objects, out);
        });
}

// ============================================================================
// writePngPages
// ============================================================================
juce::String writePngPages (const juce::File& destinationFile,
                            const PageSpec& spec,
                            const PagePainter& paintPage,
                            juce::Array<juce::File>& outFiles,
                            float dpi)
{
    // バリデーション（PDF と共通）
    if (spec.pageCount <= 0)
        return juce::String (u8"ページ数が無効です: ") + juce::String (spec.pageCount);

    if (! std::isfinite (spec.widthPt) || ! std::isfinite (spec.heightPt)
        || spec.widthPt <= 0.0f || spec.heightPt <= 0.0f)
        return juce::String (u8"ページサイズが無効です");

    if (spec.widthPt > 14400.0f || spec.heightPt > 14400.0f)
        return juce::String (u8"ページサイズが大きすぎます（PDF は各辺 14400 pt まで）");

    if (! paintPage)
        return juce::String (u8"ページ描画コールバックが設定されていません");

    if (destinationFile.getFullPathName().isEmpty())
        return juce::String (u8"保存先ファイル名が空です");

    if (dpi <= 0.0f || ! std::isfinite (dpi))
        return juce::String (u8"DPI が無効です");

    outFiles.clear();

    const juce::File parentDir = destinationFile.getParentDirectory();
    if (! parentDir.exists())
    {
        if (! parentDir.createDirectory())
            return juce::String (u8"出力ディレクトリを作成できませんでした: ") + parentDir.getFullPathName();
    }

    const juce::String stem = destinationFile.getFileNameWithoutExtension();
    const juce::String ext  = juce::String (u8".png");

    for (int i = 0; i < spec.pageCount; ++i)
    {
        juce::Image pageImage;
        if (! renderPageToImage (spec, paintPage, i, dpi, pageImage, true))
            return juce::String (u8"ページ ") + juce::String (i + 1) + juce::String (u8" の描画に失敗しました");

        juce::File outFile;
        if (spec.pageCount == 1)
        {
            outFile = destinationFile.withFileExtension (ext);
        }
        else
        {
            outFile = parentDir.getChildFile (stem + juce::String (u8"_p") + juce::String (i + 1) + ext);
        }

        const juce::String err = exporters::writePng (pageImage, outFile);
        if (err.isNotEmpty())
            return err;

        outFiles.add (outFile);
    }

    return {};
}

// ============================================================================
// writePdf (非 macOS フォールバック)
// ============================================================================
#if ! JUCE_MAC
juce::String writePdf (const juce::File& destinationFile,
                       const PageSpec& spec,
                       const PagePainter& paintPage)
{
    return writeRasterPdf (destinationFile, spec, paintPage, 200.0f);
}
#endif

} // namespace eeq::core::report_pdf