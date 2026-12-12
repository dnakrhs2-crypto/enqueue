#include "ui/MainComponent.h"
#include "ui/MidiModalScope.h"
#include "app/Commands.h"
#include "app/ShortcutCatalog.h"
#include "app/UiScale.h"
#include "RemoteClient.h"
#include <windows.h>

namespace gocue::tests
{
struct RemoteTestAccess
{
    static ProjectDocument& document (MainComponent& m) { return m.document; }
    static CueController& controller (MainComponent& m) { return m.controller; }
    static remote::Service& service (MainComponent& m) { return *m.remoteService; }
    static juce::Result execute (MainComponent& m, uint64_t connection, const remote::Request& r, double time) { return m.performRemote (connection, r, time); }
    static void release (MainComponent& m, uint64_t connection) { m.releaseRemote (connection); }
    static void stopTimers (MainComponent& m) { m.stopTimer(); m.scheduler.stopTicking(); m.controller.getFadeRunner().stopTicking(); }
    static void move (MainComponent& m, int from, int before, int parent = -1)
    { if (parent >= 0) m.table.onMoveRowsInto ({ from }, parent); else m.table.onMoveRows ({ from }, before); }
    static void card (MainComponent& m, const juce::Uuid& id, const juce::String& op)
    { if (op == "stop") m.activeCues.onStopRequested (id); else m.activeCues.onPauseRequested (id, op == "resume"); }
    static void cart (MainComponent& m, const juce::Uuid& id, bool stop)
    { if (stop) m.cart.onStop (id); else if (const auto* cue = m.document.findCueAnywhere (id)) m.cart.onTrigger (*cue); }
    static void wait (MainComponent& m, const WaitProgress& w) { m.activeCues.onCancelWaitRequested (w.cueId, w.kind, w.startId); }
    static bool menuFits (MainComponent& m)
    {
        int width = 0;
        const auto names = m.getMenuBarNames();
        for (int i = 0; i < names.size(); ++i) width += m.menuBar.getLookAndFeel().getMenuBarItemWidth (m.menuBar, i, names[i]);
        return width <= m.menuBar.getWidth() && ! m.menuBar.getBounds().intersects (m.modeToggle.getBounds());
    }
    static bool hasQr (const remote::Panel& p) { return p.qr != nullptr && p.qrImage.isValid(); }
    static const juce::Label& noNetwork (const remote::Panel& p) { return p.noNetworkLabel; }
    static juce::Rectangle<int> qrBounds (const remote::Panel& p) { return p.qrBounds; }
    static juce::TextEditor& address (remote::Panel& p) { return p.addressField; }
    static int addressScrollX (remote::Panel& p)
    {
        for (auto* child : p.addressField.getChildren())
            if (auto* viewport = dynamic_cast<juce::Viewport*> (child)) return viewport->getViewPositionX();
        return -1;
    }
    static juce::TextButton& copy (remote::Panel& p) { return p.copy; }
    static juce::ComboBox& network (remote::Panel& p) { return p.network; }
    static juce::ListBox& devices (remote::Panel& p) { return p.deviceList; }
    static std::vector<juce::Component*> verticalRows (remote::Panel& p)
    { return { &p.modeLabel, &p.off, &p.addressLabel, &p.addressField, &p.networkLabel, &p.network, &p.devicesLabel, &p.deviceList, &p.renew }; }
};
namespace
{
using remote::object;
using remote::encode;
struct LoopbackScope
{
    LoopbackScope() : previous (juce::SystemStats::getEnvironmentVariable ("ENQUEUE_REMOTE_LOOPBACK", {})) { SetEnvironmentVariableW (L"ENQUEUE_REMOTE_LOOPBACK", L"1"); }
    ~LoopbackScope() { SetEnvironmentVariableW (L"ENQUEUE_REMOTE_LOOPBACK", previous.isEmpty() ? nullptr : previous.toWideCharPointer()); }
    juce::String previous;
};
struct Fixture
{
    Fixture() : storage (directory.getChildFile ("test.settings"), options()), settings (storage)
    {
        directory.createDirectory();
        engine.prepare (44100, 256);
        main = std::make_unique<MainComponent> (engine, settings, commands);
        main->setLookAndFeel (&theme);
        RemoteTestAccess::stopTimers (*main);
        controller().clock = [this] { return time * 0.001; };
        document().settings.requireKeyUp = false;
        document().settings.doubleGoSeconds = 0;
    }
    ~Fixture() { main.reset(); storage.saveIfNeeded(); directory.deleteRecursively(); }
    static juce::PropertiesFile::Options options() { juce::PropertiesFile::Options o; o.millisecondsBeforeSaving = -1; return o; }
    ProjectDocument& document() { return RemoteTestAccess::document (*main); }
    CueController& controller() { return RemoteTestAccess::controller (*main); }
    remote::Service& service() { return RemoteTestAccess::service (*main); }
    juce::var send (juce::var request, uint64_t connection = 1)
    {
        if (! request.hasProperty ("id")) request.getDynamicObject()->setProperty ("id", ++ids[connection]);
        const auto parsed = remote::Request::parse (encode (request));
        return sessions[connection].dispatch (parsed, [&] (const auto& r) { return RemoteTestAccess::execute (*main, connection, r, time); }, time);
    }
    juce::var go (bool down, int touch = 1, uint64_t connection = 1) { return send (object ({ { "t", "go" }, { "down", down }, { "touch", touch } }), connection); }
    void release (uint64_t connection) { RemoteTestAccess::release (*main, connection); sessions.erase (connection); }
    juce::Uuid addWait (const juce::String& name = "wait")
    {
        Cue cue; cue.type = CueType::control; cue.control.kind = ControlKind::wait; cue.control.seconds = 30; cue.name = name;
        document().cues.add (cue);
        return cue.id;
    }
    void waits (int count = 6) { for (int i = 0; i < count; ++i) addWait ("wait " + juce::String (i)); document().cues.setPlayheadIndex (0); }
    int waiting() { return static_cast<int> (controller().getRunningWaits().size()); }
    juce::String tab() { return document().getContainerInfo (document().getActiveContainer()).id.toString(); }
    juce::Uuid sound()
    {
        const auto file = directory.getChildFile ("tone.wav");
        if (! file.existsAsFile())
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (44100).withNumChannels (2).withBitsPerSample (16));
            juce::AudioBuffer<float> samples (2, 44100 * 3);
            for (int c = 0; c < 2; ++c) for (int s = 0; s < samples.getNumSamples(); ++s) samples.setSample (c, s, 0.25f);
            if (writer != nullptr) writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
        }
        Cue cue; cue.name = "tone"; cue.file = file; cue.durationSeconds = 3; cue.fadeOutMs = 700;
        document().cues.add (cue);
        return cue.id;
    }
    void render (int blocks = 4)
    { juce::AudioBuffer<float> buffer (2, 256); for (int i = 0; i < blocks; ++i) engine.renderBlock (buffer, 256); engine.reapIfNeeded(); }
    void publish() { service().dispatchPending(); service().publish (remote::PlaybackSnapshot::capture (engine, controller())); }
    double time = 10000;
    LoopbackScope loopback;
    juce::File directory = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("EnqueueRemoteTests", "");
    juce::PropertiesFile storage;
    AppSettings settings;
    AudioEngine engine { 0 };
    juce::ApplicationCommandManager commands;
    GoCueLookAndFeel theme;
    std::unique_ptr<MainComponent> main;
    std::map<uint64_t, remote::Session> sessions;
    std::map<uint64_t, juce::int64> ids;
};
bool ok (const juce::var& value) { return static_cast<bool> (value["ok"]); }
juce::var command (const char* cmd) { return object ({ { "t", "cmd" }, { "cmd", cmd } }); }
juce::var cueRequest (const juce::Uuid& id, const char* op)
{ return object ({ { "t", "cue" }, { "cue", id.toString() }, { "op", op }, { "order", 1 } }); }
juce::var waitRequest (const WaitProgress& wait)
{
    return object ({ { "t", "wait" }, { "cue", wait.cueId.toString() }, { "kind", wait.kind == WaitProgress::Kind::preWait ? "pre" : wait.kind == WaitProgress::Kind::postWait ? "post" : "wait" }, { "startId", wait.startId } });
}
juce::var moveRequest (Fixture& f, const juce::Uuid& id, const juce::Uuid& before = juce::Uuid::null(), const juce::Uuid& parent = juce::Uuid::null())
{
    return object ({ { "t", "move" }, { "tab", f.tab() }, { "cue", id.toString() },
        { "before", before.isNull() ? juce::var() : juce::var (before.toString()) }, { "parent", parent.isNull() ? juce::var() : juce::var (parent.toString()) } });
}
juce::Image reviewImage (juce::Component& component, const juce::String& filename, float scale = 1.0f)
{
    auto image = component.createComponentSnapshot (component.getLocalBounds(), true, scale);
    const auto output = juce::SystemStats::getEnvironmentVariable ("ENQUEUE_REMOTE_REVIEW_DIR", {});
    if (output.isNotEmpty())
    {
        auto folder = juce::File (output); folder.createDirectory();
        auto stream = folder.getChildFile (filename + ".png").createOutputStream();
        if (stream != nullptr) { stream->setPosition (0); stream->truncate(); juce::PNGImageFormat().writeImageToStream (image, *stream); }
    }
    return image;
}
}

class RemoteProtocolTests : public juce::UnitTest
{
public:
    RemoteProtocolTests() : UnitTest ("Remote protocol", "Enqueue") {}
    void runTest() override
    {
        beginTest ("invalid JSON, unknown type and wrong payload return ack false");
        for (const auto* json : { "{", "[]", "null", "{\"t\":\"unknown\",\"id\":1}", "{\"t\":\"ping\"}",
            "{\"t\":\"go\",\"id\":1,\"down\":1,\"touch\":2}", "{\"t\":\"move\",\"id\":1,\"cue\":\"a\",\"tab\":\"b\"}",
            "{\"t\":\"cue\",\"id\":1,\"cue\":\"a\",\"op\":\"toggle\",\"order\":1}" })
        {
            remote::Session session;
            bool executed = false;
            const auto reply = session.dispatch (remote::Request::parse (json), [&] (const auto&) { executed = true; return juce::Result::ok(); });
            expect (! ok (reply)); expect (! executed); expectEquals (reply["t"].toString(), juce::String ("ack"));
            expect (reply["msg"].toString().isNotEmpty());
        }
        beginTest ("all client message types parse and unicode server messages round trip");
        for (const auto& message : std::vector<juce::var> {
            object ({ { "t", "go" }, { "down", true }, { "touch", 1 } }), command ("pause"), command ("fade"), command ("panic"),
            cueRequest (juce::Uuid(), "pause"), cueRequest (juce::Uuid(), "resume"), cueRequest (juce::Uuid(), "stop"),
            object ({ { "t", "wait" }, { "cue", "a" }, { "kind", "pre" }, { "startId", 1 } }),
            object ({ { "t", "fire" }, { "cue", "a" } }), object ({ { "t", "stopcue" }, { "cue", "a" } }),
            object ({ { "t", "tab" }, { "tab", "a" } }), object ({ { "t", "playhead" }, { "tab", "a" }, { "cue", "b" } }),
            object ({ { "t", "move" }, { "tab", "a" }, { "cue", "b" }, { "before", {} }, { "parent", {} } }),
            object ({ { "t", "mode" }, { "show", true } }), object ({ { "t", "ping" } }), object ({ { "t", "hi" }, { "device", ko ("iPad · 사파리") } }) })
        {
            message.getDynamicObject()->setProperty ("id", 1);
            const auto request = remote::Request::parse (encode (message));
            expect (request.error.wasOk(), encode (message));
            expectEquals (request.id, juce::int64 (1));
        }
        expectEquals (juce::JSON::parse (encode (remote::bye ("newkey")))["reason"].toString(), juce::String ("newkey"));
        beginTest ("same id, including rejected requests, is never executed twice");
        remote::Session session;
        int executions = 0;
        auto run = [&] (const remote::Request&) { ++executions; return juce::Result::fail (ko ("쇼 모드")); };
        const auto request = remote::Request::parse ("{\"t\":\"ping\",\"id\":1}");
        const auto first = session.dispatch (request, run);
        expectEquals (encode (first), encode (session.dispatch (request, run)));
        expectEquals (executions, 1);
    }
};

class RemoteLateRequestTests : public juce::UnitTest
{
public:
    RemoteLateRequestTests() : UnitTest ("Remote late requests", "Enqueue") {}
    void runTest() override
    {
        beginTest ("all guarded operations reject after 1500ms, accept at the boundary, and accept legacy requests");
        for (auto message : std::vector<juce::var> {
            object ({ { "t", "go" }, { "down", true }, { "touch", 1 } }), command ("pause"), command ("fade"),
            cueRequest (juce::Uuid(), "stop"), object ({ { "t", "wait" }, { "cue", "a" }, { "kind", "pre" }, { "startId", 1 } }),
            object ({ { "t", "fire" }, { "cue", "a" } }), object ({ { "t", "stopcue" }, { "cue", "a" } }),
            object ({ { "t", "tab" }, { "tab", "a" } }), object ({ { "t", "playhead" }, { "tab", "a" }, { "cue", "b" } }),
            object ({ { "t", "move" }, { "tab", "a" }, { "cue", "b" }, { "before", {} }, { "parent", {} } }),
            object ({ { "t", "mode" }, { "show", true } }) })
        {
            remote::Session session;
            int executions = 0;
            const auto run = [&] (const auto&) { ++executions; return juce::Result::ok(); };
            message.getDynamicObject()->setProperty ("id", 1);
            message.getDynamicObject()->setProperty ("st", 8500);
            const auto expired = session.dispatch (remote::Request::parse (encode (message)), run, 10001);
            expect (! ok (expired)); expectEquals (expired["msg"].toString(), ko ("늦게 도착해 취소됨"));
            expectEquals (executions, 0);
            expectEquals (encode (session.dispatch (remote::Request::parse (encode (message)), run, 10002)), encode (expired));
            message.getDynamicObject()->setProperty ("id", 2);
            expect (ok (session.dispatch (remote::Request::parse (encode (message)), run, 10000)));
            message.getDynamicObject()->setProperty ("id", 3);
            message.getDynamicObject()->removeProperty ("st");
            expect (ok (session.dispatch (remote::Request::parse (encode (message)), run, 10000)));
            expectEquals (executions, 2);
        }
        beginTest ("release, panic, ping and hi are exempt even if st is supplied");
        for (auto message : { object ({ { "t", "go" }, { "down", false }, { "touch", 1 } }), command ("panic"),
                              object ({ { "t", "ping" } }), object ({ { "t", "hi" }, { "device", "tablet" } }) })
        {
            remote::Session session;
            bool executed = false;
            message.getDynamicObject()->setProperty ("id", 1);
            message.getDynamicObject()->setProperty ("st", 8000);
            expect (ok (session.dispatch (remote::Request::parse (encode (message)), [&] (const auto&)
                { executed = true; return juce::Result::ok(); }, 10000)));
            expect (executed);
        }
        beginTest ("cancelled GO down and its up leave no hold; the next timely press executes and a late up releases it");
        {
            Fixture f; f.waits(); f.document().settings.requireKeyUp = true;
            expect (! ok (f.send (stamped (object ({ { "t", "go" }, { "down", true }, { "touch", 1 } }), f.time - 1501))));
            expectEquals (f.waiting(), 0); expect (! f.main->getShortcutService().activations().anyHeld());
            expect (ok (f.send (stamped (object ({ { "t", "go" }, { "down", false }, { "touch", 1 } }), f.time - 2000))));
            expectEquals (f.waiting(), 0); expect (! f.main->getShortcutService().activations().anyHeld());
            expect (ok (f.send (stamped (object ({ { "t", "go" }, { "down", true }, { "touch", 2 } }), f.time - 1500))));
            expectEquals (f.waiting(), 1); expect (f.main->getShortcutService().activations().anyHeld());
            expect (ok (f.send (stamped (object ({ { "t", "go" }, { "down", false }, { "touch", 2 } }), f.time - 2000))));
            expect (! f.main->getShortcutService().activations().anyHeld());
            expect (ok (f.go (true, 3))); expectEquals (f.waiting(), 2);
            expect (ok (f.go (false, 3)));
        }
        beginTest ("late fire does not play; timely fire plays; late panic still fades playback");
        {
            Fixture f; const auto id = f.sound();
            const auto fire = [&] { return object ({ { "t", "fire" }, { "cue", id.toString() } }); };
            expect (! ok (f.send (stamped (fire(), f.time - 1501)))); f.render(); expect (! f.engine.isPlaying (id));
            expect (ok (f.send (stamped (fire(), f.time - 1500)))); f.render(); expect (f.engine.isPlaying (id));
            f.document().settings.panicSeconds = 1;
            expect (ok (f.send (stamped (command ("panic"), f.time - 2000)))); f.render();
            expect (f.controller().isPanicLatched());
            expect (! f.engine.getPlayingCues().empty() && f.engine.getPlayingCues().front().fadingOut);
        }
        beginTest ("late move preserves order and undo history; timely move uses the normal undoable path");
        {
            Fixture f; const auto first = f.addWait ("first"), second = f.addWait ("second");
            const auto undo = f.document().getUndoName();
            expect (! ok (f.send (stamped (moveRequest (f, second, first), f.time - 1501))));
            expect (f.document().cues.get (0).id == first); expectEquals (f.document().getUndoName(), undo);
            expect (ok (f.send (stamped (moveRequest (f, second, first), f.time - 1500))));
            expect (f.document().cues.get (0).id == second);
            expect (f.document().undo()); expect (f.document().cues.get (0).id == first);
        }
    }
private:
    static juce::var stamped (juce::var request, double time)
    { request.getDynamicObject()->setProperty ("st", time); return request; }
};

class RemoteInputTests : public juce::UnitTest
{
public:
    RemoteInputTests() : UnitTest ("Remote input and PC actions", "Enqueue") {}
    void runTest() override
    {
        beginTest ("phone GO follows both project standby modes");
        for (const bool keep : { false, true })
        {
            Fixture f;
            f.waits (2);
            f.document().settings.goKeepsStandby = keep;
            const auto first = f.document().cues.get (0).id;
            expect (ok (f.go (true)));
            expect (ok (f.go (false)));
            expect (f.controller().isCueActive (first));
            expectEquals (f.document().cues.getPlayheadIndex(), keep ? 0 : 1);
            expectEquals (f.document().cues.getSelectedIndex(), keep ? 0 : 1);
        }

        beginTest ("real MainComponent GO down executes once and up never executes GO");
        {
            Fixture f; f.waits();
            expect (ok (f.go (true))); expectEquals (f.waiting(), 1);
            expect (ok (f.go (false))); expectEquals (f.waiting(), 1);
            expectEquals (f.document().cues.getPlayheadIndex(), 1);
            expect (! f.main->getShortcutService().activations().anyHeld());
        }
        beginTest ("duplicate id crosses the production dispatch once");
        {
            Fixture f; f.waits();
            auto request = object ({ { "t", "go" }, { "id", 10 }, { "down", true }, { "touch", 1 } });
            expect (ok (f.send (request))); expect (ok (f.send (request))); expectEquals (f.waiting(), 1);
            f.release (1);
        }
        beginTest ("keyboard and remote share requireKeyUp until the final release");
        {
            Fixture f; f.waits(); f.document().settings.requireKeyUp = true;
            auto& shortcuts = f.main->getShortcutService();
            const InputToken key { InputKind::keyboard, 1, 0, 32 };
            expect (shortcuts.activations().press (key, true, true));
            shortcuts.invokeInput ({ InputKind::keyboard, "transport.go", CommandIDs::go, true, key, f.time, InputInvocation::nextEventID() });
            expectEquals (f.waiting(), 1);
            f.go (true); expectEquals (f.waiting(), 1);
            shortcuts.activations().release (key);
            expect (! shortcuts.activations().consumeRelease());
            f.go (false); f.go (true, 2); expectEquals (f.waiting(), 2);
            f.go (true, 3); expectEquals (f.waiting(), 2);
            f.go (false, 2); f.go (true, 4); expectEquals (f.waiting(), 2);
            f.go (false, 3); f.go (false, 4); f.go (true, 5); expectEquals (f.waiting(), 3);
            f.release (1);
        }
        beginTest ("double GO follows the project setting, including when requireKeyUp is off");
        {
            Fixture f; f.waits(); f.document().settings.doubleGoSeconds = 0.5;
            f.go (true); f.go (false); f.time += 100; f.go (true, 2); f.go (false, 2); expectEquals (f.waiting(), 1);
            f.time += 500; f.go (true, 3); expectEquals (f.waiting(), 2);
            f.document().settings.doubleGoSeconds = 0; f.time += 1; f.go (true, 4); expectEquals (f.waiting(), 3);
            f.release (1);
        }
        beginTest ("disconnect releases only its own source and an old connection cannot release a new one");
        {
            Fixture f; f.waits(); f.document().settings.requireKeyUp = true;
            f.go (true, 1, 101); f.go (true, 1, 102); expectEquals (f.waiting(), 1);
            f.release (101); expect (f.main->getShortcutService().activations().anyHeld());
            f.go (true, 2, 102); expectEquals (f.waiting(), 1);
            f.release (102); expect (! f.main->getShortcutService().activations().anyHeld());
            f.go (true, 1, 103); expectEquals (f.waiting(), 2);
            f.release (102); expect (f.main->getShortcutService().activations().anyHeld()); f.release (103);
        }
        beginTest ("modal blocks ordinary requests, allows panic and releases; capture suppresses panic too");
        {
            Fixture f; f.waits(); f.go (true);
            {
                MidiModalScope modal;
                expect (! ok (f.go (true, 2))); expect (! ok (f.send (command ("pause"))));
                expect (ok (f.go (false))); expect (ok (f.go (false, 2)));
                expect (! f.main->getShortcutService().activations().anyHeld());
                expect (ok (f.send (command ("panic")))); expectEquals (f.waiting(), 0);
            }
            f.time += 5000;
            f.go (true, 3); expectEquals (f.waiting(), 1);
            f.main->getShortcutService().beginCapture (&f);
            expect (! ok (f.go (true, 4))); expect (! ok (f.send (command ("panic")))); expectEquals (f.waiting(), 1);
            expect (ok (f.go (false, 3))); expect (ok (f.go (false, 4)));
            f.main->getShortcutService().endCapture (&f);
            f.go (true, 5); expectEquals (f.waiting(), 2); f.release (1);
        }
        testModes();
        testAudio();
        testWaits();
    }
private:
    void testModes();
    void testAudio();
    void testWaits();
};

void RemoteInputTests::testModes()
{
    beginTest ("mode assigns, show mode blocks move but permits playback, tab and the actual playhead");
    Fixture f; f.waits();
    const auto a = f.document().cues.get (0).id, b = f.document().cues.get (1).id;
    const auto show = object ({ { "t", "mode" }, { "show", true } });
    expect (ok (f.send (show))); expect (ok (f.send (show)));
    expect (f.main->getShortcutService().isEditingLocked());
    auto move = f.send (moveRequest (f, a)); expect (! ok (move)); expectEquals (move["msg"].toString(), ko ("쇼 모드"));
    expect (ok (f.go (true))); expectEquals (f.waiting(), 1); f.go (false);
    f.document().cues.setLockPlayheadToSelection (false);
    f.document().cues.setSelectedIndex (0);
    expect (ok (f.send (object ({ { "t", "playhead" }, { "tab", f.tab() }, { "cue", b.toString() } }))));
    expectEquals (f.document().cues.getPlayheadIndex(), 1); expectEquals (f.document().cues.getSelectedIndex(), 0); expectEquals (f.waiting(), 1);
    const int other = f.document().addContainer ("cart", true);
    const auto otherId = f.document().getContainerInfo (other).id.toString();
    expect (ok (f.send (object ({ { "t", "tab" }, { "tab", otherId } })))); expectEquals (f.document().getActiveContainer(), other);
    expect (ok (f.send (object ({ { "t", "mode" }, { "show", false } }))));
    expect (! f.main->getShortcutService().isEditingLocked());
}

void RemoteInputTests::testAudio()
{
    beginTest ("idle cart GO leaves the interval free, direct fire and paused GO still work");
    {
        Fixture f;
        auto& doc = f.document();
        doc.settings.doubleGoSeconds = 10;
        doc.setActiveContainer (doc.addContainer ("Cart", true));
        const auto sound = f.sound();
        remote::SnapshotModel model (doc);
        const auto state = [&] { return model.state (remote::PlaybackSnapshot::capture (f.engine, f.controller()), false); };
        expect (doc.cues.getPlayhead() != nullptr && model.lists (false)["playhead"][juce::Identifier (f.tab())].isVoid());
        expect (state()["next"].isVoid() && (bool) state()["goLocked"]);
        f.go (true); f.go (false);
        expect (! f.controller().isGoLocked() && ! f.engine.isPlaying (sound));
        expect (ok (f.send (object ({ { "t", "fire" }, { "cue", sound.toString() } }))));
        f.render();
        expect (f.engine.isPlaying (sound) && (bool) state()["goLocked"]);
        f.engine.pause (sound);
        f.render();
        expect (f.engine.isPaused (sound) && ! (bool) state()["goLocked"]);
        f.go (true, 2); f.go (false, 2);
        f.render();
        expect (f.engine.isPlaying (sound) && ! f.engine.isPaused (sound) && f.controller().isGoLocked());
    }

    beginTest ("PC cart fire and remote fire share solo playback, armed and double-fire rules");
    {
        Fixture f;
        const auto id = f.sound();
        f.document().cues.update (0, [] (Cue& cue) { cue.armed = false; });
        expect (ok (f.send (object ({ { "t", "fire" }, { "cue", id.toString() } })))); expect (! f.engine.isPlaying (id));
        f.document().cues.update (0, [] (Cue& cue) { cue.armed = true; cue.preWaitSeconds = 10; cue.secondTrigger = SecondTriggerAction::stop; });
        f.document().settings.doubleGoSeconds = 0.5;
        RemoteTestAccess::cart (*f.main, id, false); f.render(); expect (f.engine.isPlaying (id)); expectEquals (f.waiting(), 0);
        expect (ok (f.send (object ({ { "t", "fire" }, { "cue", id.toString() } }))));
        f.render(); expect (! f.engine.getPlayingCues().front().fadingOut);
        f.time += 600;
        expect (ok (f.send (object ({ { "t", "fire" }, { "cue", id.toString() } }))));
        f.render(); expect (f.engine.getPlayingCues().front().fadingOut);
    }
    for (const auto* op : { "pause", "resume", "stop" })
    {
        beginTest (juce::String ("cue ") + op + " matches the PC active-card callback");
        Fixture pc, web;
        const auto a = pc.sound(), b = web.sound();
        RemoteTestAccess::cart (*pc.main, a, false); RemoteTestAccess::cart (*web.main, b, false);
        pc.render(); web.render();
        if (juce::String (op) == "resume") { pc.controller().pauseCue (a); web.controller().pauseCue (b); pc.render(); web.render(); }
        RemoteTestAccess::card (*pc.main, a, op);
        expect (ok (web.send (cueRequest (b, op)))); pc.render(); web.render();
        const auto p = pc.engine.getPlayingCues(), w = web.engine.getPlayingCues();
        expectEquals (static_cast<int> (p.size()), static_cast<int> (w.size()));
        expect (! p.empty() && ! w.empty());
        if (! p.empty() && ! w.empty()) { expect (p.front().paused == w.front().paused); expect (p.front().fadingOut == w.front().fadingOut); }
        if (juce::String (op) == "stop") { expect (web.engine.getPlayingCues().front().fadingOut); expect (! web.controller().hasPendingFor (b)); }
    }
    beginTest ("fade cue cards allow only stop while the audio card retains pause");
    {
        Fixture f;
        const auto id = f.sound();
        Cue fade;
        fade.type = CueType::fade;
        fade.fade.mode = FadeMode::fadeOut;
        fade.fade.targetId = id;
        fade.fade.durationSeconds = 2.0;
        f.document().cues.add (fade);
        f.controller().fire (id);
        f.render();
        f.controller().fire (fade.id);
        remote::SnapshotModel model (f.document());
        const auto state = model.state (remote::PlaybackSnapshot::capture (f.engine, f.controller()), false);
        const auto items = state["playing"];
        expect (items.size() == 2 && items[0]["id"].toString() == id.toString() && (bool) items[0]["canPause"]
                && items[1]["id"].toString() == fade.id.toString() && ! (bool) items[1]["canPause"]);
        expect (! ok (f.send (cueRequest (fade.id, "pause"))) && f.controller().getFadeRunner().isRunning (fade.id));
        expect (ok (f.send (cueRequest (fade.id, "stop"))) && ! f.controller().getFadeRunner().isRunning (fade.id));
        expect (f.engine.isPlaying (id));
    }
    beginTest ("card stop preserves the running auto-continue follow; cart stop cancels the whole run");
    for (bool card : { true, false })
    {
        Fixture f;
        const auto id = f.sound(); f.addWait();
        f.document().cues.update (0, [] (Cue& cue) { cue.continueMode = ContinueMode::autoContinue; cue.postWaitSeconds = 5; });
        f.controller().fireSequence (0);
        f.render();
        expect (! f.controller().getRunningWaits().empty());
        expect (ok (f.send (card ? cueRequest (id, "stop") : object ({ { "t", "stopcue" }, { "cue", id.toString() } }))));
        f.render();
        for (const auto& wait : f.controller().getRunningWaits()) expect (wait.kind != WaitProgress::Kind::preWait || wait.cueId != id);
        if (card) expect (! f.controller().getRunningWaits().empty());
        else expectEquals (f.controller().getNumPending(), 0);
    }
    beginTest ("card stop cancels a scheduled restart just like the PC card");
    {
        Fixture pc, web;
        const auto a = pc.sound(), b = web.sound();
        for (auto* f : { &pc, &web })
        {
            f->addWait();
            f->document().cues.update (0, [] (Cue& cue) { cue.continueMode = ContinueMode::autoContinue; cue.postWaitSeconds = 5; cue.secondTrigger = SecondTriggerAction::hardStopRestart; });
            f->controller().fireSequence (0);
            f->document().cues.update (0, [] (Cue& cue) { cue.preWaitSeconds = 10; });
            f->controller().fireSequence (0);
            f->render();
            expect (f->controller().hasPendingFor (f->document().cues.get (0).id));
        }
        RemoteTestAccess::card (*pc.main, a, "stop");
        expect (ok (web.send (cueRequest (b, "stop")))); pc.render(); web.render();
        expectEquals (web.controller().getNumPending(), pc.controller().getNumPending());
        expectEquals (web.waiting(), pc.waiting()); expect (! web.controller().hasPendingFor (b));
    }
    beginTest ("transport pause/fade use PC target selection; panic is fade once then immediate inside 500 ms");
    {
        Fixture f; const auto id = f.sound(); RemoteTestAccess::cart (*f.main, id, false); f.render();
        expect (ok (f.send (command ("pause")))); f.render(); expect (f.engine.isPaused (id));
        expect (ok (f.send (command ("pause")))); f.render(); expect (! f.engine.isPaused (id));
        expect (ok (f.send (command ("fade")))); f.render(); expect (f.engine.getPlayingCues().front().fadingOut);
    }
    {
        Fixture f; const auto id = f.sound(); RemoteTestAccess::cart (*f.main, id, false); f.render();
        f.document().settings.panicSeconds = 1;
        expect (ok (f.send (command ("panic")))); f.render();
        expect (f.engine.isPlaying (id)); expect (f.controller().isPanicLatched()); expect (f.engine.getPlayingCues().front().fadingOut);
        f.time += 300;
        expect (ok (f.send (command ("panic")))); f.render(); expect (! f.engine.isPlaying (id));
        expect (f.controller().isPanicLatched());
    }
    beginTest ("the state carries a running fade-out's progress for the web 페이드아웃 bar, and a paused cue as pause");
    {
        Fixture f; const auto id = f.sound(); RemoteTestAccess::cart (*f.main, id, false); f.render();
        remote::SnapshotModel model (f.document());
        const auto item = [&] { return model.state (remote::PlaybackSnapshot::capture (f.engine, f.controller()), false)["playing"][0]; };
        expect (! item().hasProperty ("fade"));
        expect (ok (f.send (command ("fade")))); f.render();
        const auto first = item();
        expectEquals (first["st"].toString(), juce::String ("fade"));
        const double early = first["fade"], leftEarly = first["fadeLeft"];
        expect (early >= 0.0 && early < 0.05, "fade progress at the start: " + juce::String (early));
        expect (leftEarly > 1.8 && leftEarly <= 2.0, "the default 2 s fade-out: " + juce::String (leftEarly));
        f.render (86);   // 0.5 s on
        const auto later = item();
        expect ((double) later["fade"] > early + 0.2, "fade progress does not move: " + later["fade"].toString());
        expect ((double) later["fadeLeft"] < leftEarly - 0.4, "fade time left does not move: " + later["fadeLeft"].toString());
    }
    {
        Fixture f; const auto id = f.sound(); RemoteTestAccess::cart (*f.main, id, false); f.render();
        remote::SnapshotModel model (f.document());
        expect (ok (f.send (command ("pause")))); f.render();
        const auto item = model.state (remote::PlaybackSnapshot::capture (f.engine, f.controller()), false)["playing"][0];
        expectEquals (item["st"].toString(), juce::String ("pause"));
        expect (! item.hasProperty ("fade"));
    }
    {
        // 전체 페이드 정지: the same progress, with panic set - the web fills 전체 페이드 정지 instead of 페이드아웃
        Fixture f; const auto id = f.sound(); RemoteTestAccess::cart (*f.main, id, false); f.render();
        f.document().settings.panicSeconds = 1;
        remote::SnapshotModel model (f.document());
        expect (ok (f.send (command ("panic")))); f.render();
        const auto value = model.state (remote::PlaybackSnapshot::capture (f.engine, f.controller()), false);
        expect ((bool) value["panic"]);
        const auto item = value["playing"][0];
        expectEquals (item["st"].toString(), juce::String ("fade"));
        expect ((double) item["fade"] >= 0.0 && (double) item["fade"] < 0.1, "panic fade progress: " + item["fade"].toString());
        expect ((double) item["fadeLeft"] > 0.9 && (double) item["fadeLeft"] <= 1.0, "panic fade left: " + item["fadeLeft"].toString());
    }
}

void RemoteInputTests::testWaits()
{
    for (const auto kind : { WaitProgress::Kind::preWait, WaitProgress::Kind::postWait, WaitProgress::Kind::waitCue })
    {
        beginTest ("remote wait x matches the PC wait-card callback: " + juce::String (static_cast<int> (kind)));
        Fixture pc, web;
        for (auto* f : { &pc, &web })
        {
            f->waits (2);
            f->document().cues.update (0, [kind] (Cue& cue)
            {
                if (kind == WaitProgress::Kind::preWait) cue.preWaitSeconds = 5;
                if (kind == WaitProgress::Kind::postWait) { cue.control.kind = ControlKind::memo; cue.continueMode = ContinueMode::autoContinue; cue.postWaitSeconds = 5; }
            });
            f->go (true); f->go (false);
        }
        const auto p = pc.controller().getRunningWaits(), w = web.controller().getRunningWaits();
        expect (! p.empty() && ! w.empty());
        if (p.empty() || w.empty()) continue;
        expect (w.front().kind == kind);
        RemoteTestAccess::wait (*pc.main, p.front()); expect (ok (web.send (waitRequest (w.front()))));
        expectEquals (web.waiting(), pc.waiting()); expectEquals (web.waiting(), 0);
        expectEquals (web.controller().getNumPending(), pc.controller().getNumPending());
    }
}

class RemoteMoveTests : public juce::UnitTest
{
public:
    RemoteMoveTests() : UnitTest ("Remote move and model snapshots", "Enqueue") {}
    void runTest() override
    {
        for (int destination = 0; destination < 5; ++destination)
        {
            beginTest ("remote move equals PC row drop, undo and redo: " + juce::String (destination));
            Fixture f;
            Cue group; group.type = CueType::group; group.name = "group";
            f.document().cues.add (group);
            const auto child = f.addWait ("child"); f.document().cues.update (1, [&] (Cue& c) { c.parentId = group.id; });
            const auto sibling = f.addWait ("sibling"); f.document().cues.update (2, [&] (Cue& c) { c.parentId = group.id; });
            const auto outside = f.addWait ("outside"); const auto end = f.addWait ("end");
            auto& list = f.document().cues;
            const auto original = layout (list);
            juce::var request;
            if (destination == 0) { request = moveRequest (f, outside, child, group.id); RemoteTestAccess::move (*f.main, 3, 1); }
            if (destination == 1) { request = moveRequest (f, child, end); RemoteTestAccess::move (*f.main, 1, 4); }
            if (destination == 2) { request = moveRequest (f, outside, juce::Uuid::null(), group.id); RemoteTestAccess::move (*f.main, 3, -1, 0); }
            if (destination == 3) { request = moveRequest (f, child); RemoteTestAccess::move (*f.main, 1, list.size()); }
            if (destination == 4) { request = moveRequest (f, group.id); RemoteTestAccess::move (*f.main, 0, list.size()); }
            const auto expected = layout (list), undoName = f.document().getUndoName();
            expect (original != expected); expect (f.document().undo()); expectEquals (layout (list), original);
            expect (ok (f.send (request))); expectEquals (layout (list), expected); expectEquals (f.document().getUndoName(), undoName);
            expect (f.document().undo()); expectEquals (layout (list), original);
            expect (f.document().redo()); expectEquals (layout (list), expected);
        }
        beginTest ("list generation changes repeatedly while already dirty, including inactive lists, heads and container replacement");
        Fixture f; f.waits (2);
        remote::SnapshotModel model (f.document());
        auto previous = model.lists (false);
        const auto changed = [&] { auto next = model.lists (false); expect (static_cast<juce::int64> (next["gen"]) > static_cast<juce::int64> (previous["gen"])); previous = next; };
        f.document().cues.update (0, [] (Cue& c) { c.name = ko ("첫 수정"); }); changed();
        f.document().cues.update (0, [] (Cue& c) { c.name = ko ("둘째 수정"); c.number = "1.2"; c.armed = false; c.color = 2; }); changed();
        const auto id = f.document().cues.get (0).id;
        const auto firstTab = f.tab();
        const int other = f.document().addContainer ("other", false); changed();
        f.document().setActiveContainer (other); changed();
        auto* inactive = f.document().listContaining (id);
        expect (inactive != nullptr);
        if (inactive != nullptr)
        {
            inactive->update (0, [] (Cue& c) { c.name = "inactive edit"; }); changed();
            inactive->setPlayheadIndex (1); changed();
            expectEquals (previous["playhead"][juce::Identifier (firstTab)].toString(), inactive->get (1).id.toString());
        }
        expect (f.document().removeContainer (0)); changed();
        f.document().newProject(); changed();
        expectEquals (previous["tabs"].size(), 1);
        beginTest ("list titles follow first save, Save As and a new project");
        for (const auto* filename : { "First.enqueue", "Second.enqueue" })
        {
            const auto file = f.directory.getChildFile (filename);
            expect (f.document().save (file).wasOk());
            changed();
            expectEquals (previous["project"].toString(), file.getFileNameWithoutExtension());
        }
        f.document().newProject(); changed();
        expectEquals (previous["project"].toString(), f.document().getDisplayName());

        beginTest ("state is built from the shared engine/fade/wait snapshot and model next cue");
        const auto sound = f.sound(); f.addWait();
        RemoteTestAccess::cart (*f.main, sound, false); f.render();
        f.document().cues.setPlayheadIndex (1); f.go (true); f.go (false);
        auto snapshot = remote::PlaybackSnapshot::capture (f.engine, f.controller());
        const auto state = model.state (snapshot, false);
        expectEquals (state["playing"].size(), 1); expectEquals (state["waits"].size(), 1);
        expectEquals (static_cast<int> (state["counts"]["playing"]), 1);
        expectEquals (state["playing"][0]["id"].toString(), sound.toString());
        expectEquals (state["playing"][0]["st"].toString(), juce::String ("play"));
        expect (static_cast<double> (state["waits"][0]["remain"]) > 0);
    }
private:
    static juce::String layout (const CueList& list)
    {
        juce::String result;
        for (const auto& cue : list.getAll()) result += cue.id.toString() + ":" + cue.parentId.toString() + ";";
        return result;
    }
};

namespace
{
struct SocketClient
{
    RemoteClient client;
    std::vector<juce::var> inbox;
    juce::var take (Fixture& f, const char* type, int id = 0, int timeout = 3000)
    {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeout;
        do
        {
            f.publish();
            for (const auto& text : client.take()) inbox.push_back (juce::JSON::parse (juce::String::fromUTF8 (text.c_str())));
            for (auto i = inbox.begin(); i != inbox.end(); ++i)
                if ((*i)["t"].toString() == type && (id == 0 || static_cast<int> ((*i)["id"]) == id))
                { auto result = *i; inbox.erase (i); return result; }
            juce::Thread::sleep (2);
        } while (juce::Time::getMillisecondCounterHiRes() < deadline);
        return {};
    }
    void send (const juce::var& value) { client.send (encode (value).toStdString()); }
};
}
class RemoteServerTests : public juce::UnitTest
{
public:
    RemoteServerTests() : UnitTest ("Remote real loopback server", "Enqueue") {}
    void runTest() override
    {
        beginTest ("loopback service serves embedded assets with MIME/no-store and returns 404 elsewhere");
        Fixture f; f.waits(); f.publish();
        f.service().setEnabled (true);
        expect (f.service().getPort() >= 49820 && f.service().getPort() <= 49829);
        expect (f.service().address().startsWith ("http://127.0.0.1:"));
        if (f.service().getPort() == 0) return;
        for (const auto& asset : std::vector<std::pair<const char*, const char*>> {
            { "/", "text/html" }, { "/app.js", "text/javascript" }, { "/app.css", "text/css" }, { "/icons/x-bold.svg", "image/svg+xml" } })
        {
            int status = 0;
            const juce::String result (RemoteClient::http (f.service().getPort(), asset.first, status));
            expectEquals (status, 200, asset.first); expect (result.contains ("Cache-Control: no-store")); expect (result.contains (asset.second));
            expect (result.length() > 100);
        }
        for (const auto* path : { "/missing", "/index.html", "/CMakeLists.txt", "/icons/missing.svg" })
        { int status = 0; RemoteClient::http (f.service().getPort(), path, status); expectEquals (status, 404, path); }
        beginTest ("real CivetWeb websocket receives hello/lists/state, then executes GO once and updates device name");
        SocketClient first;
        const auto beforeHello = static_cast<juce::int64> (juce::Time::getMillisecondCounterHiRes());
        expect (first.client.connect (f.service().getPort(), f.service().key().toStdString()), first.client.error);
        const auto hello = first.take (f, "hello");
        expectEquals (static_cast<int> (hello["proto"]), 1);
        expectEquals (hello["server"].toString(), f.service().installId());
        expect (hello["pc"].toString().isNotEmpty() && hello["app"].toString().isNotEmpty());
        expect (hello["now"].isInt() || hello["now"].isInt64());
        expect (static_cast<juce::int64> (hello["now"]) >= beforeHello);
        expect (static_cast<double> (hello["now"]) <= juce::Time::getMillisecondCounterHiRes());
        const auto lists = first.take (f, "lists"); expectEquals (lists["tabs"].size(), 1); expectEquals (lists["cues"][juce::Identifier (f.tab())].size(), 6);
        const auto state = first.take (f, "state"); expect (state["seq"].isInt() || state["seq"].isInt64());
        expect (state["now"].isInt() || state["now"].isInt64());
        expect (static_cast<juce::int64> (state["now"]) >= static_cast<juce::int64> (hello["now"]));
        first.send (object ({ { "t", "hi" }, { "id", 1 }, { "device", ko ("iPad · 사파리") } }));
        expect (ok (first.take (f, "ack", 1))); expectEquals (static_cast<int> (f.service().devices().size()), 1);
        if (! f.service().devices().empty()) expectEquals (f.service().devices().begin()->second.name, ko ("iPad · 사파리"));
        auto down = object ({ { "t", "go" }, { "id", 2 }, { "touch", 1 }, { "down", true } });
        first.send (down); expect (ok (first.take (f, "ack", 2))); expectEquals (f.waiting(), 1);
        first.send (down); expect (ok (first.take (f, "ack", 2))); expectEquals (f.waiting(), 1);
        first.send (object ({ { "t", "go" }, { "id", 3 }, { "touch", 1 }, { "down", false } }));
        expect (ok (first.take (f, "ack", 3))); expectEquals (f.waiting(), 1);
        first.client.send ("not json"); expect (! ok (first.take (f, "ack")));
        first.send (object ({ { "t", "unknown" }, { "id", 4 } })); expect (! ok (first.take (f, "ack", 4)));
        first.send (object ({ { "t", "ping" }, { "id", 5 } })); expect (ok (first.take (f, "ack", 5)));

        beginTest ("the live server rejects expired input and publishes monotonic timestamps on later states");
        first.send (object ({ { "t", "go" }, { "id", 6 }, { "touch", 2 }, { "down", true },
                             { "st", juce::Time::getMillisecondCounterHiRes() - 2000 } }));
        const auto rejected = first.take (f, "ack", 6);
        expect (! ok (rejected)); expectEquals (rejected["msg"].toString(), ko ("늦게 도착해 취소됨"));
        expectEquals (f.waiting(), 1); expect (! f.main->getShortcutService().activations().anyHeld());
        first.send (object ({ { "t", "go" }, { "id", 7 }, { "touch", 2 }, { "down", false } }));
        expect (ok (first.take (f, "ack", 7))); expect (! f.main->getShortcutService().activations().anyHeld());
        first.send (object ({ { "t", "go" }, { "id", 8 }, { "touch", 3 }, { "down", true },
                             { "st", juce::Time::getMillisecondCounterHiRes() } }));
        expect (ok (first.take (f, "ack", 8))); expectEquals (f.waiting(), 2);
        first.send (object ({ { "t", "go" }, { "id", 9 }, { "touch", 3 }, { "down", false } }));
        expect (ok (first.take (f, "ack", 9)));
        const auto laterState = first.take (f, "state");
        expect (laterState["now"].isInt() || laterState["now"].isInt64());
        expect (static_cast<juce::int64> (laterState["now"]) >= static_cast<juce::int64> (state["now"]));

        beginTest ("wrong key gets bye key; rotation gets bye newkey, retains port/install id and refuses the old key");
        SocketClient wrong;
        expect (wrong.client.connect (f.service().getPort(), "wrong"), wrong.client.error);
        expectEquals (wrong.take (f, "bye")["reason"].toString(), juce::String ("key")); wrong.client.close();
        const auto previousKey = f.service().key(), server = f.service().installId(); const auto port = f.service().getPort();
        f.service().renewKey();
        expectEquals (first.take (f, "bye")["reason"].toString(), juce::String ("newkey")); first.client.close();
        expect (f.service().key() != previousKey); expectEquals (f.service().key().length(), 43);
        expectEquals (f.service().getPort(), port); expectEquals (f.service().installId(), server);
        SocketClient old;
        expect (old.client.connect (f.service().getPort(), previousKey.toStdString()), old.client.error);
        expectEquals (old.take (f, "bye")["reason"].toString(), juce::String ("key")); old.client.close();

        beginTest ("socket disconnect releases GO; a different live connection keeps its own hold");
        SocketClient a, b;
        f.document().settings.requireKeyUp = true;
        expect (a.client.connect (f.service().getPort(), f.service().key().toStdString()), a.client.error);
        expect (b.client.connect (f.service().getPort(), f.service().key().toStdString()), b.client.error);
        expect (a.take (f, "hello").isObject()); expect (b.take (f, "hello").isObject());
        for (auto* c : { &a, &b })
        { c->send (object ({ { "t", "go" }, { "id", 1 }, { "touch", 1 }, { "down", true } })); expect (ok (c->take (f, "ack", 1))); }
        a.client.close();
        const auto disconnectDeadline = juce::Time::getMillisecondCounterHiRes() + 3000;
        while (f.service().devices().size() > 1 && juce::Time::getMillisecondCounterHiRes() < disconnectDeadline) { f.publish(); juce::Thread::sleep (2); }
        expectEquals (static_cast<int> (f.service().devices().size()), 1); expect (f.main->getShortcutService().activations().anyHeld());
        f.service().setEnabled (false);
        expectEquals (b.take (f, "bye")["reason"].toString(), juce::String ("off")); b.client.close();
        expect (! f.main->getShortcutService().activations().anyHeld()); expect (f.service().devices().empty()); expect (f.service().address().isEmpty());

        beginTest ("saved enabled/key/install id survive, safe mode stays off without clearing the preference");
        f.settings.setRemoteEnabled (true);
        f.service().restoreEnabled (true); expect (! f.service().isEnabled()); expect (f.settings.getRemoteEnabled());
        f.service().restoreEnabled (false); expect (f.service().isEnabled()); expect (f.service().getPort() > 0);
        expectEquals (f.service().key(), f.settings.getRemoteKey()); expectEquals (f.service().installId(), f.settings.getRemoteInstallId());
        f.service().setEnabled (false);
        {
            remote::Service reopened (f.settings, f.document(), { {}, {}, [] { return false; } });
            expectEquals (reopened.key(), f.service().key()); expectEquals (reopened.installId(), server);
        }
        beginTest ("busy ports advance through the ten-port range; unavailable ports are reflected in the panel");
        // Windows lends these numbers to other programs' outgoing connections, so another program on the PC can
        // already hold one of them. Such a port is busy for the service as well.
        std::vector<std::unique_ptr<juce::StreamingSocket>> occupied;
        for (int p = 49820; p <= 49829; ++p)
        {
            auto listener = std::make_unique<juce::StreamingSocket>();
            if (! listener->createListener (p, "127.0.0.1"))
            {
                logMessage ("Port " + juce::String (p) + " is already held by another program");
                listener.reset();
            }
            occupied.push_back (std::move (listener));
        }
        f.service().setEnabled (true); expect (f.service().failedToOpenPort()); expectEquals (f.service().getPort(), 0);
        // Free one of the test's ports after the first: the service walks past the busy ones to reach it.
        const auto freed = std::find_if (occupied.begin() + 1, occupied.end(), [] (const auto& s) { return s != nullptr; });
        expect (freed != occupied.end(), "the test holds a port after 49820");
        if (freed != occupied.end())
        {
            const int expected = 49820 + (int) std::distance (occupied.begin(), freed);
            freed->reset(); f.service().setEnabled (true); expectEquals (f.service().getPort(), expected);
        }
        f.service().setEnabled (false);
    }
};

class RemotePanelTests : public juce::UnitTest
{
public:
    RemotePanelTests() : UnitTest ("Remote PC panel layout", "Enqueue") {}
    void runTest() override
    {
        Fixture f;
        remote::Panel panel (f.service(), [] {}, [] {});
        panel.setLookAndFeel (&f.theme);
        beginTest ("remote menu after help and stable command ids");
        const auto names = f.main->getMenuBarNames();
        expectEquals (names[names.size() - 2], ko ("도움말")); expectEquals (names[names.size() - 1], ko ("모바일 연동"));
        for (const auto* id : { "remote.toggle", "remote.show", "remote.newKey" })
        {
            const auto* entry = ShortcutCatalog::get().find (id);
            expect (entry != nullptr);
            if (entry != nullptr) expectEquals (entry->menuCategory, ko ("모바일 연동"));
        }
        for (const auto& entry : ShortcutCatalog::get().getCommands())
            expect (! (entry.name + entry.description + entry.menuCategory).contains (ko ("외부기기 연동")));
        {
            remote::Window window (f.service(), [] {}, [] {});
            expectEquals (window.getName(), ko ("모바일 연동"));
            expect (! window.isOnDesktop());
            expectEquals (window.getWidth(), 470);
            window.setBoundsConstrained ({ 0, 0, 1, 1 });
            auto* viewport = dynamic_cast<juce::Viewport*> (window.getContentComponent());
            auto* content = viewport != nullptr ? dynamic_cast<remote::Panel*> (viewport->getViewedComponent()) : nullptr;
            expect (content != nullptr);
            if (content != nullptr)
            {
                expectEquals (content->getWidth(), remote::Panel::minimumWidth);
                expectEquals (content->getHeight(), remote::Panel::minimumHeight);
                checkLayout (*content);
            }
        }
        f.main->setSize (860, 608);
        expect (RemoteTestAccess::menuFits (*f.main), "menu fits beside the mode toggle at the main window minimum width");
        for (const auto& size : { juce::Point<int> (412, 520), juce::Point<int> (412, 598), juce::Point<int> (462, 700), juce::Point<int> (520, 850) })
        {
            beginTest ("vertical panel order and non-overlap at minimum/default/large size: " + size.toString());
            panel.setSize (size.x, size.y);
            checkLayout (panel);
        }
        beginTest ("off address empty, on address readonly mono and QR can be rendered at 100/125/150 percent without a desktop window");
        panel.setSize (remote::Panel::preferredWidth, remote::Panel::preferredHeight);
        juce::TextEditor* address = nullptr;
        juce::ListBox* deviceList = nullptr;
        for (auto* child : panel.getChildren()) if (auto* text = dynamic_cast<juce::TextEditor*> (child)) address = text;
        for (auto* child : panel.getChildren()) if (auto* list = dynamic_cast<juce::ListBox*> (child)) deviceList = list;
        expect (address != nullptr);
        expect (deviceList != nullptr);
        if (address != nullptr) { expect (address->isReadOnly()); expect (address->getText().isEmpty()); }
        std::vector<std::unique_ptr<SocketClient>> devices;
        for (bool enabled : { false, true })
        {
            f.service().setEnabled (enabled);
            if (address != nullptr) expectEquals (address->getText(), f.service().link());
            if (enabled && f.service().getPort() > 0)
            {
                beginTest ("the complete keyed address scrolls to either end and survives device refreshes");
                if (address != nullptr)
                {
                    expect (address->getText().contains ("/#k="));
                    address->moveCaretToEnd (false);
                    expectEquals (address->getCaretPosition(), address->getText().length());
                    expect (RemoteTestAccess::addressScrollX (panel) > 0);
                    address->moveCaretToTop (false);
                    expectEquals (RemoteTestAccess::addressScrollX (panel), 0);
                }
                const auto output = juce::SystemStats::getEnvironmentVariable ("ENQUEUE_REMOTE_REVIEW_DIR", {});
                if (output.isNotEmpty())
                {
                    juce::File (output).createDirectory();
                    expect (juce::File (output).getChildFile ("expected-link.txt").replaceWithText (f.service().link()));
                }
                beginTest ("an open panel follows hi/disconnect, scrolls long lists and keeps full long names in tooltips");
                for (int i = 0; i < 6; ++i)
                {
                    auto client = std::make_unique<SocketClient>();
                    expect (client->client.connect (f.service().getPort(), f.service().key().toStdString()), client->client.error);
                    expect (client->take (f, "hello").isObject());
                    const auto deviceName = i == 0 ? ko ("공연장 음향 조정실의 긴 기기 이름 iPad Pro · 사파리") : ko ("iPhone · 사파리 ") + juce::String (i);
                    client->send (object ({ { "t", "hi" }, { "id", 1 }, { "device", deviceName } }));
                    expect (ok (client->take (f, "ack", 1)));
                    if (address != nullptr) expectEquals (RemoteTestAccess::addressScrollX (panel), 0);
                    devices.push_back (std::move (client));
                }
                if (deviceList != nullptr)
                {
                    expectEquals (deviceList->getListBoxModel()->getNumRows(), 6);
                    expect (deviceList->getListBoxModel()->getTooltipForRow (0).startsWith (ko ("공연장 음향 조정실의 긴 기기 이름")));
                    deviceList->scrollToEnsureRowIsOnscreen (5);
                    expect (deviceList->getViewport()->getViewPositionY() > 0);
                    deviceList->scrollToEnsureRowIsOnscreen (0);
                }
            }
            checkWorkAreas (f, enabled);
        }
        f.service().setEnabled (false);
        if (deviceList != nullptr) expectEquals (deviceList->getListBoxModel()->getNumRows(), 0);
        if (address != nullptr) expect (address->getText().isEmpty());
        for (auto& client : devices) client->client.close();
        panel.setLookAndFeel (nullptr);
    }
private:
    void checkLayout (remote::Panel& panel)
    {
        const auto qr = RemoteTestAccess::qrBounds (panel);
        expect (qr.getWidth() >= remote::Panel::minimumQrTileSize && qr.getWidth() <= remote::Panel::qrTileSize);
        expectEquals (qr.getHeight(), qr.getWidth());
        expect (panel.getLocalBounds().contains (qr));
        expectEquals (qr.getCentreX(), panel.getWidth() / 2);
        const auto rows = RemoteTestAccess::verticalRows (panel);
        expect (qr.getBottom() <= rows.front()->getY());
        for (size_t i = 1; i < rows.size(); ++i) expect (rows[i - 1]->getBottom() <= rows[i]->getY());
        for (auto* child : panel.getChildren())
        {
            if (! child->isVisible()) continue;
            expect (panel.getLocalBounds().contains (child->getBounds()));
            expect (child->getHeight() >= 20 && child->getWidth() >= 60);
            for (auto* other : panel.getChildren())
            {
                if (other == child) break;
                if (other->isVisible()) expect (! child->getBounds().intersects (other->getBounds()));
            }
        }
        expect (RemoteTestAccess::devices (panel).getHeight() >= 40);
    }
    void checkWorkAreas (Fixture& f, bool enabled)
    {
        for (const int percent : { 100, 125, 150 })
        {
            beginTest ("portrait window fits Windows work areas at app " + juce::String (percent) + "% (" + (enabled ? "on" : "off") + ")");
            remote::Window window (f.service(), [] {}, [] {});
            const auto preferred = window.getBounds().withPosition (1000, 800);
            auto& viewport = *static_cast<juce::Viewport*> (window.getContentComponent());
            auto& content = *static_cast<remote::Panel*> (viewport.getViewedComponent());
            struct Display { int width, height, percent; const char* name; };
            for (const auto display : { Display { 1920, 1032, 100, "desktop" }, Display { 1366, 720, 100, "small" },
                                       Display { 1093, 582, 125, "win125" }, Display { 911, 480, 150, "win150" } })
            {
                // Windows DPI has already divided these work areas. Exercise the requested
                // app scale too, even before UiScale::apply can lower it for a smaller monitor.
                const float scale = static_cast<float> (percent * display.percent) / 10000.0f;
                const juce::Rectangle<int> logicalArea (display.width * 100 / percent, display.height * 100 / percent);
                window.setBounds (preferred);
                UiScale::fitWindowIntoArea (window, logicalArea);
                expect (! window.isOnDesktop());
                expect (logicalArea.contains (window.getBounds()));
                expect (window.getLocalBounds().contains (viewport.getBounds()));
                checkLayout (content);
                for (auto* child : content.getChildren())
                {
                    if (! child->isVisible()) continue;
                    viewport.setViewPosition (0, child->getY());
                    expect (viewport.getViewArea().contains (child->getBounds()), "reachable: " + child->getName());
                }
                expect (! viewport.getHorizontalScrollBar().isVisible());
                const auto filename = juce::String ("portrait-") + display.name + (enabled ? "-on-" : "-off-") + juce::String (percent);
                if (viewport.getVerticalScrollBar().isVisible())
                {
                    expect (&viewport.getVerticalScrollBar().getLookAndFeel() == &content.getLookAndFeel());
                    expectEquals (viewport.getScrollBarThickness(), Palette::scrollBarWidth);
                    reviewImage (window, filename + "-bottom", scale); // last row is the renew button
                }
                viewport.setViewPosition (0, 0);
                expect (viewport.getViewArea().contains (RemoteTestAccess::qrBounds (content)));
                auto image = reviewImage (window, filename, scale);
                expect (image.isValid());
                expectEquals (image.getWidth(), juce::roundToInt (window.getWidth() * scale));
                expect (image.getWidth() <= juce::roundToInt (logicalArea.getWidth() * scale)
                     && image.getHeight() <= juce::roundToInt (logicalArea.getHeight() * scale));
                logMessage ("app=" + juce::String (percent) + " Windows=" + juce::String (display.percent)
                    + " work=" + logicalArea.toString() + " window=" + window.getBounds().toString()
                    + " image=" + juce::String (image.getWidth()) + "x" + juce::String (image.getHeight())
                    + " QR=" + juce::String (RemoteTestAccess::qrBounds (content).getWidth())
                    + " scroll=" + juce::String (viewport.getVerticalScrollBar().isVisible() ? "yes" : "no"));
            }
        }
    }
};

class RemoteNetworkTests : public juce::UnitTest
{
public:
    RemoteNetworkTests() : UnitTest ("Remote private network", "Enqueue") {}
    void runTest() override
    {
        beginTest ("only the three private IPv4 ranges are candidates, including their boundaries");
        for (const auto* ip : { "10.0.0.1", "172.16.0.1", "172.31.255.254", "192.168.0.12",
                               "10.0.0.0", "10.255.255.255", "172.16.0.0", "172.31.255.255", "192.168.0.0", "192.168.255.255" })
            expect (remote::isPrivateIPv4 (ip), ip);
        for (const auto* ip : { "172.15.255.255", "172.32.0.1", "169.254.1.1", "100.64.0.1", "8.8.8.8", "127.0.0.1",
                               "9.255.255.255", "11.0.0.0", "192.167.255.255", "192.169.0.0", "0.0.0.0", "::1" })
            expect (! remote::isPrivateIPv4 (ip), ip);

        beginTest ("no candidates shows the router message, allows on/off, and refresh restores QR without changing the key");
        Fixture f;
        std::vector<remote::NetworkAddress> candidates;
        remote::Service service (f.settings, f.document(), { {}, {}, [] { return false; } }, [&] { return candidates; });
        remote::Panel panel (service, [] {}, [] {});
        panel.setLookAndFeel (&f.theme);
        const auto noNetwork = [&]
        {
            expect (RemoteTestAccess::noNetwork (panel).isVisible());
            expectEquals (RemoteTestAccess::noNetwork (panel).getText(), ko ("공유기가 필요합니다"));
            expect (! RemoteTestAccess::hasQr (panel));
            expect (RemoteTestAccess::address (panel).getText().isEmpty());
            expect (! RemoteTestAccess::copy (panel).isEnabled());
            expect (! RemoteTestAccess::network (panel).isEnabled());
        };
        noNetwork();
        service.setEnabled (true);
        expect (service.isEnabled()); expect (service.getPort() > 0); noNetwork();
        const auto key = service.key(); const int port = service.getPort();
        const auto& routerLabel = RemoteTestAccess::noNetwork (panel);
        expectWithinAbsoluteError (routerLabel.getFont().getHeight(), 20.0f, 0.01f);
        expect (routerLabel.getFont().isBold());
        expect (juce::GlyphArrangement::getStringWidthInt (routerLabel.getFont(), routerLabel.getText())
                <= routerLabel.getWidth() - routerLabel.getBorderSize().getLeftAndRight());
        reviewImage (panel, "portrait-no-router");
        reviewImage (panel, "portrait-no-router-125", 1.25f);
        reviewImage (panel, "portrait-no-router-150", 1.5f);
        candidates = { { "ethernet", ko ("이더넷").toStdString(), "192.168.0.12", true } };
        service.refreshNetworks();
        expect (! RemoteTestAccess::noNetwork (panel).isVisible());
        expect (RemoteTestAccess::hasQr (panel));
        expect (RemoteTestAccess::copy (panel).isEnabled());
        expect (RemoteTestAccess::network (panel).isEnabled());
        expectEquals (RemoteTestAccess::address (panel).getText(), "http://192.168.0.12:" + juce::String (port) + "/#k=" + key);
        expectEquals (service.key(), key); expectEquals (service.getPort(), port);
        reviewImage (panel, "portrait-router-restored");
        candidates.clear(); service.refreshNetworks(); noNetwork();
        service.setEnabled (false); expect (! service.isEnabled()); noNetwork();
        panel.setLookAndFeel (nullptr);
    }
};

class RemoteSettingsTests : public juce::UnitTest
{
public:
    RemoteSettingsTests() : UnitTest ("Remote settings save failure", "Enqueue") {}
    void runTest() override
    {
        for (bool existing : { false, true })
        {
            beginTest (existing ? "failed preference saves retain saved values and unrelated pending settings"
                               : "first-run remote settings failures leave no pending write for project reopening");
            auto options = Fixture::options(); options.doNotSave = true;
            juce::PropertiesFile storage (juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getNonexistentChildFile ("EnqueueRemoteSettings", ".settings"), options);
            AppSettings settings (storage);
            if (existing)
            {
                storage.setValue ("remoteKey", "previous key");
                storage.setValue ("remoteInstallId", "previous installation");
                storage.setValue ("remoteAdapter", "previous adapter");
            }
            storage.setNeedsToBeSaved (false);
            if (existing) settings.setWindowState ("pending window state");
            const auto before = storage.createXml ("settings")->toString();
            int saved = 0; settings.onSaveSucceeded = [&] { ++saved; };
            settings.setRemoteKey ("new key");
            settings.setRemoteInstallId ("new installation");
            settings.setRemoteAdapter ("new adapter");
            settings.setRemoteEnabled (true);
            settings.setMobileRemoteNoticeShown (true);
            expectEquals (storage.createXml ("settings")->toString(), before);
            expect (storage.needsToBeSaved() == existing);
            expectEquals (saved, 0);
        }
    }
};

static RemoteSettingsTests remoteSettingsTests;
static RemoteProtocolTests remoteProtocolTests;
static RemoteLateRequestTests remoteLateRequestTests;
static RemoteInputTests remoteInputTests;
static RemoteMoveTests remoteMoveTests;
static RemoteServerTests remoteServerTests;
static RemotePanelTests remotePanelTests;
static RemoteNetworkTests remoteNetworkTests;
}
