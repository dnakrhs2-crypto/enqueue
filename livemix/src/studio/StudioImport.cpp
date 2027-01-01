#include "StudioImport.h"
#include "StudioAudio.h"
#include "../Localisation.h"
#include "audio/HighQualityResampler.h"
#if JUCE_WINDOWS
 #include "audio/MediaFoundationAudioFormat.h"
#endif
#include <cmath>
#include <limits>

namespace gocue::livemix::studio
{
namespace
{
void registerFormats (juce::AudioFormatManager& formats)
{
    formats.registerBasicFormats(); // Includes CoreAudioFormat and its system extensions on macOS.
   #if JUCE_WINDOWS
    if (MediaFoundationAudioFormat::isAvailable())
        formats.registerFormat (new MediaFoundationAudioFormat(), false);
   #endif
}

// r8brain can pull past EOF for its filter tail. Propagate decoder failures separately from that silence.
class ImportSource final : public juce::AudioSource
{
public:
    explicit ImportSource (juce::AudioFormatReader& r) : reader (r) {}
    void prepareToPlay (int, double) override {}
    void releaseResources() override {}
    void getNextAudioBlock (const juce::AudioSourceChannelInfo& block) override
    {
        block.clearActiveBufferRegion();
        const int n = static_cast<int> (std::min<Frames> (block.numSamples, reader.lengthInSamples - cursor));
        if (n > 0 && ok)
        {
            ok = reader.read (block.buffer, block.startSample, n, cursor, true, true);
            cursor += n;
        }
    }
    bool ok = true;
private:
    juce::AudioFormatReader& reader;
    Frames cursor = 0;
};

// A WAV or AIFF holds at most its own size in frames. A stream written to a pipe never fills in its data size (FFmpeg
// leaves 0xFFFFFFFF: four hours at 48 kHz 24-bit stereo) and a copy cut short still claims what it lost; JUCE reads
// the missing part as silence, so the header's length would bury the lane in it.
Frames framesInFile (const juce::AudioFormatReader& reader, const juce::File& file)
{
    static const auto wav = juce::WavAudioFormat().getFormatName(), aiff = juce::AiffAudioFormat().getFormatName();
    const auto bytesPerFrame = static_cast<juce::int64> (reader.numChannels) * reader.bitsPerSample / 8;
    if ((reader.getFormatName() != wav && reader.getFormatName() != aiff) || bytesPerFrame <= 0)
        return reader.lengthInSamples;
    return std::min<Frames> (reader.lengthInSamples, file.getSize() / bytesPerFrame);
}

bool convertFile (juce::AudioFormatManager& formats, const juce::File& file, const juce::File& folder,
                  const std::set<juce::File>& reserved, double rate, Clip& clip, const std::function<bool (double)>& progress)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (! reader || reader->numChannels == 0 || reader->sampleRate <= 0 || reader->lengthInSamples <= 0)
        return false;
    const double length = static_cast<double> (framesInFile (*reader, file)) * rate / reader->sampleRate;
    if (! std::isfinite (length) || length >= static_cast<double> (std::numeric_limits<Frames>::max())) return false;
    clip.length = clip.fileLength = std::llround (length);
    if (clip.length <= 0 || clip.position > std::numeric_limits<Frames>::max() - clip.length) return false;

    clip.fileChannels = static_cast<int> (std::min (2u, reader->numChannels));
    clip.name = file.getFileNameWithoutExtension();
    clip.file = audio::availableCopy (folder, clip.name, ".wav", reserved);
    ImportSource input (*reader);
    HighQualityResampler converter (input, clip.fileChannels, reader->sampleRate);
    converter.setDeviceRate (rate);
    constexpr int blockSize = 4096;
    converter.prepareToPlay (blockSize, rate);
    juce::AudioBuffer<float> block (clip.fileChannels, blockSize);
    audio::WaveWriter writer;
    bool ok = folder.createDirectory().wasOk() && writer.open (clip.file, rate, clip.fileChannels);
    while (ok && writer.frames() < clip.length && progress (static_cast<double> (writer.frames()) / clip.length))
    {
        const int n = static_cast<int> (std::min<Frames> (blockSize, clip.length - writer.frames()));
        converter.getNextAudioBlock ({ &block, 0, n });
        ok = input.ok && writer.write (block.getReadPointer (0), block.getReadPointer (clip.fileChannels - 1), n);
    }
    ok = writer.close() && ok && writer.frames() == clip.length;
    if (! ok && writer.createdFile()) clip.file.deleteFile();
    return ok;
}
}

juce::String StudioImport::wildcard()
{
    juce::AudioFormatManager formats;
    registerFormats (formats);
    return formats.getWildcardForAllFormats();
}

StudioImport::~StudioImport()
{
    for (const auto& take : takes)
        if (take.second.file != juce::File()) take.second.file.deleteFile();
}

void StudioImport::convert (const juce::Array<juce::File>& files, const std::vector<juce::Uuid>& rows,
                            const juce::File& folder, const std::function<void (int)>& progress,
                            const std::function<void (const juce::String&)>& warn)
{
    progress (0);
    const auto report = [&] (const juce::String& message)
    {
        warnings.add (message);
        warn (message);
    };
    juce::AudioFormatManager formats;
    registerFormats (formats);
    const int count = static_cast<int> (rows.size());
    if (files.size() > count)
        report (trf ("트랙이 모자라 {0}개 파일은 불러오지 않았습니다.", juce::String (files.size() - count)));
    int lastPercent = 0;
    for (int i = 0; i < count && ! cancelled; ++i)
    {
        Clip clip;
        clip.position = position;
        const bool ok = convertFile (formats, files[i], folder, reserved, sampleRate, clip, [&] (double fraction)
        {
            const int percent = static_cast<int> (100.0 * (i + fraction) / count);
            if (percent != lastPercent) progress (lastPercent = percent);
            return ! cancelled.load();
        });
        if (ok) takes.emplace_back (rows[static_cast<size_t> (i)], std::move (clip));
        else if (! cancelled) report (trf ("오디오를 불러올 수 없습니다. {0}", files[i].getFullPathName()));
    }
    if (! cancelled) progress (100);
}

bool StudioImport::placeIn (Session& session)
{
    bool placed = false;
    for (auto& [row, clip] : takes)
        if (Edit::placeTake (session, row, clip))
        {
            clip.file = juce::File();
            placed = true;
        }
    if (placed) session.sampleRate = sampleRate;
    return placed;
}
}
