#pragma once

#include "StudioModel.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <optional>
#include <set>

namespace gocue::livemix::studio::audio
{
juce::String fileStem (const juce::String&);
void collectFiles (const Session&, std::set<juce::File>&);
juce::File availableCopy (const juce::File& folder, const juce::String& stem, const juce::String& extension,
                          const std::set<juce::File>& reserved);
std::unique_ptr<juce::AudioFormatReader> openWave (const juce::File&);

// Sequential disk reader for one track. Playback read-ahead and export use the same clip edges and gain law.
class TrackReader
{
public:
    explicit TrackReader (const Track& t) : track (t) {}
    bool add (Frames start, int count, juce::AudioBuffer<float>& sum);
    const juce::File& failedFile() const noexcept { return *failed; }
private:
    Track track;
    juce::File current;
    std::optional<juce::File> failed;
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::AudioBuffer<float> scratch;
};

class WaveWriter
{
public:
    WaveWriter() = default;
    ~WaveWriter() { close(); }
    bool open (const juce::File&, double rate, int channelCount);
    bool write (const float* left, const float* right, int count);
    bool checkpoint();
    bool close();
    Frames frames() const noexcept { return written; }
    bool createdFile() const noexcept { return created; }
private:
    bool ioOk = true, created = false;
    juce::OutputStream* stream = nullptr; // owned by writer
    std::unique_ptr<juce::AudioFormatWriter> writer;
    std::array<std::vector<int>, 2> pcm;
    Frames written = 0;
    int channels = 0;
    JUCE_DECLARE_NON_COPYABLE (WaveWriter)
};
}
