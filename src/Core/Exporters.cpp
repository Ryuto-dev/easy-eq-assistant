#include "Exporters.h"

#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace eeq::core::exporters
{

namespace
{
// Windows の日本語ユーザー名など非ASCIIパスでも確実に書けるよう、
// juce::FileOutputStream を使う（std::ofstream に narrow 文字列を渡すと
// ANSI コードページ解釈で非ASCIIパスが壊れる）。BOM 付き UTF-8 にすると
// Excel でも文字化けしない
class TextFileWriter
{
public:
    // 一時ファイルに書き、finalize() で対象と差し替える（issue #120: 同名に書き出すと
    // 既存ファイルの末尾へ追記されて CSV/REW が壊れていた）。
    // writeBom = false は REW 用（P-4: BOM があると REW が先頭の * コメント行を読めない）
    explicit TextFileWriter (const juce::File& fileToWrite, bool writeBom = true)
        : target (fileToWrite), temp (fileToWrite)
    {
        stream = temp.getFile().createOutputStream();

        if (stream != nullptr && stream->openedOk())
        {
            ok = true;

            if (writeBom)
            {
                const unsigned char bom[] = { 0xEF, 0xBB, 0xBF };
                ok = stream->write (bom, 3);
            }
        }
    }

    bool isOpen() const noexcept { return ok; }

    void writeLine (const std::string& line)
    {
        if (stream != nullptr && ok)
            ok = stream->write (line.data(), (size_t) line.size());
    }

    bool finalize()
    {
        if (stream == nullptr || ! ok)
            return false;

        stream->flush();
        const auto wasOk = stream->getStatus().wasOk();
        stream.reset();
        return wasOk && temp.overwriteTargetFileWithTemporary();
    }

private:
    juce::File target;
    juce::TemporaryFile temp;
    std::unique_ptr<juce::FileOutputStream> stream;
    bool ok = false;
};

std::string doubleToStdString (double value, int decimals)
{
    std::ostringstream s;
    // OS のロケールによって小数点が "," になると CSV/REW が壊れるので必ず "." にする（P-4）
    s.imbue (std::locale::classic());
    s << std::fixed << std::setprecision (decimals) << value;
    return s.str();
}

// 書き出し可能な測定データか（P-4: 壊れたフレームで 0 除算・範囲外参照をしない）
bool frameIsWritable (const eeq::dsp::SpectrumFrame& frame) noexcept
{
    return frame.fftSize > 0 && frame.sampleRate > 0.0 && frame.magnitudeDb.size() >= 2;
}

// 添字 k の値。配列が短い壊れたデータでも範囲外参照せず 0 を返す
float valueAt (const std::vector<float>& values, size_t index) noexcept
{
    return index < values.size() ? values[index] : 0.0f;
}
} // namespace

juce::String writeSnapshotCsv (const eeq::dsp::SpectrumFrame& frame, const juce::File& file)
{
    if (! frameIsWritable (frame))
        return juce::String (u8"書き出せる測定データがありません: ") + file.getFullPathName();

    TextFileWriter writer (file);

    if (! writer.isOpen())
        return juce::String (u8"ファイルに書き込めませんでした: ") + file.getFullPathName();

    writer.writeLine ("frequency_hz,magnitude_db,phase_deg,coherence\n");

    const auto halfBins = (int) frame.magnitudeDb.size();
    const auto binWidth = frame.sampleRate / (double) frame.fftSize;

    for (int k = 1; k < halfBins; ++k)
    {
        const auto freq = (double) k * binWidth;

        if (freq < 10.0 || freq > 24000.0)
            continue;

        writer.writeLine (doubleToStdString (freq, 2) + ","
                          + doubleToStdString (frame.magnitudeDb[(size_t) k], 3) + ","
                          + doubleToStdString (valueAt (frame.phaseDeg, (size_t) k), 3) + ","
                          + doubleToStdString (valueAt (frame.coherence, (size_t) k), 4) + "\n");
    }

    return writer.finalize() ? juce::String()
                             : juce::String (u8"ファイルへの書き込みに失敗しました: ") + file.getFullPathName();
}

juce::String writeSnapshotRewText (const eeq::dsp::SpectrumFrame& frame, const juce::String& curveName,
                                   const juce::File& file)
{
    if (! frameIsWritable (frame))
        return juce::String (u8"書き出せる測定データがありません: ") + file.getFullPathName();

    // REW は先頭の * コメント行を BOM なしで期待する（P-4）
    TextFileWriter writer (file, false);

    if (! writer.isOpen())
        return juce::String (u8"ファイルに書き込めませんでした: ") + file.getFullPathName();

    writer.writeLine ("* Easy EQ Assistant\n");
    writer.writeLine ("* " + curveName.toStdString() + "\n");
    writer.writeLine ("* Frequency (Hz)\tLevel (dB)\tPhase (deg)\n\n");

    const auto halfBins = (int) frame.magnitudeDb.size();
    const auto binWidth = frame.sampleRate / (double) frame.fftSize;

    for (int k = 1; k < halfBins; ++k)
    {
        const auto freq = (double) k * binWidth;

        if (freq < 10.0 || freq > 24000.0)
            continue;

        writer.writeLine (doubleToStdString (freq, 2) + "\t"
                          + doubleToStdString (frame.magnitudeDb[(size_t) k], 3) + "\t"
                          + doubleToStdString (valueAt (frame.phaseDeg, (size_t) k), 3) + "\n");
    }

    return writer.finalize() ? juce::String()
                             : juce::String (u8"ファイルへの書き込みに失敗しました: ") + file.getFullPathName();
}

juce::String writeFileAtomically (const juce::File& file, const std::function<bool (juce::OutputStream&)>& writeBody)
{
    juce::TemporaryFile temp (file);

    {
        std::unique_ptr<juce::FileOutputStream> stream (temp.getFile().createOutputStream());

        if (stream == nullptr || ! stream->openedOk())
            return juce::String (u8"ファイルに書き込めませんでした: ") + file.getFullPathName();

        if (! writeBody (*stream))
            return juce::String (u8"ファイルへの書き込みに失敗しました: ") + file.getFullPathName();

        stream->flush();

        if (! stream->getStatus().wasOk())
            return juce::String (u8"ファイルへの書き込みに失敗しました: ") + file.getFullPathName()
                 + " (" + stream->getStatus().getErrorMessage() + ")";
    }

    if (! temp.overwriteTargetFileWithTemporary())
        return juce::String (u8"ファイルを置き換えられませんでした: ") + file.getFullPathName();

    return {};
}

juce::String writePng (const juce::Image& image, const juce::File& file)
{
    return writeFileAtomically (file, [&image] (juce::OutputStream& out)
    {
        juce::PNGImageFormat png;
        return png.writeImageToStream (image, out);
    });
}

juce::String writeImpulseResponseWav (const eeq::dsp::ImpulseResponse& ir, const juce::File& file)
{
    if (ir.samples.empty())
        return juce::String (u8"インパルス応答がありません");

    juce::TemporaryFile temp (file);

    {
        auto stream = std::make_unique<juce::FileOutputStream> (temp.getFile());

        if (! stream->openedOk())
            return juce::String (u8"ファイルに書き込めませんでした: ") + file.getFullPathName();

        juce::WavAudioFormat wavFormat;
        auto* rawStream = stream.get();
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wavFormat.createWriterFor (rawStream, ir.sampleRate, 1, 32, {}, 0));

        if (writer == nullptr)
            return juce::String (u8"WAV を作成できませんでした: ") + file.getFullPathName(); // stream は unique_ptr が解放する

        stream.release(); // 以降は writer が所有する

        const auto* samples = ir.samples.data();

        if (! writer->writeFromFloatArrays (&samples, 1, (int) ir.samples.size()))
            return juce::String (u8"ファイルへの書き込みに失敗しました: ") + file.getFullPathName();
    } // writer の破棄でヘッダを確定して閉じる

    if (! temp.overwriteTargetFileWithTemporary())
        return juce::String (u8"ファイルを置き換えられませんでした: ") + file.getFullPathName();

    return {};
}

juce::String writeEQProposalCsv (const std::vector<eeq::dsp::peq::Band>& bands, const juce::File& file,
                                  const eeq::dsp::geq::Settings* geq)
{
    TextFileWriter writer (file);

    if (! writer.isOpen())
        return juce::String (u8"ファイルに書き込めませんでした: ") + file.getFullPathName();

    writer.writeLine ("type,frequency_hz,gain_db,q,enabled\n");

    for (const auto& band : bands)
    {
        const char* type = "bell";

        switch (band.type)
        {
            case eeq::dsp::peq::Band::Type::bell: type = "bell"; break;
            case eeq::dsp::peq::Band::Type::lowShelf: type = "low_shelf"; break;
            case eeq::dsp::peq::Band::Type::highShelf: type = "high_shelf"; break;
            case eeq::dsp::peq::Band::Type::lowPass: type = "low_pass"; break;
            case eeq::dsp::peq::Band::Type::highPass: type = "high_pass"; break;
        }

        writer.writeLine (std::string (type) + ","
                          + doubleToStdString (band.frequency, 2) + ","
                          + doubleToStdString (band.gainDb, 3) + ","
                          + doubleToStdString (band.q, 3) + ","
                          + (band.enabled ? "1" : "0") + "\n");
    }

    if (geq != nullptr && geq->hasActiveBands())
    {
        for (size_t i = 0; i < (size_t) eeq::dsp::geq::kBandCount; ++i)
        {
            const double g = geq->gainsDb[i];
            if (std::abs (g) < 0.05)
                continue;

            const double q = eeq::dsp::geq::qForBand (geq->topology, g);
            writer.writeLine ("geq_31band,"
                              + doubleToStdString (eeq::dsp::geq::kFrequencies[i], 2) + ","
                              + doubleToStdString (g, 3) + ","
                              + doubleToStdString (q, 3) + ",1\n");
        }
    }

    return writer.finalize() ? juce::String()
                             : juce::String (u8"ファイルへの書き込みに失敗しました: ") + file.getFullPathName();
}

juce::String writeEQProposalText (const std::vector<eeq::dsp::peq::Band>& bands, const juce::File& file,
                                   const eeq::dsp::geq::Settings* geq)
{
    TextFileWriter writer (file);

    if (! writer.isOpen())
        return juce::String (u8"ファイルに書き込めませんでした: ") + file.getFullPathName();

    writer.writeLine (juce::String (u8"Easy EQ Assistant - 補正EQ案\n").toStdString());
    writer.writeLine (juce::String (u8"（参考値。ミキサーへの手入力用の控えです）\n\n").toStdString());

    int index = 1;

    for (const auto& band : bands)
    {
        const char* type = "Bell";

        switch (band.type)
        {
            case eeq::dsp::peq::Band::Type::bell: type = "Bell"; break;
            case eeq::dsp::peq::Band::Type::lowShelf: type = "LowShelf"; break;
            case eeq::dsp::peq::Band::Type::highShelf: type = "HighShelf"; break;
            case eeq::dsp::peq::Band::Type::lowPass: type = "LPF"; break;
            case eeq::dsp::peq::Band::Type::highPass: type = "HPF"; break;
        }

        writer.writeLine ("CH? EQ" + std::to_string (index) + ": " + type
                          + "  " + juce::String (band.frequency, 1).toStdString() + " Hz"
                          + "  " + (band.gainDb > 0 ? "+" : "") + juce::String (band.gainDb, 2).toStdString() + " dB"
                          + "  Q=" + juce::String (band.q, 2).toStdString()
                          + (band.enabled ? "" : "  (OFF)") + "\n");

        ++index;
    }

    const bool hasGeq = geq != nullptr && geq->hasActiveBands();
    if (bands.empty() && ! hasGeq)
        writer.writeLine (juce::String (u8"（帯域なし）\n").toStdString());

    if (hasGeq)
    {
        const char* topoName = geq->topology == eeq::dsp::geq::Topology::constantQ ? "Constant-Q" : "Proportional-Q";
        writer.writeLine (juce::String (u8"\n--- ミキサー GEQ (31バンド / ").toStdString() + topoName + ") ---\n");
        for (size_t i = 0; i < (size_t) eeq::dsp::geq::kBandCount; ++i)
        {
            const double g = geq->gainsDb[i];
            if (std::abs (g) < 0.05)
                continue;

            writer.writeLine ("  " + std::string (eeq::dsp::geq::kLabels[i]) + " Hz: "
                              + (g > 0.0 ? "+" : "") + juce::String (g, 1).toStdString() + " dB\n");
        }
    }

    return writer.finalize() ? juce::String()
                             : juce::String (u8"ファイルへの書き込みに失敗しました: ") + file.getFullPathName();
}

bool createSplLogCsv (const juce::File& file)
{
    if (! file.getParentDirectory().exists())
        file.getParentDirectory().createDirectory();

    TextFileWriter writer (file);

    if (! writer.isOpen())
        return false;

    writer.writeLine ("time,spl_db,leq_1min_db,leq_15min_db,leq_session_db,peak_db\n");
    return writer.finalize();
}

bool appendSplLogLine (const juce::File& file, const juce::String& timeText,
                       double splDb, double leq1min, double leq15min, double leqSession, double peakDb)
{
    // 追記は juce::FileOutputStream の末尾へ（非ASCIIパス対応）
    juce::FileOutputStream stream (file);

    if (! stream.openedOk())
        return false;

    stream.setPosition (file.getSize());
    stream.write (timeText.toUTF8(), (size_t) timeText.getNumBytesAsUTF8());

    const auto appendField = [&stream] (double value, const char* separator)
    {
        const auto text = juce::String (value, 2).toStdString();
        stream.write (separator, std::string (separator).size());
        stream.write (text.data(), text.size());
    };

    appendField (splDb, ",");
    appendField (leq1min, ",");
    appendField (leq15min, ",");
    appendField (leqSession, ",");
    appendField (peakDb, ",");
    stream.write ("\n", 1);

    stream.flush();
    return stream.getStatus().wasOk();
}

} // namespace eeq::core::exporters
