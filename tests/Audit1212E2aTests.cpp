#include "VolumeCueUiTestSupport.h"
#include "ui/GroupModeLabels.h"
#include "ui/WorkspaceSettingsDialog.h"

#include <cmath>

namespace gocue::tests
{
namespace
{
using namespace volume_ui;
using Access = ReopenLastProjectTestAccess;
using Key = juce::KeyPress;

// Stereo-only version of the device in OutputLimitTests.cpp. prepare() alone
// leaves the device stopped, so MainComponent would defer every open cue.
class StereoDevice final : public juce::AudioIODevice
{
public:
    explicit StereoDevice (const juce::String& name) : AudioIODevice (name, name) {}
    juce::StringArray getOutputChannelNames() override { return { "L", "R" }; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { 44100.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 512 }; }
    int getDefaultBufferSize() override { return 512; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { opened = true; return {}; }
    void close() override { stop(); opened = false; }
    bool isOpen() override { return opened; }
    void start (juce::AudioIODeviceCallback* cb) override
    {
        callback = cb;
        if (callback != nullptr) callback->audioDeviceAboutToStart (this);
    }
    void stop() override
    {
        if (callback != nullptr) callback->audioDeviceStopped();
        callback = nullptr;
    }
    bool isPlaying() override { return callback != nullptr; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return 512; }
    double getCurrentSampleRate() override { return 44100.0; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return juce::BigInteger (3); }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

private:
    bool opened = false;
    juce::AudioIODeviceCallback* callback = nullptr;
};

class StereoType final : public juce::AudioIODeviceType
{
public:
    StereoType() : AudioIODeviceType ("Audit stereo") {}
    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool) const override { return { getTypeName() }; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    bool hasSeparateInputsAndOutputs() const override { return false; }
    int getIndexOfDevice (juce::AudioIODevice* d, bool) const override { return d != nullptr && d->getName() == getTypeName() ? 0 : -1; }
    juce::AudioIODevice* createDevice (const juce::String&, const juce::String&) override { return new StereoDevice (getTypeName()); }
};

class Audit1212E2aTests final : public juce::UnitTest
{
public:
    Audit1212E2aTests() : UnitTest ("Audit1212 E2a", "Enqueue") {}

    void runTest() override
    {
        beginTest ("audit1212 E2a-01: Alt+Space keeps A paused and auditions B");
        pausedShow();

        beginTest ("audit1212 E2a-01: play/pause Space pauses and resumes Alt+Space and Alt+V auditions");
        spaceDuringAudition (true, false);
        spaceDuringAudition (true, true);

        beginTest ("audit1212 E2a-01: with play/pause off Space skips paused auditions and resumes live audio");
        spaceDuringAudition (false, false);

        beginTest ("audit1212 E2a-02: audition preserves live audio and pending starts");
        fadeStop (false);
        fadeStop (true);

        beginTest ("audit1212 E2a-03: audition leaves the live playlist on A");
        playlist();

        beginTest ("audit1212 E2a-06: opening with A disabled never starts B");
        disabledStart();

        beginTest ("audit1212 E2a-07: automatic numbering and Ctrl+R keep numbers unique");
        automaticNumber();
        renumber();

        beginTest ("audit1212 E2a-08: cue 9 starts with the second list active");
        inactiveStart();

        beginTest ("audit1212 E2a-08: open uses the saved active list for legacy duplicate numbers");
        legacyNumber (true, false);

        beginTest ("audit1212 E2a-08: close uses the active list for legacy duplicate numbers");
        legacyNumber (false, false);

        beginTest ("audit1212 E2a-08: ambiguous matches outside the active list never start on open or close");
        legacyNumber (true, true);
        legacyNumber (false, true);

        beginTest ("audit1212 E2a-09: undo in another list keeps B on standby for GO");
        undoInOtherList();

        beginTest ("Close targets an armed cart cue and its sequence without switching tabs");
        closeInCart();

        beginTest ("Renumber reuses selected numbers but rejects a conflict with a cart or another generated number");
        renumberRange();

        beginTest ("Undo and redo a tab reorder with an independent standby and multiple selected cues");
        undoTabMove();
    }

private:
    // Import finite, distinguishable files through the main window. The last
    // sampled block is well before either file ends, even after the 2 s fade.
    juce::Uuid drop (Fixture& f, const juce::String& cueName)
    {
        const auto file = f.scratch.folder.getChildFile (cueName + ".wav");
        {
            std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
            auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                .withSampleRate (44100).withNumChannels (2).withBitsPerSample (16));
            if (writer == nullptr)
            {
                expect (false, "Could not create " + file.getFileName());
                return juce::Uuid::null();
            }
            juce::AudioBuffer<float> data (2, 6 * 44100);
            const float amplitude = cueName == "A" ? 0.25f : 0.5f;
            for (int i = 0; i < data.getNumSamples(); ++i)
                data.setSample (0, i, amplitude * (float) std::sin (juce::MathConstants<double>::twoPi * (i % 100) / 100.0));
            data.copyFrom (1, 0, data, 0, 0, data.getNumSamples());
            expect (writer->writeFromAudioSampleBuffer (data, 0, data.getNumSamples()));
        }

        const auto& cues = f.document().cues;
        const int before = cues.size();
        static_cast<juce::FileDragAndDropTarget&> (*f.main).filesDropped ({ file.getFullPathName() }, 0, 0);
        const auto* added = cues.getSelected();
        expect (cues.size() == before + 1 && added != nullptr && added->file == file && ! added->fileMissing, "Import " + cueName);
        return added != nullptr ? added->id : juce::Uuid::null();
    }

    void press (Fixture& f, int code, int mods = 0)
    {
        const Key key (code, mods, 0);
        f.now = juce::Time::getMillisecondCounterHiRes() * 0.001;
        expect (f.key (key, f.table()), "Shortcut " + key.getTextDescription());
        f.release (key);
        dispatch();
    }

    static float output (Fixture& f, double seconds = 0.15)
    {
        juce::AudioBuffer<float> block (2, 512);
        const int blocks = (int) std::ceil (seconds * f.engine.getSampleRate() / 512);
        for (int i = 0; i < blocks; ++i)
        {
            f.engine.renderBlock (block, 512);
            if (i % 3 == 2) Access::refreshPlayback (*f.main);
        }
        f.engine.reapIfNeeded();
        return block.getMagnitude (0, block.getNumSamples());
    }

    static bool live (const AudioEngine& engine, const juce::Uuid& id)
    {
        return engine.isPlaying (id) && ! engine.isPaused (id) && ! engine.isAuditioning (id);
    }

    static juce::String observed (const Fixture& f, const juce::Uuid& a, const juce::Uuid& b, float peak)
    {
        const auto state = [&] (const juce::Uuid& id) -> juce::String
        {
            if (! f.engine.isPlaying (id)) return "off";
            if (f.engine.isPaused (id)) return "paused";
            return f.engine.isAuditioning (id) ? "audition" : "live";
        };
        return "A=" + state (a) + ", B=" + state (b) + ", peak=" + juce::String (peak, 4);
    }

    bool noOutput (Fixture& f)
    {
        f.command (CommandIDs::workspaceSettings);
        auto* dialog = juce::Component::getCurrentlyModalComponent();
        auto* tabs = dialog != nullptr ? child<juce::TabbedComponent> (*dialog) : nullptr;
        if (tabs != nullptr)
        {
            tabs->setCurrentTabIndex (tabs->getTabNames().indexOf (ko ("오디오")));
            if (auto* box = child<juce::ComboBox> (*tabs, [] (auto& c) { return c.getItemText (1).startsWith (ko ("출력 없음")); }))
                box->setSelectedId (2, juce::sendNotificationSync);
        }
        WorkspaceSettingsDialog::closeIfOpen();
        dispatch();
        const bool ready = f.document().settings.audition == WorkspaceSettings::Audition::none;
        expect (ready, "Set audition to no output in Project Settings > Audio");
        return ready;
    }

    void toggle (Fixture& f, const juce::String& tab, const juce::String& label)
    {
        auto* tabs = child<juce::TabbedComponent> (f.inspector());
        expect (tabs != nullptr, "Inspector tabs");
        if (tabs == nullptr) return;
        tabs->setCurrentTabIndex (tabs->getTabNames().indexOf (tab));
        auto* button = child<juce::ToggleButton> (*tabs, [&] (auto& b) { return b.getButtonText() == label; });
        expect (button != nullptr && button->isEnabled(), label);
        if (button != nullptr) button->triggerClick();
        dispatch();
    }

    void startA (Fixture& f, const juce::Uuid& a, const juce::Uuid& b)
    {
        f.document().cues.setSelectedIndex (0);   // A, or the playlist containing A
        press (f, Key::spaceKey);
        const auto peak = output (f, 1.0);
        logMessage ("GO: " + observed (f, a, b, peak));
        expect (live (f.engine, a) && ! f.engine.isPlaying (b) && std::abs (peak - 0.25f) < 0.001f, "A on the main output");
    }

    void pausedShow()
    {
        Fixture f;
        if (! noOutput (f)) return;
        const auto a = drop (f, "A");
        const auto b = drop (f, "B");
        startA (f, a, b);
        press (f, 'P');
        const auto pausedPeak = output (f);
        logMessage ("P: " + observed (f, a, b, pausedPeak));
        expect (f.engine.isPaused (a) && pausedPeak < 0.00001f, "P silenced A");

        f.document().cues.setSelectedIndex (1);
        press (f, Key::spaceKey, juce::ModifierKeys::altModifier);
        const auto peak = output (f);
        expect (f.engine.isPaused (a) && f.engine.isAuditioning (b) && peak < 0.00001f,
                "Alt+Space: " + observed (f, a, b, peak));
    }

    void spaceDuringAudition (bool playPause, bool preview)
    {
        Fixture f;
        if (! noOutput (f)) return;
        if (playPause) expect (f.command (CommandIDs::toggleSpaceBarPlayPause));
        expect (f.settings.getSpaceBarPlayPause() == playPause);
        const auto a = drop (f, "A");
        const auto b = drop (f, "B");
        f.document().cues.setSelectedIndex (0);
        press (f, preview ? 'V' : Key::spaceKey, juce::ModifierKeys::altModifier);
        const auto first = output (f, 2.0);
        const auto order = f.engine.getStartOrder (a);
        expect (f.engine.isAuditioning (a) && ! f.engine.isPaused (a) && first < 0.00001f);

        press (f, playPause ? Key::spaceKey : 'P');
        const auto paused = output (f);
        expect (f.engine.isPaused (a) && f.engine.isAuditioning (a) && ! f.engine.isPlaying (b) && paused < 0.00001f,
                juce::String (preview ? "After Alt+V: " : "After Alt+Space: ") + observed (f, a, b, paused));

        press (f, Key::spaceKey);
        const auto peak = output (f);
        if (playPause)
        {
            expect (f.engine.isAuditioning (a) && ! f.engine.isPaused (a) && f.engine.getStartOrder (a) == order
                    && ! f.engine.isPlaying (b) && peak < 0.00001f, "Resume audition: " + observed (f, a, b, peak));
            return;
        }

        expect (f.engine.isPaused (a) && live (f.engine, b) && std::abs (peak - 0.5f) < 0.001f,
                "GO past paused audition: " + observed (f, a, b, peak));
        const auto liveOrder = f.engine.getStartOrder (b);
        press (f, 'P');
        const auto bothPaused = output (f);
        expect (f.engine.isPaused (a) && f.engine.isPaused (b) && bothPaused < 0.00001f,
                "Both paused: " + observed (f, a, b, bothPaused));
        f.document().cues.setSelectedIndex (0);
        press (f, Key::spaceKey);
        const auto resumed = output (f);
        expect (f.engine.isPaused (a) && live (f.engine, b) && f.engine.getStartOrder (b) == liveOrder
                && std::abs (resumed - 0.5f) < 0.001f, "Resume only live B: " + observed (f, a, b, resumed));
    }

    void fadeStop (bool withWait)
    {
        Fixture f;
        if (! noOutput (f)) return;
        auto& cues = f.document().cues;
        auto& controller = Access::controller (*f.main);
        const auto a = drop (f, "A");
        auto c = juce::Uuid::null();
        if (withWait)
        {
            c = drop (f, "C");
            cues.update (0, [] (Cue& cue) { cue.continueMode = ContinueMode::autoContinue; });
            cues.update (1, [] (Cue& cue) { cue.preWaitSeconds = 30.0; });
        }
        const auto b = drop (f, "B");
        startA (f, a, b);
        cues.setSelectedIndex (cues.indexOf (b));
        toggle (f, ko ("트리거"), ko ("시작할 때 다른 큐 페이드 정지"));
        const auto fade = cues.get (cues.indexOf (b)).fadeStopOthers;
        expect (fade.enabled && fade.scope == FadeStopScope::list && fade.seconds > 0.0);
        if (withWait)
        {
            const auto waits = controller.getRunningWaits();
            expect (waits.size() == 1 && waits.front().cueId == c && waits.front().kind == WaitProgress::Kind::preWait
                    && ! waits.front().audition, "A scheduled C's live pre-wait");
        }

        press (f, Key::spaceKey, juce::ModifierKeys::altModifier);
        const auto middle = output (f, fade.seconds / 2);
        const auto peak = output (f, fade.seconds / 2 + 0.15);
        expect (f.engine.isAuditioning (b), "B started in audition mode");
        const auto detail = "fade=" + juce::String (fade.seconds, 1) + "s, halfway peak=" + juce::String (middle, 4)
                            + ", final " + observed (f, a, b, peak);
        if (withWait)
            expect (controller.hasPendingFor (c), "A -> C auto-continue lost its 30s pre-wait, " + detail);
        else
            expect (live (f.engine, a) && std::abs (middle - 0.25f) < 0.001f && std::abs (peak - 0.25f) < 0.001f, detail);
    }

    void playlist()
    {
        Fixture f;
        if (! noOutput (f)) return;
        const auto a = drop (f, "A");
        const auto b = drop (f, "B");
        auto& cues = f.document().cues;
        cues.selectAll();
        expect (f.command (CommandIDs::groupSelectedCues));
        auto* mode = child<juce::ComboBox> (f.inspector(), [] (auto& box) { return box.getItemText (1).startsWith (ko ("플레이리스트")); });
        expect (mode != nullptr, "Playlist mode selector");
        if (mode == nullptr) return;
        mode->setSelectedId ((int) GroupPreset::playlist + 1, juce::sendNotificationSync);
        expect (cues.get (0).isGroup() && cues.get (0).group.mode == GroupMode::playlist && cues.childrenOf (0).size() == 2);
        startA (f, a, b);

        cues.setSelectedIndex (0);
        press (f, Key::spaceKey, juce::ModifierKeys::altModifier);
        const auto peak = output (f);
        expect (live (f.engine, a) && ! live (f.engine, b) && std::abs (peak - 0.25f) < 0.001f,
                "Playlist reselected: " + observed (f, a, b, peak));
    }

    void setOpenCue (Fixture& f, const juce::String& number)
    {
        auto settings = f.document().settings;
        settings.startOnOpen = true;
        settings.startOnOpenCue = number;
        f.document().setSettings (settings);
    }

    bool startDevice (Fixture& f)
    {
        auto& devices = f.engine.getDeviceManager();
        devices.addAudioDeviceType (std::make_unique<StereoType>());
        if (devices.getAvailableDeviceTypes().size() != 1)
        {
            expect (false, "Expected only the in-memory device");
            return false;
        }
        const auto error = f.engine.initialise (nullptr);
        expect (error.isEmpty() && f.engine.isDeviceRunning(), "Start in-memory stereo device: " + error);
        return error.isEmpty() && f.engine.isDeviceRunning();
    }

    float saveAndReopen (Fixture& f, const juce::String& projectName)
    {
        const auto file = f.scratch.folder.getChildFile (projectName + ".enqueue");
        expect (Access::saveAs (*f.main, file));
        f.main->openProjectFile (file);
        // The old project's stop closes the output gate on the next audio
        // block. MainComponent's normal timer then retries the open cue.
        const float peak = output (f);
        dispatch();
        expect (f.main->getProjectFile() == file && ! f.document().canUndo() && juce::Component::getCurrentlyModalComponent() == nullptr,
                "Reopened saved project without warnings");
        expect (f.engine.isDeviceRunning() && ! f.engine.isResetOutstanding() && ! Access::pendingAutoStart (*f.main),
                "Device ready, previous stop complete and no deferred start left");
        return peak;
    }

    void disabledStart()
    {
        Fixture f;
        if (! startDevice (f)) return;
        auto& doc = f.document();
        const auto a = drop (f, "A");
        setOpenCue (f, "1");
        const auto b = drop (f, "B");
        doc.cues.setSelectedIndex (0);
        toggle (f, ko ("기본"), ko ("비활성화"));

        const auto peak = saveAndReopen (f, "disabled");
        expect (doc.settings.startOnOpen && doc.settings.startOnOpenCue == "1" && doc.cues.size() == 2
                && doc.cues.get (0).id == a && doc.cues.get (0).number == "1" && ! doc.cues.get (0).armed
                && doc.cues.get (1).id == b && doc.cues.get (1).armed, "Disabled cue 1 followed by armed B");
        expect (! f.engine.isPlaying (a) && ! f.engine.isPlaying (b) && peak < 0.00001f,
                "Open on disabled A: " + observed (f, a, b, peak));
    }

    void closeInCart()
    {
        Fixture f;
        auto& doc = f.document();
        expect (f.command (CommandIDs::addCart));
        const auto a = drop (f, "A");
        const auto b = drop (f, "B");
        doc.cues.update (0, [] (Cue& c) { c.armed = false; c.continueMode = ContinueMode::autoContinue; });
        doc.settings.startOnClose = true;
        doc.settings.startOnCloseCue = doc.cues.get (0).number;
        doc.setActiveContainer (0);
        bool closed = false;
        f.main->fireCloseCueThen ([&] { closed = true; });
        expect (closed && ! f.engine.isPlaying (a) && ! f.engine.isPlaying (b), "Disabled A cannot start B");

        doc.listContaining (a)->update (0, [] (Cue& c) { c.armed = true; });
        closed = false;
        f.main->fireCloseCueThen ([&] { closed = true; });
        expect (! closed && doc.getActiveContainer() == 0 && live (f.engine, a) && live (f.engine, b),
                "Closing waits for the specified cue and allows auto-continue");
    }

    void undoTabMove()
    {
        Fixture f;
        auto& doc = f.document();
        auto settings = doc.settings;
        settings.lockPlayheadToSelection = false;
        doc.setSettings (settings);
        for (auto* title : { "A", "B", "C" }) f.addSound (title);
        doc.cues.setSelection ({ 0, 2 }, 0);
        doc.cues.setPlayheadIndex (1);
        expect (f.command (CommandIDs::addCart));
        f.addSound ("X");
        f.addSound ("Y");
        doc.cues.setPlayheadIndex (0);
        doc.cues.setSelectedIndex (1);
        expect (doc.cues.getSelectedIndex() == 1 && doc.cues.getPlayheadIndex() == 0, "Cart cursors set independently");
        doc.perform ("Move tab", [&] { doc.moveContainer (0, 1); });

        for (bool redo : { false, true })
        {
            expect (redo ? doc.redo() : doc.undo());
            expect (doc.isActiveCart() && doc.cues.getSelectedIndex() == 1 && doc.cues.getPlayheadIndex() == 0);
            const auto& list = doc.listAt (redo ? 1 : 0);
            expect (list.getSelectedIndices() == std::vector<int> { 0, 2 } && list.getSelectedIndex() == 0
                    && list.getPlayheadIndex() == 1 && list.get (1).name == "B");
        }
    }

    void automaticNumber()
    {
        Fixture f;
        auto& doc = f.document();
        const auto a = drop (f, "A");
        expect (doc.cues.get (0).number == "1");
        expect (f.command (CommandIDs::addCueList));
        expect (doc.getActiveContainer() == 1 && doc.cues.isEmpty() && doc.settings.autoNumber);
        const auto b = drop (f, "B");
        const auto number = doc.cues.get (0).number;
        expect (doc.containerOf (a) == 0 && doc.containerOf (b) == 1);
        expect (number.isNotEmpty() && ! doc.isNumberTaken (number, b),
                "Automatic: list 1 A=1, list 2 B=" + number);
    }

    void renumber()
    {
        Fixture f;
        auto& doc = f.document();
        drop (f, "A");
        const auto b = drop (f, "B");
        expect (doc.cues.get (0).number == "1" && doc.cues.get (1).number == "2" && doc.cues.getSelectedIndex() == 1);
        press (f, 'R', juce::ModifierKeys::commandModifier);
        auto* alert = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
        auto* start = alert != nullptr ? alert->getTextEditor ("start") : nullptr;
        auto* apply = alert != nullptr ? alert->getButton (ko ("적용")) : nullptr;
        expect (start != nullptr && apply != nullptr, "Ctrl+R opened the renumber dialog");
        if (start == nullptr || apply == nullptr) return;
        start->setText ("1");
        apply->triggerClick();
        dispatch();
        const auto number = doc.cues.get (doc.cues.indexOf (b)).number;
        expect (! doc.isNumberTaken (number, b), "Ctrl+R: A=" + doc.cues.get (0).number + ", B=" + number);
    }

    void renumberRange()
    {
        Fixture f;
        auto& doc = f.document();
        drop (f, "A");
        drop (f, "B");
        expect (f.command (CommandIDs::addCart));
        const auto c = drop (f, "C");
        doc.setCueNumber (c, "4");
        doc.setActiveContainer (0);
        doc.cues.setSelection ({ 0, 1 });
        auto apply = [&] (const char* start, const char* increment)
        {
            press (f, 'R', juce::ModifierKeys::commandModifier);
            auto* dialog = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
            expect (dialog != nullptr);
            if (dialog == nullptr) return;
            dialog->getTextEditor ("start")->setText (start);
            dialog->getTextEditor ("increment")->setText (increment);
            dialog->getButton (ko ("적용"))->triggerClick();
            dispatch();
        };
        apply ("2", "1");
        const auto depth = doc.getHistory().getUndoDepth();
        for (auto increment : { "1", "0.0001" })
        {
            apply ("3", increment);
            expect (doc.cues.get (0).number == "2" && doc.cues.get (1).number == "3" && doc.getHistory().getUndoDepth() == depth);
        }
    }

    void inactiveStart()
    {
        Fixture f;
        if (! startDevice (f)) return;
        auto& doc = f.document();
        const auto a = drop (f, "A");
        f.table().onSetNumber (a, "9");
        setOpenCue (f, "9");
        expect (f.command (CommandIDs::addCueList));
        const auto b = drop (f, "B");
        const auto peak = saveAndReopen (f, "second-list");
        const auto* target = doc.findCueAnywhere (a);
        expect (doc.settings.startOnOpen && doc.settings.startOnOpenCue == "9" && doc.getActiveContainer() == 1
                && doc.containerOf (a) == 0 && target != nullptr && target->armed && target->number == "9"
                && ! doc.isNumberTaken ("9", a), "Unique armed cue 9 in the first list, second list active");
        expect (live (f.engine, a) && ! f.engine.isPlaying (b) && std::abs (peak - 0.25f) < 0.001f,
                "Open on list 2: " + observed (f, a, b, peak));

        // Positive control on the same device, changing only the saved tab.
        child<ContainerTabs> (*f.main)->onSelect (0);
        const auto control = saveAndReopen (f, "first-list");
        logMessage ("Open on list 1: " + observed (f, a, b, control));
        expect (doc.getActiveContainer() == 0 && live (f.engine, a) && std::abs (control - 0.25f) < 0.001f);
    }

    void legacyNumber (bool onOpen, bool ambiguous)
    {
        bool closed = false;
        Fixture f;
        if (! startDevice (f)) return;
        auto& doc = f.document();
        const auto a = drop (f, "A");
        expect (f.command (CommandIDs::addCueList));
        const auto b = drop (f, "B");
        // 0.17.11 numbered each list independently, so both first rows were 1.
        doc.cues.update (0, [] (Cue& cue) { cue.number = "1"; });
        if (ambiguous)
        {
            expect (f.command (CommandIDs::addCueList));
            expect (doc.moveContainer (1, 0));
        }
        if (onOpen)
            setOpenCue (f, "1");
        else
        {
            doc.settings.startOnClose = true;
            doc.settings.startOnCloseCue = "1";
        }
        auto peak = saveAndReopen (f, "legacy");
        expect (doc.getActiveContainer() == (ambiguous ? 2 : 1) && doc.findCueAnywhere (a) != nullptr
                && doc.findCueAnywhere (b) != nullptr && doc.findCueAnywhere (a)->number == "1"
                && doc.findCueAnywhere (b)->number == "1", "Keep the saved tab and both original numbers");
        if (! onOpen)
        {
            expect (! f.engine.isPlaying (a) && ! f.engine.isPlaying (b));
            f.main->fireCloseCueThen ([&] { closed = true; });
            if (ambiguous)
            {
                dispatch();
                auto* alert = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
                expect (! closed && alert != nullptr && alert->getName() == ko ("대상 없음"), "Report before closing");
                if (alert != nullptr) alert->exitModalState (1);
                dispatch();
            }
            expect (closed == ambiguous, "Only wait for a resolved close cue after acknowledging any warning");
            peak = output (f);
        }
        const auto state = juce::String (onOpen ? "Open: " : "Close: ") + observed (f, a, b, peak);
        if (ambiguous)
        {
            expect (! f.engine.isPlaying (a) && ! f.engine.isPlaying (b) && peak < 0.00001f, state);
            if (onOpen)
                expect (child<juce::Label> (*f.main, [] (auto& label) { return label.getText() == ko ("대상 없음"); }) != nullptr,
                        "Report the unresolved target");
        }
        else
            expect (! f.engine.isPlaying (a) && live (f.engine, b) && std::abs (peak - 0.5f) < 0.001f, state);
    }

    void undoInOtherList()
    {
        Fixture f;
        auto& doc = f.document();
        auto* tabs = child<ContainerTabs> (*f.main);
        const auto a = drop (f, "A");
        const auto b = drop (f, "B");
        expect (f.command (CommandIDs::addCueList));
        tabs->onSelect (0);
        doc.cues.setSelectedIndex (1);
        expect (doc.cues.getPlayheadIndex() == 1 && doc.cues.get (1).id == b);
        tabs->onSelect (1);
        const auto c = drop (f, "C");
        const auto* first = doc.listContaining (b);
        expect (doc.containerOf (c) == 1 && first != nullptr && first->getPlayheadIndex() == 1,
                "B still on standby after the tab change and import");

        press (f, 'Z', juce::ModifierKeys::commandModifier);
        expect (doc.getActiveContainer() == 1 && doc.cues.isEmpty() && doc.canRedo(), "Ctrl+Z undid the import");
        tabs->onSelect (0);
        const int standby = doc.cues.getPlayheadIndex();
        press (f, Key::spaceKey);
        const auto peak = output (f);
        expect (standby == 1 && ! f.engine.isPlaying (a) && live (f.engine, b) && std::abs (peak - 0.5f) < 0.001f,
                "Standby row 2 before Ctrl+Z, row " + juce::String (standby + 1) + " on return, GO: " + observed (f, a, b, peak));
    }
};

static Audit1212E2aTests audit1212E2aTests;
}
}
