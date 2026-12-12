#include "VolumeCueUiTestSupport.h"
#include "ui/ContainerTabs.h"
#include "ui/GainControl.h"
#include "ui/SplitDivider.h"
#include "ui/TransportBar.h"

#include <cmath>

namespace gocue::tests
{
namespace
{
using namespace volume_ui;
using Access = ReopenLastProjectTestAccess;
using Key = juce::KeyPress;
using Mods = juce::ModifierKeys;
constexpr int ctrl = Mods::commandModifier, shift = Mods::shiftModifier;

double secondsNow()
{
    return juce::Time::getMillisecondCounterHiRes() * 0.001;
}

juce::AlertWindow* alert()
{
    return dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
}

void closeAlert (int result = 0)
{
    if (auto* window = alert()) window->exitModalState (result);
    dispatch();
}

struct Session : Fixture
{
    Session() { controller().clock = secondsNow; }

    CueList& cues() { return document().cues; }
    CueController& controller() { return Access::controller (*main); }
    juce::TableListBox& list() { return *child<juce::TableListBox> (table()); }
    CueCartView& cart() { return *child<CueCartView> (*main); }
    TransportBar& bar() { return *child<TransportBar> (*main); }

    juce::String order()
    {
        juce::StringArray names;
        for (const auto& c : cues().getAll()) names.add (c.name);
        return names.joinIntoString (",");
    }

    juce::String playing()
    {
        juce::StringArray names;
        document().forEachList ([&] (CueList& list)
        {
            for (const auto& c : list.getAll())
                if (engine.isPlaying (c.id)) names.add (c.name);
        });
        return names.isEmpty() ? "-" : names.joinIntoString ("+");
    }

    float peak()
    {
        settle();
        engine.renderBlock (out, out.getNumSamples());
        return out.getMagnitude (0, out.getNumSamples());
    }

    // Pump the main window, scheduler and fade runner at their installed
    // rates while feeding the offline engine, as in AuditFix0923CueTests.
    void render (double seconds)
    {
        const double block = out.getNumSamples() / engine.getSampleRate();
        double next = secondsNow();
        const double end = next + seconds;
        while (secondsNow() < end)
        {
            const auto t = secondsNow();
            while (next <= t)
            {
                engine.renderBlock (out, out.getNumSamples());
                engine.reapIfNeeded();
                next += block;
            }
            dispatch();
            juce::Timer::callPendingTimersSynchronously();
            juce::Thread::sleep (2);
        }
        dispatch();
    }

    // Same hidden peer input path as PointerPress in AuditFix0923FinalTests.
    // JUCE itself hit-tests the row, updates the selection and processes Shift.
    void pointer (juce::Component& target, juce::Point<int> point, int modifiers = Mods::leftButtonModifier,
                  int dragY = 0)
    {
        const juce::ScopedValueSetter<Mods> held (Mods::currentModifiers, Mods (modifiers).withoutMouseButtons());
        auto* peer = main->getPeer();
        auto p = main->getLocalPoint (&target, point).toFloat();
        eventTime = juce::jmax (eventTime + 1000, juce::Time::currentTimeMillis());
        auto send = [&] (Mods buttons)
        {
            peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, p, buttons, 0.0f, 0.0f, eventTime++, {});
        };
        send ({});
        send (modifiers);
        if (dragY != 0)
        {
            p.y += (float) dragY;
            send (modifiers);
        }
        send ({});
        dispatch();
    }

    void clickRow (int row, int modifiers = 0)
    {
        pointer (list(), list().getCellPosition (CueTable::colName, row, true).getCentre(), Mods::leftButtonModifier | modifiers);
    }

    juce::AudioBuffer<float> out { 2, 512 };
    juce::int64 eventTime = 0;
};

class Audit1212E4vTests final : public juce::UnitTest
{
public:
    Audit1212E4vTests() : UnitTest ("Audit1212 E4v", "Enqueue") {}

    void runTest() override
    {
        beginTest ("audit1212 E4v-02: relinking two intro.wav files keeps the acts distinct");
        relink();

        beginTest ("audit1212 E4v-03: deleting the last visible cue keeps GO on a visible row");
        deleteLast (false);
        deleteLast (true);

        beginTest ("audit1212 E4v-08: quitting during recording protects the recorded starts");
        quitRecording (false);
        quitRecording (true);

        beginTest ("audit1212 E3-01: update installation waits for sequence recording to stop");
        updateRecording();

        beginTest ("audit1212 E4v-11: table and standby identify a start target in another list");
        otherListTarget();

        beginTest ("audit1212 E4v-12: moving A by cut and paste keeps its fade target");
        cutAndPaste();

        beginTest ("audit1212 E4v-13: pasting a group in a cart puts A and B immediately after X");
        pasteInCart();

        beginTest ("audit1212 E4v-14: Down after moving B and C selects A");
        moveSelection();

        beginTest ("audit1212 E4v-15: warning details include the broken cue in another list");
        warnings();

        beginTest ("audit1212 E4v-16: pause on a fade card stops its progress");
        pauseFade();

        beginTest ("audit1212 E4v-18: a 15-row cart stays usable above the enlarged inspector");
        shortCart();

        beginTest ("audit1212 E4v-19: a fade cannot overwrite audio defaults");
        audioTemplate();

        beginTest ("Relink across tabs, leave ambiguous paths missing, and undo the batch");
        relinkOtherList();

        beginTest ("A cut moves only once and an undone cut or a different project pastes copies");
        cutIdentities();

        beginTest ("A collapsed group keeps its children, numbers and selection consistent across pastes");
        pasteCollapsed();
    }

private:
    void press (Session& f, int code, int modifiers = 0)
    {
        const Key key (code, modifiers, 0);
        f.now = secondsNow();
        auto& origin = f.document().isActiveCart() ? static_cast<juce::Component&> (f.cart())
                                                 : static_cast<juce::Component&> (f.list());
        expect (f.key (key, origin), "Shortcut " + key.getTextDescription());
        f.release (key);
        dispatch();
    }

    juce::File wave (const Scratch& scratch, const juce::String& path, float level, int seconds = 1)
    {
        const auto file = scratch.folder.getChildFile (path);
        file.getParentDirectory().createDirectory();
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
            .withSampleRate (44100).withNumChannels (2).withBitsPerSample (16));
        if (writer == nullptr)
        {
            expect (false, "Create " + path);
            return {};
        }
        juce::AudioBuffer<float> data (2, 44100);
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill (data.getWritePointer (ch), level, data.getNumSamples());
        for (int i = 0; i < seconds; ++i)
            if (! writer->writeFromAudioSampleBuffer (data, 0, data.getNumSamples()))
                expect (false, "Write " + path);
        return file;
    }

    juce::Uuid drop (Session& f, const juce::File& file)
    {
        const int count = f.cues().size();
        static_cast<juce::FileDragAndDropTarget&> (*f.main).filesDropped ({ file.getFullPathName() }, 0, 0);
        const auto* cue = f.cues().getSelected();
        expect (f.cues().size() == count + 1 && cue != nullptr && cue->file == file && ! cue->fileMissing,
                "Drop " + file.getFileName());
        return cue != nullptr ? cue->id : juce::Uuid::null();
    }

    // As in LiveMixStudioTimelineTests, accept only this process's native
    // chooser. The current folder is set to the moved audio root before launch.
    bool acceptFolder (const juce::File& folder)
    {
        const auto title = ko ("없어진 파일을 찾을 폴더 선택 (하위 폴더까지 검색)");
        const auto deadline = secondsNow() + 10.0;
        bool sent = false;
        while (secondsNow() < deadline)
        {
            dispatch();
            if (sent && alert() != nullptr) return true;
            if (! sent)
                if (const auto dialog = FindWindowW (L"#32770", title.toWideCharPointer()))
                {
                    DWORD pid = 0;
                    GetWindowThreadProcessId (dialog, &pid);
                    if (pid != GetCurrentProcessId()) return false;
                    HWND edit = nullptr;
                    EnumChildWindows (dialog, [] (HWND h, LPARAM found) -> BOOL
                    {
                        wchar_t own[64] {}, parent[64] {};
                        GetClassNameW (h, own, 64);
                        GetClassNameW (GetParent (h), parent, 64);
                        if (juce::String (own) != "Edit" || ! juce::String (parent).startsWith ("ComboBox")) return TRUE;
                        *reinterpret_cast<HWND*> (found) = h;
                        return FALSE;
                    }, (LPARAM) &edit);
                    if (edit != nullptr && IsWindowVisible (dialog))
                    {
                        const auto path = folder.getFullPathName();
                        if (SendMessageW (edit, WM_SETTEXT, 0, (LPARAM) path.toWideCharPointer()))
                            sent = PostMessageW (dialog, WM_COMMAND, IDOK, 0) != FALSE;
                    }
                }
            juce::Thread::sleep (10);
        }
        return false;
    }

    void relink()
    {
        Scratch media;
        const auto root = media.folder.getChildFile ("Audio");
        const auto moved = media.folder.getChildFile ("MovedAudio");
        const auto project = media.folder.getChildFile ("acts.enqueue");
        const auto one = ko ("1막/intro.wav"), two = ko ("2막/intro.wav");
        {
            Session original;
            original.document().settings.copyFilesIntoProject = true;  // default, first imports precede Save As
            drop (original, wave (media, "Audio/" + one, 0.25f));
            drop (original, wave (media, "Audio/" + two, 0.5f));
            expect (Access::saveAs (*original.main, project));
        } // close the project and its audio readers before moving the folder
        const bool relocated = root.moveFileTo (moved);
        expect (relocated, "Move both act folders together, Win32 error " + juce::String ((int) GetLastError()));
        if (! relocated) return;
        Session f;
        f.main->openProjectFile (project);
        f.settle();  // the audio callback completes openProjectFile's stopAll before GO
        dispatch();
        closeAlert();  // missing-media warning at open
        expect (! f.engine.isResetOutstanding(), "Audio engine ready after opening the project");
        const bool missing = f.cues().size() == 2 && f.cues().get (0).fileMissing && f.cues().get (1).fileMissing;
        expect (missing, "Both originals missing on reopen");
        if (! missing) return;
        f.settings.setLastAudioDirectory (moved);
        expect (f.command (CommandIDs::findMissingFiles));
        const bool chosen = acceptFolder (moved);
        expect (chosen, "Select the moved audio root in the native folder chooser");
        if (! chosen) return;
        const auto result = alert()->getDescription();
        closeAlert();
        const auto& a = f.cues().get (0);
        const auto& b = f.cues().get (1);
        expect (! a.fileMissing && ! b.fileMissing, "The two original act folders uniquely identify both files");
        const auto play = [&] (int i)
        {
            if (f.cues().get (i).fileMissing) return 0.0f;  // ambiguous matches may be left unresolved
            f.cues().setSelectedIndex (i);
            press (f, Key::spaceKey);
            const auto level = f.peak();
            expect (f.engine.isPlaying (f.cues().get (i).id) && f.engine.getNumPlaying() == 1,
                    "The reconnected cue plays alone, row " + juce::String (i + 1));
            f.render (1.2);
            return level;
        };
        const auto first = play (0), second = play (1);
        const auto details = result + " 1=" + a.file.getRelativePathFrom (moved) + " peak=" + juce::String (first, 4)
                            + ", 2=" + b.file.getRelativePathFrom (moved) + " peak=" + juce::String (second, 4);
        expect ((a.fileMissing || (a.file == moved.getChildFile (one) && std::abs (first - 0.25f) < 0.001f))
             && (b.fileMissing || (b.file == moved.getChildFile (two) && std::abs (second - 0.50f) < 0.001f)), details);
    }

    void relinkOtherList()
    {
        Session f;
        const auto moved = f.scratch.folder.getChildFile ("Moved");
        const auto unique = wave (f.scratch, "Moved/Act/unique.wav", 0.2f);
        wave (f.scratch, "Moved/One/effect.wav", 0.3f);
        wave (f.scratch, "Moved/Two/effect.wav", 0.4f);
        auto missing = [&] (const char* path)
        {
            Cue cue;
            cue.file = f.scratch.folder.getChildFile (path);
            cue.fileMissing = true;
            f.cues().add (cue);
            return cue.id;
        };
        const auto a = missing ("Old/unique.wav");
        const auto b = missing ("Old/effect.wav");
        expect (f.command (CommandIDs::addCart));
        const auto c = missing ("Old/unique.wav");
        f.settings.setLastAudioDirectory (moved);
        expect (f.command (CommandIDs::findMissingFiles));
        const bool chosen = acceptFolder (moved);
        expect (chosen);
        if (! chosen) return;
        closeAlert();
        auto& doc = f.document();
        expect (doc.isActiveCart() && doc.findCueAnywhere (a)->file == unique && doc.findCueAnywhere (c)->file == unique);
        expect (doc.findCueAnywhere (b)->fileMissing);
        expect (doc.undo() && doc.findCueAnywhere (a)->fileMissing && doc.findCueAnywhere (c)->fileMissing);
    }

    bool groupFirstTwo (Session& f)
    {
        f.cues().setSelection ({ 0, 1 });
        expect (f.command (CommandIDs::groupSelectedCues));
        const bool grouped = f.cues().get (0).isGroup() && f.cues().childrenOf (0).size() == 2;
        expect (grouped, "A and B grouped together");
        return grouped;
    }

    void deleteLast (bool deleteAgain)
    {
        Session f;
        f.hiddenMain();
        const auto a = f.addSound ("A").id;
        const auto b = f.addSound ("B").id;
        const auto c = f.addSound ("C").id;
        if (! groupFirstTwo (f)) return;
        f.table().onToggleCollapse (0, true);
        expect (f.list().getTableListBoxModel()->getNumRows() == 2 && ! f.cues().isRowVisible (2));
        f.clickRow (1);
        expect (f.cues().getPlayheadIndex() == 3 && f.cues().getSelectedIndex() == 3, "C selected under the collapsed group");
        press (f, Key::deleteKey);
        expect (f.cues().size() == 3 && f.cues().indexOf (c) == -1, "Only C was deleted");
        const int row = f.cues().getPlayheadIndex();
        const int selected = f.list().getNumSelectedRows();
        const bool hidden = row >= 0 && ! f.cues().isRowVisible (row);
        if (deleteAgain)
        {
            press (f, Key::deleteKey);
            expect (selected > 0 || f.cues().indexOf (b) >= 0,
                    "Second Delete with no visible selection removed B, remaining=" + f.order());
            return;
        }
        press (f, Key::spaceKey);
        const auto level = f.peak();
        expect (! hidden && selected == 1 && ! (f.engine.isPlaying (b) && ! f.engine.isPlaying (a)),
                "After Delete: selected visible rows=" + juce::String (selected) + ", standby row " + juce::String (row + 1)
                + (hidden ? " hidden" : " visible") + ", GO=" + f.playing() + ", peak=" + juce::String (level, 4));
    }

    void quitRecording (bool save)
    {
        Session f;
        const auto file = f.scratch.folder.getChildFile ("recording.enqueue");
        const auto a = drop (f, wave (f.scratch, "A.wav", 0.1f));
        const auto b = drop (f, wave (f.scratch, "B.wav", 0.2f));
        f.cues().setSelectedIndex (0);
        expect (Access::saveAs (*f.main, file) && ! f.document().isDirty());
        press (f, 'E', ctrl | shift);
        press (f, Key::spaceKey);
        expect (f.engine.isPlaying (a));
        f.render (1.5);
        press (f, Key::spaceKey);
        expect (f.engine.isPlaying (b));
        f.render (1.5);
        const int recorded = f.controller().getNumRecorded();
        expect (f.controller().isRecording() && recorded == 2 && f.main->isIdleForInterruptions(),
                "Recording with two starts, playback ended, no pending starts");
        if (save)
        {
            press (f, 'S', ctrl);
            expect (child<juce::Label> (f.bar(), [] (auto& l)
            {
                return l.isVisible() && l.getText() == ko ("저장됨: recording.enqueue");
            }) != nullptr, "Ctrl+S reported a successful save");
        }
        const bool dirty = f.main->hasUnsavedChanges();
        expect (dirty == ! save, "Recorded starts count as unsaved until Ctrl+S");

        // Main.cpp systemRequestedQuit. Observe the final quit instead of
        // exiting the unit-test process. A cancelled prompt leaves the UI up.
        bool quit = false;
        f.main->confirmReplaceProjectThen ([&] { f.main->fireCloseCueThen ([&] { quit = true; }); }, ko ("종료할까요?"));
        dispatch();
        const bool prompted = alert() != nullptr;
        if (prompted) closeAlert();
        if (! save)
            expect (prompted && ! quit && f.controller().isRecording() && f.controller().getNumRecorded() == 2,
                    "Cancelling quit preserves both starts and keeps recording");
        if (quit) f.main.reset();
        Project stored;
        expect (ProjectSerializer::load (file, stored).wasOk(), "Read the saved project after the quit request");
        int timelines = 0, starts = 0;
        for (const auto& list : stored.lists)
            for (const auto& cue : list.cues)
            {
                if (cue.isGroup() && cue.group.mode == GroupMode::timeline) ++timelines;
                if (cue.isControl() && cue.control.kind == ControlKind::start
                    && (cue.control.targetId == a || cue.control.targetId == b)) ++starts;
            }
        const bool saved = timelines == 1 && starts == 2;
        expect ((save ? saved : (prompted && ! quit) || saved),
                juce::String (save ? "Ctrl+S then quit" : "Quit") + ": recorded=" + juce::String (recorded)
                + ", dirty=" + juce::String ((int) dirty) + ", prompted=" + juce::String ((int) prompted)
                + ", quit=" + juce::String ((int) quit) + ", saved timelines=" + juce::String (timelines)
                + ", saved starts=" + juce::String (starts));
    }

    void updateRecording()
    {
        Session f;
        const auto file = f.scratch.folder.getChildFile ("update.enqueue");
        const auto a = drop (f, wave (f.scratch, "A.wav", 0.1f));
        expect (Access::saveAs (*f.main, file) && ! f.main->hasUnsavedChanges());
        const auto checkInstall = [&] (bool allowed)
        {
            int replies = 0;
            bool proceed = false;
            f.main->askSaveBeforeUpdate ([&] (bool ok) { ++replies; proceed = ok; });
            dispatch();
            expect (alert() == nullptr && replies == 1 && proceed == allowed, "Update install decision");
            if (alert() != nullptr) closeAlert();
        };

        press (f, 'E', ctrl | shift);
        checkInstall (false);   // even before the first start
        press (f, Key::spaceKey);
        expect (f.engine.isPlaying (a));
        f.render (1.5);
        expect (f.main->isIdleForInterruptions() && f.controller().getNumRecorded() == 1);
        checkInstall (false);
        expect (f.controller().isRecording() && f.controller().getNumRecorded() == 1 && f.main->hasUnsavedChanges());

        bool replaced = false;
        f.main->confirmReplaceProjectThen ([&] { replaced = true; });
        dispatch();
        expect (alert() != nullptr);
        closeAlert (1);   // Save before replacing
        expect (replaced && ! f.controller().isRecording() && ! f.main->hasUnsavedChanges());
        Project saved;
        expect (ProjectSerializer::load (file, saved).wasOk() && saved.cues().size() == 3
                && saved.cues()[1].isGroup() && saved.cues()[2].parentId == saved.cues()[1].id
                && saved.cues()[2].control.targetId == a && saved.cues()[2].control.startTargetOnly);
        checkInstall (true);
    }

    // The target column draws directly into the table. Compare its actual
    // pixels with the same cell when no target has been assigned yet.
    static juce::Image targetCell (juce::TableListBox& list)
    {
        const auto bounds = list.getCellPosition (CueTable::colFile, 0, true);
        juce::Image image (juce::Image::ARGB, bounds.getWidth(), bounds.getHeight(), true);
        juce::Graphics g (image);
        list.getTableListBoxModel()->paintCell (g, 0, CueTable::colFile, image.getWidth(), image.getHeight(), true);
        return image;
    }

    static bool samePixels (const juce::Image& a, const juce::Image& b)
    {
        if (a.getBounds() != b.getBounds()) return false;
        for (int y = 0; y < a.getHeight(); ++y)
            for (int x = 0; x < a.getWidth(); ++x)
                if (a.getPixelAt (x, y) != b.getPixelAt (x, y)) return false;
        return true;
    }

    void otherListTarget()
    {
        Session f;
        const auto sound = f.addSound ("ActOne").id;
        expect (f.command (CommandIDs::addCueList));
        press (f, '9', ctrl);
        const auto* cue = f.cues().getSelected();
        const bool ready = cue != nullptr && cue->isControl() && cue->control.kind == ControlKind::start && cue->targetId().isNull();
        expect (ready, "Untargeted start cue on the second list");
        if (! ready) return;
        const auto empty = targetCell (f.list());
        auto* standby = child<juce::Label> (f.bar(), [] (auto& l) { return l.getText() == ko ("대상 없음"); });
        auto* target = child<juce::ComboBox> (f.inspector(), [] (auto& box)
        {
            return box.isVisible() && box.getNumItems() == 2 && box.getItemText (1).contains ("ActOne");
        });
        expect (standby != nullptr && target != nullptr && empty.isValid(), "Standby label, target column and inspector target picker");
        if (target == nullptr || standby == nullptr) return;
        target->setSelectedItemIndex (1, juce::sendNotificationSync);
        dispatch();
        expect (f.cues().get (0).targetId() == sound && f.cues().indexOf (sound) == -1, "Picked the other list's audio");
        const auto text = standby->getText();
        const bool unchanged = samePixels (empty, targetCell (f.list()));
        press (f, Key::spaceKey);
        const auto level = f.peak();
        expect (f.engine.isPlaying (sound) && level > 0.09f, "GO actually started the other list's cue");
        expect (! unchanged && text.contains ("ActOne"),
                juce::String ("Table=") + (unchanged ? ko ("대상 없음") : "changed") + ", standby=" + text
                + ", GO=" + f.playing() + ", peak=" + juce::String (level, 4));
    }

    void cutAndPaste()
    {
        Session f;
        const auto original = drop (f, wave (f.scratch, "A.wav", 0.25f, 12));
        press (f, '7', ctrl | shift);
        const auto fade = f.cues().get (1);
        expect (fade.isFade() && fade.fade.targetId == original && fade.fade.mode == FadeMode::fadeOut);
        const auto anchor = f.addSound ("X").id;
        f.cues().setSelectedIndex (0);
        press (f, 'X', ctrl);
        expect (f.cues().size() == 2 && f.cues().indexOf (original) == -1 && f.cues().indexOf (fade.id) == 0);
        f.cues().setSelectedIndex (f.cues().indexOf (anchor));
        press (f, 'V', ctrl);
        const bool pasted = f.cues().size() == 3 && f.cues().get (2).name == "A" && f.cues().get (2).parentId.isNull();
        expect (pasted, "Moved A below X");
        if (! pasted) return;
        const auto moved = f.cues().get (2).id;
        const auto target = f.cues().get (0).targetId();
        f.cues().setSelectedIndex (2);
        press (f, Key::spaceKey);
        expect (f.engine.isPlaying (moved) && f.peak() > 0.24f);
        f.cues().setSelectedIndex (0);
        press (f, Key::spaceKey);
        const bool fading = f.controller().getFadeRunner().isRunning (fade.id);
        f.render (fade.fade.durationSeconds + 1.0);
        const auto level = f.peak();
        expect (target == moved && ! f.engine.isPlaying (moved) && level < 0.001f,
                juce::String ("UUID changed=") + (original != moved ? "yes" : "no")
                + ", fade target=" + (target == moved ? "A" : target == original ? "old UUID" : "other")
                + ", fade started=" + (fading ? "yes" : "no") + ", after 6s=" + f.playing() + ", peak=" + juce::String (level, 4));
    }

    void cutIdentities()
    {
        Session f;
        const auto original = f.addSound ("A").id;
        expect (f.command (CommandIDs::cutCues));
        expect (f.command (CommandIDs::addCueList));
        expect (f.command (CommandIDs::pasteCues) && f.cues().get (0).id == original);
        expect (f.command (CommandIDs::pasteCues) && f.cues().get (1).id != original);
        expect (f.command (CommandIDs::undo) && f.cues().size() == 1);
        expect (f.command (CommandIDs::cutCues) && f.cues().isEmpty());
        expect (f.command (CommandIDs::undo) && f.cues().get (0).id == original);
        expect (f.command (CommandIDs::pasteCues) && f.cues().get (1).id != original);
        f.cues().setSelectedIndex (0);
        expect (f.command (CommandIDs::cutCues));
        f.document().newProject();
        expect (f.command (CommandIDs::pasteCues) && f.cues().get (0).id != original);
    }

    void pasteCollapsed()
    {
        Session f;
        drop (f, wave (f.scratch, "A.wav", 0.1f));
        drop (f, wave (f.scratch, "B.wav", 0.2f));
        if (! groupFirstTwo (f)) return;
        f.cues().setCollapsed (0, true);
        expect (f.command (CommandIDs::copyCues));
        expect (f.command (CommandIDs::addCueList));
        expect (f.command (CommandIDs::pasteCues));
        expect (f.cues().size() == 3 && f.cues().getSelectedIndex() == 0 && f.cues().getPlayheadIndex() == 0
                && ! f.cues().isRowVisible (2));
        expect (f.command (CommandIDs::duplicateCue) && f.cues().size() == 6);
        for (const auto& cue : f.cues().getAll())
            expect (cue.number.isNotEmpty() && ! f.document().isNumberTaken (cue.number, cue.id));
        f.cues().setSelectedIndex (2);
        expect (f.cues().isRowVisible (2) && f.cues().getPlayheadIndex() == 2);
        f.document().settings.autoNumber = false;
        expect (f.command (CommandIDs::addCart) && f.command (CommandIDs::pasteCues));
        expect (f.order() == "A,B" && f.cues().get (0).number.isEmpty() && f.cues().get (1).number.isEmpty());
    }

    void pasteInCart()
    {
        Session f;
        f.hiddenMain();
        f.addSound ("A");
        f.addSound ("B");
        if (! groupFirstTwo (f)) return;
        f.cues().setSelectedIndex (0);
        press (f, 'C', ctrl);
        expect (f.command (CommandIDs::addCart));
        for (auto* title : { "X", "Y", "Z" }) f.addSound (title);
        f.cues().setSelectedIndex (2);
        auto& cart = f.cart();
        expect (f.document().isActiveCart() && cart.isVisible() && f.order() == "X,Y,Z");
        f.pointer (cart, { cart.getWidth() / 8, cart.getHeight() / 8 }, Mods::rightButtonModifier);
        expect (f.cues().getSelectedIndex() == 0 && f.engine.getNumPlaying() == 0, "Right-click X without playing it");
        press (f, 'V', ctrl);
        bool flat = true;
        for (const auto& c : f.cues().getAll())
            flat = flat && ! c.isGroup() && c.parentId.isNull();
        expect (flat && f.order() == "X,A,B,Y,Z", "Cart after pasting on X: " + f.order()
                + ", flat=" + juce::String ((int) flat));
    }

    void moveSelection()
    {
        Session f;
        f.hiddenMain();
        const auto a = f.addSound ("A").id;
        for (auto* title : { "B", "C", "D" }) f.addSound (title);
        f.clickRow (1);
        f.clickRow (2, shift);
        const bool selected = f.cues().getSelectedIndices() == std::vector<int> { 1, 2 } && f.cues().getSelectedIndex() == 2
                              && f.list().getLastRowSelected() == 2;
        expect (selected, "B clicked, Shift-click C, C primary");
        if (! selected) return;
        press (f, Key::upKey, ctrl);
        expect (f.order() == "B,C,A,D" && f.cues().getSelectedIndices() == std::vector<int> { 0, 1 }
                && f.cues().getSelectedIndex() == 1, "Ctrl+Up moved B and C, C primary");
        const int anchor = f.list().getLastRowSelected();
        // Plain arrows are handled by CueTable::TableBox / juce::ListBox.
        expect (f.list().keyPressed (Key (Key::downKey)), "Down handled by the focused list");
        dispatch();
        const auto next = f.cues().getSelectedIndex();
        press (f, Key::spaceKey);
        f.settle();
        expect (next == 2 && f.engine.isPlaying (a) && f.engine.getNumPlaying() == 1,
                "Order=" + f.order() + ", C primary (row 2), JUCE anchor row " + juce::String (anchor + 1)
                + ", Down selected row " + juce::String (next + 1) + ", GO=" + f.playing());
    }

    void warnings()
    {
        Session f;
        press (f, '9', ctrl);
        expect (f.cues().size() == 1 && f.cues().get (0).control.kind == ControlKind::start && f.cues().get (0).targetId().isNull());
        expect (f.command (CommandIDs::addCueList));
        f.addSound ("Valid");
        Access::refreshPlayback (*f.main);
        auto* button = child<juce::TextButton> (*f.main, [] (auto& b) { return b.getButtonText() == ko ("경고 1"); });
        expect (f.document().getActiveContainer() == 1 && button != nullptr && button->isVisible(), "Warning count on the clean second list");
        if (button == nullptr) return;
        button->triggerClick();
        dispatch();
        expect (alert() != nullptr, "Warnings dialog opened from the footer");
        if (alert() == nullptr) return;
        const auto text = alert()->getDescription();
        closeAlert();
        expect (text.contains (ko ("시작")) && ! text.contains (ko ("문제 있는 큐가 없습니다.")), "Footer dialog: " + text);
    }

    void pauseFade()
    {
        Session f;
        const auto a = drop (f, wave (f.scratch, "Long.wav", 0.25f, 12));
        press (f, '7', ctrl | shift);
        const auto fade = f.cues().get (1);
        expect (fade.isFade() && fade.fade.targetId == a && fade.fade.durationSeconds == 5.0);
        f.cues().setSelectedIndex (0);
        press (f, Key::spaceKey);
        expect (f.engine.isPlaying (a) && f.cues().getPlayheadIndex() == 1);
        press (f, Key::spaceKey);
        f.render (1.5);
        auto& fades = f.controller().getFadeRunner();
        auto* label = child<juce::Label> (f.active(), [&] (auto& l) { return l.getText() == fade.name; });
        expect (fades.isRunning (fade.id) && f.active().isVisible() && label != nullptr, "Running fade has its own active card");
        if (label == nullptr || ! fades.isRunning (fade.id)) return;
        auto* pause = child<juce::TextButton> (*label->getParentComponent(), [] (auto& b)
        {
            return b.getButtonText() == ko ("일시정지");
        });
        expect (pause != nullptr && pause->isVisible() && ! pause->isEnabled(), "Fade card keeps its pause button disabled");
        if (pause == nullptr || ! pause->isVisible() || ! pause->isEnabled())
        {
            logMessage ("Fade card offers no pause action");
            return;
        }

        const auto before = fades.getRunning().front().elapsedSeconds;
        pause->triggerClick();
        dispatch();
        f.render (1.5);
        const auto running = fades.getRunning();
        const auto after = running.empty() ? -1.0 : running.front().elapsedSeconds;
        f.render (2.5);  // beyond the original five seconds but well inside Long.wav
        const auto level = f.peak();
        expect (std::abs (after - before) < 0.2 && fades.isRunning (fade.id) && f.engine.isPlaying (a),
                "Fade pause at " + juce::String (before, 2) + "s, after 1.5s elapsed=" + juce::String (after, 2)
                + "s, after original end: fade=" + (fades.isRunning (fade.id) ? "on" : "off")
                + ", audio=" + f.playing() + ", peak=" + juce::String (level, 4));
    }

    void shortCart()
    {
        Session f;
        expect (f.command (CommandIDs::addCart));
        auto* tabs = child<ContainerTabs> (*f.main);
        tabs->onGridSize (f.document().getActiveContainer());
        dispatch();
        auto* dialog = alert();
        expect (dialog != nullptr, "Cart grid size dialog");
        if (dialog == nullptr) return;
        dialog->getTextEditor ("rows")->setText ("15");
        dialog->getTextEditor ("cols")->setText ("1");
        closeAlert (1);

        auto& cart = f.cart();
        const auto info = f.document().getContainerInfo (f.document().getActiveContainer());
        for (int i = 0; i < 16; ++i) f.addSound ("Sound" + juce::String (i + 1));
        f.hiddenMain();
        auto* divider = child<SplitDivider> (*f.main, [] (auto& d) { return d.getWidth() > d.getHeight(); });
        const int before = cart.getHeight();
        expect (info.isCart && info.cartRows == 15 && info.cartCols == 1 && cart.isScrollable() && divider != nullptr,
                "16 buttons in a scrollable 15 x 1 cart before dragging");
        if (divider == nullptr) return;
        const juce::Point<int> point { cart.getWidth() / 4, 9 };
        f.pointer (cart, point);
        expect (f.engine.isPlaying (f.cues().get (0).id), "First button plays before dragging");
        f.pointer (cart, point, Mods::rightButtonModifier);
        f.settle();
        expect (f.engine.getNumPlaying() == 0, "Right-click stopped the first button");
        f.pointer (*divider, { divider->getWidth() / 4, divider->getHeight() / 2 }, Mods::leftButtonModifier, -divider->getY());
        expect (cart.getHeight() < before && f.inspector().isVisible(), "Inspector enlarged by dragging its divider up");

        juce::Image view (juce::Image::RGB, cart.getWidth(), cart.getHeight(), true);
        {
            juce::Graphics g (view);
            cart.paint (g);
        } // Direct2D ends the frame when the graphics context is released, before getPixelAt.
        int painted = 0;
        for (int y = 0; y < view.getHeight(); ++y)
            for (int x = 0; x < view.getWidth(); ++x)
                if (view.getPixelAt (x, y) != view.getPixelAt (0, 0)) ++painted;

        f.pointer (cart, point);
        const bool fired = f.engine.getNumPlaying() > 0;
        juce::MouseWheelDetails wheel {};
        wheel.deltaY = -1.0f;
        const auto t = juce::Time::getCurrentTime();
        cart.mouseWheelMove ({ juce::Desktop::getInstance().getMainMouseSource(), point.toFloat(), {}, 0, 0, 0, 0, 0,
                               &cart, &cart, t, point.toFloat(), t, 0, false }, wheel);
        expect (painted > 0 && fired && cart.isScrollable() && cart.getScrollPosition() > 0,
                "Cart height " + juce::String (before) + " -> " + juce::String (cart.getHeight())
                + "px, non-background pixels=" + juce::String (painted) + ", playing=" + f.playing()
                + ", scrollbar=" + (cart.isScrollable() ? "visible" : "hidden") + ", wheel offset=" + juce::String (cart.getScrollPosition()));
        f.cues().setSelectedIndex (15);
        f.pointer (cart, { point.x, cart.getHeight() - 9 });
        expect (f.engine.isPlaying (f.cues().get (15).id), "The last button is reachable in the short cart");
    }

    void audioTemplate()
    {
        Session f;
        drop (f, wave (f.scratch, "A.wav", 0.25f));
        auto* gain = child<GainSlider> (f.inspector());
        expect (gain != nullptr && gain->isVisible(), "Audio gain slider");
        if (gain == nullptr) return;
        gain->setValue (-12.0, juce::sendNotificationSync);
        dispatch();
        const auto saveDefault = [&]
        {
            juce::ApplicationCommandInfo info (CommandIDs::saveCueTemplate);
            f.main->getCommandInfo (CommandIDs::saveCueTemplate, info);
            return (info.flags & juce::ApplicationCommandInfo::isDisabled) == 0 && f.command (CommandIDs::saveCueTemplate);
        };
        expect (saveDefault() && f.document().settings.hasCueTemplate && f.document().settings.cueTemplate.gainDb == -12.0,
                "Audio template saved with -12 dB gain");
        press (f, '7', ctrl | shift);
        expect (f.cues().getSelected() != nullptr && f.cues().getSelected()->isFade(), "Fade selected");
        const bool accepted = saveDefault();
        auto* status = child<juce::Label> (f.bar(), [] (auto& l) { return l.isVisible() && l.getText().startsWith (ko ("새 큐 기본값으로 저장")); });
        const auto message = status != nullptr ? status->getText() : juce::String ("-");
        const bool replaced = f.document().settings.cueTemplate.isFade();
        const auto b = drop (f, wave (f.scratch, "B.wav", 0.25f));
        const auto db = f.cues().get (f.cues().indexOf (b)).gainDb;
        expect (! replaced && std::abs (db + 12.0) < 0.01,
                juce::String ("Fade command=") + (accepted ? "accepted" : "disabled") + ", status=" + message
                + ", template=" + (replaced ? "fade" : "audio") + ", new B gain=" + juce::String (db, 1) + " dB, expected -12.0 dB");
    }
};

static Audit1212E4vTests audit1212E4vTests;
}
}
