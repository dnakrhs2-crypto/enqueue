#include "StudioWindow.h"

#include "MixDocument.h"
#include "MixEngine.h"
#include "StudioExportWindow.h"
#include "StudioToolbar.h"
#include "StudioTrackHeaders.h"

#include <utility>

namespace gocue::livemix::studio
{
namespace
{
constexpr int firstWidth = 1200, firstHeight = 800, minWidth = 820, minHeight = 420;
}

//==============================================================================
class StudioWindow::Content : public juce::Component, public juce::MenuBarModel, private juce::Timer
{
public:
    Content (StudioWindow& w, StudioController& c, StudioEngine& e)
        : owner (w), controller (c), engine (e), menuBar (this), timeline (c, e), headers (c, timeline), vscroll (timeline),
          bottom (timeline)
    {
        for (auto* child : { static_cast<juce::Component*> (&menuBar), static_cast<juce::Component*> (&toolbar),
                             static_cast<juce::Component*> (&headers), static_cast<juce::Component*> (&timeline),
                             static_cast<juce::Component*> (&vscroll), static_cast<juce::Component*> (&bottom) })
            addAndMakeVisible (child);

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
            safe->controller.newSession();
            safe->refresh();
            return true;
        };
        if (controller.hasFile())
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
        auto* alert = new juce::AlertWindow (tr ("저장하지 않은 레코딩 세션"), tr ("이 레코딩 세션은 아직 파일로 저장되지 않았습니다.\n저장할까요?"),
                                             juce::MessageBoxIconType::QuestionIcon, this);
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
            safe->saveAs ([safe, action, cancelled] (bool saved)
            {
                if (safe != nullptr && saved)
                    action();
                else if (cancelled)
                    cancelled();
            });
        }), true);
    }

    //==============================================================================
    void paint (juce::Graphics& g) override
    {
        g.fillAll (look::laneFace);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        menuBar.setBounds (r.removeFromTop (look::menuHeight));
        toolbar.setBounds (r.removeFromTop (look::toolbarHeight));
        bottom.setBounds (r.removeFromBottom (look::bottomHeight));
        headers.setBounds (r.removeFromLeft (look::headerWidth));
        vscroll.setBounds (r.removeFromRight (look::scrollWidth));
        timeline.setBounds (r);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        using Key = juce::KeyPress;
        constexpr int ctrl = juce::ModifierKeys::commandModifier, shift = juce::ModifierKeys::shiftModifier;

        if (key.getKeyCode() == Key::spaceKey && ! key.getModifiers().isAnyModifierKeyDown())
        {
            if (! std::exchange (spaceHeld, true))   // a held Space repeats: one toggle per press
                togglePlay();
            return true;
        }

        if (key == Key ('n', ctrl, 0)) { newSession(); return true; }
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
            case 1: newSession(); break;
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

    void newSession()
    {
        if (controller.isRecording())
            return;
        withSessionSecured ([this]
        {
            controller.newSession();
            timeline.setScrollY (0);
            timeline.setStart (0.0);
            refresh();
        });
    }

    void openSession()
    {
        if (controller.isRecording())
            return;

        const auto folder = controller.hasFile() ? controller.getFile().getParentDirectory()
                                                 : controller.getWorkingFolder().getParentDirectory();
        chooser = std::make_unique<juce::FileChooser> (tr ("세션 열기"), folder, juce::String ("*") + Session::fileExtension);
        juce::Component::SafePointer<Content> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (safe == nullptr || file == juce::File())
                return;

            safe->withSessionSecured ([safe, file]
            {
                if (safe == nullptr)
                    return;
                const auto result = safe->controller.open (file);
                if (result.failed())
                {
                    safe->showWarning (result.getErrorMessage());
                    return;
                }
                safe->timeline.setScrollY (0);
                safe->refresh();
                safe->timeline.revealPlayhead();
            });
        });
    }

public:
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
    juce::MenuBarComponent menuBar;
    StudioToolbar toolbar;
    StudioTimeline timeline;
    StudioTrackHeaders headers;
    StudioVScroll vscroll;
    StudioBottomBar bottom;
    std::unique_ptr<juce::FileChooser> chooser;
    bool spaceHeld = false, peaksChanged = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Content)
};

//==============================================================================
StudioWindow::StudioWindow (MixDocument& document, LiveMixSettings& settings)
    : DocumentWindow (tr ("레코딩"), look::laneFace, DocumentWindow::allButtons),
      controller (std::make_unique<StudioController> (document.getEngine().getStudio(), document, settings)),
      exportWindow (std::make_unique<StudioExportWindow> (*controller, settings))
{
    setUsingNativeTitleBar (true);
    content = new Content (*this, *controller, document.getEngine().getStudio());
    setContentOwned (content, false);
    setResizable (true, false);
    setResizeLimits (minWidth, minHeight, 32768, 32768);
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
    toFront (true);   // also out of the taskbar
    if (! wasVisible)
    {
        controller->windowOpened();
        content->opened();
    }
}

void StudioWindow::closeButtonPressed()
{
    controller->stop();   // a take running becomes a region before anything is asked
    juce::Component::SafePointer<StudioWindow> safe (this);
    content->withSessionSecured ([safe]
    {
        if (safe != nullptr)
            safe->hideWindow();
    });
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
    controller->newSession();
}

} // namespace gocue::livemix::studio
