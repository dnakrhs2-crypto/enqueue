#include "../livemix/src/ui/MainComponent.h"
#include "../livemix/src/ui/LiveMixLookAndFeel.h"
#include "../livemix/src/ui/studio/StudioTrackHeaders.h"
#include "../livemix/src/ui/studio/StudioWindow.h"
#include "../livemix/src/ui/studio/StudioStyle.h"
#include "../livemix/src/ui/studio/StudioText.h"
#include "studio/StudioAudio.h"
#include "livemix017/r5/RecorderChecks.h"
#include <windows.h>

namespace gocue::tests
{
namespace
{
using namespace livemix;
using namespace livemix::studio;
using Point = juce::Point<float>;
constexpr int rate = 48000;
constexpr int ctrl = juce::ModifierKeys::ctrlModifier, shift = juce::ModifierKeys::shiftModifier;

Clip makeTake (const juce::File& folder, const juce::String& stem, int channels)
{
    Clip c;
    c.name = stem;
    c.file = folder.getChildFile (stem + ".wav");
    c.fileChannels = channels;
    c.fileLength = c.length = 20 * rate;
    audio::WaveWriter writer;
    std::vector<float> left (20 * rate, 0.25f), right (20 * rate, -0.5f);
    if (! writer.open (c.file, rate, channels) || ! writer.write (left.data(), right.data(), 20 * rate) || ! writer.close())
        throw std::runtime_error ("could not write studio fixture WAV");
    return c;
}

juce::MouseEvent mouse (juce::Component& target, Point position, Point down, int modifiers, bool dragged)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), position, juce::ModifierKeys (modifiers),
             1.0f, 0, 0, 0, 0, &target, &target, now, down, now, 1, dragged };
}

void gesture (juce::Component& target, Point down, std::initializer_list<Point> path = {}, int modifiers = 0)
{
    const auto pressed = modifiers | juce::ModifierKeys::leftButtonModifier;
    target.mouseDown (mouse (target, down, down, pressed, false));
    auto last = down;
    for (auto point : path)
    {
        target.mouseDrag (mouse (target, point, down, pressed, true));
        last = point;
    }
    target.mouseUp (mouse (target, last, down, modifiers, path.size() != 0));
}

juce::Component* findDeep (juce::Component& root, const juce::String& id)
{
    if (root.getComponentID() == id)
        return &root;
    for (auto* child : root.getChildren())
        if (auto* found = findDeep (*child, id))
            return found;
    return nullptr;
}

bool cancelFolderChooser()
{
    const auto title = tr ("레코딩 저장 경로");
    bool sent = false;
    return recording::checks::waitFor ([&]
    {
        MSG msg {};
        while (PeekMessageW (&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage (&msg);
            DispatchMessageW (&msg);
        }
        if (! sent)
            if (const auto dialog = FindWindowW (L"#32770", title.toWideCharPointer()))
            {
                DWORD pid = 0;
                GetWindowThreadProcessId (dialog, &pid);
                if (pid == GetCurrentProcessId()) sent = PostMessageW (dialog, WM_CLOSE, 0, 0) != FALSE;
            }
        return sent && juce::Component::getCurrentlyModalComponent() == nullptr;
    });
}

class StudioTimelineTests final : public juce::UnitTest
{
public:
    StudioTimelineTests() : UnitTest ("LiveMix Studio Timeline mouse and shortcuts", "LiveMix") {}
    void runTest() override
    {
        recording::checks::Temp temp;
        LiveMixSettings settings (temp.path);
        settings.setRecordingOptions ({ recording::Format::wav, 320, temp.path.getFullPathName().toStdString() });
        MixEngine engine ("Local\\LiveMix.Studio." + juce::Uuid().toString());
        MixDocument doc (engine);
        engine.prepare (rate, 64);
        doc.applyToEngine();
        doc.addChannel(); doc.addChannel();
        LiveMixLookAndFeel theme;
        livemix::MainComponent main (doc, settings);
        main.setLookAndFeel (&theme);
        auto& window = main.getStudioWindow();
        auto& c = window.getController();
        beginTest ("the main recording menu prompts for the folder every time, the window open or not; cancelling leaves edits and disk alone");
        auto* recordingMenu = dynamic_cast<StudioMenuItem*> (main.findChildWithID ("menu-recording"));
        expect (recordingMenu && ! window.isVisible() && ! c.hasFile());
        if (! recordingMenu) return;
        recordingMenu->onClick();
        expect (! window.isVisible() && cancelFolderChooser() && ! window.isVisible() && ! c.hasFile());
        const auto initial = temp.path.getChildFile ("Initial");
        expect (initial.createDirectory().wasOk() && c.useFolder (initial).wasOk());
        window.open (&main);
        recordingMenu->onClick();   // open too: the folder first (another session); cancelled, the open one stays
        expect (cancelFolderChooser() && window.isVisible() && c.getFile().getParentDirectory() == initial);
        auto& content = *window.getContentComponent();
        const auto onDisk = c.getFile().loadFileAsString();
        c.setMute (c.getSession().tracks.front().channelId, true);
        expect (content.keyPressed (juce::KeyPress ('N', ctrl, 0)) && cancelFolderChooser());
        expect (c.isDirty() && c.getWorkingFolder() == initial && c.getFile().loadFileAsString() == onDisk);
        expect (c.open (c.getFile()).wasOk());
        auto* timeline = dynamic_cast<StudioTimeline*> (content.findChildWithID ("studio-timeline"));
        auto* headers = dynamic_cast<StudioTrackHeaders*> (content.findChildWithID ("studio-headers"));

        beginTest ("click and Ctrl+E split only the pointed region; Delete, cut, copy and paste keep later clips in place");
        expect (timeline && headers && window.isVisible());
        if (! timeline || ! headers) return;
        const auto folder = temp.path.getChildFile ("Audio Files");
        expect (folder.createDirectory().wasOk());
        const auto mono = makeTake (folder, "Voice", 1), stereo = makeTake (folder, "Room", 2);
        auto session = c.getSession();
        session.rateEstablished = true;
        session.tracks[0].clips = { mono };
        session.tracks[0].clips[0].fadeIn = 4 * rate;
        session.tracks[0].clips[0].fadeOut = 3 * rate;
        auto later = mono; later.id = juce::Uuid(); later.position = 28 * rate; later.length = 3 * rate;
        session.tracks[0].clips.push_back (later);
        auto middle = mono; middle.id = juce::Uuid();
        session.tracks[1].clips = { middle };
        session.tracks[2].clips = { stereo };
        const auto file = temp.path.getChildFile ("Edit.lmrec");
        const auto reset = [&] { expect (SessionFile::save (session, file).wasOk() && c.open (file).wasOk()); };
        reset();
        const auto point = [&] (double seconds, int row, int y)
        {
            return Point (static_cast<float> ((seconds - timeline->getStart()) * timeline->getPixelsPerSecond()),
                          static_cast<float> (look::rulerHeight + row * Track::defaultHeight - timeline->getScrollY() + y));
        };
        const auto key = [&] (int code, int mods = ctrl) { expect (content.keyPressed (juce::KeyPress (code, mods, 0))); };
        const auto click = [&] (int seconds, int row = 0) { gesture (*timeline, point (seconds, row, 32)); };
        const auto range = [&] (int from, int to, int row = 0)
        {
            gesture (*timeline, point (from, row, 32), { point (to, row, 32) });
        };
        const auto& tracks = c.getSession().tracks;
        const auto spans = [&] (int row, std::initializer_list<std::pair<int, int>> positions)
        {
            const auto& clips = tracks[static_cast<size_t> (row)].clips;
            return std::equal (clips.begin(), clips.end(), positions.begin(), positions.end(), [] (const Clip& clip, auto span)
            {
                return clip.position == span.first * rate && clip.end() == span.second * rate;
            });
        };
        click (8); key ('e');
        expect (spans (0, { { 0, 8 }, { 8, 20 }, { 28, 31 } }) && tracks[0].clips.back().id == later.id);
        expect (spans (1, { { 0, 20 } }) && tracks[1].clips.front().id == middle.id
                && spans (2, { { 0, 20 } }) && tracks[2].clips.front().id == stereo.id);
        key ('z'); expect (! c.canUndo());
        key ('z', ctrl | shift); expect (tracks[0].clips.size() == 3);
        key ('z'); key ('y'); expect (tracks[0].clips.size() == 3); key ('z');
        range (5, 8); key (juce::KeyPress::deleteKey, 0);
        expect (spans (0, { { 0, 5 }, { 8, 20 }, { 28, 31 } }));
        key ('z'); range (5, 8); key ('x');
        expect (spans (0, { { 0, 5 }, { 8, 20 }, { 28, 31 } }));
        click (12); key ('v');
        expect (spans (0, { { 0, 5 }, { 8, 12 }, { 12, 15 }, { 15, 20 }, { 28, 31 } })
                && tracks[0].clips[2].sourceStart == 5 * rate && tracks[0].clips[3].sourceStart == 15 * rate);
        range (3, 6, 2); key ('c'); click (22); key ('v');
        expect (tracks[0].clips.size() == 6 && tracks[0].clips[4].file == stereo.file && tracks[0].clips[4].position == 22 * rate);
        const auto expected = temp.path.getChildFile ("Expected.lmrec");
        expect (SessionFile::save (c.getSession(), expected).wasOk());
        key ('s');
        expect (! c.isDirty() && file.hasIdenticalContentTo (expected));
        expect (c.open (file).wasOk() && spans (0, { { 0, 5 }, { 8, 12 }, { 12, 15 }, { 15, 20 }, { 22, 25 }, { 28, 31 } })
                && tracks[0].clips[4].file == stereo.file);

        beginTest ("Ctrl-click track names, cut and paste to non-adjacent tracks without touching the middle track");
        reset();
        range (4, 9);
        gesture (*headers, { 60, static_cast<float> (look::rulerHeight + 2 * Track::defaultHeight + 12) }, {}, ctrl);
        expect (c.getSelection().tracks == std::vector<juce::Uuid> { tracks[0].channelId, tracks[2].channelId });
        key ('x');
        expect (spans (0, { { 0, 4 }, { 9, 20 }, { 28, 31 } }) && spans (2, { { 0, 4 }, { 9, 20 } }));
        key ('v');
        expect (spans (0, { { 0, 4 }, { 4, 9 }, { 9, 20 }, { 28, 31 } }) && tracks[0].clips[1].file == mono.file);
        expect (spans (1, { { 0, 20 } }) && tracks[1].clips.front().id == middle.id);
        expect (spans (2, { { 0, 4 }, { 4, 9 }, { 9, 20 } }) && tracks[2].clips[1].file == stereo.file);

        beginTest ("grab, trim and fade drags undo in one step; repeats and returning to mouse-down preserve the original");
        reset();
        const auto first = [&]() -> const Clip& { return tracks.front().clips.front(); };
        const auto leftFade = point (0, 0, 8).translated (3, 0), rightFade = point (20, 0, 8).translated (-3, 0);
        const auto leftEdge = point (0, 0, 35).translated (3, 0), rightEdge = point (20, 0, 35).translated (-3, 0);
        const auto grab = point (8, 0, 68);
        for (const auto down : { leftFade, rightFade, leftEdge, rightEdge, grab })
        {
            gesture (*timeline, down, { down, down.translated (0, 2) });
            expect (! c.canUndo() && ! c.isDirty());
            gesture (*timeline, down, { down.translated (20, 0), down });
            expect (! c.canUndo() && ! c.isDirty());
        }
        const auto drag = [&] (Point down, Point to)
        {
            gesture (*timeline, down, { (down + to) * 0.5f, to });
            expect (c.canUndo() && c.isDirty() && tracks[0].clips.back().id == later.id && tracks[0].clips.back().position == 28 * rate);
        };
        const auto undo = [&] { key ('z'); expect (! c.canUndo() && ! c.isDirty()); };
        drag (grab, point (11, 0, 68)); expect (first().position == 3 * rate); undo();
        drag (leftEdge, point (2, 0, 35).translated (3, 0)); expect (first().sourceStart == 2 * rate); undo();
        drag (rightEdge, point (17, 0, 35).translated (-3, 0)); expect (first().end() == 17 * rate); undo();
        drag (leftFade, point (6, 0, 8)); expect (first().fadeIn == 6 * rate && first().fadeOut == 3 * rate); undo();
        drag (rightFade, point (15, 0, 8)); expect (first().fadeIn == 4 * rate && first().fadeOut == 5 * rate); undo();

        beginTest ("Ctrl+S and reopening preserve the source, position, edges and fades of a dragged split region");
        click (8); key ('e');
        gesture (*timeline, point (14, 0, 68), { point (17, 0, 68) });
        gesture (*timeline, point (11, 0, 35).translated (3, 0), { point (12, 0, 35).translated (3, 0) });
        gesture (*timeline, point (23, 0, 35).translated (-3, 0), { point (22, 0, 35).translated (-3, 0) });
        gesture (*timeline, point (12, 0, 8).translated (3, 0), { point (14, 0, 8) });
        gesture (*timeline, point (22, 0, 8).translated (-3, 0), { point (18, 0, 8) });
        key ('s');
        window.discardChanges();
        expect (! window.isVisible() && ! c.hasFile());
        expect (c.open (file).wasOk() && spans (0, { { 0, 8 }, { 12, 22 }, { 28, 31 } }));
        window.open (&main);
        if (tracks.front().clips.size() == 3)
        {
            const auto& region = tracks.front().clips[1];
            expect (region.file == mono.file && region.sourceStart == 9 * rate
                    && region.fadeIn == 2 * rate && region.fadeOut == 4 * rate);
        }

        beginTest ("mixed lane heights share ruler, hit, selection, header and scroll boundaries");
        reset();
        c.setTrackHeight (tracks[0].channelId, 56);
        c.setTrackHeight (tracks[1].channelId, 367);
        c.setTrackHeight (tracks[2].channelId, 189);
        timeline->setSize (timeline->getWidth(), 230);
        timeline->setScrollY (42);
        const int secondTop = look::rulerHeight + 56 - 42, thirdTop = secondTop + 367;
        expectEquals (timeline->contentHeight(), 56 + 367 + 189);
        expectEquals (timeline->laneTop (1), secondTop);
        expectEquals (timeline->laneTop (2), thirdTop);
        expectEquals (timeline->rowAt (look::rulerHeight - 1), -1);
        expectEquals (timeline->rowAt (secondTop - 1), 0);
        expectEquals (timeline->rowAt (secondTop), 1);
        expectEquals (timeline->rowAt (thirdTop + 188), 2);
        expectEquals (timeline->rowAt (thirdTop + 189), -1);
        gesture (*headers, { 60, static_cast<float> (secondTop + 12) });
        expect (c.getSelection().tracks == std::vector<juce::Uuid> { tracks[1].channelId });
        const auto upper = Point (65, static_cast<float> (secondTop + 2 + (367 - 6) / 2 - 1));
        gesture (*timeline, upper, { upper.translated (20, 0) });
        expect (c.getSelection().isRange() && ! c.canUndo());
        const auto lower = upper.translated (0, 1);
        gesture (*timeline, lower, { lower.translated (20, 0) });
        expect (c.canUndo() && tracks[1].clips.front().position == 2 * rate);
        content.resized();
        timeline->setScrollY (0);

        beginTest ("a lane's bottom edge drags its height in the lanes and the headers, lit in both");
        reset();
        content.resized();
        timeline->setScrollY (0);
        const auto edgeOf = [&] (int row) { return static_cast<float> (timeline->laneTop (row + 1) - 1); };
        const int bottom0 = look::rulerHeight + Track::defaultHeight;
        expectEquals (timeline->heightRowAt (bottom0 - 5), -1);   // the region's last row
        expectEquals (timeline->heightRowAt (bottom0 - 4), 0);
        expectEquals (timeline->heightRowAt (bottom0 + 1), 0);
        expectEquals (timeline->heightRowAt (bottom0 + 2), -1);   // the next region's first row
        expectEquals (timeline->heightRowAt (bottom0 + Track::defaultHeight), 1);
        const auto at = [] (juce::Component& target, float x, float y) { return mouse (target, { x, y }, { x, y }, 0, false); };
        timeline->mouseMove (at (*timeline, 700, edgeOf (0)));
        expectEquals (timeline->getHeightHandle(), 0);
        timeline->mouseMove (at (*timeline, 700, edgeOf (0) - 20));
        expectEquals (timeline->getHeightHandle(), -1);
        headers->mouseMove (at (*headers, 100, edgeOf (1)));
        expectEquals (timeline->getHeightHandle(), 1);
        headers->mouseExit (at (*headers, 100, edgeOf (1)));
        expectEquals (timeline->getHeightHandle(), -1);

        gesture (*timeline, { 700, edgeOf (0) }, { { 700, edgeOf (0) + 20 }, { 700, edgeOf (0) + 40 } });
        expectEquals (tracks[0].height, Track::defaultHeight + 40);
        expect (! c.canUndo() && c.isDirty() && tracks[0].clips.size() == 2);   // not an edit; saved with the session
        expectEquals (timeline->laneTop (1), look::rulerHeight + Track::defaultHeight + 40);
        gesture (*headers, { 100, edgeOf (1) }, { { 100, edgeOf (1) - 300 } });
        expectEquals (tracks[1].height, Track::minHeight);
        gesture (*headers, { 100, edgeOf (1) }, { { 100, edgeOf (1) + 2000 } });
        expectEquals (tracks[1].height, Track::maxHeight);
        expectEquals (timeline->laneTop (2) - timeline->laneTop (1), Track::maxHeight);
        key ('s');
        expect (! c.isDirty() && c.open (file).wasOk());
        expect (tracks[0].height == Track::defaultHeight + 40 && tracks[1].height == Track::maxHeight);

        beginTest ("G / H zoom along the time; the bottom bar's buttons and Ctrl+Alt+[ / ] size the waveforms 1..32 times");
        reset();
        const auto pps = timeline->getPixelsPerSecond();
        key ('H', 0);
        expectWithinAbsoluteError (timeline->getPixelsPerSecond(), pps * 2.0, 1.0e-9);
        key ('G', 0);
        key ('G', 0);
        expectWithinAbsoluteError (timeline->getPixelsPerSecond(), pps * 0.5, 1.0e-9);
        key ('H', 0);
        auto* smaller = dynamic_cast<juce::Button*> (findDeep (content, "studio-wave-smaller"));
        auto* bigger = dynamic_cast<juce::Button*> (findDeep (content, "studio-wave-bigger"));
        expect (smaller && bigger && timeline->getWaveScale() == 1);
        if (smaller && bigger)
        {
            expect (! smaller->isEnabled() && bigger->isEnabled());
            expect (smaller->getTitle() == tr ("파형 작게") && bigger->getTitle() == tr ("파형 크게"));
            bigger->onClick();
            expectEquals (timeline->getWaveScale(), 2);
            expect (smaller->isEnabled());
            key (']', ctrl | juce::ModifierKeys::altModifier);
            expectEquals (timeline->getWaveScale(), 4);
            key ('[', ctrl | juce::ModifierKeys::altModifier);
            expectEquals (timeline->getWaveScale(), 2);
            for (int i = 0; i < 6; ++i)
                bigger->onClick();
            expect (timeline->getWaveScale() == StudioTimeline::maxWaveScale && ! bigger->isEnabled());
            for (int i = 0; i < 6; ++i)
                key ('[', ctrl | juce::ModifierKeys::altModifier);
            expect (timeline->getWaveScale() == 1 && ! smaller->isEnabled() && bigger->isEnabled());
            expect (! c.isDirty() && ! c.canUndo());   // the view only
        }

        beginTest ("the button under play sets where the playhead goes when playback stops, lit by default");
        auto* back = dynamic_cast<juce::Button*> (findDeep (content, "studio-return-to-start"));
        expect (back && back->getToggleState() && c.getReturnToStart());
        if (back)
        {
            expect (back->getTitle() == tr ("멈추면 처음 시점으로") && back->getTooltip() == back->getTitle());
            expect (back->getBounds().getY() > findDeep (content, "studio-play")->getBounds().getBottom());
            back->setToggleState (false, juce::sendNotification);   // as its click: the state, then onClick
            expect (! c.getReturnToStart() && ! settings.getStudioReturnToStart() && ! back->getToggleState());
            back->setToggleState (true, juce::sendNotification);
            expect (c.getReturnToStart() && settings.getStudioReturnToStart());
            c.setReturnToStart (false);
            expect (! back->getToggleState());
            c.setReturnToStart (true);
            expect (back->getToggleState());
        }

        beginTest ("closed windows ignore the retired global id; the local recording key only starts a take");
        reset();
        const auto removed = tracks.front().channelId;
        const auto disk = file.loadFileAsString();
        window.closeButtonPressed();
        doc.removeChannel (removed);
        const auto added = doc.addChannel();
        expect (! window.isVisible() && ! c.isDirty() && c.getSession().findTrack (added) == nullptr);
        bool secured = false;
        window.secureSession ([&] (bool ok) { secured = ok; });
        expect (secured && file.loadFileAsString() == disk);
        window.open (&main);
        const auto* retained = c.getSession().findTrack (removed);
        expect (retained && ! retained->hasChannel && retained->clips.size() == 2 && c.getSession().findTrack (added));
        const auto live = doc.addChannel();
        expect (c.getSession().findTrack (live) != nullptr);
        window.closeButtonPressed();
        const auto hot = doc.addChannel();
        expect (! c.isDirty() && c.getSession().findTrack (hot) == nullptr);
        main.hotkeyPressed (37);
        expect (! window.isVisible() && ! c.isRecording());
        window.open (&main);
        expect (content.findChildWithID ("studio-menu-import") != nullptr);
        expect (! content.keyPressed (juce::KeyPress ('r', ctrl, 0)) && ! c.isRecording());
        juce::TextEditor editor;
        content.addAndMakeVisible (editor);
        editor.grabKeyboardFocus();
        const auto rKey = juce::KeyPress ('R', 0, 'r');
        expect (! content.keyPressed (rKey) && editor.keyPressed (rKey) && editor.getText() == "r" && ! c.isRecording());
        content.grabKeyboardFocus();
        settings.setStudioRecordHotkey ({});
        expect (! content.keyPressed (rKey) && ! c.isRecording());
        settings.setStudioRecordHotkey ("ctrl + alt + F9");
        expect (! content.keyPressed (juce::KeyPress (juce::KeyPress::F9Key)) && ! c.isRecording());
        key (juce::KeyPress::F9Key, ctrl | juce::ModifierKeys::altModifier);
        expect (c.isRecording());
        c.stop();
        settings.setStudioRecordHotkey ("R");
        key ('r', 0);
        key ('r', 0);
        expect (window.isVisible() && c.isRecording() && c.getSession().findTrack (hot));
        if (auto* menu = dynamic_cast<StudioMenuItem*> (main.findChildWithID ("menu-recording")))
            menu->onClick();   // a take running: the window only comes up, nothing asked over the take
        expect (window.isVisible() && c.isRecording() && juce::Component::getCurrentlyModalComponent() == nullptr);
        juce::AudioBuffer<float> out (2, 64);
        engine.renderBlock (nullptr, 0, out.getArrayOfWritePointers(), 2, 64);
        window.closeButtonPressed();
        const auto* punched = c.getSession().findTrack (hot);
        expect (! c.isRecording() && ! window.isVisible() && punched && punched->clips.size() == 1 && punched->clips.front().length == 64);
    }
};
static StudioTimelineTests studioTimelineTests;

// The status line's and the export window's long text (StudioText.h): a path in any language gets the second line,
// and a long last name keeps its end - where two takes or folders usually differ.
class StudioTextTests final : public juce::UnitTest
{
public:
    StudioTextTests() : UnitTest ("LiveMix Studio long text", "LiveMix") {}
    void runTest() override
    {
        namespace text = livemix::studio::text;
        const auto font = look::words (11.0f, false);
        const auto widthOf = [&] (const juce::String& s) { return juce::GlyphArrangement::getStringWidthInt (font, s); };
        const auto dots = ko ("…");
        constexpr int rounding = 2;   // the parts are measured apart, the result as one string

        beginTest ("a path right after a Japanese full stop takes the second line and keeps its file name's end");
        const auto reason = ko ("レコーディングセッションを保存できません。");
        const auto deep = ko ("C:\\Users\\claude\\Documents\\LiveMix 녹음\\디자인 확인\\디자인 확인용 아주 긴 이름의 레코딩 세션.lmrec");
        expectEquals (text::pathStart (reason + deep), reason.length());
        expectEquals (text::pathStart ("ABC:\\x"), -1);
        const auto shown = text::twoLines (font, reason + deep, widthOf (reason) + 40);
        expectEquals (shown.upToFirstOccurrenceOf ("\n", false, false), reason);
        const auto pathLine = shown.fromFirstOccurrenceOf ("\n", false, false);
        expect (pathLine.startsWith ("C:\\") && pathLine.contains (dots) && pathLine.endsWith (ko (" 세션.lmrec")), pathLine);

        beginTest ("a long name right under a drive keeps the drive, its start and its last word");
        const auto root = text::folderText (font, ko ("D:\\방송 녹음 아주 긴 이름의 레코딩 세션.lmrec"), 170);
        expect (root.startsWith ("D:\\") && root.contains (dots) && root.endsWith (ko (" 세션.lmrec"))
                && widthOf (root) <= 170 + rounding, root);
        const auto first = text::folderText (font, ko ("D:\\방송 녹음 내보내기 아주 긴 이름 첫째"), 150);
        const auto second = text::folderText (font, ko ("D:\\방송 녹음 내보내기 아주 긴 이름 둘째"), 150);
        expect (first.contains (dots) && first.endsWith (ko (" 첫째")) && second.endsWith (ko (" 둘째")), first + " / " + second);

        beginTest ("a deeper path keeps the drive, the last folders that fit and the file name's end");
        const auto shortened = text::folderText (font, deep, 260);
        expect (shortened.startsWith ("C:\\") && shortened.contains (dots) && shortened.endsWith (ko (" 세션.lmrec"))
                && widthOf (shortened) <= 260 + rounding, shortened);
        expectEquals (text::folderText (font, ko ("C:\\짧은\\a.lmrec"), 400), ko ("C:\\짧은\\a.lmrec"));
    }
};
static StudioTextTests studioTextTests;
}
}
