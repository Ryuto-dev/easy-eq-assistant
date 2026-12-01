// macOS 専用: CoreGraphics を使ったマルチページベクタ PDF 書き出し（仕様 6.4 出力バックエンド）。
// 外部依存ゼロ。CGPDFContextCreateWithURL で一時ファイルへ直接描き、成功後に
// destinationFile へ原子的に差し替える（exporters::writeFileAtomically と同じ
// 「一時ファイル → moveFileTo」パターン）。
//
// 重要規約: Apple フレームワークは Core/JuceModules.h より必ず先に include する
// （後から読むと MacTypes.h の Point などが juce::Point と衝突してコンパイルエラーになる）。
#import <CoreGraphics/CoreGraphics.h>
#import <CoreFoundation/CoreFoundation.h>

#include "ReportPdfBackend.h"

#include "Exporters.h"

#include <cmath>

// juce::CoreGraphicsContext の宣言はモジュール内部ヘッダにある。公開ヘッダの
// juce_graphics.h は JUCE_GRAPHICS_INCLUDE_COREGRAPHICS_HELPERS が定義されている
// ときにしか取り込まない（juce::CFUniquePtr も同様に juce_core の内部ヘッダ）。
// どちらも宣言のみのヘッダなので、アプリ側から直接 include して安全。
#include <juce_core/native/juce_CFHelpers_mac.h>
#include <juce_graphics/native/juce_CoreGraphicsContext_mac.h>

namespace eeq::core::report_pdf
{

namespace
{

// 無効な指定は PDF を作らずにエラー文字列で弾く（pageCount 0・0 以下の寸法・非有限値など）
juce::String validateSpec (const PageSpec& spec, const juce::File& destinationFile, const PagePainter& paintPage)
{
    if (spec.pageCount <= 0)
        return juce::String (u8"ページ数が無効です: ") + juce::String (spec.pageCount);

    if (! std::isfinite (spec.widthPt) || ! std::isfinite (spec.heightPt)
        || spec.widthPt <= 0.0f || spec.heightPt <= 0.0f)
        return juce::String (u8"ページサイズが無効です");

    // PDF 仕様のページ寸法上限（14400 pt = 200 インチ）
    if (spec.widthPt > 14400.0f || spec.heightPt > 14400.0f)
        return juce::String (u8"ページサイズが大きすぎます（PDF は各辺 14400 pt まで）");

    if (! paintPage)
        return juce::String (u8"ページ描画コールバックが設定されていません");

    if (destinationFile.getFullPathName().isEmpty())
        return juce::String (u8"保存先ファイル名が空です");

    return {};
}

juce::CFUniquePtr<CFStringRef> createCFString (const juce::String& text)
{
    return juce::CFUniquePtr<CFStringRef> (
        CFStringCreateWithBytes (kCFAllocatorDefault,
                                 reinterpret_cast<const UInt8*> (text.toRawUTF8()),
                                 (CFIndex) text.getNumBytesAsUTF8(),
                                 kCFStringEncodingUTF8, /* externalRepresentation */ false));
}

// タイトル・著者を PDF 文書情報（DocumentInfo）として埋め込む
juce::CFUniquePtr<CFDictionaryRef> createAuxiliaryInfo (const PageSpec& spec)
{
    const juce::CFUniquePtr<CFStringRef> title (createCFString (spec.title));
    const juce::CFUniquePtr<CFStringRef> author (createCFString (spec.author));

    const void* keys[]   { kCGPDFContextTitle, kCGPDFContextAuthor };
    const void* values[] { title.get(), author.get() };

    return juce::CFUniquePtr<CFDictionaryRef> (
        CFDictionaryCreate (kCFAllocatorDefault, values, keys, 2,
                            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
}

} // namespace

juce::String writePdf (const juce::File& destinationFile, const PageSpec& spec, const PagePainter& paintPage)
{
    if (const auto error = validateSpec (spec, destinationFile, paintPage); error.isNotEmpty())
        return error;

    // 一時ファイルへ描いてから対象へ原子的に差し替える
    const juce::TemporaryFile temp (destinationFile);

    if (const auto parent = destinationFile.getParentDirectory(); ! parent.exists())
        parent.createDirectory();

    const juce::CFUniquePtr<CFStringRef> tempPath (createCFString (temp.getFile().getFullPathName()));

    if (tempPath == nullptr)
        return juce::String (u8"一時ファイルのパスを作成できませんでした: ") + destinationFile.getFullPathName();

    const juce::CFUniquePtr<CFURLRef> tempUrl (
        CFURLCreateWithFileSystemPath (kCFAllocatorDefault, tempPath.get(),
                                       kCFURLPOSIXPathStyle, /* isDirectory */ false));

    if (tempUrl == nullptr)
        return juce::String (u8"一時ファイルの URL を作成できませんでした: ") + destinationFile.getFullPathName();

    const CGRect mediaBox = CGRectMake (0.0, 0.0, (CGFloat) spec.widthPt, (CGFloat) spec.heightPt);
    const juce::CFUniquePtr<CFDictionaryRef> auxInfo (createAuxiliaryInfo (spec));

    CGContextRef pdfContext = CGPDFContextCreateWithURL (tempUrl.get(), &mediaBox, auxInfo.get());

    if (pdfContext == nullptr)
        return juce::String (u8"PDF コンテキストを作成できませんでした: ") + destinationFile.getFullPathName();

    // RAII ガード: 抜けるときに必ず close（ファイルを確定・フラッシュ）してから解放する。
    // CoreGraphicsContext がコンテキストを 1 度 retain / release するため、ここでの
    // CGContextRelease で所有カウントがちょうど 0 になる。
    struct PdfContextGuard
    {
        CGContextRef context = nullptr;

        explicit PdfContextGuard (CGContextRef c) : context (c) {}
        ~PdfContextGuard() { CGPDFContextClose (context); CGContextRelease (context); }

        PdfContextGuard (const PdfContextGuard&) = delete;
        PdfContextGuard& operator= (const PdfContextGuard&) = delete;
    };

    {
        PdfContextGuard guard { pdfContext };

        for (int i = 0; i < spec.pageCount; ++i)
        {
            CGPDFContextBeginPage (pdfContext, nullptr);

            {
                // flipHeight にはページの高さ（ポイント）を渡す（JUCE は上原点、CoreGraphics は下原点）。
                // CoreGraphicsContext はスコープを抜けるとコンテキストを release するので、
                // ページを閉じる（EndPage）より先に破棄する。
                juce::CoreGraphicsContext cgContext (pdfContext, spec.heightPt);
                juce::Graphics g (cgContext);
                paintPage (g, i, { 0.0f, 0.0f, spec.widthPt, spec.heightPt });
            }

            CGPDFContextEndPage (pdfContext);
        }
    } // ここで PDF を確定してから置き換えへ進む

    if (! temp.overwriteTargetFileWithTemporary())
        return juce::String (u8"ファイルを置き換えられませんでした: ") + destinationFile.getFullPathName();

    return {};
}

} // namespace eeq::core::report_pdf
