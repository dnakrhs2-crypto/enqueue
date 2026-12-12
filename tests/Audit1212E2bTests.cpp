#include "VolumeCueUiTestSupport.h"
#include "TestGainPlugin.h"
#include "ui/GroupModeLabels.h"
#include "ui/PluginChainComponent.h"

#include <cmath>

namespace gocue::tests
{
namespace
{
using namespace volume_ui;
using Access = ReopenLastProjectTestAccess;
using Key = juce::KeyPress;
constexpr int ctrl = juce::ModifierKeys::commandModifier;
constexpr int ctrlShift = ctrl | juce::ModifierKeys::shiftModifier;

double secondsNow()
{
    return juce::Time::getMillisecondCounterHiRes() * 0.001;
}

struct Session : Fixture
{
    // Use the same time base as the scheduler owned by MainComponent.
    Session() { controller().clock = secondsNow; }

    CueController& controller() { return Access::controller (*main); }
    CueList& cues() { return document().cues; }

    void seedRandom (int seed)
    {
        controller().randomChoice = [rng = juce::Random (seed)] (int count) mutable { return rng.nextInt (count); };
    }

    juce::Uuid effect (const juce::String& title, double preWait = 0.0)
    {
        const auto id = addSound (title).id;
        cues().update (cues().indexOf (id), [preWait] (Cue& cue)
        {
            cue.audio.infiniteLoop = false;
            cue.preWaitSeconds = preWait;
        });
        return id;
    }

    juce::String playing()
    {
        juce::StringArray names;
        for (const auto& cue : cues().getAll())
            if (engine.isPlaying (cue.id)) names.add (cue.name);
        return names.isEmpty() ? "-" : names.joinIntoString ("+");
    }

    float peak()
    {
        settle();
        engine.renderBlock (out, out.getNumSamples());
        return out.getMagnitude (0, out.getNumSamples());
    }

    // Like AuditFix0923CueTests, let the installed JUCE timers run while
    // feeding the offline engine at its sample rate. Observe actual starts.
    void renderUntil (double deadline, const std::function<void()>& observe = {})
    {
        const double blockTime = out.getNumSamples() / engine.getSampleRate();
        double next = secondsNow();
        while (secondsNow() < deadline)
        {
            dispatch();
            juce::Timer::callPendingTimersSynchronously();
            if (observe) observe();
            const auto nowSeconds = secondsNow();
            while (next <= nowSeconds)
            {
                engine.renderBlock (out, out.getNumSamples());
                engine.reapIfNeeded();
                next += blockTime;
            }
            juce::Thread::sleep (2);
        }
    }

    juce::AudioBuffer<float> out { 2, 512 };
};

class Audit1212E2bTests final : public juce::UnitTest
{
public:
    Audit1212E2bTests() : UnitTest ("Audit1212 E2b", "Enqueue") {}

    void runTest() override
    {
        beginTest ("audit1212 E2b-11: undoing B's duplicate keeps A's VST3 edit");
        pluginUndo();

        beginTest ("Cue and master bypass undo independently of edits to the other insert");
        bypassUndo();

        beginTest ("audit1212 E2b-13: second GO advances a collapsed final playlist to B");
        collapsedPlaylist();

        beginTest ("audit1212 E2b-15: GO after devamp starts C without restarting B");
        devamp();

        beginTest ("audit1212 E2b-15: GO after an auto-followed devamp starts C without restarting B");
        deferredDevamp (true);

        beginTest ("audit1212 E2b-15: a pre-wait devamp advances standby in its original tab");
        deferredDevamp (false);

        beginTest ("audit1212 E2b-19: random group plays one child per GO");
        randomGroup();

        beginTest ("audit1212 E2b-20: shuffled loop continues across disabled children");
        shuffledLoop (10294);  // ABDCE -> DEABC, five consecutive disabled slots
        shuffledLoop (10300);  // ABCDE -> CDEAB, six consecutive disabled slots

        beginTest ("audit1212 E2b-22: replay preserves recorded starts including pre-wait");
        recordedWait();

        beginTest ("audit1212 E2b-23: cart recording keeps a playable timeline");
        cartRecording();
        cartOnlyReplay();

        beginTest ("audit1212 E2b-26: Ctrl+N after a finished pre-wait cue needs no warning");
        finishedWait();
    }

private:
    void press (Session& f, int code, int mods = 0, juce::Component* origin = nullptr)
    {
        const Key key (code, mods, 0);
        f.now = secondsNow();
        expect (f.key (key, origin != nullptr ? *origin : f.table()), "Shortcut " + key.getTextDescription());
        f.release (key);
        dispatch();
    }

    bool groupAll (Session& f, GroupPreset preset)
    {
        const int count = f.cues().size();
        f.cues().selectAll();
        expect (f.command (CommandIDs::groupSelectedCues));
        auto* mode = child<juce::ComboBox> (f.inspector(), [] (const auto& box)
        {
            return box.getItemText (1).startsWith (ko ("플레이리스트"));
        });
        expect (mode != nullptr, "Group mode selector");
        if (mode == nullptr) return false;
        mode->setSelectedId ((int) preset + 1, juce::sendNotificationSync);
        const auto* group = f.cues().getPlayhead();
        const bool ready = group != nullptr && group->isGroup() && groupPresetOf (group->group) == preset
                           && f.cues().getPlayheadIndex() == 0 && (int) f.cues().childrenOf (0).size() == count;
        expect (ready, "Group selected with all children");
        return ready;
    }

    juce::Uuid song (Session& f, const juce::String& title)
    {
        const auto file = f.scratch.folder.getChildFile (title + ".wav");
        {
            std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
            auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                .withSampleRate (44100).withNumChannels (2).withBitsPerSample (16));
            if (writer == nullptr)
            {
                expect (false, "Could not write " + title);
                return juce::Uuid::null();
            }
            juce::AudioBuffer<float> data (2, 44100);
            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::fill (data.getWritePointer (ch), 0.1f, data.getNumSamples());
            for (int i = 0; i < 12; ++i)
                writer->writeFromAudioSampleBuffer (data, 0, data.getNumSamples());
        }
        static_cast<juce::FileDragAndDropTarget&> (*f.main).filesDropped ({ file.getFullPathName() }, 0, 0);
        const auto* added = f.cues().getSelected();
        expect (added != nullptr && added->file == file && added->durationSeconds >= 11.9, "Import " + title);
        return added != nullptr ? added->id : juce::Uuid::null();
    }

    void pluginUndo()
    {
        Session f;
        const auto a = f.addSound ("A").id;
        const auto b = f.effect ("B");
        f.cues().setSelectedIndex (0);

        // Same built VST3 as ControlPluginParamsTests, in the Enqueue host.
        const auto path = juce::File (LM_VST3_SHELL).getSiblingFile ("LiveMix Test Params.vst3");
        auto& host = f.engine.getPluginHost();
        juce::OwnedArray<juce::PluginDescription> types;
        if (auto* vst = host.getVST3Format()) vst->findAllTypesForFile (types, path.getFullPathName());
        expect (! types.isEmpty(), "Enumerate the local Params VST3 fixture");
        if (types.isEmpty()) return;
        juce::String error;
        auto instance = host.createInstance (*types[0], f.engine.getSampleRate(), f.engine.getBlockSize(), error);
        expect (instance != nullptr, error);
        if (instance == nullptr) return;
        auto& chain = f.engine.getCueChain (a);
        f.document().perform ("Add plugin", [&] { chain.addPlugin (std::move (instance)); }, { {}, true });
        dispatch();

        press (f, Key::spaceKey);
        const auto original = f.peak();
        expect (f.engine.isPlaying (a) && std::abs (original - 0.05f) < 0.001f, "A plays through Drive at 0.5");
        f.cues().setSelectedIndex (f.cues().indexOf (b));
        press (f, 'D', ctrl);
        expect (f.cues().size() == 3 && f.cues().get (2).id != b && f.cues().get (2).file == f.cues().get (1).file,
                "Ctrl+D duplicated B");

        f.cues().setSelectedIndex (0);
        auto* tabs = child<juce::TabbedComponent> (f.inspector());
        const int tab = tabs != nullptr ? tabs->getTabNames().indexOf (ko ("플러그인")) : -1;
        expect (tab >= 0, "Plugin inspector tab");
        if (tab < 0) return;
        tabs->setCurrentTabIndex (tab);
        auto* strip = child<PluginChainComponent> (*tabs);
        auto* edit = strip != nullptr ? child<juce::TextButton> (*strip, [] (auto& button)
        {
            return button.getButtonText() == ko ("편집");
        }) : nullptr;
        expect (edit != nullptr && strip->getChain() == &chain, "A's plugin edit button");
        if (edit == nullptr) return;
        edit->triggerClick();
        dispatch();

        // The fixture has no custom editor. Adjust Drive in the generic
        // editor opened by the real chain strip, including its host gesture.
        juce::Slider* drive = nullptr;
        auto& desktop = juce::Desktop::getInstance();
        for (int i = 0; i < desktop.getNumComponents(); ++i)
            if (auto* window = dynamic_cast<PluginEditorWindow*> (desktop.getComponent (i));
                window != nullptr && &window->getPlugin() == chain.getSlot (0).plugin.get())
                if (auto* label = child<juce::Label> (*window, [] (auto& l) { return l.getText() == "Drive"; }))
                    drive = child<juce::Slider> (*label->getParentComponent());

        expect (drive != nullptr, "Drive slider in A's VST3 window");
        if (drive == nullptr) return;
        const auto driveValue = [&] { return f.engine.getCueChain (a).getSlot (0).plugin->getParameters()[0]->getValue(); };
        const auto initialValue = driveValue();
        drive->setValue (0.25, juce::sendNotificationSync);
        f.renderUntil (secondsNow() + 2.0);  // let the main window process the plugin change
        const auto adjusted = f.peak();
        const auto editedValue = driveValue();
        expect (std::abs (editedValue - 0.25f) < 0.001f && std::abs (adjusted - 0.025f) < 0.001f, "Drive changed the audio");
        f.table().focusTable();
        expect (f.document().getUndoName() == ko ("큐 복제"), "Undo still targets B's duplicate");
        press (f, 'Z', ctrl);
        const auto after = f.peak();
        expect (f.cues().size() == 2 && f.cues().indexOf (b) == 1 && f.engine.isPlaying (a), "Undo removed the copy while A continued");
        const auto value = driveValue();
        const auto detail = "Drive " + juce::String (initialValue, 2) + " -> " + juce::String (editedValue, 2)
                            + " -> " + juce::String (value, 2) + ", peak " + juce::String (original, 4)
                            + " -> " + juce::String (adjusted, 4) + " -> " + juce::String (after, 4);
        expect (std::abs (value - editedValue) < 0.001f && std::abs (after - adjusted) < 0.001f, detail);
    }

    void bypassUndo()
    {
        Session f;
        auto& cue = f.engine.getCueChain (f.addSound ("A").id);
        auto& master = f.engine.getMasterChain();
        for (auto* chain : { &cue, &master })
            chain->addPlugin (std::make_unique<TestGainPlugin> (1.0f));

        for (auto* edited : { &cue, &master })
        {
            auto& other = edited == &cue ? master : cue;
            auto* gain = dynamic_cast<TestGainPlugin*> (other.getSlot (0).plugin.get());
            expect (gain != nullptr);
            if (gain == nullptr) return;
            f.document().perform ("Bypass", [&] { edited->setBypassed (0, true); }, { {}, true });
            gain->gain = 0.25f;
            expect (f.document().undo() && ! edited->getSlot (0).bypassed.load() && gain->gain == 0.25f);
            gain->gain = 0.75f;
            expect (f.document().redo() && edited->getSlot (0).bypassed.load() && gain->gain == 0.75f);
        }
    }

    void collapsedPlaylist()
    {
        Session f;
        const auto a = song (f, "A");
        const auto b = song (f, "B");
        const auto c = song (f, "C");
        if (! groupAll (f, GroupPreset::playlist)) return;
        f.table().onToggleCollapse (0, true);
        expect (! f.document().settings.goKeepsStandby && f.cues().getPlayheadIndex() == 0 && ! f.cues().isRowVisible (3),
                "Next-cue standby, collapsed last group");
        press (f, Key::spaceKey);
        f.renderUntil (secondsNow() + 1.5);
        const auto first = f.peak();
        expect (f.engine.isPlaying (a) && f.engine.getNumPlaying() == 1, "Only A after the first GO");
        const auto row = f.cues().getPlayheadIndex();
        const bool visible = f.cues().isRowVisible (row);

        press (f, Key::spaceKey);  // no re-selection between GOs
        f.renderUntil (secondsNow() + 1.5);
        const auto second = f.peak();
        expect (visible && ! f.engine.isPlaying (a) && f.engine.isPlaying (b) && ! f.engine.isPlaying (c),
                "Standby row " + juce::String (row + 1) + (visible ? " visible" : " hidden")
                + ", second GO=" + f.playing() + ", peak " + juce::String (first, 4) + " -> " + juce::String (second, 4));
    }

    void devamp()
    {
        Session f;
        const auto a = f.addSound ("A").id;  // one-second pass, infinite loop
        f.cues().setSelectedIndex (0);
        expect (f.command (CommandIDs::addDevampCue));
        const auto b = song (f, "B");
        const auto c = f.effect ("C");
        expect (f.cues().size() == 4 && f.cues().get (1).isDevamp() && f.cues().get (1).devamp.targetId == a
                && f.cues().get (1).devamp.startNextCue && f.cues().indexOf (b) == 2 && f.cues().indexOf (c) == 3);

        f.cues().setSelectedIndex (0);
        press (f, Key::spaceKey);
        f.renderUntil (secondsNow() + 1.3);
        expect (f.engine.isPlaying (a) && f.cues().getPlayheadIndex() == 1);
        press (f, Key::spaceKey);
        expect (! f.engine.isPlaying (b) && f.controller().getNumPending() == 1, "Devamp waiting for the loop end");
        f.renderUntil (secondsNow() + 2.3);
        const auto before = f.engine.getStartOrder (b);
        const auto position = [&] { return f.engine.getVirtualPosition (b) / 44100.0; };
        const auto elapsed = position();
        expect (! f.engine.isPlaying (a) && before >= 0 && elapsed > 1.0 && ! f.engine.isPlaying (c), "B started at the boundary");
        const int standby = f.cues().getPlayheadIndex();
        press (f, Key::spaceKey);
        f.settle();
        const auto after = f.engine.getStartOrder (b);
        expect (f.engine.isPlaying (c) && after == before,
                "Standby row " + juce::String (standby + 1) + ", GO=" + f.playing()
                + ", B start order " + juce::String (before) + " -> " + juce::String (after)
                + ", position " + juce::String (elapsed, 2) + "s -> " + juce::String (position(), 2) + "s");
    }

    void deferredDevamp (bool follow)
    {
        Session f;
        const auto a = f.addSound ("A").id;
        if (follow)
        {
            f.effect ("X");
            f.cues().update (1, [] (Cue& cue) { cue.continueMode = ContinueMode::autoFollow; });
        }
        Cue dev;
        dev.type = CueType::devamp;
        dev.devamp.targetId = a;
        dev.preWaitSeconds = follow ? 0.0 : 1.0;
        f.cues().add (dev);
        const auto b = song (f, "B");
        const auto c = f.effect ("C");
        f.cues().setSelectedIndex (0);
        press (f, Key::spaceKey);
        f.renderUntil (secondsNow() + 1.3);
        expect (f.engine.isPlaying (a) && f.cues().getPlayheadIndex() == 1);
        press (f, Key::spaceKey);
        expect (f.cues().getPlayheadIndex() == f.cues().indexOf (b) && ! f.engine.isPlaying (b),
                "B on standby while the devamp has not fired");
        if (follow)
            expect (f.engine.isPlaying (f.cues().get (1).id), "X playing before the devamp");
        else
        {
            expect (f.command (CommandIDs::addCueList));
            f.effect ("D");
            f.effect ("E");
            f.cues().setSelectedIndex (0);
        }

        f.renderUntil (secondsNow() + 3.3);
        const auto before = f.engine.getStartOrder (b);
        expect (! f.engine.isPlaying (a) && f.engine.isPlaying (b) && ! f.engine.isPlaying (c), "B started at the loop end");
        if (! follow)
        {
            expect (f.document().getActiveContainer() == 1 && f.cues().getPlayheadIndex() == 0, "Other tab unchanged");
            f.document().setActiveContainer (0);
        }
        const int standby = f.cues().getPlayheadIndex();
        press (f, Key::spaceKey);
        f.settle();
        expect (standby == f.cues().indexOf (c) && f.engine.isPlaying (c) && f.engine.getStartOrder (b) == before,
                "Standby row " + juce::String (standby + 1) + ", GO=" + f.playing()
                + ", B start order " + juce::String (before) + " -> " + juce::String (f.engine.getStartOrder (b)));
    }

    void randomGroup()
    {
        Session f;
        f.effect ("A");
        f.effect ("B");
        f.cues().update (0, [] (Cue& cue) { cue.continueMode = ContinueMode::autoContinue; });
        if (! groupAll (f, GroupPreset::random)) return;
        f.seedRandom (1);  // A, then the only unused child B
        press (f, Key::spaceKey);
        const auto firstPeak = f.peak();
        const auto first = f.playing();
        f.renderUntil (secondsNow() + 1.3);
        expect (f.engine.getNumPlaying() == 0, "First draw finished naturally");

        f.cues().setSelectedIndex (0);  // explicitly fire the same group again
        press (f, Key::spaceKey);
        const auto secondPeak = f.peak();
        const auto second = f.playing();
        expect (first == "A" && second == "B", "Draw 1=" + first + " (peak " + juce::String (firstPeak, 4)
                + "), draw 2=" + second + " (peak " + juce::String (secondPeak, 4) + ")");
    }

    void shuffledLoop (int seed)
    {
        Session f;
        for (auto* title : { "A", "B", "C", "D", "E" }) f.effect (title);
        if (! groupAll (f, GroupPreset::randomLoop)) return;
        const auto group = f.cues().get (0).id;
        f.cues().setSelection ({ 3, 4, 5 });
        f.table().onEditCues (f.cues().getSelectedIndices(), ko ("비활성화"),
                              [] (Cue& c) { c.armed = false; c.skipIfDisarmed = true; });
        f.cues().setSelectedIndex (0);
        // Use the production RNG with a repeatable seed. The controller does
        // both shuffles and all advances, including skipping disabled slots.
        f.seedRandom (seed);
        press (f, Key::spaceKey);
        const auto first = f.playing();
        f.renderUntil (secondsNow() + 1.4);
        const auto second = f.playing();
        expect ((first == "A" && second == "B") || (first == "B" && second == "A"), "Both enabled effects played in round one");
        f.renderUntil (secondsNow() + 1.2);
        const auto third = f.playing();
        const bool active = f.controller().isCueActive (group);
        const auto detail = "Seed " + juce::String (seed) + ": " + first + " -> " + second + " -> " + third
                            + ", group=" + (active ? "running" : "stopped") + ", peak=" + juce::String (f.peak(), 4);
        logMessage (detail);
        expect (active && third == first, "Round two must continue without repeating the last song");
    }

    struct Starts
    {
        double a = -1.0, b = -1.0;
        juce::String text() const { return "A=" + juce::String (a, 3) + "s, B=" + juce::String (b, 3) + "s"; }
    };

    void recordedWait()
    {
        Session f;
        const auto a = f.effect ("A", 3.0);
        const auto b = f.effect ("B");
        f.cues().setSelectedIndex (0);
        const auto observe = [&] (Starts& starts, double origin)
        {
            if (starts.a < 0 && f.engine.isPlaying (a)) starts.a = secondsNow() - origin;
            if (starts.b < 0 && f.engine.isPlaying (b)) starts.b = secondsNow() - origin;
        };

        Starts recorded, replay;
        const auto start = secondsNow();
        press (f, 'E', ctrlShift);
        expect (f.controller().isRecording());
        f.renderUntil (start + 1.0);
        press (f, Key::spaceKey);
        expect (f.controller().hasPendingFor (a) && ! f.engine.isPlaying (a), "A in its 3s pre-wait");
        f.renderUntil (start + 6.0, [&] { observe (recorded, start); });
        press (f, Key::spaceKey);
        f.renderUntil (start + 7.5, [&] { observe (recorded, start); });
        expect (f.controller().getNumRecorded() == 2 && std::abs (recorded.a - 4) < 0.5 && std::abs (recorded.b - 6) < 0.5,
                "Recording: " + recorded.text());
        press (f, 'E', ctrlShift);
        const auto* group = f.cues().getSelected();
        const auto index = f.cues().getSelectedIndex();
        const bool ready = group != nullptr && group->isGroup() && group->group.mode == GroupMode::timeline
                           && f.cues().childrenOf (index).size() == 2 && f.engine.getNumPlaying() == 0;
        expect (ready, "Recorded timeline selected, both original sounds ended");
        if (! ready) return;
        const auto rows = f.cues().childrenOf (index);
        const auto& first = f.cues().get (rows[0]);
        const auto& second = f.cues().get (rows[1]);
        expect (first.isControl() && first.control.targetId == a && second.isControl() && second.control.targetId == b,
                "The two timeline entries target A and B in order");
        const Starts offsets { first.preWaitSeconds, second.preWaitSeconds };
        logMessage ("Recorded " + recorded.text() + ", timeline offsets " + offsets.text());

        const auto play = secondsNow();
        press (f, Key::spaceKey);
        f.renderUntil (play + 8.0, [&] { observe (replay, play); });
        expect (replay.a >= 0 && replay.b >= 0 && replay.a < replay.b
                && std::abs (replay.a - recorded.a) < 0.5 && std::abs (replay.b - recorded.b) < 0.5,
                "Replay " + replay.text());
    }

    static void clickCart (CueCartView& cart, int slot)
    {
        // Centres of the first two cells of the default 4 by 4 cart.
        const juce::Point<float> point ((2 * slot + 1) * cart.getWidth() / 8.0f, cart.getHeight() / 8.0f);
        const auto time = juce::Time::getCurrentTime();
        const juce::MouseEvent click (juce::Desktop::getInstance().getMainMouseSource(), point,
            juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &cart, &cart, time, point, time, 1, false);
        cart.mouseDown (click);
        cart.mouseUp (click);
    }

    void cartRecording()
    {
        Session f;
        expect (f.command (CommandIDs::addCart));
        auto* cart = child<CueCartView> (*f.main);
        expect (cart != nullptr && cart->isVisible() && f.document().isActiveCart(), "Active cart");
        if (cart == nullptr) return;
        const auto a = f.effect ("A");
        const auto b = f.effect ("B");
        press (f, 'E', ctrlShift, cart);
        expect (f.controller().isRecording(), "Start recording from the cart");
        clickCart (*cart, 0);
        expect (f.engine.isPlaying (a) && f.controller().getNumRecorded() == 1);
        f.renderUntil (secondsNow() + 3.0);
        clickCart (*cart, 1);
        expect (f.engine.isPlaying (b) && f.controller().getNumRecorded() == 2);
        f.renderUntil (secondsNow() + 1.3);
        press (f, 'E', ctrlShift, cart);
        expect (! f.controller().isRecording());

        // The cart itself should stay flat. A timeline in any list counts.
        int timelines = 0, looseStarts = 0;
        bool paired = false;
        juce::StringArray offsets;
        f.document().forEachList ([&] (CueList& list)
        {
            for (int i = 0; i < list.size(); ++i)
            {
                const auto& cue = list.get (i);
                if (cue.isControl() && cue.control.kind == ControlKind::start)
                {
                    if (cue.parentId.isNull()) ++looseStarts;
                    offsets.add (juce::String (cue.preWaitSeconds, 3));
                }
                if (! cue.isGroup() || cue.group.mode != GroupMode::timeline) continue;
                ++timelines;
                const auto children = list.childrenOf (i);
                if (children.size() != 2) continue;
                const auto& x = list.get (children[0]);
                const auto& y = list.get (children[1]);
                if (x.isControl() && y.isControl() && x.control.kind == ControlKind::start && y.control.kind == ControlKind::start
                    && x.control.targetId == a && y.control.targetId == b && std::abs (y.preWaitSeconds - x.preWaitSeconds - 3) < 0.5)
                    paired = true;
            }
        });
        expect (paired, "Recorded 2 clicks, timelines=" + juce::String (timelines) + ", loose starts=" + juce::String (looseStarts)
                + ", start offsets (s)=" + offsets.joinIntoString (", "));
    }

    void cartOnlyReplay()
    {
        Session f;
        f.document().setContainerCart (0, true, 4, 4);
        auto* cart = child<CueCartView> (*f.main);
        expect (cart != nullptr && f.document().isActiveCart() && f.document().getNumContainers() == 1);
        if (cart == nullptr) return;
        const auto a = f.effect ("A", 3.0);
        const auto b = f.effect ("B");
        f.cues().update (0, [] (Cue& cue) { cue.continueMode = ContinueMode::autoContinue; });
        press (f, 'E', ctrlShift, cart);
        clickCart (*cart, 0);
        expect (f.engine.isPlaying (a) && ! f.engine.isPlaying (b));
        const auto file = f.scratch.folder.getChildFile ("cart-only.enqueue");
        expect (Access::saveAs (*f.main, file));
        f.main->openProjectFile (file);
        f.settle();
        expect (! f.document().isActiveCart() && f.document().getNumContainers() == 2
                && f.document().cueIdsOf (0) == std::vector<juce::Uuid> { a, b });
        expect (f.cues().size() == 2 && f.cues().get (0).isGroup() && f.cues().get (1).parentId == f.cues().get (0).id);
        f.cues().setPlayheadIndex (0);
        press (f, Key::spaceKey);
        f.renderUntil (secondsNow() + 1.5);
        expect (f.controller().hasPlayed (a) && ! f.controller().hasPlayed (b) && ! f.controller().hasPendingStarts(),
                "Reopened timeline reproduces the cart click without A's 3s pre-wait or automatic B");
    }

    void finishedWait()
    {
        Session f;
        const auto a = f.effect ("A", 2.0);
        f.cues().setSelectedIndex (0);
        expect (Access::saveAs (*f.main, f.scratch.folder.getChildFile ("finished.enqueue")));
        expect (f.main->isIdleForInterruptions(), "Saved project in edit mode without a pending start");
        press (f, Key::spaceKey);
        expect (f.controller().hasPendingFor (a) && ! f.engine.isPlaying (a), "A waiting");
        f.renderUntil (secondsNow() + 8.0);  // 2 s pre-wait, 1 s audio, 5 s idle
        const auto pending = f.controller().getNumPending();
        const bool reported = f.controller().hasPendingStarts();
        expect (f.controller().hasPlayed (a) && ! f.main->hasUnsavedChanges() && f.engine.getNumPlaying() == 0
                && pending == 0 && f.controller().getRunningWaits().empty(), "Cue finished with no edits or active waits");
        press (f, 'N', ctrl);
        auto* alert = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
        const auto message = alert != nullptr ? alert->getDescription() : juce::String ("none");
        expect (alert == nullptr && f.main->getProjectFile() == juce::File() && f.cues().isEmpty(),
                "Ctrl+N after 5s idle, pending=" + juce::String (pending) + ", hasPendingStarts=" + (reported ? "true" : "false")
                + ", dialog=" + message);
        if (alert != nullptr) alert->exitModalState (0);
        dispatch();
    }
};

static Audit1212E2bTests audit1212E2bTests;
}
}
