#include "StudioAudio.h"
#include "../recording/WavSink.h"
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace gocue::livemix::studio::audio
{
std::unique_ptr<juce::AudioFormatReader> openWave (const juce::File& file)
{
    auto input = file.createInputStream();
    if (! input) return {};
    juce::WavAudioFormat format;
    return std::unique_ptr<juce::AudioFormatReader> (format.createReaderFor (input.release(), true));
}

juce::String fileStem (const juce::String& name)
{
    juce::String stem;
    const juce::String forbidden ("<>:\"/\\|?*");
    for (auto c : name)
        stem += c < 32 || forbidden.containsChar (c) ? juce::juce_wchar ('_') : c;
    stem = stem.trim().trimCharactersAtEnd (". ").substring (0, 200);
    if (stem.isEmpty()) return "Track";
    const auto base = stem.upToFirstOccurrenceOf (".", false, false).toUpperCase();
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL"
        || (base.length() == 4 && (base.startsWith ("COM") || base.startsWith ("LPT"))
            && juce::CharacterFunctions::isDigit (base[3])))
        stem = "_" + stem;
    return stem;
}

void collectFiles (const Session& session, std::set<juce::File>& files)
{
    for (const auto& track : session.tracks)
        for (const auto& clip : track.clips) files.insert (clip.file);
}

juce::File availableCopy (const juce::File& folder, const juce::String& name, const juce::String& extension,
                          const std::set<juce::File>& reserved)
{
   #if JUCE_MAC
    // Import and Save As share these paths. Session files interpret a backslash as a directory separator.
    const auto stem = fileStem (name);
   #else
    const auto& stem = name;
   #endif
    auto path = folder.getNonexistentChildFile (stem, extension, true);
    if (reserved.count (path) == 0) return path;
    for (int number = 2; ; ++number)
    {
        path = folder.getChildFile (stem + "(" + juce::String (number) + ")" + extension);
        if (reserved.count (path) == 0 && ! path.exists()) return path;
    }
}

namespace
{
// Keep the exclusive handle from name reservation through the final header. JUCE can still
// seek back and write the length of the completed PCM blocks after a disk-full data write.
#if JUCE_MAC
using WaveOutput = recording::RecordingRecovery::Stream;
#else
class WaveOutput final : public juce::OutputStream
{
public:
    WaveOutput (const juce::File& file, bool& status) : ok (status)
    {
        handle = CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_WRITE, FILE_SHARE_READ,
                              nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        ok = handle != INVALID_HANDLE_VALUE;
    }
    ~WaveOutput() override
    {
        if (handle != INVALID_HANDLE_VALUE)
        {
            flush();
            if (! CloseHandle (handle)) ok = false;
        }
    }
    bool write (const void* bytes, size_t n) override
    {
        DWORD done = 0;
        const bool success = n <= MAXDWORD && WriteFile (handle, bytes, static_cast<DWORD> (n), &done, nullptr) && done == n;
        position += done;
        if (! success) ok = false;
        return success;
    }
    juce::int64 getPosition() override { return position; }
    bool setPosition (juce::int64 pos) override
    {
        LARGE_INTEGER offset;
        offset.QuadPart = pos;
        if (! SetFilePointerEx (handle, offset, nullptr, FILE_BEGIN)) { ok = false; return false; }
        position = pos;
        return true;
    }
    void flush() override { if (! FlushFileBuffers (handle)) ok = false; }
private:
    HANDLE handle = INVALID_HANDLE_VALUE;
    bool& ok;
    juce::int64 position = 0;
};
#endif

float gain (const Clip& c, Frames pos) noexcept
{
    if (pos < c.fadeIn)
        return c.fadeIn == 1 ? 0.0f : static_cast<float> (static_cast<double> (pos) / static_cast<double> (c.fadeIn - 1));
    const auto remaining = c.length - 1 - pos;
    if (remaining < c.fadeOut)
        return c.fadeOut == 1 ? 0.0f : static_cast<float> (static_cast<double> (remaining) / static_cast<double> (c.fadeOut - 1));
    return 1.0f;
}
}

bool TrackReader::add (Frames start, int count, juce::AudioBuffer<float>& sum)
{
    auto it = std::lower_bound (track.clips.begin(), track.clips.end(), start,
                                [] (const Clip& c, Frames f) { return c.end() <= f; });
    failed.reset();
    for (; it != track.clips.end() && it->position < start + count; ++it)
    {
        const auto& c = *it;
        const auto first = std::max (start, c.position);
        const auto n = static_cast<int> (std::min (start + count, c.end()) - first);
        const auto pos = first - c.position;
        if (current != c.file || ! reader)
        {
            current = c.file;
            reader = openWave (current);
        }
        scratch.setSize (c.fileChannels, n, false, false, true);
        if (! reader || c.sourceStart + pos + n > reader->lengthInSamples
            || ! reader->read (&scratch, 0, n, c.sourceStart + pos, true, true))
        {
            if (! failed) failed = c.file;
            continue;
        }
        const auto* left = scratch.getReadPointer (0);
        const auto* right = scratch.getReadPointer (c.fileChannels - 1);
        const auto offset = static_cast<int> (first - start);
        auto* l = sum.getWritePointer (0, offset);
        auto* r = sum.getNumChannels() == 2 ? sum.getWritePointer (1, offset) : nullptr;
        for (int i = 0; i < n; ++i)
        {
            const auto level = gain (c, pos + i);
            if (r)
            {
                l[i] += left[i] * level;
                r[i] += right[i] * level;
            }
            else
                l[i] += (left[i] + right[i]) * 0.5f * level;
        }
    }
    return ! failed;
}

bool WaveWriter::open (const juce::File& file, double rate, int channelCount)
{
    channels = channelCount;
    std::unique_ptr<juce::OutputStream> fileStream = std::make_unique<WaveOutput> (file, ioOk);
    if (! ioOk) return false;
    created = true;
    stream = fileStream.get();
    juce::WavAudioFormat format;
    writer = format.createWriterFor (fileStream, juce::AudioFormatWriterOptions().withSampleRate (rate)
        .withNumChannels (channels).withBitsPerSample (24));
    return checkpoint();
}
bool WaveWriter::write (const float* left, const float* right, int n)
{
    const float* in[] { left, right };
    const int* data[3] {};
    std::uint64_t clipped = 0;
    for (int ch = 0; ch < channels; ++ch)
    {
        auto& buf = pcm[static_cast<size_t> (ch)];
        buf.resize (static_cast<size_t> (n));
        for (int i = 0; i < n; ++i)
            buf[static_cast<size_t> (i)] = recording::WavSink::quantize (in[ch][i], clipped) * 256;
        data[ch] = buf.data();
    }
    if (! writer->write (data, n) || ! ioOk) return false;
    written += n;
    return true;
}
bool WaveWriter::checkpoint()
{
    if (! writer || ! writer->flush()) return false;
    stream->flush();
    return ioOk;
}
bool WaveWriter::close()
{
    writer.reset();
    stream = nullptr;
    return ioOk;
}
}
