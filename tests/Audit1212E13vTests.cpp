#include "VolumeCueUiTestSupport.h"
#include "TestGainPlugin.h"
#include "MidiTestHarness.h"
#include "ui/KeyCapture.h"
#include "ui/ShortcutSettingsTab.h"
#include "ui/PluginChainComponent.h"
#include "ui/WaveformView.h"

#include <cmath>
#include <cstring>
#include <optional>

namespace gocue::tests
{
namespace
{
using namespace volume_ui;
using Component = juce::Component;
using Key = juce::KeyPress;
using Point = juce::Point<float>;
using Text = juce::String;
using Access = ReopenLastProjectTestAccess;
constexpr int rateHz = 44100, blockSize = 512;

void pointer (Component& target, Point at, int clicks = 1, std::optional<Point> dragTo = {})
{
    exposeForPointer (target, at);
    auto* top = target.getTopLevelComponent();
    static juce::int64 time = 0;
    time = juce::jmax (time + 1000, juce::Time::currentTimeMillis());
    auto send = [&] (Point p, juce::ModifierKeys mods)
    {
        top->getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse,
                                         top->getLocalPoint (&target, p), mods, 0, 0, time++, {}, 0);
        dispatch();
    };
    send (at, {});
    for (int i = 0; i < clicks; ++i)
    {
        send (at, juce::ModifierKeys::leftButtonModifier);
        if (dragTo) send (*dragTo, juce::ModifierKeys::leftButtonModifier);
        send (dragTo.value_or (at), {});
    }
}

bool click (juce::Button* button)
{
    if (button == nullptr || ! button->isEnabled() || ! button->isVisible()) return false;
    button->triggerClick();
    dispatch();
    return true;
}

struct Rig : volume_ui::Fixture
{
    Rig()
    {
        hiddenMain();
        command (CommandIDs::newProject);
        document().settings.autoBackup = false;
        document().settings.backupBeforeSave = false;
        document().settings.copyFilesIntoProject = false;
        settle();
        dispatch();
    }

    Component* tab (const Text& title)
    {
        auto* tabs = child<juce::TabbedComponent> (inspector());
        const int index = tabs != nullptr ? tabs->getTabNames().indexOf (title) : -1;
        if (index < 0) return nullptr;
        tabs->setCurrentTabIndex (index);
        dispatch();
        return tabs->getCurrentContentComponent();
    }

    bool press (const Key& k)
    {
        auto* focus = Component::getCurrentlyFocusedComponent();
        const bool handled = focus != nullptr && key (k, *focus);
        release (k);
        dispatch();
        return handled;
    }

    bool importAudio (const juce::File& file)
    {
        juce::ComponentPeer::DragInfo info;
        info.position = main->getLocalPoint (&table(), table().getLocalBounds().getCentre());
        info.files.add (file.getFullPathName());
        auto* peer = main->getPeer();
        peer->handleDragMove (info);
        const bool accepted = peer->handleDragDrop (info);
        dispatch();
        const auto* cue = document().cues.getSelected();
        return accepted && cue != nullptr && cue->file == file && cue->durationSeconds > 0;
    }

    bool sound (const Text& title, double seconds, std::function<float (double)> sample)
    {
        const auto file = scratch.folder.getChildFile (title + ".wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (rateHz)
                                                 .withNumChannels (2).withBitsPerSample (16));
        if (writer == nullptr) return false;
        juce::AudioBuffer<float> data (2, juce::roundToInt (rateHz * seconds));
        for (int i = 0; i < data.getNumSamples(); ++i)
            data.setSample (0, i, sample (i / (double) rateHz));
        data.copyFrom (1, 0, data, 0, 0, data.getNumSamples());
        if (! writer->writeFromAudioSampleBuffer (data, 0, data.getNumSamples())) return false;
        writer.reset();
        return importAudio (file);
    }

    // Use the Plugins tab's actual document transaction (AuditFix0923EngineTests).
    TestGainPlugin* insert (float gain, int delaySamples = 0)
    {
        auto* page = tab (ko ("플러그인"));
        auto* strip = page != nullptr ? child<PluginChainComponent> (*page) : nullptr;
        auto* chain = strip != nullptr ? strip->getChain() : nullptr;
        if (chain == nullptr || ! strip->performEdit || chain->getNumSlots() != 0) return nullptr;
        auto fx = std::make_unique<TestGainPlugin> (gain, delaySamples / (double) rateHz);
        fx->latencySamples = delaySamples;
        fx->reportLatency = false; // wet delay, not latency compensation
        strip->performEdit (ko ("플러그인 추가"), [&] { chain->addPlugin (std::move (fx)); });
        strip->refresh();
        table().focusTable();
        dispatch();
        return chain->getNumSlots() == 1 ? dynamic_cast<TestGainPlugin*> (chain->getSlot (0).plugin.get()) : nullptr;
    }

    std::optional<AudioEngine::PlayingCue> playing (juce::Uuid id)
    {
        for (const auto& p : engine.getPlayingCues())
            if (p.id == id && ! p.loaded) return p;
        return {};
    }

    float render (int blocks = 1)
    {
        float peak = 0;
        for (int i = 0; i < blocks; ++i)
        {
            engine.renderBlock (block, blockSize);
            peak = juce::jmax (peak, block.getMagnitude (0, blockSize));
            now += blockSize / (double) rateHz;
        }
        engine.reapIfNeeded();
        return peak;
    }

    juce::AudioBuffer<float> block { 2, blockSize };
};

class Audit1212E13vTests final : public juce::UnitTest
{
public:
    Audit1212E13vTests() : UnitTest ("Audit1212 E13v", "Enqueue") {}

    void runTest() override
    {
        auditionDelay();
        restartGain();
        restartDuringTail();
        stretchHits();
        vbrLength();
        skipPlayingSlice();
        scrubPaused();
        replaceSpace();
        // Same loopback-only test environment as RemoteTests, before the services are constructed.
        const auto previous = juce::SystemStats::getEnvironmentVariable ("ENQUEUE_REMOTE_LOOPBACK", {});
        SetEnvironmentVariableW (L"ENQUEUE_REMOTE_LOOPBACK", L"1");
        switchProject();
        addressSpace();
        cartGo();
        SetEnvironmentVariableW (L"ENQUEUE_REMOTE_LOOPBACK", previous.isEmpty() ? nullptr : previous.toWideCharPointer());
    }

private:
    bool require (bool ok, const Text& description)
    {
        expect (ok, description);
        return ok;
    }

    void auditionDelay()
    {
        beginTest (ko ("audit1212 E13v-E1-02: 출력 없는 오디션의 딜레이는 실제 GO로 넘어오지 않는다"));
        Rig f;
        // A half second of silence before the voice. The wet delay is shorter than that silence.
        if (! require (f.sound ("Voice", 3.0, [] (double t)
            { return t < 0.5 ? 0.0f : (float) (0.25 * std::sin (juce::MathConstants<double>::twoPi * 220 * t)); }),
            "import voice with silent lead-in")) return;
        const auto id = f.document().cues.get (0).id;
        f.document().settings.audition = WorkspaceSettings::Audition::none;
        auto* delay = f.insert (1.0f, 18 * blockSize);
        if (! require (delay != nullptr && f.press (Key ('V', juce::ModifierKeys::altModifier, 0)), "delay and Alt+V")) return;
        const float audition = f.render (100);
        const auto before = f.playing (id);
        if (! require (before && before->audition && before->filePositionSeconds > 1.0 && audition < 1.0e-5f,
                       "silent audition during voice")) return;
        if (! require (f.press (Key (Key::spaceKey)), "real GO")) return;
        const float start = f.render (16);
        const auto after = f.playing (id);
        if (! require (after && ! after->audition && after->startOrder > before->startOrder
                       && after->filePositionSeconds < 0.5, "restarted from silence")) return;
        const float voice = f.render (60);
        logMessage ("peaks audition / first 186 ms / later voice = " + Text (audition, 6) + " / "
                    + Text (start, 6) + " / " + Text (voice, 6));
        expect (start < 1.0e-5f && voice > 0.2f, "only the new voice should reach the output");
    }

    void restartGain()
    {
        beginTest (ko ("audit1212 E13v-E1-03: 핫키로 재시작해도 플러그인의 30dB 감쇠가 유지된다"));
        Rig f;
        if (! require (f.sound ("Music", 12.0, [] (double t)
            { return (float) (0.25 * std::sin (juce::MathConstants<double>::twoPi * 440 * t)); }), "import music")) return;
        const Key hotkey (Key::F8Key);
        f.document().cues.update (0, [&] (Cue& c) { c.hotkey = hotkey.getTextDescription(); });
        const auto cue = f.document().cues.get (0);
        const float wet = 0.25f * juce::Decibels::decibelsToGain (-30.0f);
        if (! require (cue.secondTrigger == SecondTriggerAction::hardStopRestart && f.insert (wet / 0.25f)
                       && f.press (hotkey), "default second trigger, -30 dB, F8")) return;
        f.render (100);
        const auto before = f.playing (cue.id);
        const auto steady = f.render();
        if (! require (before && before->filePositionSeconds > 1.0 && std::abs (steady - wet) < 0.0001f
                       && f.press (hotkey), "press the same hotkey during attenuated sound")) return;
        const auto transition = f.render();
        int lastExcess = -1;
        for (int i = 0; i < blockSize; ++i)
            if (std::abs (f.block.getSample (0, i)) > 2.01f * wet) lastExcess = i;
        const auto after = f.playing (cue.id);
        const auto settled = f.render (10);
        if (! require (after && after->startOrder > before->startOrder && after->filePositionSeconds < 0.05,
                       "hotkey started a fresh instance")) return;
        logMessage ("peaks steady / restart block / settled = " + Text (steady, 6) + " / "
                    + Text (transition, 6) + " / " + Text (settled, 6) + ", last excess at (ms) = "
                    + Text ((lastExcess + 1) * 1000.0 / rateHz, 2));
        // Even two overlapping processed signals cannot exceed twice the wet peak.
        expect (transition <= 2.01f * wet && std::abs (settled - wet) < 0.0001f, "no dry signal on restart");
    }

    void restartDuringTail()
    {
        for (const auto& mode : { Text ("fade-in after F"), Text ("GO"), Text ("LOAD then GO"), Text ("fade-in after end"), Text ("hard stop") })
        {
            beginTest ("Review A3 - delayed programme audio on restart: " + mode);
            Rig f;
            if (! require (f.sound ("Music", 2.0, [] (double) { return 0.25f; }), "import music")) return;
            auto& doc = f.document();
            const auto id = doc.cues.get (0).id;
            auto& controller = Access::controller (*f.main);
            auto* delay = f.insert (1.0f, 90 * blockSize);
            doc.settings.fadeOutSeconds = 0.25;
            if (! require (delay != nullptr && controller.go() == CueController::GoResult::started, "GO with a wet delay")) return;
            controller.goKeyReleased();
            f.render (110);
            const auto order = f.engine.getStartOrder (id);
            const bool hard = mode == "hard stop";
            if (hard)
                controller.stopCue (id);
            else if (mode == "fade-in after F")
            {
                if (! require (controller.fadeOutTarget(), "F fades the source")) return;
                f.render (30);
            }
            else
                f.render (75); // 185 blocks in all: the two-second source has ended

            f.render (2);
            if (! require (hard ? ! f.engine.isPlaying (id) : f.render() > 0.24f, "hard stop reaped or delay still ringing")) return;
            const int resets = delay->resetCount;
            if (mode.startsWith ("fade-in"))
            {
                Cue fade;
                fade.type = CueType::fade;
                fade.fade.mode = FadeMode::fadeIn;
                fade.fade.targetId = id;
                doc.cues.add (fade);
                doc.cues.setPlayheadIndex (1);
            }
            else
            {
                doc.cues.setPlayheadIndex (0);
                if (mode == "LOAD then GO" && ! require (controller.loadSelected() && f.engine.isLoaded (id), "load the next start")) return;
            }
            expect (controller.go() == CueController::GoResult::started && f.engine.getStartOrder (id) > order, "start a new instance");
            const auto first = f.render();
            const auto next = f.render (8);
            logMessage ("Restart peaks " + Text (first, 5) + ", " + Text (next, 5));
            if (hard)
                expect (first == 0 && next == 0 && delay->resetCount > resets, "no old signal after a hard stop");
            else
                expect (first > 0.24f && first < 0.26f && next > 0.24f && delay->resetCount == resets,
                        "one continuous wet signal without a reset or a doubled ramp");
        }
    }

    void stretchHits()
    {
        beginTest (ko ("audit1212 E13v-E1-07: 피치 유지 0.50배에서 효과음의 처음과 끝 타격음이 모두 들린다"));
        Rig f;
        if (! require (f.sound ("Hits", 0.4, [] (double t)
        {
            // Two 25 ms attacks, separated by silence.
            const double age = t < 0.375 ? t : t - 0.375;
            if (age >= 0.025) return 0.0f;
            return (float) (0.6 * (1.0 - age / 0.025) * std::sin (juce::MathConstants<double>::twoPi
                                                                * (t < 0.375 ? 800 : 1600) * age));
        }), "import 400 ms effect")) return;
        if (! require (f.command (CommandIDs::preview), "normal-speed preview")) return;
        const float originalStart = f.render (4);
        f.render (28);
        const float originalEnd = f.render (4); // block 33 starts at 371.5 ms
        if (! require (originalStart > 0.2f && originalEnd > 0.2f && f.engine.getPlayingCues().empty(),
                       "both attacks audible at normal speed")) return;
        auto* page = f.tab (ko ("재생"));
        auto* pitch = page != nullptr ? child<juce::ToggleButton> (*page, [] (auto& b)
            { return b.getButtonText() == ko ("피치 유지"); }) : nullptr;
        if (! require (click (pitch), "enable preserve pitch")) return;
        auto* label = child<juce::Label> (*page, [] (auto& l) { return l.getText() == ko ("속도"); });
        auto* rate = label != nullptr ? child<juce::TextEditor> (*page, [label] (auto& e)
            { return e.getY() == label->getY() && e.getX() == label->getRight(); }) : nullptr;
        if (! require (rate != nullptr, "rate field")) return;
        rate->grabKeyboardFocus();
        rate->selectAll();
        rate->insertTextAtCaret ("0.50");
        dispatch();
        rate->getPeer()->handleKeyPress (Key (Key::returnKey));
        dispatch();
        const auto cue = f.document().cues.get (0);
        if (! require (cue.audio.preservePitch && cue.audio.rate == 0.5 && f.command (CommandIDs::go)
                       && f.engine.isPlaying (cue.id), "GO with preserved pitch at 0.50x")) return;

        double first = -1, last = -1;
        float start = 0, end = 0, peak = 0;
        int rendered = 0;
        while (f.engine.isPlaying (cue.id) && rendered < rateHz)
        {
            peak = juce::jmax (peak, f.render());
            for (int i = 0; i < blockSize; ++i)
            {
                const double t = (rendered + i) / (double) rateHz;
                const auto value = std::abs (f.block.getSample (0, i));
                if (first < 0 && value > 0.02f) first = t;
                if (value > 0.02f) last = t;
                if (t < 0.05) start = juce::jmax (start, value);
                if (t >= 0.70) end = juce::jmax (end, value);
            }
            rendered += blockSize;
        }
        logMessage ("1x attack peaks = " + Text (originalStart, 4) + " / " + Text (originalEnd, 4)
                    + ", 0.5x peak = " + Text (peak, 4) + ", first / last above 0.02 (ms) = "
                    + Text (first * 1000, 2) + " / " + Text (last * 1000, 2) + ", first 50 / last 100 ms peaks = "
                    + Text (start, 6) + " / " + Text (end, 6) + ", rendered (s) = " + Text (rendered / (double) rateHz, 4));
        expect (start > 0.02f && end > 0.02f, "both hits should survive in the 800 ms output");
    }

    void vbrLength()
    {
        beginTest (ko ("audit1212 E13v-E1-08: 길이 태그 없이 자른 VBR MP3도 실제 프레임 길이만큼 재생한다"));
        // As in Mp3DecodeTests, cut complete frames from the existing LAME recording.
        // This asset is MPEG-2 Layer III, 24 kHz, 576 samples per frame.
        juce::MemoryBlock data;
        const auto file = juce::File (LIVEMIX_TEST_SOURCE_ROOT).getChildFile ("tests/assets/lsf24k_vbr.mp3");
        if (! require (file.loadFileAsData (data), "lsf24k_vbr fixture")) return;
        const auto* bytes = static_cast<const juce::uint8*> (data.getData());
        const int kbps[] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
        std::vector<int> frame;
        const int size = (int) data.getSize();
        int pos = 0;
        while (pos + 4 <= size && bytes[pos] == 0xff && (bytes[pos + 1] & 0xfe) == 0xf2
               && (bytes[pos + 2] & 12) == 4)
        {
            const int bitrate = kbps[bytes[pos + 2] >> 4];
            if (bitrate == 0) break;
            frame.push_back (pos);
            pos += 72000 * bitrate / 24000 + ((bytes[pos + 2] >> 1) & 1);
        }
        if (! require (pos == size && frame.size() == 212, "walk the complete recording including Xing header")) return;
        bool accurate = true;
        // The same ending after two different cuts, starting at a loud attack and in a quiet part.
        for (const int cut : { 85, 51 })
        {
            Rig f;
            const auto mp3 = f.scratch.folder.getChildFile ("Cut.mp3");
            const auto* first = bytes + frame[cut];
            const int length = size - frame[cut];
            if (! require (std::memcmp (first + 21, "Xing", 4) != 0 && std::memcmp (first + 21, "Info", 4) != 0
                           && mp3.replaceWithData (first, (size_t) length)
                           && f.importAudio (mp3), "import a frame-aligned VBR cut without Xing/Info")) return;
            const auto cue = f.document().cues.get (0);
            const double expected = ((int) frame.size() - cut) * 576.0 / 24000;
            if (! require (f.command (CommandIDs::go) && f.engine.isPlaying (cue.id), "GO from beginning")) return;
            int rendered = 0;
            double lastAudio = 0;
            while (f.engine.isPlaying (cue.id) && rendered < 15 * rateHz)
            {
                const float peak = f.render();
                rendered += blockSize;
                if (peak > 0.01f) lastAudio = rendered / (double) rateHz;
            }
            const double elapsed = rendered / (double) rateHz;
            logMessage ("first frame bytes = " + Text (frame[cut + 1] - frame[cut]) + ", frames = "
                        + Text ((int) frame.size() - cut) + ", actual / cue / rendered / last audible (s) = "
                        + Text (expected, 3) + " / " + Text (cue.durationSeconds, 3) + " / " + Text (elapsed, 3)
                        + " / " + Text (lastAudio, 3));
            accurate &= std::abs (cue.durationSeconds - expected) <= 0.024 && std::abs (elapsed - expected) < 0.04;
        }
        expect (accurate, "show and play both clips within one MP3 frame plus the last render block");
    }

    void skipPlayingSlice()
    {
        beginTest (ko ("audit1212 E13v-E1-14: 재생 중 첫 슬라이스를 0회로 바꾸면 다음 구간을 재생한다"));
        Rig f;
        if (! require (f.sound ("Slices", 4.0, [] (double t) { return t < 2.0 ? 0.1f : 0.4f; }), "two regions")) return;
        auto& cues = f.document().cues;
        const auto id = cues.get (0).id;
        auto* page = f.tab (ko ("재생"));
        auto* wave = page != nullptr ? child<WaveformView> (*page) : nullptr;
        if (! require (wave != nullptr, "waveform")) return;
        pointer (*wave, wave->getLocalBounds().toFloat().getCentre());
        if (! require (wave->hasKeyboardFocus (false) && f.press (Key ('M')) && cues.get (0).audio.slices.size() == 1
                       && std::abs (cues.get (0).audio.slices[0].seconds - 2.0) < 0.01, "M at midpoint")) return;
        f.render (190); // the waveform click preview ends before GO
        if (! require (! f.engine.isPlaying (id) && f.command (CommandIDs::go), "start at the beginning")) return;
        const auto initialPeak = f.render (86);
        const auto before = f.playing (id);
        if (! require (before && before->filePositionSeconds < 2.0 && std::abs (initialPeak - 0.1f) < 0.001f,
                       "first slice is audible")) return;
        pointer (*wave, { 17, 41 }, 2); // centre of the first count badge
        auto* alert = dynamic_cast<juce::AlertWindow*> (Component::getCurrentlyModalComponent());
        auto* count = alert != nullptr ? alert->getTextEditor ("count") : nullptr;
        if (! require (count != nullptr && count->getText() == "1", "double-click first badge")) return;
        count->selectAll();
        count->insertTextAtCaret ("0");
        if (! require (click (alert->getButton (0)) && cues.get (0).audio.firstSliceCount == 0
                       && cues.get (0).audio.slices[0].playCount == 1, "apply 0, leave second slice at 1")) return;
        const auto transition = f.render();
        const auto peak = f.render (8);
        const auto after = f.playing (id);
        logMessage ("before (s) = " + Text (before->filePositionSeconds, 4) + ", after = "
                    + (after ? Text (after->filePositionSeconds, 4) : "stopped") + ", transition / next peak = "
                    + Text (transition, 5) + " / " + Text (peak, 5));
        expect (after && after->filePositionSeconds >= 2.0 && after->filePositionSeconds < 2.2 && peak > 0.35f,
                "continue into the second slice");
    }

    void scrubPaused()
    {
        beginTest (ko ("audit1212 E13v-E1-18: 일시정지 중 진행 막대를 끌면 파형 위치와 경과 시간도 이동한다"));
        Rig f;
        if (! require (f.sound ("Scrub", 8.0, [] (double t) { return t < 4.0 ? 0.1f : 0.4f; })
                       && f.tab (ko ("재생")) && f.command (CommandIDs::go), "8 s recording on Playback tab")) return;
        const auto id = f.document().cues.get (0).id;
        f.render (100);
        Access::refreshPlayback (*f.main);
        auto* pause = child<juce::TextButton> (f.active(), [] (auto& b) { return b.getButtonText() == ko ("일시정지"); });
        if (! require (click (pause), "pause the active card")) return;
        f.render (8);
        Access::refreshPlayback (*f.main);
        const auto before = f.playing (id);
        if (! require (before && before->paused && f.active().isScrubEnabled() && pause->getButtonText() == ko ("재개"),
                       "paused and scrubbable")) return;
        auto& row = *pause->getParentComponent();
        auto bar = [&] (double fraction)
        {
            return Point { (float) (16 + fraction * (row.getWidth() - 32)),
                           (float) (Palette::cardInset + 62 + Palette::progressHeight / 2) };
        };
        pointer (row, bar (before->progress), 1, bar (0.75));
        const float muted = f.render (8);
        Access::refreshPlayback (*f.main);
        const auto after = f.playing (id);
        if (! require (after && after->paused && std::abs (after->progress - 0.75) < 0.01 && muted < 1.0e-5f,
                       "seek to 75% and remain silent and paused")) return;
        // Read the card and the file position passed to WaveformView before any resume.
        const double target = after->progress * after->lengthSeconds;
        auto* elapsed = child<juce::Label> (row, [] (auto& l) { return l.getText().contains (" / "); });
        auto* countdown = child<juce::Label> (row, [] (auto& l) { return l.getText().startsWithChar ('-'); });
        if (! require (elapsed && countdown, "elapsed and remaining labels on the paused card")) return;
        const auto displayed = elapsed->getText();
        const auto remaining = countdown->getText();
        if (! require (click (pause), "resume after observing paused state")) return;
        const float resumedPeak = f.render();
        const auto resumed = f.playing (id);
        logMessage ("file before = " + Text (before->filePositionSeconds, 4) + ", scrubbed to = " + Text (target, 4)
                    + ", remaining / elapsed / waveform = " + Text (after->remainingSeconds, 4) + " / "
                    + Text (after->positionSeconds, 4) + " / " + Text (after->filePositionSeconds, 4)
                    + ", card = " + displayed + " (" + remaining + "), resume = "
                    + (resumed ? Text (resumed->filePositionSeconds, 4) : "stopped")
                    + ", peak = " + Text (resumedPeak, 5));
        expect (displayed.startsWith (formatSeconds (target)) && std::abs (after->positionSeconds - target) < 0.02
                && std::abs (after->filePositionSeconds - target) < 0.02
                && resumed && std::abs (resumed->filePositionSeconds - target) < 0.03, "one position before and after resume");
    }

    void replaceSpace()
    {
        beginTest (ko ("audit1212 E13v-E3-03: GO의 키 바꾸기는 MIDI 노트를 별도 입력으로 추가하지 않는다"));
        const juce::ScopedValueSetter<std::function<bool()>> foreground (KeyCapture::foregroundProcessCheck, [] { return true; });
        Rig f;
        const auto cue = f.addSound();
        auto& service = f.main->getShortcutService();
        midi_test::FakeDevices devices;
        devices.list = { { "Stage keys", "E13v" } };
        auto& port = devices.ports["E13v"];
        MidiInputService input (service, Access::midiCallbacks (*f.main), devices.backend(), false);
        MidiInputSettings selected;
        selected.selected["E13v"] = "Stage keys";
        if (! require (service.setMidiInputSettings (selected).wasOk() && port.starts == 1
                       && service.getMidiTriggers ("transport.go").empty()
                       && f.command (CommandIDs::workspaceSettings), "selected MIDI port, no GO note yet")) return;
        dispatch();
        auto* dialog = dynamic_cast<juce::DialogWindow*> (Component::getCurrentlyModalComponent());
        auto* tabs = dialog != nullptr ? child<juce::TabbedComponent> (*dialog) : nullptr;
        if (! require (tabs != nullptr, "workspace settings")) return;
        tabs->setCurrentTabIndex (tabs->getTabNames().indexOf (ko ("단축키·MIDI")));
        dispatch();
        auto* tab = child<ShortcutSettingsTab> (*dialog);
        if (! require (tab != nullptr, "Shortcuts and MIDI tab")) return;
        auto* commands = child<juce::ListBox> (*tab, [tab] (auto& list) { return list.getParentComponent() == tab; });
        if (! require (commands != nullptr, "command list")) return;
        commands->selectRow (0); // GO is the first command in ShortcutCatalog.
        auto* choice = child<juce::ComboBox> (*tab, [] (auto& box) { return box.getItemText (0) == ko ("키: Space"); });
        if (! require (choice != nullptr && choice->isShowing(), "GO key dropdown")) return;
        choice->setSelectedItemIndex (0, juce::sendNotificationSync);
        auto button = [tab] (const char* title)
        {
            return child<juce::TextButton> (*tab, [title] (auto& b) { return b.getButtonText() == ko (title); });
        };
        if (! require (click (button ("키 바꾸기")) && service.isCapturing(), "replace Space")) return;
        devices.send ("E13v", midi_test::on (60));
        midi_test::drain (input, devices.now);
        devices.now = devices.now.load() + 200;
        devices.send ("E13v", midi_test::off (60));
        midi_test::drain (input, devices.now);
        dispatch();
        if (! require (input.counters().received == 2 && ! f.engine.isPlaying (cue.id), "note pressed and released in capture")) return;
        click (button ("등록"));
        const auto midi = service.getMidiTriggers ("transport.go");
        const bool space = service.getKeys (CommandIDs::go).contains (Key (Key::spaceKey));
        dialog->closeButtonPressed();
        dispatch();
        f.table().focusTable();
        f.press (Key (Key::spaceKey));
        const auto peak = f.render (8);
        logMessage ("GO MIDI notes = " + Text ((int) midi.size()) + (midi.empty() ? "" : " (note " + Text (midi[0].number) + ")")
                    + ", Space retained = " + Text ((int) space) + ", Space peak = " + Text (peak, 6));
        expect (midi.empty() || (! space && peak < 1.0e-5f), "reject a different input kind or actually replace Space");
    }

    static juce::TextEditor* openAddress (Rig& f)
    {
        if (juce::SystemStats::getEnvironmentVariable ("ENQUEUE_REMOTE_LOOPBACK", {}) != "1"
            || ! f.command (CommandIDs::remoteToggle) || ! f.command (CommandIDs::remoteShow)) return nullptr;
        dispatch();
        auto& desktop = juce::Desktop::getInstance();
        for (int i = 0; i < desktop.getNumComponents(); ++i)
            if (auto* window = dynamic_cast<remote::Window*> (desktop.getComponent (i)))
                return child<juce::TextEditor> (*window, [] (auto& e)
                    { return e.isReadOnly() && e.getText().startsWith ("http://127.0.0.1:"); });
        return nullptr;
    }

    void addressSpace()
    {
        beginTest (ko ("audit1212 E13v-E3-09: 모바일 연동의 읽기 전용 주소에 포커스가 있어도 Space로 GO한다"));
        Rig f;
        const auto cue = f.addSound();
        auto* address = openAddress (f);
        if (! require (address != nullptr, "mobile QR/address window on loopback")) return;
        pointer (*address, address->getLocalBounds().toFloat().getCentre());
        if (! require (address->hasKeyboardFocus (false) && Component::getCurrentlyModalComponent() == nullptr,
                       "read-only address focused without a modal dialog")) return;
        const Key space (Key::spaceKey);
        const auto context = Access::keyboard (*f.main).contextFor (address, space);
        const bool routed = f.press (space);
        const float peak = f.render (8);
        const bool playing = f.engine.isPlaying (cue.id);
        auto trace = "address classified modal = " + Text ((int) (context.window == ShortcutRouter::Window::modal))
                   + ", routed = " + Text ((int) routed) + ", playing = " + Text ((int) playing) + ", peak = " + Text (peak, 6);
        if (! playing)
        {
            address->findParentComponentOfClass<remote::Window>()->closeButtonPressed();
            f.table().focusTable();
            f.press (space);
            trace += ", main window Space peak = " + Text (f.render (8), 6);
        }
        logMessage (trace);
        expect (playing && peak > 0.05f, "Space starts the standby cue");
    }

    // Exercise the embedded app.js, including its rendering and touch handlers, in a fresh
    // Playwright phone viewport. The only connection is to the test service on loopback.
    juce::var phone (Rig& f, const juce::File& nextProject = {})
    {
        auto* address = openAddress (f);
        if (! require (address != nullptr, "loopback address")) return {};
        const auto link = address->getText();
        address->findParentComponentOfClass<remote::Window>()->closeButtonPressed();
        auto& controller = Access::controller (*f.main);
        controller.clock = [] { return juce::Time::getMillisecondCounterHiRes() / 1000.0; };
        const auto ready = f.scratch.folder.getChildFile ("connected");
        const bool change = nextProject != juce::File();
        const char* script = R"PY(
import json, pathlib, sys
sys.stdout.reconfigure(encoding='utf-8')
from playwright.sync_api import sync_playwright
url, directory, mode = sys.argv[1:]
folder = pathlib.Path(directory)
with sync_playwright() as pw:
    context = pw.chromium.launch_persistent_context(folder / 'profile', headless=True,
        viewport=dict(width=412, height=915), is_mobile=True, has_touch=True)
    page = context.pages[0]
    page.set_default_timeout(8000)
    sockets = []
    page.on('websocket', lambda ws: sockets.append(ws))
    page.goto(url)
    page.wait_for_selector('#remote.is-connected')
    def text(selector):
        return page.locator(selector).text_content()
    go = page.locator('#go')
    if mode == 'project':
        page.wait_for_selector('.cue-name-text:text-is("Cue-A")')
        first = text('#project-name')
        (folder / 'connected').touch()
        page.wait_for_selector('.cue-name-text:text-is("Cue-B")')
        page.wait_for_selector('#next-name:text-is("Cue-B")')
        result = dict(first=first, heading=text('#project-name'), row=text('.cue-name-text'),
            title=page.locator('#project-identity').get_attribute('title').split(' · ')[-1])
    else:
        page.get_by_role('tab', name='FXCart').tap()
        page.wait_for_selector('.cart-name:text-is("Chime")')
        # Observe a published state for the new tab even if it has no next cue.
        sockets[0].wait_for_event('framereceived', predicate=lambda msg: json.loads(msg)['t'] == 'state')
        result = dict(number=text('#next-number'), length=text('#next-length'), next=text('#next-name'))
    result['enabled'] = go.is_enabled()
    if result['enabled']:
        with sockets[0].expect_event('framereceived', predicate=lambda msg: json.loads(msg)['t'] == 'ack') as ack:
            go.tap()
        result['accepted'] = json.loads(ack.value)['ok']
        sockets[0].wait_for_event('framereceived', predicate=lambda msg: json.loads(msg)['t'] == 'state')
    result.update(locked=go.is_disabled(), connections=len(sockets))
    context.close()
    print(json.dumps(result))
)PY";
        juce::ChildProcess browser;
        if (! require (browser.start (juce::StringArray { "python", "-B", "-c", Text::fromUTF8 (script), link,
                                                           f.scratch.folder.getFullPathName(), change ? "project" : "cart" }),
                       "start Playwright phone")) return {};
        bool opened = false;
        while (browser.isRunning())
        {
            // Keep the actual MainComponent timer and WebSocket dispatch live.
            dispatch();
            if (change && ! opened && ready.existsAsFile())
            {
                f.main->openProjectFile (nextProject);
                f.settle(); // process the old project's stopAll before the new list reaches the phone
                opened = true;
            }
            MsgWaitForMultipleObjects (0, nullptr, FALSE, 20, QS_ALLINPUT);
        }
        dispatch();
        const auto output = browser.readAllProcessOutput().replace (link, "[loopback]");
        const auto result = juce::JSON::parse (output);
        if (! require (browser.getExitCode() == 0 && result.isObject() && (int) result["connections"] == 1,
                       "one continuous phone connection: " + output)) return {};
        if (! require (! (bool) result["enabled"] || (bool) result["accepted"], "GO acknowledged when enabled")) return {};
        return result;
    }

    void switchProject()
    {
        beginTest (ko ("audit1212 E13v-E3-04: 연결된 폰의 프로젝트 이름과 GO 대상이 함께 바뀐다"));
        Rig f;
        const auto a = f.scratch.folder.getChildFile ("Show-A.enqueue");
        const auto b = f.scratch.folder.getChildFile ("Show-B.enqueue");
        f.addSound ("Cue-A");
        if (! require (Access::saveAs (*f.main, a) && f.command (CommandIDs::newProject), "save show A")) return;
        const auto second = f.addSound ("Cue-B");
        if (! require (Access::saveAs (*f.main, b), "save show B")) return;
        f.main->openProjectFile (a);
        f.settle();
        if (! require (f.main->getProjectFile() == a, "open A")) return;
        const auto result = phone (f, b);
        if (! result.isObject()) return;
        const float peak = f.render (8);
        if (! require (result["first"].toString().endsWith ("Show-A") && f.main->getProjectFile() == b
                       && result["row"].toString() == "Cue-B" && f.engine.isPlaying (second.id) && peak > 0.05f,
                       "list updated and phone GO fired B")) return;
        const auto heading = result["heading"].toString();
        logMessage ("PC Show-A -> Show-B, phone heading" + heading + ", title = " + result["title"].toString()
                    + ", list and GO = Cue-B, peak = " + Text (peak, 6));
        expect (heading.endsWith ("Show-B") && result["title"].toString() == "Show-B", "both phone titles follow B");
    }

    void cartGo()
    {
        beginTest (ko ("audit1212 E13v-E3-11: 재개할 큐가 없는 카트는 폰에 실행 불가능한 다음 큐와 GO를 표시하지 않는다"));
        Rig f;
        auto& doc = f.document();
        doc.settings.doubleGoSeconds = 10.0;
        const int cart = doc.addContainer ("FXCart", true);
        doc.setActiveContainer (cart);
        if (! require (f.sound ("Chime", 3.0, [] (double) { return 0.25f; }), "cart with sound")) return;
        const auto id = doc.cues.get (0).id;
        doc.setActiveContainer (0);
        if (! require (! doc.isActiveCart() && f.engine.getPlayingCues().empty(), "connect on list with nothing running")) return;
        const auto result = phone (f);
        if (! result.isObject()) return;
        if (! require (doc.isActiveCart(), "phone selected cart")) return;
        const auto peak = f.render (8);
        const bool started = f.engine.isPlaying (id);
        const bool locked = Access::controller (*f.main).isGoLocked();
        const auto next = result["next"].toString();
        const bool enabled = result["enabled"];
        logMessage ("cart next = " + result["number"].toString() + " " + next + " " + result["length"].toString()
                    + ", GO enabled = " + Text ((int) enabled) + ", playing = " + Text ((int) started)
                    + ", peak = " + Text (peak, 6) + ", GO interval consumed = " + Text ((int) locked)
                    + ", phone disabled after = " + Text ((int) result["locked"]));
        expect ((next.isEmpty() && ! enabled && ! locked) || (started && peak > 0.2f),
                "no unusable GO or lockout on an idle cart");
    }
};

static Audit1212E13vTests audit1212E13vTests;
}
}
