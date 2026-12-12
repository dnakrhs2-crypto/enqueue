#include "audio/CueFileInfo.h"

#include <cstring>
#include <map>

namespace gocue
{
namespace
{
// MPEG Layer III. The frame includes its header, side information, optional CRC and padding.
int frameBytes (const juce::uint8* header, int sampleRate)
{
    constexpr int rates[] = { 44100, 48000, 32000, 0 };
    constexpr int mpeg1[] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
    constexpr int lsf[] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
    const int version = (header[1] >> 3) & 3;
    if (header[0] != 0xff || (header[1] & 0xe6) != 0xe2 || version == 1)
        return 0;

    const int divisor = version == 3 ? 1 : (version == 2 ? 2 : 4);
    if (rates[(header[2] >> 2) & 3] / divisor != sampleRate)
        return 0;

    const int kbps = (version == 3 ? mpeg1 : lsf)[header[2] >> 4];
    return kbps > 0 ? (version == 3 ? 144000 : 72000) * kbps / sampleRate + ((header[2] >> 1) & 1) : 0;
}

juce::int64 countMp3Samples (const juce::File& file, int rate)
{
    // Keep JUCE's decoder and its reservoir / seek state untouched. Only read frame headers.
    juce::FileInputStream stream (file);
    if (! stream.openedOk() || rate <= 0)
        return 0;

    juce::BufferedInputStream in (stream, 65536);
    const auto size = in.getTotalLength();
    juce::int64 pos = 0;
    juce::uint8 id3[10];
    if (in.read (id3, 10) == 10 && std::memcmp (id3, "ID3", 3) == 0)
    {
        // ID3v2 stores its size in four seven-bit bytes, excluding the header.
        for (int i = 6; i < 10; ++i)
            pos = (pos << 7) | (id3[i] & 0x7f);
        pos += 10;
    }

    const bool mpeg1 = rate >= 32000;
    const auto searchEnd = pos + 32768;   // the decoder also accepts leading junk before the first frame
    juce::int64 frames = 0;
    bool first = true;
    while (pos + 4 <= size && in.setPosition (pos))
    {
        juce::uint8 header[4];
        if (in.read (header, 4) != 4)
            return 0;
        const int bytes = frameBytes (header, rate);
        if (bytes == 0 || pos + bytes > size)
        {
            if (! first || pos >= searchEnd)
                break;
            ++pos;
            continue;
        }

        if (first)
        {
            first = false;
            const bool mono = (header[3] >> 6) == 3;
            const int tag = 4 + (mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17));
            juce::uint8 data[12];
            if (bytes >= tag + 12 && in.setPosition (pos + tag) && in.read (data, 12) == 12
                && (std::memcmp (data, "Xing", 4) == 0 || std::memcmp (data, "Info", 4) == 0))
            {
                if ((data[7] & 1) != 0 && juce::ByteOrder::bigEndianInt (data + 8) > 0)
                    return 0;   // JUCE already has the frame count
                pos += bytes;   // a tag without a count is still not an audio frame
                continue;
            }
        }

        ++frames;
        pos += bytes;
    }

    return frames * (mpeg1 ? 1152 : 576);
}

juce::int64 mp3Samples (const juce::File& file, int rate)
{
    // Opening the same recording for the waveform, analysis and every GO must not walk it again.
    struct Entry { juce::int64 size, modified, samples; };
    static juce::CriticalSection lock;
    static std::map<juce::String, Entry> cache;
    const auto size = file.getSize();
    const auto modified = file.getLastModificationTime().toMilliseconds();
    const auto& path = file.getFullPathName();
    {
        const juce::ScopedLock sl (lock);
        const auto it = cache.find (path);
        if (it != cache.end() && it->second.size == size && it->second.modified == modified)
            return it->second.samples;
    }

    const auto samples = countMp3Samples (file, rate);
    if (samples > 0)
    {
        const juce::ScopedLock sl (lock);
        cache[path] = { size, modified, samples };
    }
    return samples;
}
}

std::unique_ptr<juce::AudioFormatReader> openCueReader (juce::AudioFormatManager& formats, const juce::File& file)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader != nullptr && file.hasFileExtension ("mp3"))
        if (const auto samples = mp3Samples (file, (int) reader->sampleRate); samples > 0)
            reader->lengthInSamples = samples;
    return reader;
}

} // namespace gocue
