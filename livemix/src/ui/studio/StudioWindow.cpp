#include "StudioWindow.h"

#include "MixDocument.h"
#include "MixEngine.h"
#include "StudioExportWindow.h"
#include "StudioMenuItem.h"
#include "LiveMixSettings.h"
#include "GlobalHotkeys.h"
#include "studio/StudioImport.h"
#include "StudioToolbar.h"
#include "StudioTrackHeaders.h"

#include <algorithm>
#include <utility>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <imm.h>
#endif

namespace gocue::livemix::studio
{
namespace
{
constexpr int firstWidth = 1200, firstHeight = 800, minWidth = 820, minHeight = 420;
constexpr double trackSizeStep = 1.5;   // 트랙 크기 + / −: each click, every region this much taller / shorter

/** The window takes keys, not text: with Korean input on 한, Windows' input method took G / H / R into a syllable
    before the window saw the key, and they did nothing (gom 2026-12-10 "한영 상태에서도 확대 축소"). JUCE turns the
    input method off only after a text box had the focus; this window has none, so it is turned off here. */
void keysNotText (juce::Component& window)
{
   #if JUCE_WINDOWS
    if (auto* peer = window.getPeer())
        if (peer->findCurrentTextInputTarget() == nullptr)
            ImmAssociateContext (static_cast<HWND> (peer->getNativeHandle()), nullptr);
   #else
    juce::ignoreUnused (window);
   #endif
}

/** An output pair the way the main window's pickers write it: '3-4', and the device's name for its first channel. */
juce::String pairText (int first, const juce::StringArray& names = {})
{
    auto text = juce::String (first + 1) + "-" + juce::String (first + 2);
    if (first >= 0 && first < names.size() && names[first].isNotEmpty())
        text += "  " + names[first];
    return text;
}
}

//==============================================================================
class StudioWindow::Content : public juce::Component, public juce::MenuBarModel, private juce::Timer
{
public:
    Content (StudioWindow& w, StudioController& c, StudioEngine& e, LiveMixSettings& prefs)
        : owner (w), controller (c), engine (e), settings (prefs), menuBar (this), timeline (c, e), headers (c, timeline), vscroll (timeline),
          bottom (timeline)
    {
        for (auto* child : { static_cast<juce::Component*> (&menuBar), static_cast<juce::Component*> (&toolbar),
                             static_cast<juce::Component*> (&headers), static_cast<juce::Component*> (&timeline),
                             static_cast<juce::Component*> (&vscroll), static_cast<juce::Component*> (&bottom) })
            addAndMakeVisible (child);

        addAndMakeVisible (importMenu);
        importMenu.onClick = [this] { importAudio(); };
        controller.onImportProgress = [this] (int percent, const juce::String& warnings)
        {
            if (percent < 0) toolbar.showMessage (warnings, warnings.isNotEmpty());
            else toolbar.showMessage (trf ("오디오 불러오는 중 {0}%", juce::String (percent)), false, true);
        };
        toolbar.onStop = [this] { controller.stop(); };
        toolbar.onPlay = [this]
        {
            if (! controller.isPlaying())
                togglePlay();
        };
        toolbar.onRecord = [this] { record(); };
        toolbar.onExport = [this] { owner.exportWindow->open (&owner); };
        toolbar.onCollabSource = [this] (StudioEngine::CollabSource source)
        {
            controller.setCollabSource (source);
            toolbar.setCollabSource (controller.getCollabSource());
        };
        toolbar.onReturnToStart = [this] (bool on)
        {
            controller.setReturnToStart (on);
            toolbar.setReturnToStart (controller.getReturnToStart());
        };
        toolbar.onTrackSize = [this] (bool bigger) { sizeTracks (bigger); };
        toolbar.onPlaybackMonitor = [this] (juce::Component& button) { showPlaybackMonitorMenu (button); };
        timeline.onViewChanged = [this]
        {
            headers.repaint();
            vscroll.repaint();
            bottom.repaint();
        };
        engine.getPeaks().onChange = [this] { peaksChanged = true; };

        setOpaque (true);
        setWantsKeyboardFocus (true);   // the edit keys and Space; no child takes the keyboard
        refresh();
    }

    ~Content() override
    {
        stopTimer();
        controller.onImportProgress = {};
        engine.getPeaks().onChange = {};
        menuBar.setModel (nullptr);
    }

    void opened()
    {
        refresh();
        timeline.revealPlayhead();
        startTimerHz (30);
        grabKeyboardFocus();
    }

    void closed()
    {
        stopTimer();
        spaceHeld = false;
    }

    /** Anything shown changed (the controller's onChanged). */
    void refresh()
    {
        toolbar.setTransport (controller.isPlaying(), controller.isRecording());
        toolbar.setCollabSource (controller.getCollabSource());
        toolbar.setReturnToStart (controller.getReturnToStart());
        showPlaybackMonitor();
        timeline.contentChanged();   // the view stays inside the session; the headers and the bars follow
        headers.repaint();
        updateTitle();
        owner.exportWindow->refresh();
    }

    void showWarning (const juce::String& text)
    {
        toolbar.showMessage (text, true);
    }

    /** The main window's rule: a session with a file is saved; one never saved asks 저장 / 저장 안 함 / 취소. Going on
        without saving drops the changes - a new session; the recorded files stay in their folder. */
    void withSessionSecured (std::function<void()> action, std::function<void()> cancelled = {})
    {
        if (! controller.isDirty())
        {
            action();
            return;
        }

        juce::Component::SafePointer<Content> safe (this);
        const auto dropChanges = [safe]
        {
            if (safe == nullptr)
                return false;
            safe->owner.discardChanges();
            return true;
        };
        // A backup goes into its session file only on 저장: closing must not put an older state over the session.
        const bool fromBackup = controller.isFromBackup();
        if (controller.hasFile() && ! fromBackup)
        {
            const auto result = controller.save();
            refresh();
            if (result.wasOk())
            {
                action();
                return;
            }

            auto* alert = new juce::AlertWindow (tr ("저장 실패"),
                                                 trf ("레코딩 세션을 저장하지 못했습니다:\n{0}\n\n저장하지 않은 변경을 버리고 계속할까요?", result.getErrorMessage()),
                                                 juce::MessageBoxIconType::WarningIcon, this);
            alert->addButton (tr ("버리고 계속"), 1);
            alert->addButton (tr ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
            alert->enterModalState (true, juce::ModalCallbackFunction::create ([action, cancelled, dropChanges] (int r)
            {
                if (r == 1 && dropChanges())
                    action();
                else if (cancelled)
                    cancelled();
            }), true);
            return;
        }

        // '레코딩 세션' in the title and text: quitting with both unsaved asks twice, and the two must not look alike.
        // One sentence a line: the box balances its lines by width and broke a word in two ('않았습 / 니다').
        const auto question = fromBackup
            ? trf ("레코딩 세션 \"{0}\"에 저장하지 않은 변경이 있습니다.\n저장하시겠습니까?", controller.getDisplayName())
            : tr ("이 레코딩 세션은 아직 파일로 저장되지 않았습니다.\n저장할까요?");
        auto* alert = new juce::AlertWindow (tr ("저장하지 않은 레코딩 세션"), question, juce::MessageBoxIconType::QuestionIcon, this);
        alert->addButton (tr ("저장"), 1, juce::KeyPress (juce::KeyPress::returnKey));
        alert->addButton (tr ("저장 안 함"), 2);
        alert->addButton (tr ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
        alert->enterModalState (true, juce::ModalCallbackFunction::create ([safe, action, cancelled, dropChanges] (int r)
        {
            if (safe == nullptr || r == 0)
            {
                if (cancelled)
                    cancelled();
                return;
            }
            if (r == 2)
            {
                if (dropChanges())
                    action();
                return;
            }
            const auto then = [safe, action, cancelled] (bool saved)
            {
                if (safe != nullptr && saved)
                    action();
                else if (cancelled)
                    cancelled();
            };
            if (safe->controller.isFromBackup()) safe->save (then);   // into its session file, as Ctrl+S
            else safe->saveAs (then);
        }), true);
    }

    //==============================================================================
    void paint (juce::Graphics& g) override
    {
        g.fillAll (look::laneFace);
    }

    /** The toolbar's narrowest (its status line keeps room for why a take did not start). */
    int minimumWidth() const { return toolbar.minimumWidth(); }

    void resized() override
    {
        auto r = getLocalBounds();
        menuBar.setBounds (r.removeFromTop (look::menuHeight));
        importMenu.placeAfter (getMenuBarNames());
        toolbar.setBounds (r.removeFromTop (look::toolbarHeight));
        bottom.setBounds (r.removeFromBottom (look::bottomHeight));
        headers.setBounds (r.removeFromLeft (look::headerWidth));
        vscroll.setBounds (r.removeFromRight (look::scrollWidth));
        timeline.setBounds (r);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        using Key = juce::KeyPress;
        constexpr int ctrl = juce::ModifierKeys::commandModifier, shift = juce::ModifierKeys::shiftModifier,
                      alt = juce::ModifierKeys::altModifier;

        auto* focus = juce::Component::getCurrentlyFocusedComponent();
        if (dynamic_cast<juce::TextInputTarget*> (focus) || (focus && focus->findParentComponentOfClass<juce::TextEditor>()))
            return false;
        if (key.getKeyCode() == Key::spaceKey && ! key.getModifiers().isAnyModifierKeyDown())
        {
            if (! std::exchange (spaceHeld, true))   // a held Space repeats: one toggle per press
                togglePlay();
            return true;
        }

        const auto recordKey = Key::createFromDescription (settings.getStudioRecordHotkey());
        const Key pressed (key.getKeyCode(), key.getModifiers().withoutMouseButtons(), 0);
        if (recordKey.isValid() && GlobalHotkeys::withNumberPad (pressed) == recordKey)
        {
            if (! controller.isRecording()) record();
            return true;
        }
        // the view: G / H along the time (gom 2026-12-09), Ctrl+Alt+[ / ] the waveforms' height (Pro Tools' keys)
        if (key == Key ('g', 0, 0)) { timeline.zoom (0.5); return true; }
        if (key == Key ('h', 0, 0)) { timeline.zoom (2.0); return true; }
        if (key == Key ('[', ctrl | alt, 0)) { bottom.scaleWaves (false); return true; }
        if (key == Key (']', ctrl | alt, 0)) { bottom.scaleWaves (true); return true; }

        if (key == Key ('n', ctrl, 0)) { owner.chooseSessionFolder (&owner); return true; }
        if (key == Key ('s', ctrl, 0)) { save(); return true; }
        if (key == Key ('s', ctrl | shift, 0)) { saveAs ({}); return true; }

        // the edits wait while a take runs; copying changes nothing, so it still works
        const auto edit = [this] (bool (StudioController::*command)())
        {
            if (! controller.isRecording())
                (controller.*command)();
            return true;
        };
        if (key == Key ('c', ctrl, 0)) { controller.copy(); return true; }
        if (key == Key ('e', ctrl, 0)) return edit (&StudioController::split);
        if (key == Key ('x', ctrl, 0)) return edit (&StudioController::cut);
        if (key == Key ('v', ctrl, 0)) return edit (&StudioController::paste);
        if (key == Key (Key::deleteKey) || key == Key (Key::backspaceKey)) return edit (&StudioController::remove);
        if (key == Key ('z', ctrl, 0)) return edit (&StudioController::undo);
        if (key == Key ('z', ctrl | shift, 0) || key == Key ('y', ctrl, 0)) return edit (&StudioController::redo);
        return false;
    }

    bool keyStateChanged (bool) override
    {
        if (spaceHeld && ! juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::spaceKey))
            spaceHeld = false;
        return false;
    }

    void focusLost (FocusChangeType) override
    {
        spaceHeld = false;   // released elsewhere
    }

    /** 트랙 크기 + / −: every track's region a step taller or shorter, each from its own height (one dragged taller
        stays the tallest), within Track::minHeight..maxHeight. Like dragging a region's bottom edge it is saved with
        the session and is not an edit. gom 2026-12-10: "트랙크기가 확대 축소가아니라 리전 크기를 조절하는걸
        말한거야" - the time zoom stays on G / H and the bottom bar's + / −. */
    void sizeTracks (bool bigger)
    {
        std::vector<std::pair<juce::Uuid, int>> heights;   // first: setTrackHeight publishes the session each time
        for (const auto& track : controller.getSession().tracks)
            heights.emplace_back (track.channelId, track.height);
        for (const auto& [id, height] : heights)
            controller.setTrackHeight (id, juce::roundToInt (bigger ? height * trackSizeStep : height / trackSizeStep));
    }

    /** 녹음 모니터: where the recorded regions play (gom 2026-12-10 "녹음 모니터 칸을 위에 하나 더 만들어 별도로 만지지
        않으면 "기본"으로 해놓고 (마이크 모니터랑 같은 장치) 이거를 클릭하면 다른 asio 장치로 뺼 수 있게 해"). 기본 is the
        main output pair, where the microphones are monitored; another ASIO device takes only the playback, and the
        collab send keeps the playback either way ("합방에 소리가 안들어가면 안돼"). */
    void showPlaybackMonitor()
    {
        const auto state = controller.getPlaybackMonitorState();
        const auto& chosen = state.choice;

        // why the chosen device does not play goes to the status line too, once for each reason (the engine keeps
        // trying it); when it plays again, or 기본 is chosen, only that line goes (review 2026-12-10)
        const bool down = chosen.deviceName.isNotEmpty() && ! state.running;
        if (down && state.lastError.isNotEmpty() && state.lastError != monitorMessage)
            showMonitorMessage (state.lastError);
        else if (! down && monitorWasDown)
            clearMonitorMessage();
        monitorWasDown = down;

        const auto value = StudioWindow::playbackMonitorText (chosen);

        if (chosen.deviceName.isEmpty())
        {
            toolbar.setPlaybackMonitor (value, false, {});
            return;
        }

        const auto whole = chosen.deviceName + "  " + pairText (chosen.firstOutput, controller.getPlaybackMonitorChannelNames());
        toolbar.setPlaybackMonitor (value, ! state.running, state.running || state.lastError.isEmpty() ? whole : state.lastError);
    }

    void showPlaybackMonitorMenu (juce::Component& button)
    {
        const auto state = controller.getPlaybackMonitorState();
        std::vector<PlaybackMonitorChoice> choices;
        auto menu = StudioWindow::playbackMonitorMenu (state.choice, state.running, controller.getPlaybackMonitorDevices(),
                                                       controller.getPlaybackMonitorChannelNames(), choices);
        juce::Component::SafePointer<Content> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&button).withMinimumWidth (button.getWidth()),
                            [safe, choices] (int id)
        {
            if (safe != nullptr && id > 0 && id <= (int) choices.size())
                safe->pickPlaybackMonitor (choices[(size_t) id - 1]);
        });
    }

    void pickPlaybackMonitor (const PlaybackMonitorChoice& choice)
    {
        if (controller.isRecording())   // a take started while the menu was open (the button is off during one)
            return;

        const auto state = controller.getPlaybackMonitorState();
        const bool same = choice.deviceName == state.choice.deviceName && choice.firstOutput == state.choice.firstOutput;

        // what already plays, picked again (기본 after a device that would not open): nothing changes but a reason left
        // in the top bar goes; a chosen device that is not playing is opened again
        if (same && (choice.deviceName.isEmpty() || state.running))
        {
            clearMonitorMessage();
            return;
        }

        const auto error = controller.setPlaybackMonitor (choice);
        if (error.isNotEmpty())
            showMonitorMessage (error);
        else
            clearMonitorMessage();
        showPlaybackMonitor();
    }

    void showMonitorMessage (const juce::String& text)
    {
        monitorMessage = text;
        toolbar.showMessage (text, true);
    }

    /** Takes 녹음 모니터's own line off the status line; a take's or a save's line that replaced it stays. */
    void clearMonitorMessage()
    {
        if (monitorMessage.isNotEmpty() && toolbar.getMessage() == monitorMessage)
            toolbar.showMessage ({}, false);
        monitorMessage.clear();
    }

    void focusGained (FocusChangeType) override
    {
        keysNotText (owner);   // each time the window comes back, whatever happened to it meanwhile
    }

    //==============================================================================
    juce::StringArray getMenuBarNames() override
    {
        return { tr ("세션") };
    }

    juce::PopupMenu getMenuForIndex (int, const juce::String&) override
    {
        const bool free = ! controller.isRecording();
        const auto item = [free] (int id, const juce::String& text, const char* shortcut)
        {
            juce::PopupMenu::Item i (text);
            i.itemID = id;
            i.isEnabled = free;
            i.shortcutKeyDescription = shortcut;
            return i;
        };

        juce::PopupMenu menu;
        menu.addItem (item (1, tr ("새 세션"), "Ctrl+N"));
        menu.addItem (item (2, tr ("열기..."), ""));
        menu.addItem (item (3, tr ("저장"), "Ctrl+S"));
        menu.addItem (item (4, tr ("다른 이름으로 저장..."), "Ctrl+Shift+S"));
        return menu;
    }

    void menuItemSelected (int id, int) override
    {
        switch (id)
        {
            case 1: owner.chooseSessionFolder (&owner); break;
            case 2: openSession(); break;
            case 3: save(); break;
            case 4: saveAs ({}); break;
            default: break;
        }
    }

private:
    void timerCallback() override
    {
        toolbar.setTime ((double) controller.getPlayhead() / juce::jmax (1.0, controller.getSession().sampleRate));
        toolbar.setTransport (controller.isPlaying(), controller.isRecording());
        timeline.tick (std::exchange (peaksChanged, false));
        headers.tick();
        if (controller.isPlaying())
            bottom.repaint();   // a take lengthens what the bar scrolls over
        updateTitle();          // the * while a take runs
    }

    void updateTitle()
    {
        const auto title = tr ("레코딩") + " - " + controller.getDisplayName() + (controller.isDirty() ? " *" : "");
        if (owner.getName() != title)
            owner.setName (title);
    }

    void togglePlay()
    {
        toolbar.clearWarning();
        controller.togglePlay();
    }

    void record()
    {
        toolbar.clearWarning();
        controller.record();   // why not, if so, comes back through onMessage
    }

    void sessionOpenFailed (const juce::Result& result, juce::Component* over)
    {
        if (owner.isVisible()) showWarning (result.getErrorMessage());
        else juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, tr ("레코딩"),
                                                     result.getErrorMessage(), {}, over && over->isShowing() ? over : nullptr);
    }

public:
    void chooseSessionFolder (juce::Component* over)
    {
        if (controller.isRecording()) return;
        // JUCE passes an existing directory to IFileDialog::SetFolder, with an empty SetFileName.
        chooser = std::make_unique<juce::FileChooser> (tr ("레코딩 저장 경로"), controller.getSessionChooserDirectory(),
                                                        juce::String(), true, false, over);
        juce::Component::SafePointer<Content> safe (this);
        juce::Component::SafePointer<juce::Component> parent (over);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [safe, parent] (const juce::FileChooser& fc)
        {
            const auto folder = fc.getResult();
            if (! safe) return;
            if (folder == juce::File())
            {
                if (safe->owner.isVisible()) safe->owner.open (parent);
                return;
            }
            const auto use = [safe, parent, folder]
            {
                if (! safe) return;
                const auto result = safe->controller.useFolder (folder, false);   // 새로 만들기: never an older session there
                if (result.failed())
                {
                    safe->sessionOpenFailed (result, parent);
                    return;
                }
                safe->timeline.setScrollY (0);
                safe->timeline.setStart (0.0);
                safe->owner.open (parent);
                safe->timeline.revealPlayhead();
            };
            if (safe->owner.isVisible()) safe->withSessionSecured (use);
            else use();
        });
    }

private:
    void importAudio()
    {
        if (controller.isRecording() || controller.isImporting()) return;
        chooser = std::make_unique<juce::FileChooser> (tr ("오디오 불러오기"), controller.getImportFolder(), StudioImport::wildcard());
        juce::Component::SafePointer<Content> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                | juce::FileBrowserComponent::canSelectMultipleItems, [safe] (const juce::FileChooser& fc)
        {
            if (safe && safe->owner.isVisible()) safe->controller.importAudio (fc.getResults());
        });
    }

    void openSession()
    {
        openSessionFile (controller.hasFile() ? controller.getFile().getParentDirectory() : controller.getLastSessionDirectory(),
                         &owner);
    }

    /** The open dialog at 'initial' (a folder, or a file there picked already). The window shows the session opened. */
    void openSessionFile (const juce::File& initial, juce::Component* over)
    {
        if (controller.isRecording())
            return;

        chooser = std::make_unique<juce::FileChooser> (tr ("세션 열기"), initial, juce::String ("*") + Session::fileExtension,
                                                        true, false, over);
        juce::Component::SafePointer<Content> safe (this);
        juce::Component::SafePointer<juce::Component> parent (over);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe, parent] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (safe == nullptr)
                return;
            if (file == juce::File())
            {
                if (safe->owner.isVisible()) safe->owner.open (parent);
                return;
            }
            const auto use = [safe, parent, file]
            {
                if (safe == nullptr)
                    return;
                const auto result = safe->controller.open (file);
                if (result.failed())
                {
                    safe->sessionOpenFailed (result, parent);
                    return;
                }
                safe->timeline.setScrollY (0);
                safe->owner.open (parent);
                safe->refresh();
                safe->timeline.revealPlayhead();
            };
            if (safe->owner.isVisible()) safe->withSessionSecured (use);
            else use();
        });
    }

public:
    /** 불러오기 (gom 2026-12-10 "기존꺼 불러오려면 세션폴더를 또지정해야됨"): the open dialog where the last session is,
        the newest session there picked already - 열기 (Enter) goes on with it. */
    void loadSession (juce::Component* over)
    {
        const auto folder = controller.getLastSessionDirectory();
        const auto sessions = folder.findChildFiles (juce::File::findFiles, false, juce::String ("*") + Session::fileExtension);
        const auto newest = std::max_element (sessions.begin(), sessions.end(), [] (const juce::File& a, const juce::File& b)
                                              { return a.getLastModificationTime() < b.getLastModificationTime(); });
        openSessionFile (newest != sessions.end() ? *newest : folder, over);
    }

    void save (std::function<void (bool)> then = {})
    {
        if (controller.isRecording())
        {
            if (then)
                then (false);
            return;
        }
        if (! controller.hasFile())
        {
            saveAs (std::move (then));
            return;
        }

        const auto result = controller.save();
        if (result.failed())
            showWarning (result.getErrorMessage());
        refresh();
        if (then)
            then (result.wasOk());
    }

    void saveAs (std::function<void (bool)> then)
    {
        if (controller.isRecording())
        {
            if (then)
                then (false);
            return;
        }

        // a new session goes into its working folder, where its takes already are
        auto folder = controller.hasFile() ? controller.getFile().getParentDirectory() : controller.getWorkingFolder();
        if (! folder.isDirectory())
            folder = folder.getParentDirectory();
        const auto suggested = folder.getChildFile (controller.getDisplayName() + Session::fileExtension);

        chooser = std::make_unique<juce::FileChooser> (tr ("세션 저장"), suggested, juce::String ("*") + Session::fileExtension);
        juce::Component::SafePointer<Content> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe, then] (const juce::FileChooser& fc)
        {
            if (safe == nullptr)
                return;

            auto file = fc.getResult();
            if (file == juce::File())
            {
                if (then)
                    then (false);
                return;
            }

            if (! file.hasFileExtension (Session::fileExtension))
            {
                file = file.withFileExtension (Session::fileExtension);
                // the chooser warned about the name typed, not this one: never overwrite it unseen
                if (file.existsAsFile())
                {
                    safe->showWarning (trf ("같은 이름의 세션 파일이 이미 있습니다 (확장자를 붙인 이름): {0}", file.getFullPathName()));
                    if (then)
                        then (false);
                    return;
                }
            }

            const auto result = safe->controller.saveAs (file);
            if (result.failed())
                safe->showWarning (result.getErrorMessage());
            safe->refresh();
            if (then)
                then (result.wasOk());
        });
    }

private:
    StudioWindow& owner;
    StudioController& controller;
    StudioEngine& engine;
    LiveMixSettings& settings;
    juce::MenuBarComponent menuBar;
    StudioMenuItem importMenu { menuBar, tr ("오디오 불러오기"), "studio-menu-import" };
    StudioToolbar toolbar;
    StudioTimeline timeline;
    StudioTrackHeaders headers;
    StudioVScroll vscroll;
    StudioBottomBar bottom;
    std::unique_ptr<juce::FileChooser> chooser;
    bool spaceHeld = false, peaksChanged = false;
    juce::String monitorMessage;   // 녹음 모니터's reason last put on the status line
    bool monitorWasDown = false;   // the chosen device was not playing at the last showPlaybackMonitor()
    juce::TooltipWindow tooltips { this, 700 };   // LiveMix has no app-wide one: this window's tips

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Content)
};

//==============================================================================
StudioWindow::StudioWindow (MixDocument& document, LiveMixSettings& settings)
    : DocumentWindow (tr ("레코딩"), look::laneFace, DocumentWindow::allButtons),
      controller (std::make_unique<StudioController> (document.getEngine().getStudio(), document, settings)),
      exportWindow (std::make_unique<StudioExportWindow> (*controller, settings))
{
    setUsingNativeTitleBar (true);
    content = new Content (*this, *controller, document.getEngine().getStudio(), settings);
    setContentOwned (content, false);
    setResizable (true, false);
    setResizeLimits (juce::jmax (minWidth, content->minimumWidth()), minHeight, 32768, 32768);
    setSize (firstWidth, firstHeight);

    controller->onChanged = [this] { content->refresh(); };
    controller->onMessage = [this] (const juce::String& text) { content->showWarning (text); };
}

StudioWindow::~StudioWindow()
{
    controller->onChanged = {};
    controller->onMessage = {};
    exportWindow.reset();
    clearContentComponent();
    // the controller goes last: it stops a take and waits for an export
}

StudioController& StudioWindow::getController() noexcept
{
    return *controller;
}

void StudioWindow::open (juce::Component* over)
{
    if (! placed)
    {
        placed = true;
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        const auto* main = displays.getPrimaryDisplay();
        const auto around = over != nullptr ? over->getScreenBounds()
                                            : (main != nullptr ? main->userBounds.toNearestInt() : getScreenBounds());
        const auto frame = getPeer() != nullptr ? getPeer()->getFrameSize() : juce::BorderSize<int> (31, 8, 8, 8);
        if (const auto* display = displays.getDisplayForRect (around))
            setBounds (placeWithFrame ({ firstWidth, firstHeight }, around.getCentre(), display->userBounds.toNearestInt(), frame));
        else
            centreAroundComponent (over, firstWidth, firstHeight);
    }

    const bool wasVisible = isVisible();
    setVisible (true);
    keysNotText (*this);
    toFront (true);   // also out of the taskbar
    if (! wasVisible)
    {
        controller->windowOpened();
        content->opened();
    }
}

void StudioWindow::closeButtonPressed()
{
    controller->cancelImport();
    controller->stop();   // a take running becomes a region before anything is asked
    juce::Component::SafePointer<StudioWindow> safe (this);
    content->withSessionSecured ([safe]
    {
        if (safe != nullptr && safe->isVisible())
            safe->hideWindow();
    });
}

juce::PopupMenu StudioWindow::sessionMenu()
{
    const auto icon = [] (const char* svg)
    {
        auto image = std::make_unique<juce::DrawablePath>();
        image->setPath (look::icon::path (svg));
        image->setFill (juce::Colours::transparentBlack);
        image->setStrokeFill (Palette::text);
        image->setStrokeType (juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return image;
    };
    juce::PopupMenu menu;
    menu.addItem (juce::PopupMenu::Item (tr ("새로 만들기")).setID (1).setImage (icon (look::icon::folderPlus)));
    menu.addItem (juce::PopupMenu::Item (tr ("불러오기")).setID (2).setImage (icon (look::icon::folderOpen)));
    return menu;
}

juce::PopupMenu StudioWindow::playbackMonitorMenu (const PlaybackMonitorChoice& chosen, bool running, const juce::StringArray& devices,
                                                  const juce::StringArray& channelNames, std::vector<PlaybackMonitorChoice>& choices)
{
    choices.assign (1, PlaybackMonitorChoice {});   // 기본
    const auto add = [&choices] (juce::PopupMenu& menu, const juce::String& text, PlaybackMonitorChoice choice, bool ticked)
    {
        choices.push_back (std::move (choice));
        menu.addItem (juce::PopupMenu::Item (text).setID ((int) choices.size()).setTicked (ticked));
    };

    juce::PopupMenu menu;
    menu.addItem (juce::PopupMenu::Item (tr ("기본")).setID (1).setTicked (chosen.deviceName.isEmpty()));
    menu.addSeparator();

    for (const auto& device : devices)
    {
        const bool current = device == chosen.deviceName;

        if (current && running && channelNames.size() > 2)
        {
            juce::PopupMenu pairs;   // the pairs as the main window's output pickers list them
            for (int first = 0; first + 1 < channelNames.size(); first += 2)
                add (pairs, pairText (first, channelNames), { device, first }, first == chosen.firstOutput);
            menu.addSubMenu (device, pairs, true, nullptr, true);
        }
        else
        {
            add (menu, device, { device, current ? chosen.firstOutput : 0 }, current);
        }
    }

    if (chosen.deviceName.isNotEmpty() && ! devices.contains (chosen.deviceName))
        menu.addItem (juce::PopupMenu::Item (chosen.deviceName).setEnabled (false).setTicked (true));   // unplugged
    else if (devices.isEmpty())
        menu.addItem (juce::PopupMenu::Item (tr ("ASIO 장치 없음")).setEnabled (false));
    return menu;
}

juce::String StudioWindow::playbackMonitorText (const PlaybackMonitorChoice& chosen)
{
    // the pair stays readable when a long device name is shortened in the middle (it is the last word)
    return chosen.deviceName.isEmpty() ? tr ("기본") : chosen.deviceName + " " + pairText (chosen.firstOutput);
}

void StudioWindow::showSessionMenu (juce::Component& item, juce::Component* over, std::function<void()> closed)
{
    juce::Component::SafePointer<StudioWindow> safe (this);
    juce::Component::SafePointer<juce::Component> parent (over);
    sessionMenu().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&item),
                                 [safe, parent, closed = std::move (closed)] (int chosen)
    {
        if (closed)
            closed();
        if (safe == nullptr)
            return;
        if (chosen == 1)
            safe->chooseSessionFolder (parent.getComponent());
        else if (chosen == 2)
            safe->loadSession (parent.getComponent());
    });
}

void StudioWindow::chooseSessionFolder (juce::Component* over)
{
    content->chooseSessionFolder (over);
}

void StudioWindow::loadSession (juce::Component* over)
{
    content->loadSession (over);
}

void StudioWindow::pickPlaybackMonitor (const PlaybackMonitorChoice& choice)
{
    content->pickPlaybackMonitor (choice);
}

void StudioWindow::hideWindow()
{
    controller->windowClosed();   // playback stops; the collab send goes back to the plugin sound
    content->closed();
    exportWindow->setVisible (false);
    setVisible (false);
}

void StudioWindow::mixChannelsChanged()
{
    if (isVisible())
        controller->syncChannels();
}

void StudioWindow::secureSession (std::function<void (bool)> then)
{
    controller->cancelImport();
    controller->stop();   // a take running becomes a region first
    if (! controller->isDirty())
    {
        then (true);
        return;
    }
    open();
    content->withSessionSecured ([then] { then (true); }, [then] { then (false); });
}

void StudioWindow::saveSession (std::function<void (bool)> then)
{
    controller->stop();
    content->save (std::move (then));
}

void StudioWindow::discardChanges()
{
    if (isVisible()) hideWindow();
    controller->newSession();
}

} // namespace gocue::livemix::studio
