#pragma once

#include "app/AppSettings.h"
#include "app/CueController.h"
#include "app/ProjectDocument.h"
#include "app/Scheduler.h"
#include "app/ShortcutService.h"
#include "app/MidiTriggerRouter.h"
#include "ui/ShortcutRouter.h"
#include "audio/AudioEngine.h"
#include "audio/LoudnessScan.h"
#include "ui/ActiveCuesPanel.h"
#include "ui/ActiveCuesWindow.h"
#include "ui/ContainerTabs.h"
#include "ui/CueCartView.h"
#include "ui/CueInspector.h"
#include "ui/SplitDivider.h"
#include "ui/ManualWindow.h"
#include "ui/PluginManager.h"
#include "ui/YouTubeWindow.h"
#include "ui/CueTable.h"
#include "ui/FooterBar.h"
#include "ui/PluginWindows.h"
#include "ui/TransportBar.h"
#include "remote/RemoteService.h"
#include "remote/RemoteWindow.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>

namespace gocue
{

namespace tests { struct ReopenLastProjectTestAccess; struct RemoteTestAccess; }

/** The single main window content: menu bar / transport / cue table / inspector / footer.
    Owns the project document, the scheduler, the cue controller, the plugin editor windows and
    dispatches every command. */
class MainComponent : public juce::Component,
                      public juce::ApplicationCommandTarget,
                      public juce::MenuBarModel,
                      public juce::DragAndDropContainer,
                      public juce::FileDragAndDropTarget,
                      private juce::Timer,
                      private CueList::Listener,
                      private ProjectDocument::Listener,
                      private ShortcutService::Listener
{
public:
    MainComponent (AudioEngine& engine, AppSettings& settings, juce::ApplicationCommandManager& commands);
    ~MainComponent() override;

    ShortcutService& getShortcutService() noexcept { return *shortcuts; }
    MidiInputService& getMidiInputService() noexcept { return *midiInput; }
    void startRemoteOnStartup (bool safeMode) { remoteService->restoreEnabled (safeMode); }

    void resized() override;
    void paint (juce::Graphics& g) override;
    void paintOverChildren (juce::Graphics& g) override;

    // ApplicationCommandTarget
    juce::ApplicationCommandTarget* getNextCommandTarget() override;
    void getAllCommands (juce::Array<juce::CommandID>& commands) override;
    void getCommandInfo (juce::CommandID commandID, juce::ApplicationCommandInfo& result) override;
    bool perform (const InvocationInfo& info) override;

    // MenuBarModel
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex (int topLevelMenuIndex, const juce::String& menuName) override;
    void menuItemSelected (int menuItemID, int topLevelMenuIndex) override;

    /** Opens a project file (.enqueue / .gocue) passed on the command line (file association / drag onto the exe). */
    void openProjectFromCommandLine (const juce::String& commandLine);
    void openProjectFile (const juce::File& file, bool allowAutoStart = true);
    juce::File getProjectFile() const noexcept { return document.getFile(); }
    /** After command-line/update opening, apply this PC's recent-project policy. */
    void reopenLastProjectOnStartup (bool openedFromCommandLine, bool reopenedAfterUpdate, bool safeMode);

    /** Runs 'action' immediately, or once the user has saved / discarded unsaved changes. */
    void confirmDiscardChangesThen (std::function<void()> action);
    /** Replacing the whole project while cues play is asked about first (a double-clicked file must not end a
        running show by accident), then confirmDiscardChangesThen() runs 'action'. */
    void confirmReplaceProjectThen (std::function<void()> action, const juce::String& question = {});
    /** Message thread: ask once before the installer runs; discarding waits for its shutdown request. */
    void askSaveBeforeUpdate (std::function<void (bool proceed)> reply);
    void applyUpdateDecisionBeforeQuit();
    /** Nothing plays and show mode is off: the moment for anything that may put a window up (update checks). */
    bool isIdleForInterruptions() const noexcept
    {
        return engine.getNumPlaying() == 0 && ! showModeFlag.load (std::memory_order_acquire) && ! controller.hasPendingStarts();
    }

    /** Current panic key, with its event-time gesture; retains the quiet-plugin gate path. */
    void panicFromAnywhere (double eventTimeMs, bool hardStop);
    /** Off for a launch that must not start cues by itself (safe mode, an update restart, a fallback device). */
    void setAutoStartOnOpenAllowed (bool allowed) noexcept { autoStartOnOpenAllowed = allowed; }

    /** Fires the "start on close" cue (if configured) and runs 'then' once it has finished (or after 2 minutes). */
    void fireCloseCueThen (std::function<void()> then);

    /** Thread-safe snapshot of the dirty flag. */
    bool hasUnsavedChanges() const noexcept { return unsavedChanges.load (std::memory_order_relaxed); }

    std::function<void (const juce::String& title)> onWindowTitleChanged;
    std::function<void()> onToggleFullScreen;
    std::function<bool()> isFullScreenActive;
    /** The window entered or left full screen (also when that happened outside the command): the menu bar's button
        and the Edit menu follow. */
    void fullScreenChanged();

private:
    friend struct tests::ReopenLastProjectTestAccess;
    friend struct tests::RemoteTestAccess;
    juce::Result performRemote (uint64_t connection, const remote::Request&, double observedTimeMs);
    void releaseRemote (uint64_t connection);
    void showRemoteWindow();
    void confirmRemoteNewKey();
    void fireCartCue (const juce::Uuid&);
    void stopCartCue (const juce::Uuid&);
    void pauseActiveCue (const juce::Uuid&, bool resume);
    void stopActiveCue (const juce::Uuid&);
    void cancelActiveWait (const juce::Uuid&, WaitProgress::Kind, int startId);
    void moveRowsInList (CueList&, const std::vector<int>&, int insertIndex, int intoGroup = -1);
    // FileDragAndDropTarget: audio files / folders dropped anywhere else in the window are appended,
    // a .gocue file is opened.
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

    /** Inserts audio cues at 'insertAt', or as the last children of the group at 'intoGroup' when that is a group. */
    void addCuesFromFiles (const juce::StringArray& files, int insertAt, int intoGroup = -1);
    void addCueViaDialog();
    /** Inserts a 페이드 인 / 페이드 아웃 cue after the selection, targeting the selected sound cue. */
    void addFadeCue();
    void addFadeOutCue();
    void addFadeCueOfMode (FadeMode mode);
    /** Inserts a devamp cue after the selection, targeting the selected audio cue. */
    void addDevampCue();
    /** Inserts an empty group after the selection (a sibling of it). */
    void addGroupCue();
    /** Inserts a control cue of 'kind' after the selection (targeting it, when the kind needs a target). */
    void addControlCue (ControlKind kind);
    /** Inserts a mic cue (device inputs 1-2) after the selection. */
    void addMicCue();
    /** Opens as many device inputs as the project's mic cues need. */
    void updateInputsWanted();
    /** Starts recording cue starts; stopping turns them into a timeline group of start cues. */
    void toggleSequenceRecording();
    void finishSequenceRecording();
    /** Cue lists / carts (the tabs above the list). */
    void addContainer (bool cart);
    void renameContainer (int index);
    void removeContainer (int index);
    /** Moves a tab to index 'to' (a drag on the tab strip, or its menu's 왼쪽으로 / 오른쪽으로 이동): one undo step. */
    void moveContainer (int from, int to);
    void setContainerGrid (int index);
    void toggleContainerCart (int index);
    /** Shows the table or the cart for the active container and refreshes the tabs. */
    void updateContainerView();
    void containersChanged() override;
    /** Wraps the selected cues (with their subtrees) in a new group. */
    void groupSelectedCues();
    /** Dissolves the selected group: its children move up one level. */
    void ungroupSelected();
    void setAllGroupsCollapsed (bool collapsed);
    void removeSelectedCues();
    void duplicateSelectedCue();
    void moveSelection (int delta);
    void moveRows (const std::vector<int>& rows, int insertIndex);
    void moveRowsInto (const std::vector<int>& rows, int groupIndex);
    void editCues (const std::vector<int>& rows, const juce::String& name, const std::function<void (Cue&)>& mutator);
    void setShowMode (bool shouldBeShowMode);
    /** 설정 > 글씨·화면 크기: puts this PC's scale into effect now; returns the percent applied
        (lower than asked when the display could not fit the minimum window). */
    int applyUiScale (int percent);
    void showLoadToTimeDialog();
    void showRenumberDialog();
    void deleteNumbersOfSelection();
    void copySelectedCues();
    void cutSelectedCues();
    void pasteCues();
    void pasteCueProperties();
    void showFindDialog();
    /** Selects the next cue whose number / name / file / notes contain the last search text (wraps around). */
    void findNext (bool includeCurrent);
    void saveCueTemplate();
    void clearCueTemplate();
    /** After the new-cue template and file info: restores a template plugin chain onto freshly added cues. */
    void restoreChainsForCues (const std::vector<juce::Uuid>& ids);
    void findMissingFiles();
    void showWarnings();
    int countBrokenCues (juce::StringArray* details = nullptr) const;
    void newProject();
    void openProjectViaDialog();
    void saveProject (bool saveAs, std::function<void (bool ok)> then = {});
    bool writeProjectToFile (juce::File file);
    void rememberLastSessionProject (const juce::File& file);
    void applyReopenLastProjectPolicy (ReopenLastProjectPolicy policy);
    void restorePluginChainsFromDocument (juce::StringArray& errors);
    void refreshFileInfoForAllCues();
    /** Copies the file that is about to be overwritten into the backup folder (settings permitting, once a minute). */
    void backupBeforeSave (const juce::File& file);
    /** Writes the unsaved state into the backup folder every backupIntervalSeconds while the project is dirty. */
    void autoBackupIfDue();
    /** Copies the live plugin chain states into a project (for saving and for undo snapshots). */
    void captureLivePluginStates (Project& project);
    /** After undo / redo: restores plugin chains and the live values changed by the restored project. */
    void reconcileChainsAfterRestore (const ProjectSnapshot& snapshot, const Project& previous);
    void applyLiveCueChanges (const Cue* before, const Cue& cue);
    /** Plugins may report state changes right after their state was restored; ignore those for a moment. */
    void ignorePluginChangesBriefly();
    void showPluginManager();
    void showAbout();
    void showYouTubeWindow();
    void showActiveCuesWindow();
    void showAlert (const juce::String& title, const juce::String& message, bool isError, std::function<void()> then = {});
    void updateTransportStandby();
    void updateAudioStatus();

    void timerCallback() override;
    void cueListStructureChanged() override;
    void cueChanged (int index) override;
    void cueSelectionChanged (int index) override;
    void playheadChanged (int index) override;
    void documentStateChanged() override;
    void projectReplaced() override { clipboard.cut = false; }
    void shortcutsChanged() override;

    AudioEngine& engine;
    AppSettings& settings;
    bool releaseGoWhenSpaceUp = false;   // 스페이스바 재생/일시정지 with Space on 일시정지 / 재개: the GO it made ends at key up
    juce::ApplicationCommandManager& commands;
    std::unique_ptr<ShortcutService> shortcuts;
    std::unique_ptr<PanicKeyHook> panicHook;
    std::unique_ptr<ShortcutRouter> shortcutRouter;
    ProjectDocument document;
    PluginWindowManager pluginWindows;
    Scheduler scheduler;
    CueController controller;
    std::unique_ptr<MidiTriggerRouter> midiRouter;
    std::unique_ptr<MidiInputService> midiInput;
    std::unique_ptr<remote::Service> remoteService;
    std::unique_ptr<remote::Window> remoteWindow;
    bool remoteInput = false; // suppress only focus changes caused by this remote dispatch
    std::atomic<bool> unsavedChanges { false };
    double ignorePluginChangesUntilMs = 0.0;
    std::map<juce::String, double> lastSaveBackupByPath;
    double nextAutoBackupMs = 0.0;
    bool showMode = false;
    std::atomic<bool> showModeFlag { false };   // the same, for readers off the message thread (the updater's callbacks)
    int windowScanCountdown = 0;
    /** 자동 레벨's loudness match: every audio cue measured once (a thread apart from playback), its gain to the target
        handed to the engine for its next start. */
    std::unique_ptr<LoudnessScan> loudnessScan;
    /** The matches for every audio cue of every list from what is measured so far (the rest is queued); off: none. */
    void refreshLoudnessMatches();
    int matchAudioCues = 0, matchMatched = 0, matchWaiting = 0;   // the last refresh's counts, for the 자동 레벨 dialog
    juce::int64 lastLoudnessSubBlockCount = 0;
    double lastLoudnessSubBlockMs = 0.0;
    bool autoStartOnOpenAllowed = true;
    juce::Uuid pendingStartOnOpenCue = juce::Uuid::null();   // resolved before waiting for the previous stop to settle
    double pendingStartOnOpenDeadlineMs = 0.0;
    void tryPendingStartOnOpen();
    void installEscapePolicy (juce::Component& root);

    struct CueClipboard
    {
        std::vector<Cue> cues;   // includes the live plugin states
        bool cut = false;        // eligible for one move, within this project
    };
    CueClipboard clipboard;
    juce::String lastSearch;
    std::function<void()> closeContinuation;
    double closeDeadlineMs = 0.0;
    juce::Uuid closeCueId = juce::Uuid::null();
    juce::Uuid autoLoadedId = juce::Uuid::null();   // the standby cue we loaded automatically (dropped when the playhead moves)
    juce::Component::SafePointer<juce::AlertWindow> discardDialog;
    juce::Component::SafePointer<juce::AlertWindow> updateSaveDialog;
    bool updateSavePending = false, discardForUpdate = false;
    std::unique_ptr<juce::AlertWindow> reopenDialog;
    std::optional<juce::String> notifiedFailedSession;

    juce::MenuBarComponent menuBar;
    TransportBar transport;
    ContainerTabs containerTabs;
    CueTable table;
    CueCartView cart;
    CueInspector inspector;
    ActiveCuesPanel activeCues;
    FooterBar footer;
    juce::TooltipWindow tooltipWindow { this, 700 };   // shows every setTooltip() in the main window (the footer diagnostics, the transport buttons)
    ModeToggle modeToggle;
    Palette::CachedShadow listShadow, activeShadow, inspectorShadow;
    juce::Rectangle<int> listCardBounds;
    std::unique_ptr<juce::FileChooser> chooser;
    bool dragOverWindow = false;
    bool activeCuesVisible = true;
    bool inspectorCollapsed = false;
    double inspectorFraction = 0.326, activeCuesFraction = 0.27;   // shares of the split areas: kept across window resizes
    int splitHeight = 0, splitWidth = 0, dragStartSize = 0;
    SplitDivider inspectorDivider { SplitDivider::Orientation::horizontal }, activeCuesDivider { SplitDivider::Orientation::vertical };

    void ensureInspectorShown();
    /** The gear next to the panic button: the project's two fade times (전체 페이드 정지 / 페이드아웃), each with presets and a typed value. */
    void showPanicSecondsMenu (juce::Point<int> screenPosition);
    void applyPanicSeconds (double seconds);
    void applyFadeOutSeconds (double seconds);
    std::unique_ptr<ManualWindow> manualWindow;   // made on first use, hidden on close
    std::unique_ptr<ActiveCuesWindow> activeCuesWindow;
    std::unique_ptr<YouTubeWindow> youtubeWindow;   // the same
    std::unique_ptr<PluginManagerWindow> pluginManagerWindow;   // the same (Ctrl+P)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

} // namespace gocue
