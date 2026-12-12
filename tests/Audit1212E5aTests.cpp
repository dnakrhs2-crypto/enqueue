#include "VolumeCueUiTestSupport.h"
#include "ui/GainControl.h"
#include "ui/LevelMatrixComponent.h"

#include <cmath>

namespace gocue::tests
{
namespace
{
using namespace volume_ui;
using Grid = LevelMatrixComponent;
using Key = juce::KeyPress;
using Component = juce::Component;

// Column/row zero are the main cell and the level strips. The first crosspoint is (1, 1).
juce::Point<int> cell (int column, int row)
{
    return { Grid::headerWidth + Grid::gap + column * (Grid::cellWidth + Grid::gap) + Grid::cellWidth / 2,
             Grid::headerHeight + Grid::gap + row * (Grid::cellHeight + Grid::gap) + Grid::cellHeight / 2 };
}

// Let JUCE transfer focus, select the row and deliver the editor's queued focus loss in its own order.
void click (Component& target, juce::Point<int> point, int button = juce::ModifierKeys::leftButtonModifier, int count = 1)
{
    exposeForPointer (target, point.toFloat());
    auto* top = target.getTopLevelComponent();
    const auto position = top->getLocalPoint (&target, point).toFloat();
    static juce::int64 time = 0;
    time = juce::jmax (time + 1000, juce::Time::currentTimeMillis());
    auto send = [&] (juce::ModifierKeys mods)
    {
        top->getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, position, mods, 0, 0, time++, {}, 0);
    };
    send ({});
    for (int i = 0; i < count; ++i)
    {
        send (button);
        send ({});
    }
}

bool press (Component& target, const Key& key)
{
    const bool handled = target.hasKeyboardFocus (false) && target.getPeer()->handleKeyPress (key);
    dispatch();
    return handled;
}

bool enterText (juce::TextEditor& editor, const juce::String& value)
{
    editor.grabKeyboardFocus();
    editor.selectAll();
    editor.insertTextAtCaret (value);
    dispatch();
    return editor.getText() == value && press (editor, Key (Key::returnKey));
}

Component* tab (Component& root, const juce::String& name)
{
    auto* tabs = child<juce::TabbedComponent> (root);
    const int index = tabs != nullptr ? tabs->getTabNames().indexOf (name) : -1;
    if (index < 0) return nullptr;
    tabs->setCurrentTabIndex (index);
    dispatch();
    return tabs->getCurrentContentComponent();
}

Grid* gridOn (Component& root, const juce::String& name)
{
    auto* page = tab (root, name);
    return page != nullptr ? child<Grid> (*page) : nullptr;
}

bool startMainEdit (Grid& grid, char digit)
{
    click (grid, cell (0, 0));
    if (! press (grid, Key (digit, 0, digit))) return false;
    auto* editor = child<juce::TextEditor> (grid);
    return editor != nullptr && editor->hasKeyboardFocus (false) && editor->getText() == juce::String::charToString (digit);
}

struct Peaks
{
    float left, right;
    juce::String text() const { return juce::String (left, 6) + "/" + juce::String (right, 6); }
};

struct EditorFixture : Fixture
{
    EditorFixture()
    {
        hiddenMain();
        command (CommandIDs::newProject); // creates the default patch and installs it in the engine
        document().settings.autoBackup = false;
        settle();
        dispatch();
    }

    juce::DialogWindow* dialog (juce::CommandID id)
    {
        command (id);
        dispatch();
        return dynamic_cast<juce::DialogWindow*> (Component::getCurrentlyModalComponent());
    }

    bool row (int index)
    {
        auto* list = child<juce::TableListBox> (table());
        if (list == nullptr) return false;
        click (*list, list->getCellPosition (CueTable::colName, index, true).getCentre());
        dispatch();
        return document().cues.getSelectedIndex() == index;
    }

    bool shortcut (const Key& k)
    {
        auto* focus = Component::getCurrentlyFocusedComponent();
        const bool handled = focus != nullptr && key (k, *focus);
        release (k);
        dispatch();
        return handled;
    }

    Peaks peaks (const float* const* inputs = nullptr)
    {
        // Measure the block after the same eight settling blocks used by Fixture::settle().
        juce::AudioBuffer<float> block (2, 512);
        for (int i = 0; i < 9; ++i)
            engine.renderBlock (block, 512, inputs, inputs != nullptr ? 2 : 0);
        return { block.getMagnitude (0, 0, 512), block.getMagnitude (1, 0, 512) };
    }
};

class Audit1212E5aTests final : public juce::UnitTest
{
public:
    Audit1212E5aTests() : UnitTest ("Audit1212 E5a", "Enqueue") {}

    void runTest() override
    {
        beginTest (ko ("audit1212 E5a-01: 큐 출력 32개 입력 후 Enter"));
        // TestMain is a console main, so JUCEApplicationBase does not hold its arguments.
        const auto args = juce::StringArray::fromTokens (juce::String (GetCommandLineW()), true);
        if (const int index = args.indexOf ("--e5a-32"); index >= 0)
        {
            // The parent owns this directory even if the native dialog crashes during Return.
            const auto folder = args[index + 1].unquoted();
            if (! require (SetEnvironmentVariableW (L"TMP", folder.toWideCharPointer()) != 0, "use the parent's scratch directory")) return;
            EditorFixture f;
            struct Witness : ProjectDocument::Listener
            {
                std::function<void()> onChange;
                void documentStateChanged() override { onChange(); }
            } witness;
            witness.onChange = [&]
            {
                logMessage ("Document committed " + juce::String (f.document().patches.front().numCueOutputs) + " cue outputs");
            };
            f.document().addListener (&witness);
            if (auto* grid = checkOutputCount (f, 32))
            {
                grid->findParentComponentOfClass<juce::DialogWindow>()->closeButtonPressed();
                dispatch();
                checkSavedPatch (f);
            }
            f.document().removeListener (&witness);
            return;
        }
        isolatedOutputCount();
        switchPatches();
        silenceMic();
        editAfterVolume();
        deleteSecondCue();
        audition();
        unchangedGain();
        muteGang();
        resetRouting();
        resetLiveLevels();
        undoOneCell();
    }

private:
    bool require (bool ok, const juce::String& description)
    {
        expect (ok, description);
        return ok;
    }

    // A write beyond the routing table can terminate the process. Run just this action with
    // the same name filter and hidden-desktop runner, retaining its native exit status in our log.
    void isolatedOutputCount()
    {
        Scratch scratch;
        const auto log = scratch.folder.getChildFile ("outputs.log");
        const auto harness = juce::File (LIVEMIX_TEST_SOURCE_ROOT).getSiblingFile ("tools")
                                .getChildFile ("claude_harness/run_tests_hidden_desktop.py");
        const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        juce::ChildProcess process;
        if (! require (process.start (juce::StringArray { "python", harness.getFullPathName(), "--timeout", "60",
                            exe.getFullPathName(), log.getFullPathName(), getName(), "--e5a-32", scratch.folder.getFullPathName() }),
                       "launch the isolated patch editor")) return;
        const auto diagnostic = process.readAllProcessOutput();
        const auto result = log.loadFileAsString().removeCharacters ("\r").trim();
        const int start = result.indexOf ("Cue outputs ");
        logMessage ((start < 0 ? result : result.substring (start)) + diagnostic);
        expect (process.getExitCode() == 0 && result.contains ("RUN_EXIT=0 "), "32 outputs must commit and display without a crash");
    }

    Grid* checkOutputCount (EditorFixture& f, int count)
    {
        auto* window = f.dialog (CommandIDs::audioPatches);
        auto* content = window != nullptr ? window->getContentComponent() : nullptr;
        if (! require (content != nullptr, "open the audio patch editor")) return nullptr;
        auto* field = child<juce::TextEditor> (*content, [content] (auto& e)
        {
            return e.getParentComponent() == content && e.getInputFilter() != nullptr;
        });
        if (! require (field != nullptr, "cue output count field")) return nullptr;
        logMessage ("Cue outputs " + field->getText() + " -> " + juce::String (count) + ", Return");
        if (! require (enterText (*field, juce::String (count)), "enter cue output count")) return nullptr;
        auto* grid = gridOn (*content, ko ("패치 라우팅"));
        if (! require (grid != nullptr, "routing tab")) return nullptr;
        expectEquals (f.document().patches.front().numCueOutputs, count, "document cue outputs");
        expectEquals (grid->getMatrix().numInputs(), count, "visible routing rows");
        return grid;
    }

    void checkSavedPatch (EditorFixture& f)
    {
        auto& doc = f.document();
        auto wide = AudioPatch::makeDefault ("Wide");
        wide.numCueOutputs = 128;
        wide.setRouting (127, 1, -9.0);
        doc.setPatches ({ AudioPatch::fromVar (wide.toVar()), doc.patches.front() });
        f.engine.setPatches (doc.patches);
        auto* window = f.dialog (CommandIDs::audioPatches);
        if (! require (window != nullptr, "open a saved 128-output patch")) return;
        auto* grid = gridOn (*window, ko ("패치 라우팅"));
        auto* list = child<juce::ListBox> (*window);
        auto* viewport = grid != nullptr ? grid->findParentComponentOfClass<juce::Viewport>() : nullptr;
        if (! require (viewport != nullptr && list != nullptr && grid->getMatrix().numInputs() == 128
                       && grid->getMatrix().crosspointDb[127][1] == -9, "last saved routing row")) return;
        viewport->setViewPosition (0, grid->getHeight());
        click (*grid, cell (1, 128));
        if (! require (press (*grid, Key ('4', 0, '4')), "edit last row without Return")) return;
        click (*list, list->getRowPosition (1, true).getCentre());
        dispatch();
        expect (doc.patches[0].routing (127, 0) == -4 && doc.patches[0].routing (127, 1) == -9
                && grid->getMatrix().numInputs() == 32 && doc.patches[1].routing (31, 31) == 0,
                "commit to row 128 and display the 32-output patch with its default diagonal");
        click (*list, list->getRowPosition (0, true).getCentre());
        dispatch();
        expect (grid->getMatrix().numInputs() == 128 && grid->getMatrix().crosspointDb[127][0] == -4,
                "reselect the wide patch");
    }

    void switchPatches()
    {
        beginTest (ko ("audit1212 E5a-03: 패치 A의 메인 편집 중 B 선택"));
        EditorFixture f;
        auto& doc = f.document();
        const auto a = AudioPatch::makeDefault ("A");
        auto b = AudioPatch::makeDefault ("B");
        b.setRouting (0, 0, LevelMatrix::silentDb);
        doc.setPatches ({ a, b });
        f.engine.setPatches (doc.patches);
        f.addSound();
        doc.cues.update (0, [&] (Cue& cue) { cue.patchId = b.id; });
        f.command (CommandIDs::go);
        const auto before = f.peaks();
        if (! require (before.left == 0 && before.right > 0, "B plays on device 2 only")) return;

        auto* window = f.dialog (CommandIDs::audioPatches);
        if (! require (window != nullptr, "open audio patches")) return;
        auto* list = child<juce::ListBox> (*window);
        auto* grid = gridOn (*window, ko ("패치 라우팅"));
        if (! require (list != nullptr && list->getSelectedRow() == 0 && grid != nullptr && startMainEdit (*grid, '6'),
                       "type 6 into A's main cell without Return")) return;
        click (*list, list->getRowPosition (1, true).getCentre());
        dispatch();
        if (! require (list->getSelectedRow() == 1 && ! grid->isTyping(), "B selected and the editor closed")) return;
        const auto after = f.peaks();
        const auto& first = doc.patches[0];
        const auto& second = doc.patches[1];
        logMessage ("A/B main dB " + juce::String (first.mainDb) + "/" + juce::String (second.mainDb)
                    + ", B 1->1 dB " + juce::String (b.routing (0, 0)) + " -> " + juce::String (second.routing (0, 0))
                    + ", B peaks " + before.text() + " -> " + after.text());
        expect (first.mainDb == -6 && second.mainDb == b.mainDb && second.routing (0, 0) == b.routing (0, 0)
                && after.left == 0 && juce::approximatelyEqual (after.right, before.right),
                "A must receive -6 dB and B must keep its own routing and sound");
    }

    void silenceMic()
    {
        beginTest (ko ("audit1212 E5a-04: 새 마이크 전부 무음 후 GO"));
        EditorFixture f;
        f.command (CommandIDs::addMicCue);
        const auto* mic = f.document().cues.getSelected();
        if (! require (mic != nullptr && mic->isMic() && mic->mic.firstInput == 0 && mic->mic.numInputs == 2,
                       "new mic with the default two inputs")) return;
        const auto id = mic->id;
        auto* page = tab (f.inspector(), ko ("레벨"));
        if (! require (page != nullptr, "mic levels")) return;
        auto* mute = child<juce::TextButton> (*page, [] (auto& b) { return b.getButtonText() == ko ("전부 무음"); });
        auto* grid = child<Grid> (*page);
        if (! require (grid != nullptr && mute != nullptr && mute->isEnabled(), "mic level matrix and silence all button")) return;
        const auto displayedRows = grid->getMatrix().numInputs();
        struct ClickWitness : juce::Button::Listener
        {
            int clicks = 0;
            void buttonClicked (juce::Button*) override { ++clicks; }
        } witness;
        mute->addListener (&witness);
        click (*mute, mute->getLocalBounds().getCentre());
        dispatch();
        mute->removeListener (&witness);
        if (! require (witness.clicks == 1, "the silence all button received the click")) return;
        const auto storedRows = f.document().cues.get (0).levels.numInputs();
        f.command (CommandIDs::go);
        juce::AudioBuffer<float> inputs (2, 512);
        juce::FloatVectorOperations::fill (inputs.getWritePointer (0), 0.25f, 512);
        juce::FloatVectorOperations::fill (inputs.getWritePointer (1), 0.125f, 512);
        const auto out = f.peaks (inputs.getArrayOfReadPointers());
        if (! require (f.engine.isPlaying (id), "GO started the mic")) return;
        logMessage ("Mic rows displayed " + juce::String (displayedRows) + ", silence all clicks " + juce::String (witness.clicks)
                    + ", rows stored " + juce::String (storedRows)
                    + ", inputs 0.25/0.125, output peaks " + out.text());
        expect (out.left == 0 && out.right == 0, "neither input should reach the device");

        auto* reset = child<juce::TextButton> (*page, [] (auto& b) { return b.getButtonText() == ko ("기본 레벨로"); });
        if (! require (reset != nullptr && f.row (0) && tab (f.inspector(), ko ("레벨")) == page, "return to the running mic")) return;
        click (*reset, reset->getLocalBounds().getCentre());
        dispatch();
        const auto restored = f.peaks (inputs.getArrayOfReadPointers());
        expect (restored.left > 0 && restored.right > 0, "restore both default routes during playback");
        for (const auto point : { cell (0, 1), cell (2, 0) })
        {
            click (*grid, point);
            if (! require (press (*grid, Key ('3', 0, '3')), "adjust an input or output")) return;
            auto* editor = child<juce::TextEditor> (*grid);
            if (! require (editor != nullptr && press (*editor, Key (Key::returnKey)), "commit -3 dB")) return;
        }
        click (*mute, mute->getLocalBounds().getCentre());
        dispatch();
        const auto muted = f.peaks (inputs.getArrayOfReadPointers());
        expect (muted.left == 0 && muted.right == 0 && f.engine.isPlaying (id), "silence both routes without stopping the mic");
        AudioEngine::LiveState live;
        const auto& levels = f.document().cues.get (0).levels;
        expect (f.engine.getLiveState (id, live) && levels.inputDb[0] == -3 && levels.outputDb[1] == -3
                && live.levels.inputDb[0] == -3 && live.levels.outputDb[1] == -3, "silence keeps input and output gains");
    }

    void editAfterVolume()
    {
        beginTest (ko ("audit1212 E5a-05: 볼륨 큐 완료 후 출력 1 조절"));
        EditorFixture f;
        const auto music = f.addSound();
        f.command (CommandIDs::addVolumeCue);
        f.inspector().showTimeTab();
        auto* offset = child<juce::TextEditor> (f.inspector(), [] (auto& e) { return e.getTooltip().startsWith (ko ("원래 볼륨 대비")); });
        if (! require (offset != nullptr && enterText (*offset, "-12"), "set volume offset to -12 dB")) return;
        const auto volume = f.document().cues.get (1);
        if (! require (volume.fade.targetId == music.id && volume.fade.mainDb == -12 && f.row (0), "select the volume target")) return;
        f.command (CommandIDs::go);
        f.settle();
        f.now += 1.0;
        if (! require (f.engine.isPlaying (music.id) && f.row (1), "select volume while music plays")) return;
        f.command (CommandIDs::go);
        auto& fades = ReopenLastProjectTestAccess::controller (*f.main).getFadeRunner();
        if (! require (fades.isRunning (volume.id), "volume cue started")) return;
        f.now += volume.fade.durationSeconds;
        fades.tick();
        AudioEngine::LiveState live;
        const auto before = f.peaks();
        if (! require (! fades.isRunning (volume.id) && f.engine.getLiveState (music.id, live) && live.gainDb == -12
                       && before.left > 0 && before.right > 0 && f.row (0), "volume settled at -12 dB on the playing music")) return;
        auto* grid = gridOn (f.inspector(), ko ("레벨"));
        if (! require (grid != nullptr, "music levels")) return;
        click (*grid, cell (1, 0));
        if (! require (press (*grid, Key ('1', 0, '1')), "type 1 in output 1")) return;
        auto* editor = child<juce::TextEditor> (*grid);
        if (! require (editor != nullptr && press (*editor, Key (Key::returnKey)), "commit output 1")) return;
        const auto after = f.peaks();
        if (! require (f.engine.getLiveState (music.id, live) && live.levels.numOutputs() >= 2 && live.levels.outputDb[0] == -1,
                       "output 1 went down by 1 dB on the playing instance")) return;
        logMessage ("Live main dB -12 -> " + juce::String (live.gainDb) + ", output 1 dB " + juce::String (live.levels.outputDb[0])
                    + ", peaks " + before.text() + " -> " + after.text());
        expect (live.gainDb == -12 && std::abs (after.left - before.left * LevelMatrix::linear (-1)) < 0.00001f
                && juce::approximatelyEqual (after.right, before.right),
                "only output 1 should get quieter");

        Cue fade;
        fade.type = CueType::fade;
        fade.fade.targetId = music.id;
        fade.fade.mainActive = false;
        fade.fade.curve.domain = AudioDomain::decibel;
        fade.fade.levels.resize (2, 2);
        fade.fade.resizeActive (2, 2);
        fade.fade.levels.outputDb[1] = -9;
        fade.fade.setOutputActive (1, true);
        if (! require (fades.start (fade), "fade output 2 independently")) return;
        f.now += fade.fade.durationSeconds;
        fades.tick();
        if (! require (f.engine.getLiveState (music.id, live) && live.levels.outputDb[1] == -9, "output 2 faded")) return;
        if (! require (menuItem (*grid, 1, ko ("갱 1")), "assign a gang while playing")) return;
        expect (f.engine.getLiveState (music.id, live) && live.gainDb == -12 && live.levels.outputDb[1] == -9,
                "gang assignment must leave the playing levels alone");
        click (*grid, cell (1, 0));
        if (! require (press (*grid, Key (Key::deleteKey)), "mute output 1")) return;
        auto* trimPage = tab (f.inspector(), ko ("트림"));
        auto* trim = trimPage != nullptr ? child<juce::Slider> (*trimPage, [] (auto& s)
        {
            return s.getSliderStyle() == juce::Slider::LinearHorizontal;
        }) : nullptr;
        if (! require (trim != nullptr, "main trim slider")) return;
        trim->setValue (-3, juce::sendNotificationSync);
        expect (f.engine.getLiveState (music.id, live) && live.trim.mainDb == -3 && live.gainDb == -12
                && LevelMatrix::isSilent (live.levels.outputDb[0]) && live.levels.outputDb[1] == -9,
                "editing another output and trim must preserve both completed fades");
    }

    static bool fadeMusic (EditorFixture& f, const juce::Uuid& target, bool volume)
    {
        auto& fades = ReopenLastProjectTestAccess::controller (*f.main).getFadeRunner();
        Cue fade;
        fade.type = CueType::fade;
        fade.fade.targetId = target;
        fade.fade.mode = volume ? FadeMode::volume : FadeMode::custom;
        fade.fade.mainActive = volume;
        fade.fade.mainDb = -12;
        fade.fade.curve.domain = AudioDomain::decibel;
        fade.fade.levels.resize (2, 2);
        fade.fade.resizeActive (2, 2);
        fade.fade.levels.outputDb[1] = -9;
        fade.fade.setOutputActive (1, true);
        if (! fades.start (fade)) return false;
        f.now += fade.fade.durationSeconds + 1.0;
        fades.tick();
        AudioEngine::LiveState live;
        return ! fades.isRunning (fade.id) && f.engine.getLiveState (target, live)
               && (volume ? live.gainDb == -12 : live.levels.outputDb[1] == -9);
    }

    void resetLiveLevels()
    {
        beginTest ("Review A4 - explicit unity restores only the touched cells including their gang");
        EditorFixture f;
        const auto music = f.addSound();
        f.command (CommandIDs::go);
        auto* grid = gridOn (f.inspector(), ko ("레벨"));
        if (! require (grid != nullptr && fadeMusic (f, music.id, false), "fade output 2")) return;
        auto& history = f.document().getHistory();
        const int depth = history.getUndoDepth();
        AudioEngine::LiveState live;
        for (int action = 0; action < 3; ++action)
        {
            if (! require (fadeMusic (f, music.id, true), "volume cue to -12 dB")) return;
            const auto before = f.peaks();
            if (action == 0) click (*grid, cell (0, 0), juce::ModifierKeys::leftButtonModifier, 2);
            if (action == 1)
            {
                if (! require (startMainEdit (*grid, '0'), "type zero")) return;
                auto* field = child<juce::TextEditor> (*grid);
                if (! require (field != nullptr && press (*field, Key (Key::returnKey)), "commit zero")) return;
            }
            if (action == 2 && ! require (menuItem (*grid, 0, ko ("기본값으로")), "reset via menu")) return;
            const auto after = f.peaks();
            expect (f.engine.getLiveState (music.id, live) && live.gainDb == 0 && live.levels.outputDb[1] == -9
                    && after.left > 3.9f * before.left && history.getUndoDepth() == depth,
                    "restore the main only, no undo entry");
        }
        click (*grid, cell (2, 0), juce::ModifierKeys::leftButtonModifier, 2);
        expect (f.engine.getLiveState (music.id, live) && live.levels.outputDb[1] == 0 && history.getUndoDepth() == depth,
                "restore the faded output even though it was already zero in the document");
        if (! require (fadeMusic (f, music.id, false) && fadeMusic (f, music.id, true)
                       && menuItem (*grid, 0, ko ("갱 1")) && menuItem (*grid, 2, ko ("갱 1")), "gang main and output 2")) return;
        expect (f.engine.getLiveState (music.id, live) && live.gainDb == -12 && live.levels.outputDb[1] == -9, "gang assignment is silent");
        const int grouped = history.getUndoDepth();
        click (*grid, cell (2, 0), juce::ModifierKeys::leftButtonModifier, 2);
        expect (f.engine.getLiveState (music.id, live) && live.gainDb == 0 && live.levels.outputDb[1] == 0
                && history.getUndoDepth() == grouped, "restore both gang members");

        beginTest ("Review A4 - restore all default levels after fades without changing the document");
        auto* page = tab (f.inspector(), ko ("레벨"));
        auto* reset = page != nullptr ? child<juce::TextButton> (*page, [] (auto& b) { return b.getButtonText() == ko ("기본 레벨로"); }) : nullptr;
        if (! require (reset != nullptr && fadeMusic (f, music.id, false) && fadeMusic (f, music.id, true), "both fades completed")) return;
        reset->triggerClick();
        dispatch();
        expect (f.engine.getLiveState (music.id, live) && live.gainDb == 0 && live.levels.outputDb[1] == 0
                && history.getUndoDepth() == grouped, "restore all live levels without a redundant undo entry");
    }

    void undoOneCell()
    {
        for (auto which : { cell (1, 0), cell (0, 1), cell (1, 1) })
        {
            const bool output = which == cell (1, 0), input = which == cell (0, 1);
            beginTest (juce::String ("Review A5 - undo and redo preserve output 2 after editing ") +
                       (output ? "output 1" : input ? "input 1" : "crosspoint 1-1"));
            EditorFixture f;
            const auto music = f.addSound();
            f.command (CommandIDs::go);
            auto* grid = gridOn (f.inspector(), ko ("레벨"));
            if (! require (grid != nullptr && fadeMusic (f, music.id, true) && fadeMusic (f, music.id, false),
                           "volume and output fades complete")) return;
            auto check = [&] (double edited)
            {
                AudioEngine::LiveState live;
                if (! f.engine.getLiveState (music.id, live)) return false;
                const auto& m = live.levels;
                return (output ? m.outputDb[0] : input ? m.inputDb[0] : m.crosspointDb[0][0]) == edited
                    && m.outputDb[1] == -9 && live.gainDb == -12;
            };
            click (*grid, which);
            if (! require (press (*grid, Key ('3', 0, '3')), "type 3")) return;
            auto* editor = child<juce::TextEditor> (*grid);
            if (! require (editor != nullptr && press (*editor, Key (Key::returnKey)) && check (-3), "lower only the chosen cell")) return;
            expect (f.command (CommandIDs::undo) && check (0), "undo only the chosen cell");
            expect (f.command (CommandIDs::redo) && check (-3), "redo only the chosen cell");
        }
    }

    void deleteSecondCue()
    {
        beginTest (ko ("audit1212 E5a-16: 큐 A 편집 중 B 클릭 후 Delete"));
        EditorFixture f;
        const auto a = f.addSound ("A");
        const auto b = f.addSound ("B");
        auto* grid = gridOn (f.inspector(), ko ("레벨"));
        if (! require (grid != nullptr && startMainEdit (*grid, '6'), "edit A's main cell without Return")) return;
        if (! require (f.row (1) && ! grid->isTyping(), "click B and finish editing")) return;
        auto& doc = f.document();
        const auto aGain = doc.cues.get (0).gainDb;
        const auto bGain = doc.cues.get (1).gainDb;
        const bool gridFocused = grid->hasKeyboardFocus (false);
        if (! require (f.shortcut (Key (Key::deleteKey)), "route Delete to the actual focus owner")) return;
        const auto* remaining = doc.findCueAnywhere (b.id);
        logMessage ("After click A/B main dB " + juce::String (aGain) + "/" + juce::String (bGain)
                    + ", matrix focused " + (gridFocused ? "yes" : "no") + ", after Delete B "
                    + (remaining != nullptr ? juce::String (remaining->gainDb) + " dB" : juce::String ("deleted")));
        expect (aGain == -6 && bGain == b.gainDb && remaining == nullptr && doc.cues.size() == 1
                && doc.cues.get (0).id == a.id && doc.cues.get (0).gainDb == -6, "Delete must remove B, leaving A at -6 dB");
    }

    void audition()
    {
        beginTest (ko ("audit1212 E5a-18: 새 프로젝트에서 대체 패치로 Alt+V"));
        EditorFixture f;
        const auto sound = f.addSound();
        auto& doc = f.document();
        auto* window = f.dialog (CommandIDs::workspaceSettings);
        auto* page = window != nullptr ? tab (*window, ko ("오디오")) : nullptr;
        if (! require (page != nullptr && doc.patches.size() == 1, "new project audio settings")) return;
        auto* mode = child<juce::ComboBox> (*page, [] (auto& box) { return box.getItemText (2) == ko ("대체 패치로 재생"); });
        if (! require (mode != nullptr, "audition mode")) return;
        mode->setSelectedId (mode->getItemId (2), juce::sendNotificationSync);
        auto* patches = child<juce::ComboBox> (*page, [&] (auto& box) { return box.getItemText (0) == doc.patches.front().name; });
        if (! require (patches != nullptr && patches->isEnabled() && doc.settings.audition == WorkspaceSettings::Audition::alternatePatch,
                       "alternate output enabled")) return;
        const auto displayed = patches->getSelectedId();
        window->closeButtonPressed();
        dispatch();
        if (! require (f.row (0) && f.shortcut (Key ('V', juce::ModifierKeys::altModifier, 'v')) && f.engine.isAuditioning (sound.id),
                       "Alt+V started audition preview")) return;
        const auto preview = f.peaks();
        if (! require (f.shortcut (Key ('V', 0, 'v')) && ! f.engine.isAuditioning (sound.id), "ordinary preview of the same sound")) return;
        const auto normal = f.peaks();
        if (! require (normal.left > 0 && normal.right > 0, "default patch carries the sound")) return;
        // The ordinary preview is now on air, and an audition leaves a live run alone (E2-01..03):
        // stop it before auditioning the same sound again.
        f.command (CommandIDs::hardStopAll);
        dispatch();
        f.peaks();   // the stop takes effect on the audio thread
        if (! require (! f.engine.isPlaying (sound.id), "ordinary preview stopped")) return;
        const auto stored = doc.settings.auditionPatchId;
        logMessage ("Displayed item " + juce::String (displayed) + ", stored patch " + (stored.isNull() ? "null" : stored.toString())
                    + ", Alt+V peaks " + preview.text() + ", V peaks " + normal.text());
        expect (displayed == 0 ? stored.isNull() && preview.left == 0 && preview.right == 0
                               : stored == doc.patches.front().id && preview.left > 0 && preview.right > 0,
                "a displayed default patch must be saved and audible, or the selector must show no patch");

        doc.settings.auditionPatchId = juce::Uuid();   // the previously selected patch has been deleted
        window = f.dialog (CommandIDs::workspaceSettings);
        page = window != nullptr ? tab (*window, ko ("오디오")) : nullptr;
        patches = page != nullptr ? child<juce::ComboBox> (*page, [&] (auto& box)
        {
            return box.getItemText (0) == doc.patches.front().name;
        }) : nullptr;
        if (! require (patches != nullptr && patches->getSelectedId() == 0, "no selection after patch deletion")) return;
        patches->setSelectedId (patches->getItemId (0), juce::sendNotificationSync);
        window->closeButtonPressed();
        dispatch();
        if (! require (doc.settings.auditionPatchId == doc.patches.front().id && f.row (0)
                       && f.shortcut (Key ('V', juce::ModifierKeys::altModifier, 'v')) && f.engine.isAuditioning (sound.id),
                       "select the first patch explicitly and audition")) return;
        const auto selected = f.peaks();
        expect (selected.left > 0 && selected.right > 0, "explicitly selected patch is audible");
    }

    void unchangedGain()
    {
        beginTest (ko ("audit1212 E5a-19: 메인 +6 dB에서 F2 후 Enter"));
        EditorFixture f;
        f.addSound();
        auto* page = tab (f.inspector(), ko ("기본"));
        auto* gain = page != nullptr ? child<GainSlider> (*page) : nullptr;
        if (! require (gain != nullptr, "basic gain slider")) return;
        gain->setValue (6.0, juce::sendNotificationSync);
        auto* grid = gridOn (f.inspector(), ko ("레벨"));
        if (! require (grid != nullptr && grid->getMainDb() == 6, "main starts at +6 dB")) return;
        click (*grid, cell (0, 0));
        if (! require (press (*grid, Key (Key::F2Key)), "F2 on main")) return;
        auto* editor = child<juce::TextEditor> (*grid);
        if (! require (editor != nullptr, "F2 opened the editor")) return;
        const auto text = editor->getText();
        if (! require (press (*editor, Key (Key::returnKey)) && ! grid->isTyping(), "Return without editing")) return;
        const auto after = f.document().cues.get (0).gainDb;
        logMessage ("Main +6 dB, F2 text '" + text + "', after Return " + juce::String (after) + " dB");
        expectEquals (after, 6.0, "opening and closing the editor should keep the gain");

        f.document().cues.update (0, [] (Cue& c)
        {
            c.gainDb = 6.04;
            c.levels.mainGang = c.levels.outputGang[0] = 1;
            c.levels.outputDb[0] = -3.0;
        });
        if (! require (press (*grid, Key (Key::F2Key)), "Return kept focus on the cell")) return;
        editor = child<juce::TextEditor> (*grid);
        if (! require (editor != nullptr && press (*editor, Key (Key::returnKey)), "close the rounded value")) return;
        const auto cue = f.document().cues.get (0);
        expect (cue.gainDb == 6.04 && cue.levels.outputDb[0] == -3, "preserve precision and the other gang member");

        f.command (CommandIDs::go);
        auto replaceMain = [&] (const juce::String& value, double expected)
        {
            click (*grid, cell (0, 0));
            if (! press (*grid, Key (Key::F2Key))) return false;
            auto* field = child<juce::TextEditor> (*grid);
            AudioEngine::LiveState live;
            return field != nullptr && enterText (*field, value) && f.engine.getLiveState (cue.id, live)
                && live.gainDb == expected && live.levels.outputDb[0] == expected;
        };
        expect (replaceMain ("6", -6), "unsigned entry lowers the live main and its gang");
        expect (replaceMain ("+6", 6), "explicit positive entry raises them");
        expect (replaceMain ("", LevelMatrix::silentDb), "clearing the value silences them");
    }

    // The gang menu opens inside the right-click's mouse-down and then hears every mouse event of the app. When this
    // process is not the foreground one (the tests on the user's desktop), the menu closes itself on the first such
    // event more than 10 ms after it opened (PopupMenu checkButtonState): the right-click's own mouse-up, or its
    // mouse-down once opening the window took that long. A global listener added before the click runs ahead of the
    // menu's own, inside that same mouse-down, and chooses the item there.
    struct MenuChoice final : juce::MouseListener
    {
        explicit MenuChoice (juce::String wanted) : label (std::move (wanted)) { juce::Desktop::getInstance().addGlobalMouseListener (this); }
        ~MenuChoice() override { juce::Desktop::getInstance().removeGlobalMouseListener (this); }

        void mouseDown (const juce::MouseEvent&) override
        {
            auto* menu = found ? nullptr : Component::getCurrentlyModalComponent();
            if (menu == nullptr) return;
            for (auto* item : menu->getChildren())
                if (auto* handler = item->getAccessibilityHandler(); handler != nullptr && handler->getTitle().startsWith (label))
                {
                    found = true;
                    pressed = handler->getActions().invoke (juce::AccessibilityActionType::press);
                    return;
                }
        }

        const juce::String label;
        bool found = false, pressed = false;
    };

    bool menuItem (Grid& grid, int output, const juce::String& label, int row = 0)
    {
        MenuChoice choice (label);
        click (grid, cell (output, row), juce::ModifierKeys::rightButtonModifier);
        dispatch();
        if (! choice.found)
        {
            std::fprintf (stderr, "MENU ITEM MISSING: '%s' after a right-click on output %d row %d\n", label.toRawUTF8(), output, row);
            std::fflush (stderr);
        }
        return choice.pressed;
    }

    void muteGang()
    {
        beginTest (ko ("audit1212 E5a-20: 같은 갱의 출력 우클릭 무음"));
        EditorFixture f;
        f.addSound();
        auto* grid = gridOn (f.inspector(), ko ("레벨"));
        if (! require (grid != nullptr && menuItem (*grid, 1, ko ("갱 1")) && menuItem (*grid, 2, ko ("갱 1")),
                       "assign both outputs to gang 1 via the context menus")) return;
        const auto& gang = f.document().cues.get (0).levels.outputGang;
        if (! require (gang.size() >= 2 && gang[0] == 1 && gang[1] == 1,
                       "both assignments saved")) return;
        f.command (CommandIDs::go);
        const auto before = f.peaks();
        if (! require (before.left > 0 && before.right > 0 && menuItem (*grid, 1, ko ("무음")),
                       "choose Mute on output 1 while both are audible")) return;
        const auto after = f.peaks();
        const auto& levels = f.document().cues.get (0).levels;
        logMessage ("Gang 1 output dB " + juce::String (levels.outputDb[0]) + "/" + juce::String (levels.outputDb[1])
                    + ", peaks " + before.text() + " -> " + after.text());
        expect (LevelMatrix::isSilent (levels.outputDb[0]) && LevelMatrix::isSilent (levels.outputDb[1])
                && after.left == 0 && after.right == 0, "both ganged outputs should be silent");
    }

    void resetRouting()
    {
        beginTest (ko ("audit1212 E5a-21: 단일 출력 패치의 1→2 더블클릭"));
        EditorFixture f;
        f.addSound();
        auto* grid = checkOutputCount (f, 1);
        if (grid == nullptr) return;
        const auto before = f.document().patches.front().routing (0, 1);
        if (! require (grid->getMatrix().numOutputs() >= 2 && LevelMatrix::isSilent (before), "device 2 starts disconnected")) return;
        click (*grid, cell (2, 1), juce::ModifierKeys::leftButtonModifier, 2);
        dispatch();
        const auto after = f.document().patches.front().routing (0, 1);
        grid->findParentComponentOfClass<juce::DialogWindow>()->closeButtonPressed();
        dispatch();
        f.command (CommandIDs::go);
        const auto out = f.peaks();
        if (! require (out.left > 0, "cue output 1 reaches device 1")) return;
        logMessage ("Patch 1->2 dB " + juce::String (before) + " -> " + juce::String (after) + ", device peaks " + out.text());
        expect (after == AudioPatch::defaultRoutingDb (0, 1) && out.right == 0, "device 2 must remain silent");

        grid = checkOutputCount (f, 1);
        if (grid == nullptr) return;
        {
            // JUCE takes keyboard modifiers from the current state, mouse buttons from the peer.
            const juce::ScopedValueSetter<juce::ModifierKeys> alt (juce::ModifierKeys::currentModifiers, juce::ModifierKeys::altModifier);
            click (*grid, cell (2, 1), juce::ModifierKeys::leftButtonModifier, 2);
        }
        dispatch();
        if (! require (f.document().patches.front().routing (0, 1) == 0, "Alt-double-click connects device 2")) return;
        if (! require (menuItem (*grid, 1, ko ("갱 1"), 1) && menuItem (*grid, 2, ko ("갱 1"), 1)
                       && menuItem (*grid, 1, ko ("기본값으로"), 1), "reset the patch gang from the diagonal")) return;
        const auto& patch = f.document().patches.front();
        expect (patch.routing (0, 0) == 0 && LevelMatrix::isSilent (patch.routing (0, 1)),
                "each ganged crosspoint gets its own patch default");
    }
};

static Audit1212E5aTests audit1212E5aTests;
}
}
