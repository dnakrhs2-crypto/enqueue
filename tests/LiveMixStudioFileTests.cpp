#include "LiveMixStudioEngineTestAccess.h"
#include "studio/StudioAudio.h"
#include "studio/StudioExport.h"
#include "studio/StudioImport.h"

namespace gocue::tests
{
namespace
{
using namespace livemix;
using namespace livemix::studio;

class StudioFileTests final : public juce::UnitTest
{
public:
    StudioFileTests() : UnitTest ("LiveMix Studio take files", "LiveMix") {}

    void runTest() override
    {
       #if JUCE_MAC
        importNames();
       #endif
        beginTest ("an existing take cannot be opened for WAV or MP3 recording");
        recording::checks::Temp temp;
        const auto root = temp.path.getChildFile (juce::String::fromUTF8 ("녹음 日本語"));
        const auto folder = root.getChildFile ("Audio Files");
        const auto name = juce::String::fromUTF8 ("목소리・声");
        const auto original = folder.getChildFile (name + "_01.wav");
        const auto mp3 = folder.getChildFile (name + ".mp3");
        expect (folder.createDirectory().wasOk() && original.replaceWithText ("original") && mp3.replaceWithText ("existing"));
        audio::WaveWriter refused;
        expect (! refused.open (original, 44100, 2) && ! refused.createdFile());
        recording::MfMp3Sink encoding;
        expect (! encoding.open (mp3, 44100, 128) && encoding.errorCode() == recording::Error::openFailed);
        expect (original.loadFileAsString() == "original" && mp3.loadFileAsString() == "existing");

        beginTest ("raw stereo and mono takes survive a device interruption and moving their saved session");
        constexpr int block = 257, blocks = 191, frames = block * blocks;
        MixSession mixer;
        auto& mic = mixer.channels.emplace_back();
        mic.name = name;
        mic.stereo = true;
        Session session;
        session.sampleRate = 44100;
        syncTracks (session, { { mic.id, name, true } });
        const auto mono = Edit::addInputTrack (session, 1, false);
        for (auto& track : session.tracks) track.recArm = true;
        StudioEngine engine;
        StudioEngineTestAccess::prepare (engine, session.sampleRate, block);
        engine.setSession (session);
        const auto reason = engine.record (300, folder);
        expect (reason.isEmpty(), reason);
        if (reason.isNotEmpty()) return;
        recording::checks::Signal signal (44100, frames);
        juce::AudioBuffer<float> playback (2, block);
        for (int i = 0; i < blocks; ++i)
        {
            juce::AudioBuffer<float> input (signal.audio[0].getArrayOfWritePointers(), 2, i * block, block);
            StudioEngineTestAccess::chunk (engine, mixer, input, {}, playback);
        }
        StudioEngineTestAccess::prepare (engine, 48000, block);
        const auto takes = engine.stop();
        expect (takes.size() == 2 && original.loadFileAsString() == "original");
        if (takes.size() != 2) return;
        for (const auto& [id, clip] : takes)
        {
            expect (clip.position == 300 && clip.length == frames && clip.fileChannels == (id == mono ? 1 : 2));
            if (id == mic.id) expect (clip.file == folder.getChildFile (name + "_02.wav"));
            expect (Edit::placeTake (session, id, clip));
        }
        Edit::addMarker (session, 300, name);
        const auto file = root.getChildFile (name + ".lmrec");
        const auto moved = temp.path.getChildFile (juce::String::fromUTF8 ("移動한 폴더"));
        expect (SessionFile::save (session, file).wasOk() && root.moveFileTo (moved));
        Session loaded;
        expect (SessionFile::load (moved.getChildFile (file.getFileName()), loaded).wasOk());
        expect (loaded.tracks.size() == 2 && loaded.markers == session.markers && loaded.sampleRate == 44100);
        if (loaded.tracks.size() != 2) return;
        for (const auto& track : loaded.tracks)
        {
            expect (track.clips.size() == 1 && track.clips.front().file.isAChildOf (moved));
            if (track.clips.empty()) return;
            const auto& clip = track.clips.front();
            auto reader = audio::openWave (clip.file);
            expect (reader && reader->lengthInSamples == frames && reader->bitsPerSample == 24
                    && reader->sampleRate == 44100 && reader->numChannels == (track.id == mono ? 1u : 2u));
            if (! reader) return;
            juce::AudioBuffer<float> decoded (clip.fileChannels, frames);
            expect (reader->read (&decoded, 0, frames, 0, true, true));
            for (int ch = 0; ch < clip.fileChannels; ++ch)
            {
                const auto* raw = signal.audio[0].getReadPointer (track.id == mono ? 1 : ch);
                bool exact = true;
                for (int i = 0; i < frames; ++i)
                    exact &= decoded.getSample (ch, i) * 8388608.0f == static_cast<float> (recording::checks::q24 (raw[i]));
                expect (exact, "every raw frame retained");
            }
        }

        beginTest ("per-track MP3 export and import to a 48 kHz session keep channel widths and tones");
        ExportOptions options;
        options.folder = moved;
        options.format = recording::Format::mp3;
        options.mp3Kbps = 128;
        const auto result = exportTracks (loaded, options);
        expect (result.result.wasOk() && result.files.size() == 2, result.result.getErrorMessage());
        if (result.files.size() != 2) return;
        expect (result.files[0].getFileName() == name + ".mp3");
        Session target;
        target.tracks.resize (2);
        StudioImport batch (48000, 100, {});
        batch.convert (result.files, { target.tracks[0].id, target.tracks[1].id }, moved.getChildFile ("imports"),
                       [] (int) {}, [this] (const auto& message) { expect (false, message); });
        expect (batch.placeIn (target));
        for (int i = 0; i < 2; ++i)
        {
            const auto& clips = target.tracks[(size_t) i].clips;
            expect (clips.size() == 1 && clips.front().position == 100 && clips.front().fileChannels == 2 - i);
            if (clips.empty()) return;
            auto reader = audio::openWave (clips.front().file);
            expect (reader && reader->sampleRate == 48000 && reader->bitsPerSample == 24
                    && reader->numChannels == static_cast<unsigned> (2 - i)
                    && std::abs (static_cast<double> (reader->lengthInSamples) - frames * 48000.0 / 44100.0) < 4096);
            if (! reader) return;
            juce::AudioBuffer<float> data (2 - i, 24000);
            expect (reader->read (&data, 0, 24000, 0, true, true));
            for (int ch = 0; ch < 2 - i; ++ch)
                expect (recording::checks::tone (data, 48000, ch, 233 + (ch + i) * 53) > .075);
        }
    }

   #if JUCE_MAC
private:
    void importNames()
    {
        beginTest ("Mac imports keep display names and avoid existing and undo-reserved WAV paths after sanitising");
        recording::checks::Temp temp;
        const auto root = temp.path.getChildFile ("Session");
        const auto folder = root.getChildFile ("Audio Files");
        const auto vocal = juce::String::fromUTF8 ("보컬_더블");
        const auto song = juce::String::fromUTF8 ("声と노래");
        const auto existing = folder.getChildFile (vocal + ".wav");
        expect (folder.createDirectory().wasOk() && existing.replaceWithText ("original"));
        const juce::StringArray names { juce::String::fromUTF8 ("보컬\\더블"), juce::String::fromUTF8 ("보컬?더블"), "AUX", song };
        const juce::StringArray stems { vocal + "(3)", vocal + "(4)", "_AUX", song };
        constexpr int frames = 512;
        Session session;
        juce::Array<juce::File> files;
        std::vector<juce::Uuid> rows;
        for (int i = 0; i < names.size(); ++i)
        {
            files.add (temp.path.getChildFile (names[i] + ".wav"));
            rows.push_back (Edit::addInputTrack (session, i, false));
            float data[frames] {};
            data[64 * (i + 1)] = 0.25f;
            audio::WaveWriter writer;
            expect (writer.open (files[i], 48000, 1) && writer.write (data, data, frames) && writer.close());
        }

        const auto warn = [this] (const auto& message) { expect (false, message); };
        StudioImport first (48000, 0, {});
        first.convert ({ files[0] }, { rows[0] }, folder, [] (int) {}, warn);
        expect (first.placeIn (session));
        const auto missing = folder.getChildFile (vocal + "(2).wav");
        expect (missing.existsAsFile() && missing.deleteFile(), missing.getFullPathName());
        History history;
        history.push (session);
        std::set<juce::File> reserved;
        audio::collectFiles (session, reserved);
        expect (Edit::remove (session, { 0, frames, { rows[0] } }));
        history.push (session);
        StudioImport batch (48000, 0, reserved);
        batch.convert (files, rows, folder, [] (int) {}, warn);
        expect (batch.placeIn (session) && existing.loadFileAsString() == "original" && ! missing.exists());
        expect (history.undo (session) && history.undo (session));
        const auto& earlier = session.tracks.front().clips;
        expect (earlier.size() == 1 && earlier.front().file == missing && ! missing.exists());
        expect (history.redo (session) && history.redo (session));

        beginTest ("the moved session and its backup play and export each imported sound");
        const auto file = root.getChildFile (juce::String::fromUTF8 ("録音.lmrec"));
        const auto moved = temp.path.getChildFile (juce::String::fromUTF8 ("移動한 폴더"));
        expect (SessionFile::save (session, file).wasOk()
                && SessionFile::backup (session, file, juce::Time::getCurrentTime()).wasOk()
                && root.moveFileTo (moved));
        const auto saved = moved.getChildFile (file.getFileName());
        const auto backups = moved.getChildFile ("Session File Backups").findChildFiles (juce::File::findFiles, false, "*.lmrec");
        expect (backups.size() == 1);
        if (backups.size() != 1) return;
        for (const auto& path : { saved, backups[0] })
        {
            Session opened;
            juce::File original;
            expect (SessionFile::load (path, opened, &original).wasOk() && original == saved && opened.tracks.size() == rows.size());
            StudioEngine engine;
            StudioEngineTestAccess::prepare (engine, 48000, frames);
            engine.setSession (opened);
            expect (engine.play (0));
            juce::AudioBuffer<float> silence (2, frames), playback (2, frames);
            silence.clear();
            playback.clear();
            StudioEngineTestAccess::chunk (engine, {}, silence, {}, playback);
            engine.stop();
            ExportOptions options;
            options.folder = moved;
            const auto result = exportTracks (opened, options);
            expect (result.result.wasOk() && result.files.size() == names.size(), result.result.getErrorMessage());
            if (result.files.size() != names.size()) return;
            for (int i = 0; i < names.size(); ++i)
            {
                const auto& clips = opened.tracks[static_cast<size_t> (i)].clips;
                expect (clips.size() == 1 && clips.front().name == names[i]
                        && clips.front().file == moved.getChildFile ("Audio Files").getChildFile (stems[i] + ".wav"), names[i]);
                const int pos = 64 * (i + 1);
                expect (playback.getSample (0, pos) == 0.25f && playback.getSample (1, pos) == 0.25f);
                auto reader = audio::openWave (result.files[i]);
                juce::AudioBuffer<float> samples (1, frames);
                expect (reader && reader->read (&samples, 0, frames, 0, true, false) && samples.getSample (0, pos) == 0.25f);
            }
        }
    }
   #endif
};

static StudioFileTests studioFileTests;
}
}
