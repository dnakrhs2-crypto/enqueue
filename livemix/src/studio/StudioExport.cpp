#include "StudioExport.h"
#include "StudioAudio.h"
#include "../Localisation.h"
#include "../recording/MfMp3Sink.h"

#include <algorithm>

namespace gocue::livemix::studio
{
namespace
{
bool isSoloBounceTrack (const Track& track)
{
    return track.solo && ! track.mute && ! track.clips.empty();
}

// All tracks written to one file share a timeline range and an output channel count.
struct ExportGroup
{
    void add (const Track& track)
    {
        const juce::Range<Frames> span (track.clips.front().position, track.clips.back().end());
        range = tracks.empty() ? span : range.getUnionWith (span);
        tracks.push_back (&track);
        names.add (track.name);
        if (std::any_of (track.clips.begin(), track.clips.end(), [] (const Clip& c) { return c.fileChannels == 2; }))
            channels = 2;
    }

    std::vector<const Track*> tracks;
    juce::Range<Frames> range;
    juce::StringArray names;
    int channels = 1;
};
}

std::vector<const Track*> soloBounceTracks (const Session& session)
{
    std::vector<const Track*> tracks;
    for (const auto& track : session.tracks)
        if (isSoloBounceTrack (track))
            tracks.push_back (&track);
    return tracks;
}

bool canSoloBounce (const Session& session)
{
    return std::any_of (session.tracks.begin(), session.tracks.end(), isSoloBounceTrack);
}

ExportResult exportTracks (const Session& session, const ExportOptions& options, const std::function<bool (double)>& progress)
{
    ExportResult result;
    const auto cancelled = [] { return juce::Result::fail (tr ("내보내기를 취소했습니다.")); };
    const auto error = [] (const juce::File& file)
    {
        return juce::Result::fail (trf ("오디오를 내보낼 수 없습니다. {0}", file.getFullPathName()));
    };
    std::vector<ExportGroup> groups;
    if (options.soloBounce)
    {
        auto& mix = groups.emplace_back();
        for (const auto* track : soloBounceTracks (session))
            mix.add (*track);
    }
    else
    {
        for (const auto& track : session.tracks)
            if (! track.clips.empty())
                groups.emplace_back().add (track);
    }
    double total = 0, done = 0;
    for (const auto& group : groups)
        total += static_cast<double> (group.range.getLength());
    if (total == 0)
    {
        result.result = juce::Result::fail (tr ("내보낼 오디오 리전이 없습니다."));
        return result;
    }
    if (progress && ! progress (0)) { result.result = cancelled(); return result; }
    if (options.folder == juce::File() || options.folder.createDirectory().failed())
    {
        result.result = error (options.folder);
        return result;
    }
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d_%H-%M-%S");
    result.folder = options.folder.getNonexistentChildFile (stamp, {}, true);
    if (result.folder.createDirectory().failed()) { result.result = error (result.folder); return result; }
    const bool wav = options.format == recording::Format::wav;
    constexpr int block = 8192;
    for (const auto& group : groups)
    {
        auto stem = audio::fileStem (group.names.joinIntoString (" + "));
        if (options.soloBounce) stem = stem.substring (0, 100);
        const juce::String ext = wav ? ".wav" : ".mp3";
        auto file = result.folder.getChildFile (stem + ext);
        for (int i = 2; file.exists(); ++i)
            file = result.folder.getChildFile (stem + " (" + juce::String (i) + ")" + ext);
        result.files.add (file);
        audio::WaveWriter wave;
        const int channels = group.channels;
        recording::MfMp3Sink mp3 (channels);
        if (wav ? ! wave.open (file, session.sampleRate, channels) : ! mp3.open (file, session.sampleRate, options.mp3Kbps))
        {
            // Cleanup owns only files this export created.
            if (wav ? ! wave.createdFile() : mp3.errorCode() == recording::Error::openFailed)
                result.files.removeLast();
            result.result = error (file);
            break;
        }
        std::vector<audio::TrackReader> readers;
        readers.reserve (group.tracks.size());
        for (const auto* track : group.tracks)
            readers.emplace_back (*track);
        juce::AudioBuffer<float> buffer (channels, block);
        std::vector<float> interleaved (! wav && channels == 2 ? 2 * block : 0);
        const auto end = group.range.getEnd();
        for (Frames pos = group.range.getStart(); pos < end;)
        {
            const int n = static_cast<int> (std::min<Frames> (block, end - pos));
            buffer.clear (0, n);
            for (auto& reader : readers)
            {
                if (! reader.add (pos, n, buffer)) { result.result = error (reader.failedFile()); break; }
            }
            if (result.result.failed()) break;
            const auto* l = buffer.getReadPointer (0);
            const auto* r = buffer.getReadPointer (channels - 1);
            if (! interleaved.empty())
                for (int i = 0; i < n; ++i)
                {
                    interleaved[static_cast<size_t> (2 * i)] = l[i];
                    interleaved[static_cast<size_t> (2 * i + 1)] = r[i];
                }
            if (wav ? ! wave.write (l, r, n) : ! mp3.write (channels == 1 ? l : interleaved.data(), n))
            {
                result.result = error (file);
                break;
            }
            pos += n;
            done += n;
            if (progress && ! progress (done / total)) { result.result = cancelled(); break; }
        }
        if (! (wav ? wave.close() : mp3.close()) && result.result.wasOk()) result.result = error (file);
        if (result.result.failed()) break;
    }
    if (result.result.failed())
    {
        for (const auto& file : result.files) file.deleteFile();
        result.files.clear();
        result.folder.deleteFile();
    }
    return result;
}
}
