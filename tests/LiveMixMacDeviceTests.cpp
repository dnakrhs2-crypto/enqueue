#include "LiveMixSettings.h"
#include "LiveMixStudioEngineTestAccess.h"
#include "Startup.h"
#include "studio/StudioAudio.h"
#include "studio/StudioController.h"
#include "ui/ChannelCard.h"

namespace gocue::livemix
{
namespace
{
using namespace studio;

struct OnePeer final : PartnerDirectory
{
    std::vector<PartnerPeer> peers() const override
    {
        return { { 7, "Guest", false, true, PartnerStatus::readyToArm, 1, 1 } };
    }
    std::uint64_t request (std::uint32_t) override { return 1; }
    void stop (std::uint32_t, std::uint64_t) override {}
    PartnerRequestState state (std::uint32_t, std::uint64_t) const override
    {
        return { PartnerStatus::receiving, PartnerFailure::none, 1 };
    }
};

class MacDeviceTests final : public juce::UnitTest
{
public:
    MacDeviceTests() : UnitTest ("LiveMix Mac launch and recording inputs", "LiveMix") {}

    void runTest() override
    {
        beginTest ("Shift and --safe-mode work independently of a window or startup file");
        expect (wantsSafeMode ("", true) && wantsSafeMode ("--safe-mode", false));
        expect (! wantsSafeMode ("", false));

        recording::checks::Temp temp;
        beginTest ("a Finder document arriving after the launch arguments is still named, even when missing");
        const auto file = temp.path.getChildFile ("My Mix.livemix");
        const auto recordingFile = temp.path.getChildFile ("My Recording.LMREC");
        SessionFiles files;
        files.add ("");
        files.add (file.getFullPathName().quoted());
        expect (files.mix == file && files.recording == juce::File());
        files = {};
        files.add ("");
        files.add (recordingFile.getFullPathName().quoted());
        expect (files.mix == juce::File() && files.recording == recordingFile);
        files.add (file.getFullPathName().quoted());
        expect (files.mix == file && files.recording == recordingFile);

        beginTest ("an output-only device cannot arm or start a microphone take");
        OnePeer peer;
        LiveMixSettings settings (temp.path.getChildFile ("settings"));
        settings.setRecordingOptions ({ recording::Format::wav, 320, temp.path.getFullPathName().toStdString() });
        MixEngine mix ("LiveMix.Test." + juce::Uuid().toString());
        MixDocument doc (mix);
        StudioController c (mix.getStudio(), doc, settings);
        doc.applyToEngine();
        const auto inputs = [&] (int mask) { mix.prepare (48000, 64, juce::BigInteger (mask)); };
        inputs (0);
        c.windowOpened();
        expect (c.saveAs (recordingFile).wasOk());
        const auto& session = c.getSession();
        const auto mic = doc.getSession().channels.front().id;
        const auto copy = c.duplicateTrack (mic);
        const auto pair = c.addInputTrack (2, true);
        const auto mono = c.addInputTrack (2, false);
        const auto directCopy = c.duplicateTrack (pair);
        const auto tracks = { mic, copy, pair, mono, directCopy };
        for (auto id : tracks)
        {
            const auto* t = session.findTrack (id);
            expect (t != nullptr);
            if (! t) return;
            c.setRecArm (id, true);
            expect (! t->recArm && ! c.hasRecordingInput (*t));
        }
        const auto folder = temp.path.getChildFile ("Audio Files");
        auto refuse = [&]
        {
            const auto before = folder.getNumberOfChildFiles (juce::File::findFiles);
            RecordingBlock reason {};
            expect (c.recordingBlock() == RecordingBlock::noInput);
            expect (c.record (&reason).isNotEmpty() && reason == RecordingBlock::noInput && ! c.isRecording());
            expectEquals (folder.getNumberOfChildFiles (juce::File::findFiles), before);
        };
        refuse();

        beginTest ("arming follows a changed mixer patch, duplicate tracks and both sides of a pair");
        inputs (0x5); // physical 1 and 3
        c.setRecArm (mic, true);
        expect (session.findTrack (mic)->recArm);
        doc.setChannelInput (mic, 1, false);
        c.syncChannels();
        expect (! session.findTrack (mic)->recArm && ! c.hasRecordingInput (*session.findTrack (copy)));
        doc.setChannelInput (mic, 2, true);
        c.syncChannels();
        for (auto id : tracks)
        {
            c.setRecArm (id, true);
            expect (session.findTrack (id)->recArm == (id == mono));
        }
        c.setRecArm (mono, false);
        refuse();
        inputs (0xd); // physical 1, 3, 4 in three packed buffers
        for (auto id : tracks) c.setRecArm (id, true);
        const auto armed = session;
        beginTest ("a two-input interface cannot record the previous interface's inputs 3 and 4");
        inputs (3);
        for (auto id : tracks)
        {
            const auto* t = session.findTrack (id);
            expect (! t->recArm && ! c.hasRecordingInput (*t));
        }
        refuse();
        expect (doc.getSession().findChannel (mic)->inputFirst == 2 && session.findTrack (copy)->stereo);
        // A session captured before the device change still cannot create takes.
        mix.getStudio().setSession (armed);
        refuse();
        mix.getStudio().setSession (session);
        inputs (0xd);
        for (auto id : tracks) c.setRecArm (id, true);
        inputs (0);
        for (auto id : tracks) expect (! session.findTrack (id)->recArm);
        refuse();

        beginTest ("mixer OFF still records the physical pair as raw audio, including its copies");
        inputs (0xd);
        doc.setChannelOn (mic, false);
        for (auto id : tracks) c.setRecArm (id, true);
        juce::AudioBuffer<float> in (3, 64), out (2, 64);
        in.clear();
        for (int i = 0; i < 64; ++i)
        {
            in.setSample (1, i, 0.25f);
            in.setSample (2, i, -0.5f);
        }
        expect (c.record().isEmpty() && c.isRecording());
        mix.renderBlock (in.getArrayOfReadPointers(), 3, out.getArrayOfWritePointers(), 2, 64);
        c.stop();
        for (auto id : tracks)
        {
            const auto& clips = session.findTrack (id)->clips;
            expect (clips.size() == 1);
            if (clips.empty()) return;
            auto wav = audio::openWave (clips.front().file);
            expect (wav && wav->numChannels == (id == mono ? 1u : 2u));
            if (! wav) return;
            expect (wav->read (&out, 0, 64, 0, true, true));
            expectEquals (out.getSample (0, 32), 0.25f);
            if (id != mono) expectEquals (out.getSample (1, 32), -0.5f);
        }

        beginTest ("after removing the input, existing audio survives a refused punch and plays through the output");
        inputs (0);
        c.setPlayhead (0);
        const auto original = session.findTrack (mic)->clips.front();
        refuse();
        expect (session.findTrack (mic)->clips.front().id == original.id && original.file.existsAsFile());
        c.setSolo (mic, true);
        c.togglePlay();
        mix.renderBlock (nullptr, 0, out.getArrayOfWritePointers(), 2, 64);
        expectEquals (out.getSample (0, 32), 0.25f);
        expectEquals (out.getSample (1, 32), -0.5f);
        c.stop();
        c.setSolo (mic, false);

        beginTest ("a guest can record raw audio alone without local device inputs");
        c.setPartnerDirectory (&peer);
        c.syncPartners();
        const auto guest = session.tracks.back().id;
        expect (session.findTrack (guest)->partner.has_value());
        c.setRecArm (guest, true);
        c.syncPartners();
        expect (c.record().isEmpty() && c.isRecording());
        PartnerRawBlock raw { 7, 1, 1, 2, 64, in.getReadPointer (1), in.getReadPointer (2), true };
        StudioEngineTestAccess::chunk (mix.getStudio(), doc.getSession(), in, { raw }, out);
        c.stop();
        const auto& clips = session.findTrack (guest)->clips;
        expect (clips.size() == 1 && clips.front().length == 64 && clips.front().file.existsAsFile());

        beginTest ("changing a running mixer take to an unavailable pair preserves the last valid audio");
        c.setRecArm (guest, false);
        inputs (0xd);
        c.setRecArm (mic, true);
        c.setPlayhead (128);
        expect (c.record().isEmpty() && c.isRecording());
        mix.renderBlock (in.getArrayOfReadPointers(), 3, out.getArrayOfWritePointers(), 2, 64);
        doc.setChannelInput (mic, 0, true); // input 2 is missing, even though this is another stereo pair
        c.syncChannels();
        const auto* recorded = session.findTrack (mic);
        expect (! c.isRecording() && ! recorded->recArm && recorded->clips.size() == 2
                && recorded->clips.back().length == 64 && recorded->clips.front().id == original.id);
    }
};
static MacDeviceTests macDeviceTests;

class MacPanTests final : public juce::UnitTest
{
public:
    MacPanTests() : UnitTest ("LiveMix Mac pan centre", "LiveMix") {}

    void runTest() override
    {
        beginTest ("snapping to centre keeps exact zero through the channel card and a saved session");
        MixEngine mix ("LiveMix.Test." + juce::Uuid().toString());
        MixDocument doc (mix);
        doc.applyToEngine();
        const auto id = doc.getSession().channels.front().id;
        doc.setChannelPan (id, 0.5);
        ChannelCard card (doc, id);
        PanSlider* pan = nullptr;
        for (auto* child : card.getChildren())
            if ((pan = dynamic_cast<PanSlider*> (child)) != nullptr) break;
        expect (pan != nullptr);
        if (! pan) return;
        expectEquals (pan->getValue(), 0.5);

        const auto expectCentre = [this] (const juce::String& stage, double value)
        {
            logMessage (stage + " = " + juce::String::formatted ("%.17g", value));
            expectEquals (value, 0.0, stage);
        };
        for (const auto step : { 0.01, 0.1, 0.2 })
        {
            const juce::NormalisableRange<double> range (pan->getMinimum(), pan->getMaximum(), step);
            expectCentre ("interval " + juce::String (step, 2), range.snapToLegalValue (0.0));
        }

        // Use the card's own callback and the same reset value as a double-click.
        pan->setValue (pan->getDoubleClickReturnValue(), juce::sendNotificationSync);
        expectCentre ("PanSlider", pan->getValue());
        expectCentre ("setChannelPan", doc.getSession().channels.front().pan);
        recording::checks::Temp temp;
        const auto file = temp.path.getChildFile ("Pan.livemix");
        const auto saved = doc.save (file);
        expect (saved.wasOk(), saved.getErrorMessage());
        if (saved.failed()) return;
        const auto stored = juce::JSON::parse (file)["channels"][0]["pan"];
        expect (! stored.isVoid());
        expectCentre ("saved pan", (double) stored);

        doc.setChannelPan (id, -0.5);
        const auto loaded = doc.load (file);
        expect (loaded.wasOk(), loaded.getErrorMessage());
        if (loaded.failed()) return;
        card.refresh();
        expectCentre ("reopened pan", doc.getSession().channels.front().pan);
        expectCentre ("reopened PanSlider", pan->getValue());
        doc.setChannelPan (id, 0.0);
        expect (! doc.isDirty(), "Reapplying centre must not dirty a centred session");
    }
};
static MacPanTests macPanTests;
}
}
