#include "app/Links.h"
#include "ui/MainComponent.h"

#include "ui/SplitLayout.h"

#include <algorithm>
#include <array>

#include "app/BackupManager.h"
#include "app/Commands.h"
#include "app/ShortcutCatalog.h"
#include "ui/MidiModalScope.h"
#include "app/ShortcutDisplay.h"
#include "app/UiScale.h"
#include "app/Updater.h"
#include "audio/CueFileInfo.h"
#include "model/CueNumbering.h"
#include "ui/AudioSettingsDialog.h"
#include "ui/CueMenuIcons.h"
#include "ui/PluginDialogs.h"
#include "ui/UiUtils.h"
#include "ui/PastePropertiesDialog.h"
#include "ui/PatchEditorDialog.h"
#include "ui/AutoLevelDialog.h"
#include "ui/WorkspaceSettingsDialog.h"

#include <map>
#include <set>
#include <utility>

namespace gocue
{

namespace
{
    void focusAlertEditor (juce::AlertWindow& alert, const juce::String& editorName);   // defined further down

    constexpr double pluginChangeGraceMs = 1500.0;
}

MainComponent::MainComponent (AudioEngine& e, AppSettings& s, juce::ApplicationCommandManager& cm)
    : engine (e),
      settings (s),
      commands (cm),
      controller (e, document, scheduler),
      menuBar (this),
      transport (cm),
      table (document.cues, e.getFormatManager(), cm),
      inspector (document, e, s, pluginWindows),
      activeCues (e, document.cues),
      containerTabs (document),
      cart (document.cues, e.getFormatManager())
{
    settings.onSaveSucceeded = [this] { notifiedFailedSession.reset(); };
    setWantsKeyboardFocus (true);

    addAndMakeVisible (menuBar);
    addAndMakeVisible (modeToggle);
    addAndMakeVisible (transport);
    addAndMakeVisible (table);
    addAndMakeVisible (inspector);
    addAndMakeVisible (activeCues);
    containerTabs.setStatusBar (footer);
    footer.attachAudioStatus (menuBar);

    inspectorFraction = settings.getInspectorFraction();
    inspectorCollapsed = settings.getInspectorCollapsed();
    activeCuesFraction = settings.getActiveCuesFraction();
    activeCuesVisible = ! settings.getActiveCuesCollapsed();

    inspectorDivider.onDragStart = [this] { dragStartSize = inspector.getHeight(); };
    inspectorDivider.onDrag = [this] (int delta)
    {
        inspectorFraction = SplitLayout::fractionFor (dragStartSize - delta, splitHeight, inspectorFraction);   // dragging up = taller inspector
        resized();
    };
    inspectorDivider.onDragEnd = [this] { settings.setInspectorFraction (inspectorFraction); };
    inspectorDivider.onToggle = [this] { commands.invokeDirectly (CommandIDs::toggleInspector, true); };
    addAndMakeVisible (inspectorDivider);

    activeCuesDivider.onDragStart = [this] { dragStartSize = activeCues.getWidth(); };
    activeCuesDivider.onDrag = [this] (int delta)
    {
        activeCuesFraction = SplitLayout::fractionFor (dragStartSize - delta, splitWidth, activeCuesFraction);   // dragging left = wider panel
        resized();
    };
    activeCuesDivider.onDragEnd = [this] { settings.setActiveCuesFraction (activeCuesFraction); };
    activeCuesDivider.onToggle = [this] { commands.invokeDirectly (CommandIDs::toggleActiveCues, true); };
    addAndMakeVisible (activeCuesDivider);

    controller.onStatus = [this] (const juce::String& message, bool isError) { transport.showStatus (message, isError); };
    controller.onGoRejected = [this] { transport.flashGoRejected(); };

    table.onFilesDropped = [this] (const juce::StringArray& files, int insertAt, int intoGroup) { addCuesFromFiles (files, insertAt, intoGroup); };
    table.onMoveRows = [this] (const std::vector<int>& rows, int insertIndex) { moveRows (rows, insertIndex); };
    table.onMoveRowsInto = [this] (const std::vector<int>& rows, int group) { moveRowsInto (rows, group); };
    table.onToggleCollapse = [this] (int index, bool collapsed) { document.cues.setCollapsed (index, collapsed); };

    // cue lists / carts
    addAndMakeVisible (containerTabs);
    addChildComponent (cart);
    containerTabs.onSelect = [this] (int index) { document.setActiveContainer (index); };
    containerTabs.onAddList = [this] { addContainer (false); };
    containerTabs.onAddCart = [this] { addContainer (true); };
    containerTabs.onRename = [this] (int index) { renameContainer (index); };
    containerTabs.onRemove = [this] (int index) { removeContainer (index); };
    containerTabs.onMoveTab = [this] (int from, int to) { moveContainer (from, to); };
    containerTabs.onToggleCart = [this] (int index) { toggleContainerCart (index); };
    containerTabs.onGridSize = [this] (int index) { setContainerGrid (index); };
    cart.onTrigger = [this] (const Cue& cue)
    {
        fireCartCue (cue.id);
    };
    cart.onFilesDropped = [this] (const juce::StringArray& files, int slot) { addCuesFromFiles (files, slot); };
    cart.onStop = [this] (const juce::Uuid& id) { stopCartCue (id); };
    table.isNumberTaken = [this] (const juce::String& number, const juce::Uuid& exceptId) { return document.isNumberTaken (number, exceptId); };
    document.onPatchesChanged = [this] { inspector.refreshDeviceDependent(); updateTransportStandby(); };   // output columns and next-cue metadata follow the patch
    document.onBeforeContainerSwitch = [this] { table.finishEditing(); inspector.finishEditing(); };   // a half-typed field belongs to the list that is leaving
    table.onEditCues = [this] (const std::vector<int>& rows, const juce::String& name, const std::function<void (Cue&)>& mutator)
    {
        editCues (rows, name, mutator);
    };
    table.onSetNumber = [this] (const juce::Uuid& id, const juce::String& number)
    {
        if (! showMode)
            document.setCueNumber (id, number);
    };
    table.onStatus = [this] (const juce::String& message) { transport.showStatus (message, false); };
    table.onEditNotes = [this] (int) { ensureInspectorShown(); inspector.showNotes(); };
    table.hasPlayed = [this] (const juce::Uuid& id) { return controller.hasPlayed (id); };
    transport.describeGroup = [this] (const Cue& groupCue) -> juce::String
    {
        const int index = document.cues.indexOf (groupCue.id);

        if (index < 0)
            return {};

        const int count = (int) document.cues.childrenOf (index).size();
        const double length = document.cues.effectiveLengthOf (index);
        juce::String text = ko ("자식 ") + juce::String (count) + ko ("개");

        if (length < 0.0)
            text << ko ("   길이 ") << juce::String::fromUTF8 ("\xE2\x88\x9E");
        else if (length > 0.0)
            text << ko ("   길이 ") << formatSeconds (length);

        return text;
    };

    transport.describeFadeTarget = [this] (const Cue& fadeCue) -> juce::String
    {
        int index = -1;
        const auto* list = document.listContaining (fadeCue.targetId(), &index);

        if (list == nullptr)
            return {};

        const auto& t = list->get (index);
        return juce::String::fromUTF8 ("\xE2\x86\x92 ") + (t.number.isNotEmpty() ? t.number + " " : "#" + juce::String (index + 1) + " ") + t.name;
    };
    transport.describePatch = [this] (const Cue& cue)
    {
        const auto& patch = document.patchForCue (cue);
        return patch.name + " (" + juce::String (patch.numCueOutputs) + ")";
    };
    table.onEditDuration = [this] (int) { ensureInspectorShown(); inspector.showTimeTab(); };

    inspector.onOpenPluginManager = [this] { showPluginManager(); };
    inspector.onCancelEdit = [this] { table.focusTable(); };
    inspector.onReturnFocus = [this] { table.focusTable(); };
    activeCues.onPauseRequested = [this] (const juce::Uuid& id, bool resume)
    {
        pauseActiveCue (id, resume);
    };
    activeCues.onStopRequested = [this] (const juce::Uuid& id)
    {
        stopActiveCue (id);
    };
    activeCues.onCancelWaitRequested = [this] (const juce::Uuid& id, WaitProgress::Kind kind, int startId) { cancelActiveWait (id, kind, startId); };
    activeCues.findCue = [this] (const juce::Uuid& id) { return document.findCueAnywhere (id); };   // a cue of another list runs too
    activeCues.onBigViewRequested = [this] { showActiveCuesWindow(); };
    table.findCue = activeCues.findCue;
    transport.onPanicSettings = [this] (juce::Point<int> screenPosition) { showPanicSecondsMenu (screenPosition); };
    inspector.onStatus = [this] (const juce::String& message, bool isError) { transport.showStatus (message, isError); };
    inspector.onPreview = [this] { controller.preview(); };
    inspector.onSeekPlay = [this] (double fileSeconds)
    {
        if (showMode)
            return;   // the waveform refuses the click itself in show mode (WaveformView); kept here for any other caller

        const auto* cue = document.cues.getSelected();

        if (cue == nullptr || ! cue->isAudio())
            return;

        const double length = cue->regionLength();
        const double offset = length > 0.0 ? juce::jlimit (0.0, length, fileSeconds - cue->regionStart())
                                           : juce::jmax (0.0, fileSeconds - cue->regionStart());
        AudioEngine::LiveState live;

        if (engine.getLiveState (cue->id, live))
            engine.seekToFileSeconds (cue->id, cue->regionStart() + offset);   // running: jump there, inside the current pass
        else
            controller.previewFrom (offset);                                   // otherwise play from there
    };
    inspector.onResetCue = [this] { controller.resetSelected(); };

    modeToggle.onShowModeChanged = [this] (bool mode) { setShowMode (mode); };
    // the menu bar's full screen button runs the same command as F11 and the Edit menu (after this click is done)
    modeToggle.onFullScreenClicked = [this] { commands.invokeDirectly (CommandIDs::toggleFullScreen, true); };
    transport.onLufsAverageSecondsChanged = [this] (int seconds) { settings.setLufsAverageSeconds (seconds); };
    // the standby cue's gain in the unit the inspector's gain button picks (dB or %), switched at once with it
    transport.onGainUnitChanged = [this] { updateTransportStandby(); };
    transport.bindGainUnit (inspector.getGainUnit());
    footer.onWarningsClicked = [this] { showWarnings(); };

    document.snapshotDecorator = [this] (Project& project) { captureLivePluginStates (project); };
    document.onSnapshotRestored = [this] (const ProjectSnapshot& snapshot, const Project& previous)
    {
        reconcileChainsAfterRestore (snapshot, previous);
    };

    engine.setChainListener (&pluginWindows);
    pluginWindows.onChainChanged = [this] (PluginChain& chain)
    {
        // Only chain edits notify synchronously here. Later editor knob changes don't belong to this step.
        if (document.isEditingChains())
        {
            if (&chain == &engine.getMasterChain())
                document.getHistory().recordChainEdit (juce::Uuid::null());
            else
                for (const auto& id : engine.getCueChainIds())
                    if (engine.findCueChain (id) == &chain)
                    {
                        document.getHistory().recordChainEdit (id);
                        break;
                    }
        }
        document.markDirty();
        inspector.pluginChainChanged (&chain);
        PluginDialogs::chainChanged (&chain);
        PatchEditorDialog::chainChanged (&chain);
    };

    document.cues.addListener (this);
    document.addListener (this);

    commands.registerAllCommandsForTarget (this);
    commands.setFirstCommandTarget (this);
    shortcuts = std::make_unique<ShortcutService> (commands, [this] (const juce::String& current, const juce::String& lastGood)
    {
        return settings.saveKeyboardShortcuts (current, lastGood) ? juce::Result::ok()
                                                                 : juce::Result::fail (ko ("단축키 설정을 저장하지 못했습니다."));
    });
    const auto shortcutRestore = shortcuts->restore (settings.getKeyboardShortcutsXml(), settings.getKeyboardShortcutsLastGoodXml());
    shortcuts->setInputStorage ([this] (const InputSettingsTransaction& transaction)
    { return settings.saveInputSettings (transaction) ? juce::Result::ok() : juce::Result::fail ("Could not save MIDI input settings"); });
    const auto midiRestore = shortcuts->restoreMidi (settings.getMidiShortcutsXml(), settings.getMidiShortcutsLastGoodXml());
    const auto inputRestore = shortcuts->restoreMidiInputs (settings.getMidiInputSettingsXml(), settings.getMidiInputSettingsLastGoodXml());
    if (midiRestore.message.isNotEmpty()) juce::Logger::writeToLog ("MIDI mappings: " + midiRestore.message);
    if (inputRestore.message.isNotEmpty()) juce::Logger::writeToLog ("MIDI inputs: " + inputRestore.message);
    if (shortcutRestore.message.isNotEmpty())
    {
        juce::Logger::writeToLog ("Shortcuts: " + shortcutRestore.message);
        transport.showStatus (ko ("단축키 설정을 읽지 못해 직전 정상 설정 또는 기본값을 사용합니다. 원문은 보존했습니다."), true);
    }
    panicHook = std::make_unique<PanicKeyHook> (*shortcuts, [this] (double timeMs, bool hardStop)
    {
        panicFromAnywhere (timeMs, hardStop);
    });
    ShortcutRouter::Callbacks input;
    input.context = [this] (ShortcutKeyContext& context)
    {
        document.forEachList ([&] (CueList& list)
        {
            for (const auto& cue : list.getAll())
                if (cue.hotkey.isNotEmpty())
                    context.cueHotkeys.push_back ({ cue.id.toString(), juce::KeyPress::createFromDescription (cue.hotkey), true, cue.armed });
        });
    };
    input.cueInput = [this] (const InputInvocation& invocation, bool repeat)
    {
        if (! repeat) controller.triggerCueById (juce::Uuid (invocation.id), invocation);
    };
    input.panic = [this] (double timeMs) { panicHook->fromJuce (timeMs); };
    input.requireGoKeyUp = [this] { return document.settings.requireKeyUp; };
    shortcutRouter = std::make_unique<ShortcutRouter> (*shortcuts, commands, std::move (input));
    shortcutRouter->activateDesktopRouting();
    shortcutRouter->attach (*this, ShortcutKeyContext::Window::main);
    MidiTriggerRouter::Callbacks midiCallbacks;
    midiCallbacks.context = [this] { return currentMidiContext (*this); };
    midiCallbacks.cue = [this] (const juce::Uuid& id, const InputInvocation& invocation) { controller.triggerCueById (id, invocation); };
    midiCallbacks.panic = [this] (double timeMs, bool hard) { panicFromAnywhere (timeMs, hard); };
    midiCallbacks.requireGoKeyUp = [this] { return document.settings.requireKeyUp; };
    midiRouter = std::make_unique<MidiTriggerRouter> (*shortcuts, commands, document, std::move (midiCallbacks));
    midiInput = std::make_unique<MidiInputService> (*shortcuts, midiRouter->inputCallbacks());
    remoteService = std::make_unique<remote::Service> (settings, document, remote::Service::Callbacks {
        [this] (uint64_t connection, const remote::Request& request, double time) { return performRemote (connection, request, time); },
        [this] (uint64_t connection) { releaseRemote (connection); }, [this] { return showMode; } });
    inspector.setShortcutService (*shortcuts, midiInput.get(), midiRouter.get());
    transport.setShortcutService (*shortcuts);
    footer.setShowMode (showMode, shortcuts.get());
    fullScreenChanged();   // the button's tooltip names the restored key from the start
    shortcuts->addListener (this);
    panicHook->beforeTimedDispatch = [this] (int vk, int modifiers, bool down, bool repeat, double timeMs)
    { shortcutRouter->prepareNativeEvent (vk, modifiers, down, repeat, timeMs); };
    if (const auto installed = panicHook->install(); installed.failed())
    {
        juce::Logger::writeToLog ("Panic hook: " + installed.getErrorMessage());
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, ko ("전체 정지 단축키"),
            ko ("키보드 훅을 설치하지 못했습니다. 전체 정지 단축키는 Enqueue의 JUCE 창 안에서만 동작합니다.\n")
                + installed.getErrorMessage(), ko ("확인"));
    }
    setApplicationCommandManagerToWatch (&commands);

    setSize (1100, 820);
    updateTransportStandby();
    engine.setPatches (document.patches, true);   // the default patch of the empty project
    loudnessScan = std::make_unique<LoudnessScan> (LoudnessScan::makeFormats(), settings.getLoudnessCacheFile());
    loudnessScan->onResults = [this] { refreshLoudnessMatches(); };
    startTimerHz (30);
    scheduler.startTicking (1);   // pre-waits, post-waits, auto-follows
    controller.getFadeRunner().startTicking (10);   // fade cues at 100 Hz
}

MainComponent::~MainComponent()
{
    remoteWindow.reset();
    remoteService.reset(); // release GO before the shortcut router / controller and close all sockets
    // the loudness scan first, before the engine whose formats it reads with: a read that does not return (a share that
    // stopped answering) is left to the process end - its results saved - rather than the thread killed mid-read
    if (loudnessScan != nullptr && ! loudnessScan->stopForExit (3000))
        static_cast<void> (loudnessScan.release());

    activeCuesWindow.reset();   // its panel refers to the engine, document and this command target
    settings.setLastSessionProject (document.getFile()); // best effort on shutdown: no notice or interruption
    settings.onSaveSucceeded = {};
    reopenDialog.reset();
    // Stop reception first, retaining queryable services through capture callbacks
    // and every UI owner that can still refresh or dismiss a learning callout.
    if (midiInput != nullptr) midiInput->shutdown();
    shortcuts->removeListener (this);
    shortcuts->cancelCapture();
    panicHook.reset();
    shortcutRouter.reset();
    scheduler.stopTicking();
    controller.cancelPending();
    stopTimer();
    pluginManagerWindow.reset();   // listens to the plugin host's known-plugin list: gone before the engine is
    PluginDialogs::closeAll();
    WorkspaceSettingsDialog::closeIfOpen();
    inspector.detachShortcutService();
    midiInput.reset();
    midiRouter.reset();
    AudioSettingsDialog::closeIfOpen();
    PatchEditorDialog::closeIfOpen();   // references the document, engine and plugin windows: before they go
    AutoLevelDialog::closeIfOpen();
    pluginWindows.closeAll();
    engine.setChainListener (nullptr);
    document.removeListener (this);
    document.cues.removeListener (this);
    commands.setFirstCommandTarget (nullptr);
}

void MainComponent::resized()
{
    auto area = getLocalBounds();
    auto menuArea = area.removeFromTop (Palette::menuBarHeight);
    modeToggle.setBounds (menuArea.removeFromRight (modeToggle.getIdealWidth()));
    menuBar.setBounds (menuArea);
    int menuEnd = 0;
    const auto menuNames = getMenuBarNames();
    for (int i = 0; i < menuNames.size(); ++i)
        menuEnd += menuBar.getLookAndFeel().getMenuBarItemWidth (menuBar, i, menuNames[i]);
    // ModeToggle's first button starts 12px inside its bounds: leave 16px before that button.
    const int audioLeft = juce::jmin (menuArea.getWidth(), menuEnd + 16);
    footer.setAudioBounds ({ audioLeft, 3, juce::jmax (0, menuArea.getWidth() + Palette::gap - 16 - audioLeft), 26 });
    area.reduce (Palette::gap, Palette::gap);
    transport.setBounds (area.removeFromTop (Palette::transportHeight));
    area.removeFromTop (Palette::gap);

    // below the transport: [ cue list | active cues ] over a divider over the inspector. The two secondary panes
    // take a share of the area (not a fixed size), so a resized window keeps the proportions.
    splitHeight = area.getHeight();
    const int inspectorH = SplitLayout::inspectorHeight (splitHeight, inspectorFraction, inspectorCollapsed, SplitDivider::thickness);
    inspector.setVisible (! inspectorCollapsed);
    inspector.setBounds (area.removeFromBottom (inspectorH));
    inspectorDivider.setCollapsed (inspectorCollapsed);
    inspectorDivider.setBounds (area.removeFromBottom (SplitDivider::thickness));

    splitWidth = area.getWidth();
    const int activeW = SplitLayout::activeCuesWidth (splitWidth, activeCuesFraction, ! activeCuesVisible, SplitDivider::thickness);
    activeCues.setVisible (activeCuesVisible);
    activeCues.setBounds (area.removeFromRight (activeW));
    activeCuesDivider.setCollapsed (! activeCuesVisible);
    activeCuesDivider.setBounds (area.removeFromRight (SplitDivider::thickness));

    listCardBounds = area;
    listShadow.resize (listCardBounds);
    activeShadow.resize (activeCues.getBounds());
    inspectorShadow.resize (inspector.getBounds());
    area.reduce (1, 1);
    containerTabs.setBounds (area.removeFromTop (ContainerTabs::height));
    table.setBounds (area);
    cart.setBounds (area);
}

void MainComponent::shortcutsChanged()
{
    juce::PopupMenu::dismissAllActiveMenus();
    transport.refreshShortcutHints();
    updateTransportStandby();
    footer.setShowMode (showMode, shortcuts.get());
    fullScreenChanged();   // the button's tooltip names the current key
    menuItemsChanged();
}

void MainComponent::fullScreenChanged()
{
    const bool hasKey = shortcuts != nullptr && ! shortcuts->getKeys (CommandIDs::toggleFullScreen).isEmpty();   // none: no "(미지정)"
    modeToggle.setFullScreen (isFullScreenActive && isFullScreenActive(),
                              hasKey ? ShortcutDisplay::currentKeys (shortcuts.get(), CommandIDs::toggleFullScreen) : juce::String());
    commands.commandStatusChanged();
}

void MainComponent::showPanicSecondsMenu (juce::Point<int> screenPosition)
{
    // the project's two fade times, one submenu each: 전체 페이드 정지 (Esc) and 페이드아웃 (F) - presets, and a typed value
    const double panicNow = document.settings.panicSeconds;
    const double fadeNow = document.settings.fadeOutSeconds;
    const std::array<double, 6> presets { 0.5, 1.0, 2.0, 3.0, 5.0, 10.0 };
    const std::array<double, 7> panicPresets { 0.0, 0.5, 1.0, 2.0, 3.0, 5.0, 10.0 };   // 0 = no fade, cut (gom 2026-11-26)
    auto secondsText = [] (double s) { return secondsLabel (s); };   // "1초", "0.5초", "0.25초" - the same text as the buttons and the status line
    auto panicText = [] (double s) { return WorkspaceSettings::panicSecondsLabel (s); };   // the same, and 0 = "0초 (컷)"

    juce::PopupMenu panic;
    panic.addSectionHeader (ShortcutDisplay::currentKeys (shortcuts.get(), CommandIDs::panicAll) + ko (": 재생 중인 모든 큐가 페이드아웃되는 시간"));

    for (size_t i = 0; i < panicPresets.size(); ++i)
        panic.addItem ((int) i + 1, panicText (panicPresets[i]), true, std::abs (panicNow - panicPresets[i]) < 0.001);

    panic.addSeparator();
    panic.addItem (100, ko ("직접 입력... (지금 ") + panicText (panicNow) + ")");

    juce::PopupMenu fade;
    fade.addSectionHeader (ShortcutDisplay::currentKeys (shortcuts.get(), CommandIDs::fadeOutSelected) + ko (": 대상 큐(선택 큐, 재생 중이 아니면 최근 재생 큐)가 페이드아웃되는 시간"));

    for (size_t i = 0; i < presets.size(); ++i)
        fade.addItem (200 + (int) i + 1, secondsText (presets[i]), true, fadeNow > 0.0 && std::abs (fadeNow - presets[i]) < 0.001);

    fade.addSeparator();
    fade.addItem (300, ko ("큐마다 정한 정지 페이드 사용"), true, fadeNow <= 0.0);
    fade.addItem (301, ko ("직접 입력... (지금 ") + (fadeNow > 0.0 ? secondsText (fadeNow) : ko ("큐별")) + ")");

    juce::PopupMenu menu;
    menu.addSubMenu (ko ("전체 페이드 정지 (") + ShortcutDisplay::currentKeys (shortcuts.get(), CommandIDs::panicAll) + ko (") · ") + panicText (panicNow), panic);
    menu.addSubMenu (ko ("페이드아웃 (") + ShortcutDisplay::currentKeys (shortcuts.get(), CommandIDs::fadeOutSelected) + ko (") · ") + (fadeNow > 0.0 ? secondsText (fadeNow) : ko ("큐별")), fade);

    juce::Component::SafePointer<MainComponent> safeThis (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea ({ screenPosition.x, screenPosition.y, 1, 1 }),
                        [safeThis, presets, panicPresets, panicNow, fadeNow] (int result)
    {
        if (safeThis == nullptr || result == 0)
            return;

        if (result >= 1 && result <= (int) panicPresets.size())
        {
            safeThis->applyPanicSeconds (panicPresets[(size_t) result - 1]);
            return;
        }

        if (result >= 201 && result <= 200 + (int) presets.size())
        {
            safeThis->applyFadeOutSeconds (presets[(size_t) result - 201]);
            return;
        }

        if (result == 300)
        {
            safeThis->applyFadeOutSeconds (0.0);
            return;
        }

        const bool forPanic = result == 100;
        auto* alert = new juce::AlertWindow (forPanic ? ko ("전체 페이드 정지 시간") : ko ("페이드아웃 시간"),
                                             forPanic ? ShortcutDisplay::currentKeys (safeThis->shortcuts.get(), CommandIDs::panicAll) + ko ("를 눌렀을 때 전체 페이드아웃 시간 (초, 0 = 즉시 정지)")
                                                      : ShortcutDisplay::currentKeys (safeThis->shortcuts.get(), CommandIDs::fadeOutSelected) + ko ("를 눌렀을 때 대상 큐 페이드아웃 시간 (초, 0 = 큐별)"),
                                             juce::MessageBoxIconType::NoIcon);
        alert->addTextEditor ("seconds", plainSeconds (forPanic ? panicNow : fadeNow), ko ("초"));
        alert->addButton (ko ("확인"), 1, juce::KeyPress (juce::KeyPress::returnKey));
        alert->addButton (ko ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
        auto seconds = std::make_shared<std::optional<double>>();
        alert->getButton (0)->onClick = [alert, seconds]
        {
            if (! alert->isCurrentlyModal()) return;
            *seconds = parseSeconds (alert->getTextEditorContents ("seconds"));
            if (! seconds->has_value())
            {
                alert->setMessage (ko ("초를 숫자로 입력하세요 (예: 1.5)"));
                return;
            }
            alert->exitModalState (1);
        };
        ShortcutRouter::watchWindow (alert);
        alert->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, seconds, forPanic] (int r)
        {
            if (safeThis == nullptr || r != 1 || ! seconds->has_value())
                return;

            if (forPanic)
                safeThis->applyPanicSeconds (**seconds);
            else
                safeThis->applyFadeOutSeconds (**seconds);
        }), true);
        focusAlertEditor (*alert, "seconds");
    });
}

void MainComponent::applyPanicSeconds (double seconds)
{
    auto updated = document.settings;
    // a positive value never rounds down to 0 (= 즉시 정지) when it is shown and re-edited with two decimals
    updated.panicSeconds = seconds > 0.0 ? juce::jlimit (0.01, WorkspaceSettings::maxPanicSeconds, seconds) : 0.0;
    document.setSettings (updated);
    const double applied = document.settings.panicSeconds;   // as kept (sanitised)
    transport.setPanicSeconds (applied);
    transport.showStatus (ko ("전체 페이드 정지 시간: ") + WorkspaceSettings::panicSecondsLabel (applied), false);
}

void MainComponent::applyFadeOutSeconds (double seconds)
{
    auto updated = document.settings;
    // a positive value never rounds down to 0 (= 큐별) when it is shown and re-edited with two decimals
    updated.fadeOutSeconds = seconds > 0.0 ? juce::jlimit (0.01, WorkspaceSettings::maxFadeOutSeconds, seconds) : 0.0;
    document.setSettings (updated);
    const double applied = document.settings.fadeOutSeconds;   // as kept (sanitised)
    transport.setFadeOutSeconds (applied);
    transport.showStatus (applied > 0.0 ? ko ("페이드아웃 시간: ") + secondsLabel (applied)
                                        : ko ("페이드아웃: 큐마다 정한 정지 페이드"), false);
}

void MainComponent::ensureInspectorShown()
{
    if (! inspectorCollapsed)
        return;

    inspectorCollapsed = false;
    settings.setInspectorCollapsed (false);
    resized();
    commands.commandStatusChanged();
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (Palette::background);
    // Draw shadows in the parent so they can extend into the gaps between the existing components.
    listShadow.draw (g);
    if (activeCues.isVisible())
        activeShadow.draw (g);
    if (inspector.isVisible())
        inspectorShadow.draw (g);
    Palette::drawCard (g, listCardBounds);
    if (activeCues.isVisible())
        Palette::drawCard (g, activeCues.getBounds());
    if (inspector.isVisible())
        Palette::drawCard (g, inspector.getBounds());
}

void MainComponent::paintOverChildren (juce::Graphics& g)
{
    Palette::finishCard (g, listCardBounds);
    if (activeCues.isVisible())
        Palette::finishCard (g, activeCues.getBounds());
    if (inspector.isVisible())
        Palette::finishCard (g, inspector.getBounds());
    if (dragOverWindow)
    {
        g.setColour (Palette::standby);
        g.drawRect (getLocalBounds(), 3);
    }
}

//==============================================================================
bool MainComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
        if (juce::File (path).hasFileExtension (ProjectSerializer::openableExtensions))
            return true;

    return ! showMode && containsAudioOrFolder (engine.getFormatManager(), files);
}

void MainComponent::fileDragEnter (const juce::StringArray& files, int, int)
{
    dragOverWindow = true;
    repaint();
    transport.showStatus (ko ("파일 드래그 감지 (창): ") + juce::String (files.size()) + ko ("개"), false);
}

void MainComponent::fileDragExit (const juce::StringArray&)
{
    dragOverWindow = false;
    repaint();
}

void MainComponent::filesDropped (const juce::StringArray& files, int, int)
{
    dragOverWindow = false;
    repaint();

    for (const auto& path : files)
    {
        const juce::File file (path);

        if (file.existsAsFile() && file.hasFileExtension (ProjectSerializer::openableExtensions))
        {
            confirmReplaceProjectThen ([this, file] { openProjectFile (file); });
            return;
        }
    }

    if (showMode)
        return;

    const auto audioFiles = collectAudioFiles (engine.getFormatManager(), files);

    if (! audioFiles.isEmpty())
        addCuesFromFiles (audioFiles, -1);
}

//==============================================================================
juce::ApplicationCommandTarget* MainComponent::getNextCommandTarget()
{
    return juce::JUCEApplication::getInstance();
}

void MainComponent::getAllCommands (juce::Array<juce::CommandID>& ids)
{
    ids.addArray (CommandIDs::getAllMainCommands());
}

void MainComponent::getCommandInfo (juce::CommandID commandID, juce::ApplicationCommandInfo& result)
{
    const bool hasSelection = document.cues.getSelected() != nullptr;
    const bool canEdit = ! showMode;
    const auto& selectedRows = document.cues.getSelectedIndices();
    const int firstSelected = selectedRows.empty() ? -1 : selectedRows.front();
    const int lastSelected = selectedRows.empty() ? -1 : selectedRows.back();
    ShortcutCatalog::get().getCommandInfo (commandID, result);

    switch (commandID)
    {
        case CommandIDs::preview:
            result.setActive (hasSelection);
            break;

        case CommandIDs::auditionPreview:
            result.setActive (hasSelection);
            break;

        case CommandIDs::toggleAlwaysAudition:
            result.setTicked (document.settings.alwaysAudition);
            break;

        case CommandIDs::loadCue:
            result.setActive (hasSelection);
            break;

        case CommandIDs::loadToTime:
            result.setActive (hasSelection);
            break;

        case CommandIDs::resetCue:
            result.setActive (hasSelection);
            break;

        case CommandIDs::addCue:
            result.setActive (canEdit);
            break;

        case CommandIDs::addFadeCue:
            result.setActive (canEdit);
            break;

        case CommandIDs::addFadeOutCue:
        case CommandIDs::addVolumeCue:
            result.setActive (canEdit);
            break;

        case CommandIDs::addDevampCue:
            result.setActive (canEdit);
            break;

        case CommandIDs::addGroupCue:
            result.setActive (canEdit && ! document.isActiveCart());   // a cart is flat
            break;

        case CommandIDs::groupSelectedCues:
            result.setActive (canEdit && document.cues.getSelectedIndex() >= 0 && ! document.isActiveCart());
            break;

        case CommandIDs::ungroupSelected:
            result.setActive (canEdit && document.cues.getSelected() != nullptr && document.cues.getSelected()->isGroup());
            break;

        case CommandIDs::addControlCue:
            result.setActive (canEdit);
            break;

        case CommandIDs::addWaitCue:
            result.setActive (canEdit);
            break;

        case CommandIDs::addMicCue:
            result.setActive (canEdit);
            break;

        case CommandIDs::addMemoCue:
            result.setActive (canEdit);
            break;

        case CommandIDs::addCueList:
            result.setActive (canEdit);
            break;

        case CommandIDs::addCart:
            result.setActive (canEdit);
            break;

        case CommandIDs::nextContainer:
            result.setActive (document.getNumContainers() > 1 && canEdit);   // show mode: the GO target list stays
            break;

        case CommandIDs::previousContainer:
            result.setActive (document.getNumContainers() > 1 && canEdit);   // show mode: the GO target list stays
            break;

        case CommandIDs::renameContainer:
            result.setActive (canEdit);
            break;

        case CommandIDs::removeContainer:
            result.setActive (canEdit && document.getNumContainers() > 1);
            break;

        case CommandIDs::toggleSequenceRecording:
            result.shortName = controller.isRecording() ? ko ("시퀀스 녹음 정지 (") + juce::String (controller.getNumRecorded()) + ko ("개 기록됨)") : ko ("시퀀스 녹음 시작...");
            result.setActive (canEdit || controller.isRecording());
            result.setTicked (controller.isRecording());
            break;

        case CommandIDs::revertFade:
            result.setActive (controller.getFadeRunner().canRevert());
            break;

        case CommandIDs::fetchFadeLevels:
            result.setActive (canEdit && hasSelection && document.cues.getSelected()->isFade());
            break;

        case CommandIDs::removeCue:
            result.shortName = selectedRows.size() > 1 ? ko ("큐 삭제 (") + juce::String (selectedRows.size()) + ")" : ko ("큐 삭제");
            result.setActive (canEdit && hasSelection);
            break;

        case CommandIDs::duplicateCue:
            result.setActive (canEdit && hasSelection);
            break;

        case CommandIDs::moveCueUp:
            result.setActive (canEdit && firstSelected > 0);
            break;

        case CommandIDs::moveCueDown:
            result.setActive (canEdit && hasSelection && lastSelected < document.cues.size() - 1);
            break;

        case CommandIDs::selectAll:
            result.setActive (! document.cues.isEmpty());
            break;

        case CommandIDs::copyCues:
            result.shortName = selectedRows.size() > 1 ? ko ("큐 복사 (") + juce::String (selectedRows.size()) + ")" : ko ("큐 복사");
            result.setActive (hasSelection);
            break;

        case CommandIDs::cutCues:
            result.shortName = selectedRows.size() > 1 ? ko ("큐 잘라내기 (") + juce::String (selectedRows.size()) + ")" : ko ("큐 잘라내기");
            result.setActive (canEdit && hasSelection);
            break;

        case CommandIDs::pasteCues:
        {
            const auto count = document.isActiveCart()
                ? (size_t) std::count_if (clipboard.cues.begin(), clipboard.cues.end(), [] (const Cue& c) { return ! c.isGroup(); })
                : clipboard.cues.size();
            result.shortName = count > 1 ? ko ("큐 붙여넣기 (") + juce::String (count) + ")" : ko ("큐 붙여넣기");
            result.setActive (canEdit && count > 0);
            break;
        }

        case CommandIDs::pasteCueProperties:
            result.setActive (canEdit && hasSelection && ! clipboard.cues.empty());
            break;

        case CommandIDs::find:
            result.setActive (! document.cues.isEmpty());
            break;

        case CommandIDs::findNext:
            result.setActive (lastSearch.isNotEmpty() && ! document.cues.isEmpty());
            break;

        case CommandIDs::saveCueTemplate:
            result.setActive (canEdit && hasSelection && document.cues.getSelected()->isAudio());
            break;

        case CommandIDs::clearCueTemplate:
            result.setActive (canEdit && document.settings.hasCueTemplate);
            break;

        case CommandIDs::renumber:
            result.setActive (canEdit && hasSelection);
            break;

        case CommandIDs::deleteNumbers:
            result.setActive (canEdit && hasSelection);
            break;

        case CommandIDs::findMissingFiles:
            result.setActive (canEdit && countBrokenCues() > 0);
            break;

        case CommandIDs::newProject:
            result.setActive (canEdit);   // show mode: the project, devices, patches, plugins and updates are locked
            break;

        case CommandIDs::openProject:
            result.setActive (canEdit);   // show mode: the project, devices, patches, plugins and updates are locked
            break;

        case CommandIDs::workspaceSettings:
            result.setActive (canEdit);   // show mode: the project, devices, patches, plugins and updates are locked
            break;

        case CommandIDs::uiScale100:
        case CommandIDs::uiScale110:
        case CommandIDs::uiScale125:
        case CommandIDs::uiScale150:
        {
            // 설정 > 글씨·화면 크기: one entry per choice; the saved choice is ticked, and when the display could not
            // take it (or safe mode started at 100%) that entry says what is in force
            const int percent = UiScale::allowedPercents[commandID - CommandIDs::uiScale100];
            const int saved = settings.getUiScalePercent();
            const int inForce = UiScale::currentPercent();
            auto name = juce::String (percent) + "%" + (percent == UiScale::defaultPercent ? ko (" (기본)") : juce::String());

            if (percent == saved && inForce != saved)
                name << ko ("   — 지금은 ") << inForce << ko ("% (화면이 작거나 안전 모드)");
            result.shortName = name;
            result.setTicked (percent == saved);
            result.setActive (canEdit);   // show mode: the layout stays put during the show
            break;
        }

        case CommandIDs::reopenLastProjectAsk:
        case CommandIDs::reopenLastProjectAlways:
        case CommandIDs::reopenLastProjectNever:
            result.setTicked (settings.getReopenLastProjectPolicy()
                             == reopenLastProjectPolicies[commandID - CommandIDs::reopenLastProjectAsk]);
            result.setActive (canEdit);
            break;

        case CommandIDs::toggleSpaceBarPlayPause:
            result.setTicked (settings.getSpaceBarPlayPause());
            result.setActive (canEdit);   // show mode: locked like the other 설정 choices
            break;

        case CommandIDs::undo:
            result.shortName = document.canUndo() ? ko ("실행 취소: ") + document.getUndoName() : ko ("실행 취소");
            result.setActive (canEdit && document.canUndo());
            break;

        case CommandIDs::redo:
            result.shortName = document.canRedo() ? ko ("다시 실행: ") + document.getRedoName() : ko ("다시 실행");
            result.setActive (canEdit && document.canRedo());
            break;

        case CommandIDs::remoteToggle:
            result.setTicked (remoteService != nullptr && remoteService->isEnabled());
            break;

        case CommandIDs::toggleShowMode:
            result.shortName = showMode ? ko ("편집 모드로") : ko ("쇼 모드로 (편집 잠금)");
            break;

        case CommandIDs::toggleActiveCues:
            result.shortName = activeCuesVisible ? ko ("활성 큐 패널 접기") : ko ("활성 큐 패널 펴기");
            break;

        case CommandIDs::toggleInspector:
            result.shortName = inspectorCollapsed ? ko ("인스펙터 펴기") : ko ("인스펙터 접기");
            break;

        case CommandIDs::toggleFullScreen:   // the same words as the menu bar's button
            result.shortName = isFullScreenActive && isFullScreenActive() ? ko ("전체 화면 종료") : ko ("전체 화면");
            result.setActive (onToggleFullScreen != nullptr);
            break;

        case CommandIDs::audioSettings:
            result.setActive (canEdit);   // show mode: the project, devices, patches, plugins and updates are locked
            break;

        case CommandIDs::audioPatches:
            result.setActive (canEdit);   // show mode: the project, devices, patches, plugins and updates are locked
            break;

        case CommandIDs::autoLevelSettings:
            result.setActive (canEdit);
            result.setTicked (document.settings.autoLevelEnabled);
            break;

        case CommandIDs::pluginManager:
            result.setActive (canEdit);   // show mode: the project, devices, patches, plugins and updates are locked
            break;

        case CommandIDs::masterInserts:
            result.setActive (canEdit);   // show mode: the project, devices, patches, plugins and updates are locked
            break;

        case CommandIDs::checkForUpdates:
            result.setActive (canEdit && Updater::isAvailable());   // show mode: no update UI during a show
            break;

        case CommandIDs::feedbackChat:
            result.setActive (juce::String (Links::feedbackChat).isNotEmpty());
            break;

        default:
            break;
    }
}

bool MainComponent::perform (const InvocationInfo& info)
{
    if (shortcuts->isCapturing() && ! (info.commandID == CommandIDs::go && ! info.isKeyDown && shortcuts->currentInvocation() != nullptr))
        return true;

    const auto* input = shortcuts->currentInvocation();
    const bool midi = input != nullptr && input->kind == InputKind::midi;
    const bool remote = input != nullptr && input->kind == InputKind::remote;
    const bool physical = midi || remote || info.invocationMethod == InvocationInfo::fromKeyPress;
    // 설정 > 스페이스바 재생/일시정지: a plain Space key only - the GO button, MIDI and Alt+Space stay what they were
    const bool spaceBarPlayPause = settings.getSpaceBarPlayPause() && ! midi
                                   && info.invocationMethod == InvocationInfo::fromKeyPress
                                   && info.keyPress.isKeyCode (juce::KeyPress::spaceKey)
                                   && ! info.keyPress.getModifiers().isAnyModifierKeyDown();
    switch (info.commandID)
    {
        case CommandIDs::go:
            if (physical && ! info.isKeyDown)
            {
                if (shortcuts->activations().consumeRelease())
                    controller.goKeyReleased();
            }
            else
            {
                controller.go (false, input != nullptr ? input->observedTimeMs * 0.001 : -1.0, spaceBarPlayPause);
                if (! midi && ! remote && (info.invocationMethod != InvocationInfo::fromKeyPress
                    || (info.originatingComponent != nullptr && isParentOf (info.originatingComponent))))
                    table.focusTable();
                if (! physical && ! shortcutRouter->anyGoKeyHeld())
                    controller.goKeyReleased();
            }
            break;

        case CommandIDs::pauseToggle:
            if (spaceBarPlayPause)
            {
                // Space moved onto 일시정지 / 재개 in the shortcut settings: the same play / pause / resume as on GO.
                // This command gets no key-up callback: Space joins the held GO keys until it is really up, so "release
                // the GO key first" opens once every GO key - Space and the others, whichever comes up first - is up.
                if (input != nullptr)
                    shortcuts->activations().hold (input->token);
                controller.go (false, input != nullptr ? input->observedTimeMs * 0.001 : -1.0, true);
                releaseGoWhenSpaceUp = true;
                break;
            }
            if (! controller.togglePause())
                transport.showStatus (ko ("재생 중인 큐가 없습니다"), false);
            break;

        case CommandIDs::fadeOutSelected:
            controller.fadeOutTarget();
            break;

        case CommandIDs::remoteToggle:
            remoteService->setEnabled (! remoteService->isEnabled());
            commands.commandStatusChanged();
            break;
        case CommandIDs::remoteShow:
            showRemoteWindow();
            break;
        case CommandIDs::remoteNewKey:
            confirmRemoteNewKey();
            break;

        case CommandIDs::panicAll:
            // Keyboard panic belongs exclusively to PanicKeyHook (or its router
            // fallback). This applies to every mapping, including an empty list.
            if (info.invocationMethod != InvocationInfo::fromKeyPress)
                panicHook->fromUi (juce::Time::getMillisecondCounterHiRes());
            break;

        case CommandIDs::hardStopAll:
            controller.hardStopAll();
            break;

        case CommandIDs::preview:
            controller.preview();
            break;

        case CommandIDs::auditionGo:
            controller.go (true, input != nullptr ? input->observedTimeMs * 0.001 : -1.0);
            controller.goKeyReleased();
            if (! midi) table.focusTable();
            break;

        case CommandIDs::auditionPreview:
            controller.preview (true);
            break;

        case CommandIDs::toggleAlwaysAudition:
        {
            auto s = document.settings;
            s.alwaysAudition = ! s.alwaysAudition;
            document.setSettings (s);
            transport.setAuditionMode (s.alwaysAudition);
            commands.commandStatusChanged();
            transport.showStatus (s.alwaysAudition ? ko ("항상 오디션: 켜짐") : ko ("항상 오디션: 꺼짐"), false);
            break;
        }

        case CommandIDs::loadCue:
            controller.loadSelected (0.0);
            break;

        case CommandIDs::loadToTime:
            showLoadToTimeDialog();
            break;

        case CommandIDs::resetCue:
            controller.resetSelected();
            break;

        case CommandIDs::resetAll:
            controller.resetAll();
            break;

        case CommandIDs::addCue:
            addCueViaDialog();
            break;

        case CommandIDs::addFadeCue:
            addFadeCue();
            break;

        case CommandIDs::addFadeOutCue:
            addFadeOutCue();
            break;

        case CommandIDs::addVolumeCue:
            addFadeCueOfMode (FadeMode::volume);
            break;

        case CommandIDs::addDevampCue:
            addDevampCue();
            break;

        case CommandIDs::addGroupCue:
            if (! document.isActiveCart())
                addGroupCue();
            break;

        case CommandIDs::groupSelectedCues:
            if (! document.isActiveCart())
                groupSelectedCues();
            break;

        case CommandIDs::ungroupSelected:
            ungroupSelected();
            break;

        case CommandIDs::collapseAllGroups:
            setAllGroupsCollapsed (true);
            break;

        case CommandIDs::addControlCue:
            addControlCue (ControlKind::start);
            break;

        case CommandIDs::addWaitCue:
            addControlCue (ControlKind::wait);
            break;

        case CommandIDs::addMicCue:
            addMicCue();
            break;

        case CommandIDs::addMemoCue:
            addControlCue (ControlKind::memo);
            break;

        case CommandIDs::toggleSequenceRecording:
            toggleSequenceRecording();
            break;

        case CommandIDs::addCueList:
            addContainer (false);
            break;

        case CommandIDs::addCart:
            addContainer (true);
            break;

        case CommandIDs::nextContainer:
            if (showMode)
                break;   // the GO target does not change during a show

            document.setActiveContainer ((document.getActiveContainer() + 1) % juce::jmax (1, document.getNumContainers()));
            break;

        case CommandIDs::previousContainer:
            if (showMode)
                break;   // the GO target does not change during a show

            document.setActiveContainer ((document.getActiveContainer() + document.getNumContainers() - 1) % juce::jmax (1, document.getNumContainers()));
            break;

        case CommandIDs::renameContainer:
            renameContainer (document.getActiveContainer());
            break;

        case CommandIDs::removeContainer:
            removeContainer (document.getActiveContainer());
            break;

        case CommandIDs::expandAllGroups:
            setAllGroupsCollapsed (false);
            break;

        case CommandIDs::fetchFadeLevels:
            inspector.fetchFadeLevelsFromTarget();
            break;

        case CommandIDs::revertFade:
            if (controller.getFadeRunner().revertLast())
                transport.showStatus (ko ("페이드 되돌림"), false);
            else
                transport.showStatus (ko ("되돌릴 페이드가 없습니다 (대상이 재생 중이어야 합니다)"), true);
            break;

        case CommandIDs::removeCue:
            removeSelectedCues();
            break;

        case CommandIDs::duplicateCue:
            duplicateSelectedCue();
            break;

        case CommandIDs::moveCueUp:
            moveSelection (-1);
            break;

        case CommandIDs::moveCueDown:
            moveSelection (1);
            break;

        case CommandIDs::selectAll:
            document.cues.selectAll();
            break;

        case CommandIDs::copyCues:
            copySelectedCues();
            break;

        case CommandIDs::cutCues:
            cutSelectedCues();
            break;

        case CommandIDs::pasteCues:
            pasteCues();
            break;

        case CommandIDs::pasteCueProperties:
            pasteCueProperties();
            break;

        case CommandIDs::find:
            showFindDialog();
            break;

        case CommandIDs::findNext:
            findNext (false);
            break;

        case CommandIDs::saveCueTemplate:
            saveCueTemplate();
            break;

        case CommandIDs::clearCueTemplate:
            clearCueTemplate();
            break;

        case CommandIDs::renumber:
            showRenumberDialog();
            break;

        case CommandIDs::deleteNumbers:
            deleteNumbersOfSelection();
            break;

        case CommandIDs::findMissingFiles:
            findMissingFiles();
            break;

        case CommandIDs::newProject:
            confirmReplaceProjectThen ([this] { newProject(); });
            break;

        case CommandIDs::openProject:
            confirmReplaceProjectThen ([this] { openProjectViaDialog(); });
            break;

        case CommandIDs::saveProject:
            saveProject (false);
            break;

        case CommandIDs::saveProjectAs:
            saveProject (true);
            break;

        case CommandIDs::workspaceSettings:
            WorkspaceSettingsDialog::show (document, *shortcuts, this, midiInput.get(), midiRouter.get());
            break;

        case CommandIDs::uiScale100:
        case CommandIDs::uiScale110:
        case CommandIDs::uiScale125:
        case CommandIDs::uiScale150:
        {
            const int percent = UiScale::allowedPercents[info.commandID - CommandIDs::uiScale100];
            settings.setUiScalePercent (percent);   // the choice is kept even when the display takes less of it now
            applyUiScale (percent);
            break;
        }

        case CommandIDs::reopenLastProjectAsk:
        case CommandIDs::reopenLastProjectAlways:
        case CommandIDs::reopenLastProjectNever:
            applyReopenLastProjectPolicy (reopenLastProjectPolicies[info.commandID - CommandIDs::reopenLastProjectAsk]);
            break;

        case CommandIDs::toggleSpaceBarPlayPause:
        {
            const bool on = ! settings.getSpaceBarPlayPause();
            settings.setSpaceBarPlayPause (on);
            commands.commandStatusChanged();
            updateTransportStandby();   // the list's key hint names what Space does now
            transport.showStatus (on ? ko ("스페이스바 재생/일시정지: 켜짐") : ko ("스페이스바 재생/일시정지: 꺼짐"), false);
            break;
        }

        case CommandIDs::undo:
            if (document.undo())
                transport.showStatus (ko ("실행 취소"), false);
            break;

        case CommandIDs::redo:
            if (document.redo())
                transport.showStatus (ko ("다시 실행"), false);
            break;

        case CommandIDs::toggleShowMode:
            setShowMode (! showMode);
            break;

        case CommandIDs::toggleActiveCues:
            activeCuesVisible = ! activeCuesVisible;
            settings.setActiveCuesCollapsed (! activeCuesVisible);
            resized();
            commands.commandStatusChanged();
            break;

        case CommandIDs::showActiveCuesWindow:
            showActiveCuesWindow();
            break;

        case CommandIDs::toggleInspector:
            inspectorCollapsed = ! inspectorCollapsed;
            settings.setInspectorCollapsed (inspectorCollapsed);
            resized();
            commands.commandStatusChanged();
            break;

        case CommandIDs::toggleFullScreen:
            if (onToggleFullScreen)
            {
                onToggleFullScreen();
                if (document.isActiveCart())
                    cart.grabKeyboardFocus();
                else
                    table.focusTable();
                fullScreenChanged();
            }
            break;

        case CommandIDs::audioSettings:
            AudioSettingsDialog::show (engine.getDeviceManager(), this);
            break;

        case CommandIDs::audioPatches:
            PatchEditorDialog::show (document, engine, pluginWindows, [this] { showPluginManager(); }, this);
            break;

        case CommandIDs::autoLevelSettings:
            if (! showMode)
                AutoLevelDialog::show (document, engine, this, [safe = juce::Component::SafePointer<MainComponent> (this)]
                {
                    AutoLevelDialog::MatchStatus status;
                    if (safe != nullptr)
                        status = { safe->matchAudioCues, safe->matchMatched, safe->matchWaiting };
                    return status;
                });
            break;

        case CommandIDs::pluginManager:
            showPluginManager();
            break;

        case CommandIDs::masterInserts:
            PluginDialogs::showMasterInserts (engine, pluginWindows, [this] { showPluginManager(); },
                                              [this] (const juce::String& name, const std::function<void()>& edit)
                                              {
                                                  document.perform (name, edit, { {}, true });
                                              },
                                              this);
            break;

        case CommandIDs::checkForUpdates:
            Updater::checkForUpdatesWithUI();
            break;

        case CommandIDs::showManual:
            if (manualWindow == nullptr)
                manualWindow = std::make_unique<ManualWindow>();

            manualWindow->open();
            break;

        case CommandIDs::feedbackChat:
            if (juce::String (Links::feedbackChat).isNotEmpty())
                juce::URL (Links::feedbackChat).launchInDefaultBrowser();
            break;

        case CommandIDs::about:
            showAbout();
            break;

        case CommandIDs::youtubeDownload:
            showYouTubeWindow();
            break;

        default:
            return false;
    }

    return true;
}

//==============================================================================
juce::StringArray MainComponent::getMenuBarNames()
{
    return { ko ("파일"), ko ("편집"), ko ("큐"), ko ("재생"), ko ("설정"), ko ("유튜브다운"), ko ("도움말"), ko ("모바일 연동") };
}

juce::PopupMenu MainComponent::getMenuForIndex (int topLevelMenuIndex, const juce::String&)
{
    juce::PopupMenu menu;

    switch (topLevelMenuIndex)
    {
        case 0:
            menu.addCommandItem (&commands, CommandIDs::newProject);
            menu.addCommandItem (&commands, CommandIDs::openProject);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::saveProject);
            menu.addCommandItem (&commands, CommandIDs::saveProjectAs);
            menu.addSeparator();
            menu.addCommandItem (&commands, juce::StandardApplicationCommandIDs::quit);
            break;

        case 1:
            menu.addCommandItem (&commands, CommandIDs::undo);
            menu.addCommandItem (&commands, CommandIDs::redo);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::cutCues);
            menu.addCommandItem (&commands, CommandIDs::copyCues);
            menu.addCommandItem (&commands, CommandIDs::pasteCues);
            menu.addCommandItem (&commands, CommandIDs::pasteCueProperties);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::find);
            menu.addCommandItem (&commands, CommandIDs::findNext);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::selectAll);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::toggleShowMode);
            menu.addCommandItem (&commands, CommandIDs::toggleActiveCues);
            menu.addCommandItem (&commands, CommandIDs::showActiveCuesWindow);
            menu.addCommandItem (&commands, CommandIDs::toggleInspector);
            menu.addCommandItem (&commands, CommandIDs::toggleFullScreen);
            break;

        case 2:
            for (auto id : { CommandIDs::addCue, CommandIDs::addFadeCue, CommandIDs::addFadeOutCue, CommandIDs::addVolumeCue, CommandIDs::addDevampCue,
                             CommandIDs::addGroupCue, CommandIDs::addControlCue, CommandIDs::addWaitCue,
                             CommandIDs::addMemoCue, CommandIDs::addMicCue })
                menu.addCommandItem (&commands, id, {}, CueMenuIcons::create (id));
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::toggleSequenceRecording);
            menu.addSeparator();

            {
                juce::PopupMenu lists;
                lists.addCommandItem (&commands, CommandIDs::addCueList, {}, CueMenuIcons::create (CommandIDs::addCueList));
                lists.addCommandItem (&commands, CommandIDs::addCart, {}, CueMenuIcons::create (CommandIDs::addCart));
                lists.addCommandItem (&commands, CommandIDs::nextContainer);
                lists.addCommandItem (&commands, CommandIDs::previousContainer);
                lists.addCommandItem (&commands, CommandIDs::renameContainer);
                lists.addCommandItem (&commands, CommandIDs::removeContainer);
                menu.addSubMenu (ko ("큐 리스트 / 카트"), lists);
            }
            menu.addCommandItem (&commands, CommandIDs::groupSelectedCues);
            menu.addCommandItem (&commands, CommandIDs::ungroupSelected);
            menu.addCommandItem (&commands, CommandIDs::collapseAllGroups);
            menu.addCommandItem (&commands, CommandIDs::expandAllGroups);
            menu.addCommandItem (&commands, CommandIDs::fetchFadeLevels);
            menu.addCommandItem (&commands, CommandIDs::removeCue);
            menu.addCommandItem (&commands, CommandIDs::duplicateCue);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::moveCueUp);
            menu.addCommandItem (&commands, CommandIDs::moveCueDown);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::renumber);
            menu.addCommandItem (&commands, CommandIDs::deleteNumbers);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::findMissingFiles);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::saveCueTemplate);
            menu.addCommandItem (&commands, CommandIDs::clearCueTemplate);
            break;

        case 3:
            menu.addCommandItem (&commands, CommandIDs::go);
            menu.addCommandItem (&commands, CommandIDs::preview);
            menu.addCommandItem (&commands, CommandIDs::auditionGo);
            menu.addCommandItem (&commands, CommandIDs::auditionPreview);
            menu.addCommandItem (&commands, CommandIDs::toggleAlwaysAudition);
            menu.addCommandItem (&commands, CommandIDs::loadCue);
            menu.addCommandItem (&commands, CommandIDs::loadToTime);
            menu.addCommandItem (&commands, CommandIDs::pauseToggle);
            menu.addCommandItem (&commands, CommandIDs::fadeOutSelected);
            menu.addCommandItem (&commands, CommandIDs::resetCue);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::panicAll);
            menu.addCommandItem (&commands, CommandIDs::hardStopAll);
            menu.addCommandItem (&commands, CommandIDs::resetAll);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::revertFade);
            break;

        case 4:   // 설정: the audio device and patches, plugins, this PC's UI scale, the project's own settings
            menu.addCommandItem (&commands, CommandIDs::audioSettings);
            menu.addCommandItem (&commands, CommandIDs::audioPatches);
            menu.addCommandItem (&commands, CommandIDs::autoLevelSettings);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::pluginManager);
            menu.addCommandItem (&commands, CommandIDs::masterInserts);
            menu.addSeparator();

            {
                juce::PopupMenu scale;
                scale.addCommandItem (&commands, CommandIDs::uiScale100);
                scale.addCommandItem (&commands, CommandIDs::uiScale110);
                scale.addCommandItem (&commands, CommandIDs::uiScale125);
                scale.addCommandItem (&commands, CommandIDs::uiScale150);
                menu.addSubMenu (ko ("글씨·화면 크기 (이 PC)"), scale, ! showMode);
            }

            {
                juce::PopupMenu reopen;
                reopen.addCommandItem (&commands, CommandIDs::reopenLastProjectAsk);
                reopen.addCommandItem (&commands, CommandIDs::reopenLastProjectAlways);
                reopen.addCommandItem (&commands, CommandIDs::reopenLastProjectNever);
                menu.addSubMenu (ko ("시작할 때 최근 프로젝트 (이 PC)"), reopen, ! showMode);
            }

            menu.addCommandItem (&commands, CommandIDs::toggleSpaceBarPlayPause);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::workspaceSettings);
            break;

        case 5:
            menu.addCommandItem (&commands, CommandIDs::youtubeDownload);
            break;

        case 6:
            menu.addCommandItem (&commands, CommandIDs::showManual);
            menu.addCommandItem (&commands, CommandIDs::feedbackChat);
            menu.addCommandItem (&commands, CommandIDs::checkForUpdates);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::about);
            break;

        case 7:
            menu.addCommandItem (&commands, CommandIDs::remoteToggle);
            menu.addCommandItem (&commands, CommandIDs::remoteShow);
            menu.addSeparator();
            menu.addCommandItem (&commands, CommandIDs::remoteNewKey);
            break;

        default:
            break;
    }

    return menu;
}

void MainComponent::menuItemSelected (int, int)
{
    // Command items dispatch themselves through the command manager.
}

//==============================================================================
void MainComponent::addCuesFromFiles (const juce::StringArray& files, int insertAt, int intoGroup)
{
    if (files.isEmpty() || showMode)
        return;

    // Download completion may arrive while a field still has focus. Its edit
    // belongs before the addition's snapshot, which will select the new cue.
    inspector.finishEditing();

    const bool copyIn = document.settings.copyFilesIntoProject && document.hasFile();
    const auto projectDir = document.getFile().getParentDirectory();
    const bool autoLoad = document.settings.autoLoadNewCues;
    const WorkspaceSettings templateSettings = document.settings;   // hasCueTemplate / cueTemplate
    const bool templateHasPlugins = templateSettings.hasCueTemplate && ! templateSettings.cueTemplate.plugins.empty();

    document.perform (files.size() == 1 ? ko ("큐 추가") : ko ("큐 추가 (") + juce::String (files.size()) + ")",
                      [this, files, insertAt, intoGroup, copyIn, projectDir, autoLoad, templateSettings]
    {
        const bool inCart = document.isActiveCart();   // a cart is flat: no parent, no drop into a group
        const bool intoAGroup = ! inCart && document.cues.isValidIndex (intoGroup) && document.cues.get (intoGroup).isGroup();
        const juce::Uuid groupId = intoAGroup ? document.cues.get (intoGroup).id : juce::Uuid::null();
        int index = intoAGroup ? document.cues.subtreeEnd (intoGroup) : insertAt;
        int last = -1;
        std::vector<juce::Uuid> added;

        for (const auto& path : files)
        {
            const juce::File file = copyIn ? BackupManager::copyIntoProject (juce::File (path), projectDir) : juce::File (path);

            Cue cue;
            cue.name = file.getFileNameWithoutExtension();
            cue.file = file;
            cue.autoLoad = autoLoad;
            templateSettings.applyTemplate (cue);          // before the file info so the trim is clamped to this file
            refreshCueFileInfo (engine.getFormatManager(), cue);

            const int at = index < 0 ? document.cues.size() : index;
            cue.parentId = intoAGroup ? groupId : inCart ? juce::Uuid::null() : document.cues.parentForInsertion (at);   // dropped between a group's children (or onto a group): joins it

            cue.number = document.nextCueNumber (at);

            added.push_back (cue.id);
            last = document.cues.add (std::move (cue), index);
            index = last + 1;
        }

        if (intoAGroup)
            document.cues.setCollapsed (intoGroup, false);   // show what just went in

        if (last >= 0)
            document.cues.setSelectedIndex (last);

        restoreChainsForCues (added);
    }, { {}, templateHasPlugins });

    settings.setLastAudioDirectory (juce::File (files[0]).getParentDirectory());
}

void MainComponent::showActiveCuesWindow()
{
    if (activeCuesWindow == nullptr)
        activeCuesWindow = std::make_unique<ActiveCuesWindow> (engine, document.cues, settings);
    activeCuesWindow->getPanel().findCue = activeCues.findCue;
    activeCuesWindow->getPanel().setNewestFirst (activeCues.isNewestFirst());
    activeCuesWindow->onTableKey = [this] (const juce::KeyPress& key) { return table.routeTableKey (key); };
    activeCuesWindow->open();
}

void MainComponent::addFadeCue()
{
    addFadeCueOfMode (FadeMode::fadeIn);
}

void MainComponent::addFadeOutCue()
{
    addFadeCueOfMode (FadeMode::fadeOut);
}

void MainComponent::addFadeCueOfMode (FadeMode mode)
{
    if (showMode)
        return;

    const int selected = document.cues.getSelectedIndex();
    const auto* selectedCue = document.cues.getSelected();
    const juce::Uuid target = selectedCue != nullptr && selectedCue->makesSound() ? selectedCue->id
                            : selectedCue != nullptr && selectedCue->isFade() ? selectedCue->fade.targetId : juce::Uuid::null();
    const auto kind = mode == FadeMode::fadeIn ? ko ("페이드 인") : mode == FadeMode::volume ? ko ("볼륨") : ko ("페이드 아웃");

    document.perform (kind + ko (" 큐 추가"), [this, selected, target, mode, kind]
    {
        Cue fade;
        fade.type = CueType::fade;
        fade.fade.mode = mode;
        fade.fade.targetId = target;
        fade.fade.durationSeconds = mode == FadeMode::fadeIn ? 3.0 : mode == FadeMode::volume ? 2.0 : 5.0;
        if (mode == FadeMode::volume)
            fade.fade.mainDb = -6.0;
        fade.name = kind;

        if (const auto* t = document.findCueAnywhere (target))
            fade.name = kind + ": " + t->name;

        const int at = selected >= 0 ? document.cues.subtreeEnd (selected) : document.cues.size();

        fade.number = document.nextCueNumber (at);

        const int index = document.cues.addAfter (std::move (fade), selected);
        document.cues.setSelectedIndex (index);
    });
}

void MainComponent::addDevampCue()
{
    if (showMode)
        return;

    const int selected = document.cues.getSelectedIndex();
    const auto* selectedCue = document.cues.getSelected();
    const juce::Uuid target = selectedCue != nullptr ? (selectedCue->makesSound() ? selectedCue->id : selectedCue->targetId()) : juce::Uuid::null();

    document.perform (ko ("디밴프 큐 추가"), [this, selected, target]
    {
        Cue devamp;
        devamp.type = CueType::devamp;
        devamp.devamp.targetId = target;
        devamp.name = ko ("디밴프");

        if (const auto* t = document.cues.findById (target))
            devamp.name = ko ("디밴프: ") + t->name;

        const int at = selected >= 0 ? document.cues.subtreeEnd (selected) : document.cues.size();

        devamp.number = document.nextCueNumber (at);

        const int index = document.cues.addAfter (std::move (devamp), selected);
        document.cues.setSelectedIndex (index);
    });
}

void MainComponent::addControlCue (ControlKind kind)
{
    if (showMode)
        return;

    const int selected = document.cues.getSelectedIndex();
    const auto* selectedCue = document.cues.getSelected();
    const juce::Uuid target = selectedCue != nullptr && kind != ControlKind::wait && kind != ControlKind::memo ? selectedCue->id : juce::Uuid::null();

    document.perform (ko ("제어 큐 추가"), [this, selected, target, kind]
    {
        Cue control;
        control.type = CueType::control;
        control.control.kind = kind;
        control.control.targetId = target;
        control.control.seconds = kind == ControlKind::wait ? 5.0 : 0.0;
        control.name = kind == ControlKind::wait ? ko ("대기") : kind == ControlKind::memo ? ko ("메모") : ko ("시작");

        if (const auto* t = document.cues.findById (target))
            control.name = ko ("시작: ") + t->name;

        const int at = selected >= 0 ? document.cues.subtreeEnd (selected) : document.cues.size();

        control.number = document.nextCueNumber (at);

        const int index = document.cues.addAfter (std::move (control), selected);
        document.cues.setSelectedIndex (index);
    });
}

void MainComponent::toggleSequenceRecording()
{
    if (! controller.isRecording())
    {
        if (showMode)
            return;

        controller.startRecording();
        commands.commandStatusChanged();
        return;
    }

    finishSequenceRecording();
}

void MainComponent::finishSequenceRecording()
{
    const auto starts = controller.stopRecording();
    commands.commandStatusChanged();

    if (starts.empty())
    {
        transport.showStatus (ko ("시퀀스 녹음: 기록된 큐가 없어 그룹을 만들지 않았습니다"), false);
        return;
    }

    document.perform (ko ("시퀀스 녹음 → 타임라인 그룹"), [this, &starts]
    {
        // Carts flatten groups on insertion. Append the complete recording to the first list instead.
        const bool fromCart = document.isActiveCart();
        if (fromCart)
        {
            int list = 0;
            while (list < document.getNumContainers() && document.getContainerInfo (list).isCart)
                ++list;

            if (list == document.getNumContainers())
                list = document.addContainer (ko ("큐 리스트 ") + juce::String (list + 1), false);

            document.setActiveContainer (list);
        }

        const int selected = fromCart ? -1 : document.cues.getSelectedIndex();
        Cue group;
        group.type = CueType::group;
        group.group.mode = GroupMode::timeline;
        group.name = ko ("녹음한 시퀀스 ") + juce::Time::getCurrentTime().formatted ("%H:%M");
        const int at = selected >= 0 ? document.cues.subtreeEnd (selected) : document.cues.size();

        group.number = document.nextCueNumber (at);

        const auto groupId = group.id;
        const int groupIndex = document.cues.addAfter (std::move (group), selected);
        int insertAt = groupIndex + 1;

        for (const auto& s : starts)
        {
            const auto* target = document.findCueAnywhere (s.cueId);

            if (target == nullptr)
                continue;

            Cue start;
            start.type = CueType::control;
            start.control.kind = ControlKind::start;
            start.control.targetId = s.cueId;
            start.control.startTargetOnly = true;
            start.preWaitSeconds = std::round (s.seconds * 1000.0) / 1000.0;
            start.name = ko ("시작: ") + target->name;
            start.parentId = groupId;
            insertAt = document.cues.add (std::move (start), insertAt) + 1;
        }

        document.cues.setSelectedIndex (groupIndex);
    });
}

void MainComponent::addMicCue()
{
    if (showMode)
        return;

    const int selected = document.cues.getSelectedIndex();

    document.perform (ko ("마이크 큐 추가"), [this, selected]
    {
        Cue mic;
        mic.type = CueType::mic;
        mic.name = ko ("마이크");
        mic.mic.firstInput = 0;
        mic.mic.numInputs = 2;
        mic.fadeOutMs = 100;
        const int at = selected >= 0 ? document.cues.subtreeEnd (selected) : document.cues.size();

        mic.number = document.nextCueNumber (at);

        const int index = document.cues.addAfter (std::move (mic), selected);
        document.cues.setSelectedIndex (index);
    });
}

void MainComponent::updateInputsWanted()
{
    int wanted = 0;

    document.forEachList ([&wanted] (CueList& list)
    {
        for (const auto& c : list.getAll())
            if (c.isMic())
                wanted = juce::jmax (wanted, c.mic.firstInput + c.mic.numInputs);
    });

    const auto error = engine.setInputsWanted (wanted);   // no-op when the first 'wanted' inputs are open (or none are needed)

    if (error.isNotEmpty())
        transport.showStatus (ko ("장치 입력을 열지 못했습니다: ") + error, true);
}

void MainComponent::addGroupCue()
{
    if (showMode)
        return;

    const int selected = document.cues.getSelectedIndex();

    document.perform (ko ("그룹 큐 추가"), [this, selected]
    {
        Cue group;
        group.type = CueType::group;
        group.name = ko ("그룹");
        const int at = selected >= 0 ? document.cues.subtreeEnd (selected) : document.cues.size();

        group.number = document.nextCueNumber (at);

        const int index = document.cues.addAfter (std::move (group), selected);
        document.cues.setSelectedIndex (index);
    });
}

void MainComponent::groupSelectedCues()
{
    const auto rows = document.cues.getSelectedIndices();

    if (rows.empty() || showMode)
        return;

    document.perform (ko ("그룹으로 묶기"), [this, rows]
    {
        Cue group;
        group.type = CueType::group;
        group.name = ko ("그룹");

        group.number = document.nextCueNumber (rows.front());

        document.cues.wrapInGroup (rows, std::move (group));
    });
}

void MainComponent::ungroupSelected()
{
    const int index = document.cues.getSelectedIndex();

    if (! document.cues.isValidIndex (index) || ! document.cues.get (index).isGroup() || showMode)
        return;

    const auto id = document.cues.get (index).id;
    controller.stopGroup (id, 0);

    document.perform (ko ("그룹 해제"), [this, index]
    {
        document.cues.ungroup (index);
    });
}

void MainComponent::setAllGroupsCollapsed (bool collapsed)
{
    for (int i = 0; i < document.cues.size(); ++i)
        if (document.cues.get (i).isGroup())
            document.cues.setCollapsed (i, collapsed);
}

void MainComponent::addCueViaDialog()
{
    if (chooser != nullptr || showMode)
        return;

    auto startDir = settings.getLastAudioDirectory();

    if (startDir == juce::File())
        startDir = juce::File::getSpecialLocation (juce::File::userMusicDirectory);

    chooser = std::make_unique<juce::FileChooser> (ko ("큐로 추가할 오디오 파일 선택"), startDir,
                                                   engine.getFormatManager().getWildcardForAllFormats());

    const int browseFlags = juce::FileBrowserComponent::openMode
                          | juce::FileBrowserComponent::canSelectFiles
                          | juce::FileBrowserComponent::canSelectMultipleItems;

    launchMidiFileChooser (*chooser, browseFlags, [this] (const juce::FileChooser& fc)
    {
        juce::StringArray files;

        for (const auto& f : fc.getResults())
            files.add (f.getFullPathName());

        chooser.reset();

        if (files.isEmpty())
            return;

        const int selected = document.cues.getSelectedIndex();
        addCuesFromFiles (files, selected >= 0 ? selected + 1 : -1);
    });
}

void MainComponent::removeSelectedCues()
{
    const auto rows = document.cues.getSelectedIndices();

    if (rows.empty() || showMode)
        return;

    std::vector<juce::Uuid> ids;

    for (int row : document.cues.withSubtrees (rows))   // a group takes its children along
        ids.push_back (document.cues.get (row).id);

    for (int row : rows)
        if (document.cues.get (row).isGroup())
            controller.stopGroup (document.cues.get (row).id, 0);

    document.perform (rows.size() == 1 ? ko ("큐 삭제") : ko ("큐 삭제 (") + juce::String (rows.size()) + ")", [this, rows, ids]
    {
        for (const auto& id : ids)
        {
            controller.stopCue (id);   // fades / groups / waits included
            engine.removeCueChain (id);
        }

        document.cues.removeIndices (rows);
    }, { {}, true });
}

void MainComponent::duplicateSelectedCue()
{
    const int index = document.cues.getSelectedIndex();

    if (! document.cues.isValidIndex (index) || showMode)
        return;

    document.perform (ko ("큐 복제"), [this, index]
    {
        // the originals of the whole subtree, in order: the copies come out in the same order
        std::vector<juce::Uuid> originals;

        for (int i = index, end = document.cues.subtreeEnd (index); i < end; ++i)
            originals.push_back (document.cues.get (i).id);

        const int newIndex = document.cues.duplicate (index);

        if (newIndex < 0)
            return;

        juce::StringArray errors;

        for (size_t k = 0; k < originals.size(); ++k)
        {
            const int row = newIndex + (int) k;

            if (! document.cues.isValidIndex (row))
                break;

            const auto number = document.nextCueNumber (row);
            document.cues.update (row, [number] (Cue& c) { c.number = number; });

            // the live plugin chain of every copied row (a group's children included)
            if (auto* source = engine.findCueChain (originals[k]); source != nullptr && source->getNumSlots() > 0)
                errors.addArray (engine.getCueChain (document.cues.get (row).id).restore (source->getStates(), engine.makePluginFactory()));
        }

        if (! errors.isEmpty())
            showAlert (ko ("일부 플러그인을 복제하지 못했습니다"), errors.joinIntoString ("\n"), false);

        document.cues.setSelectedIndex (newIndex);
        inspector.refreshPlugins();
    }, { {}, true });
}

void MainComponent::moveSelection (int delta)
{
    const auto rows = document.cues.getSelectedIndices();

    if (rows.empty() || showMode)
        return;

    const auto& cues = document.cues;
    const int first = rows.front();
    const int last = rows.back();
    int insertIndex;

    if (delta < 0)
    {
        // in front of the previous visible row (a group's last child: leaves the group; an open group above: enters it as the last child)
        insertIndex = cues.previousVisible (first);

        if (insertIndex < 0)
            return;
    }
    else
    {
        // behind the next visible row (an open group: becomes its first child; a closed one is skipped whole)
        const int next = cues.subtreeEnd (last);

        if (next >= cues.size())
            return;

        const auto& nextCue = cues.get (next);
        insertIndex = nextCue.isGroup() && nextCue.group.collapsed ? cues.subtreeEnd (next) : next + 1;
    }

    document.perform (ko ("큐 이동"), [this, rows, insertIndex] { document.cues.moveSubtrees (rows, insertIndex); });
}

void MainComponent::moveRows (const std::vector<int>& rows, int insertIndex)
{
    moveRowsInList (document.cues, rows, insertIndex);
}

void MainComponent::moveRowsInto (const std::vector<int>& rows, int groupIndex)
{
    if (document.cues.isValidIndex (groupIndex)) moveRowsInList (document.cues, rows, -1, groupIndex);
}

void MainComponent::editCues (const std::vector<int>& rows, const juce::String& name, const std::function<void (Cue&)>& mutator)
{
    if (rows.empty() || showMode)
        return;

    document.perform (name, [this, rows, mutator]
    {
        for (int row : rows)
            document.cues.update (row, mutator);
    });
}

int MainComponent::applyUiScale (int percent)
{
    pluginWindows.closeAll();   // a hosted editor is a native child window laid out for the old scale: reopened, it comes back right

    const int applied = UiScale::apply (percent, getTopLevelComponent());

    transport.showStatus (applied < UiScale::normalise (percent)
                              ? ko ("글씨·화면 크기: 화면이 작아 ") + juce::String (applied) + ko ("%까지만 적용됩니다")
                              : ko ("글씨·화면 크기 ") + juce::String (applied) + "%",
                          false);
    return applied;
}

void MainComponent::setShowMode (bool shouldBeShowMode)
{
    if (showMode == shouldBeShowMode) return;
    if (shouldBeShowMode) AutoLevelDialog::closeIfOpen();
    showMode = shouldBeShowMode;
    shortcuts->setEditingLocked (showMode);
    showModeFlag.store (shouldBeShowMode, std::memory_order_release);
    activeCues.setScrubEnabled (! showMode);   // a stray click on a progress bar must not move a running cue
    table.setEditable (! showMode);
    cart.setEditable (! showMode);
    containerTabs.setEditable (! showMode);
    inspector.setEditable (! showMode);
    footer.setShowMode (showMode, shortcuts.get());
    modeToggle.setShowMode (showMode);

    if (pluginManagerWindow != nullptr)
        pluginManagerWindow->setLocked (showMode);   // an open manager must not scan / switch plugins during the show either

    commands.commandStatusChanged();
    transport.showStatus (showMode ? ko ("쇼 모드: 편집 잠김") : ko ("편집 모드"), false);
    if (! remoteInput) table.focusTable();
}

namespace
{
    /** An AlertWindow shown with enterModalState() focuses itself, not its text editor: typing would go nowhere. */
    void focusAlertEditor (juce::AlertWindow& alert, const juce::String& editorName)
    {
        alert.toFront (true);

        if (auto* editor = alert.getTextEditor (editorName))
            editor->grabKeyboardFocus();
    }
}

void MainComponent::showLoadToTimeDialog()
{
    const auto* cue = document.cues.getSelected();

    if (cue == nullptr)
        return;

    auto* alert = new juce::AlertWindow (ko ("시간으로 로드"),
                                         ko ("시작 위치 (초 또는 m:ss.mmm, 음수 = 끝에서부터). 로드된 큐는 다음 GO에서 그 위치부터 재생됩니다."),
                                         juce::MessageBoxIconType::NoIcon, this);
    alert->addTextEditor ("time", "0:00.000", ko ("시작 위치"));
    alert->addButton (ko ("로드"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    alert->addButton (ko ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    alert->setVisible (true);

    juce::Component::SafePointer<MainComponent> safeThis (this);
    auto loadPosition = std::make_shared<std::optional<double>>();
    alert->getButton (0)->onClick = [safeThis, alert, loadPosition]
    {
        if (safeThis == nullptr || ! alert->isCurrentlyModal())
            return;

        const auto text = alert->getTextEditorContents ("time").trim();
        const bool fromEnd = text.startsWithChar ('-');
        double seconds = parseTimeText (fromEnd ? text.substring (1) : text);

        if (seconds < 0.0)
        {
            alert->setMessage (ko ("시간 형식을 읽을 수 없습니다: ") + text);
            return;
        }

        const auto* c = safeThis->document.cues.getSelected();

        if (c == nullptr)
            return;

        // the dialog speaks cue-timeline seconds (rate applied); the engine wants file seconds inside the region
        const double total = c->effectiveLength();

        if (fromEnd)
        {
            if (total < 0.0)
            {
                alert->setMessage (ko ("무한 루프 큐는 끝에서부터 로드할 수 없습니다"));
                return;
            }

            seconds = juce::jmax (0.0, total - seconds);
        }

        if (total >= 0.0 && seconds >= total)
        {
            alert->setMessage (ko ("큐 길이를 넘는 위치입니다: ") + formatTimeMs (seconds));
            return;
        }

        const double passSeconds = c->passLength() > 0.0 ? std::fmod (seconds, c->passLength()) : 0.0;   // inside the first pass
        *loadPosition = passSeconds * c->audio.rate;
        alert->exitModalState (1);
    };
    ShortcutRouter::watchWindow (alert);
    alert->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, loadPosition] (int result)
    {
        if (safeThis != nullptr && result == 1 && loadPosition->has_value())
            safeThis->controller.loadSelected (**loadPosition);
    }), true);

    focusAlertEditor (*alert, "time");
}

void MainComponent::showRenumberDialog()
{
    const auto rows = document.cues.getSelectedIndices();

    if (rows.empty() || showMode)
        return;

    auto* alert = new juce::AlertWindow (ko ("선택 큐 재번호"), ko ("선택한 큐 ") + juce::String (rows.size()) + ko ("개에 순서대로 번호를 매깁니다."),
                                         juce::MessageBoxIconType::NoIcon, this);
    alert->addTextEditor ("start", "1", ko ("시작"));
    alert->addTextEditor ("increment", juce::String (document.settings.numberIncrement, 2), ko ("증가"));
    alert->addTextEditor ("prefix", "", ko ("접두"));
    alert->addTextEditor ("suffix", "", ko ("접미"));
    alert->addButton (ko ("적용"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    alert->addButton (ko ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    for (const auto* name : { "start", "increment" })
    {
        auto* editor = alert->getTextEditor (name);
        editor->onTextChange = [editor]
        {
            editor->getProperties().set ("slateInputError", false);
            editor->repaint();
        };
    }
    auto options = std::make_shared<CueNumbering::RenumberOptions>();
    alert->getButton (0)->onClick = [alert, options]
    {
        if (! alert->isCurrentlyModal()) return;
        const auto start = alert->getTextEditorContents ("start").trim();
        const auto increment = alert->getTextEditorContents ("increment").trim();
        const auto isNumber = [] (const juce::String& text)
        {
            const auto digits = text.startsWithChar ('-') || text.startsWithChar ('+') ? text.substring (1) : text;
            return CueNumbering::isNumeric (digits) && ! digits.endsWithChar ('.') && std::isfinite (text.getDoubleValue());
        };
        const bool startValid = isNumber (start);
        const bool incrementValid = isNumber (increment) && increment.getDoubleValue() > 0.0;
        auto mark = [alert] (const char* name, bool valid)
        {
            auto* editor = alert->getTextEditor (name);
            editor->getProperties().set ("slateInputError", ! valid);
            editor->repaint();
        };
        mark ("start", startValid);
        mark ("increment", incrementValid);
        if (! startValid || ! incrementValid) return;

        options->start = start.getDoubleValue();
        options->increment = increment.getDoubleValue();
        options->prefix = alert->getTextEditorContents ("prefix").trim();
        options->suffix = alert->getTextEditorContents ("suffix").trim();
        alert->exitModalState (1);
    };
    alert->setVisible (true);

    juce::Component::SafePointer<MainComponent> safeThis (this);
    ShortcutRouter::watchWindow (alert);
    alert->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, options, rows] (int result)
    {
        if (safeThis == nullptr || result != 1)
            return;

        const auto numbers = CueNumbering::generate ((int) rows.size(), *options);

        // Reserve the proposed numbers together. A selected row may give up its old number to another.
        const auto& doc = safeThis->document;
        std::set<juce::String> used;
        for (int i = 0; i < doc.getNumContainers(); ++i)
        {
            const auto& list = doc.listAt (i);
            for (int row = 0; row < list.size(); ++row)
                if (&list != &doc.cues || ! std::binary_search (rows.begin(), rows.end(), row))
                    used.insert (list.get (row).number);
        }

        for (const auto& number : numbers)
            if (number.isNotEmpty() && ! used.insert (number).second)
            {
                safeThis->transport.showStatus (ko ("번호 ") + number + topicParticle (number) + ko (" 이미 쓰고 있습니다"), true);
                return;
            }

        safeThis->document.perform (ko ("재번호"), [safeThis, rows, numbers]
        {
            for (size_t i = 0; i < rows.size(); ++i)
            {
                const auto number = numbers[i];
                safeThis->document.cues.update (rows[i], [number] (Cue& c) { c.number = number; });
            }
        });
    }), true);

    focusAlertEditor (*alert, "start");
}

void MainComponent::deleteNumbersOfSelection()
{
    editCues (document.cues.getSelectedIndices(), ko ("번호 삭제"), [] (Cue& c) { c.number.clear(); });
}

//==============================================================================
void MainComponent::copySelectedCues()
{
    const auto rows = document.cues.getSelectedIndices();

    if (rows.empty())
        return;

    clipboard.cues.clear();
    clipboard.cut = false;

    for (int row : document.cues.withSubtrees (rows))   // a group is copied with its children
    {
        const auto& cue = document.cues.get (row);
        clipboard.cues.push_back (cue);

        if (auto* chain = engine.findCueChain (cue.id))
            clipboard.cues.back().plugins = chain->getStates();
    }

    commands.commandStatusChanged();
    transport.showStatus (rows.size() == 1 ? ko ("큐 복사: ") + clipboard.cues.front().name
                                           : ko ("큐 복사: ") + juce::String (rows.size()) + ko ("개"), false);
}

void MainComponent::cutSelectedCues()
{
    if (showMode || document.cues.getSelectedIndices().empty())
        return;

    copySelectedCues();
    removeSelectedCues();
    clipboard.cut = true;
}

void MainComponent::pasteCues()
{
    if (clipboard.cues.empty() || showMode)
        return;

    const int selected = document.cues.getSelectedIndex();
    const int insertAt = selected >= 0 ? document.cues.subtreeEnd (selected) : document.cues.size();
    auto copies = clipboard.cues;
    if (document.isActiveCart())
    {
        // Remove group headers before computing ids or insertion positions. Carts contain only leaves.
        copies.erase (std::remove_if (copies.begin(), copies.end(), [] (const Cue& c) { return c.isGroup(); }), copies.end());
        if (copies.empty())
            return;
    }

    const bool moving = clipboard.cut && std::none_of (copies.begin(), copies.end(), [this] (const Cue& c)
    {
        return document.findCueAnywhere (c.id) != nullptr;   // undo may already have brought the originals back
    });
    clipboard.cut = false;
    const bool anyPlugins = std::any_of (copies.begin(), copies.end(), [] (const Cue& c) { return ! c.plugins.empty(); });

    document.perform (copies.size() == 1 ? ko ("큐 붙여넣기") : ko ("큐 붙여넣기 (") + juce::String (copies.size()) + ")",
                      [this, &copies, insertAt, moving]
    {
        int index = insertAt;
        int last = -1;
        juce::StringArray errors;
        const auto parentAtPoint = document.cues.parentForInsertion (insertAt);
        std::map<juce::Uuid, juce::Uuid> newIds;   // copied groups keep their copied children

        for (const auto& c : copies)
            newIds[c.id] = moving ? c.id : juce::Uuid();

        for (auto& cue : copies)
        {
            cue.id = newIds.at (cue.id);
            cue.parentId = newIds.count (cue.parentId) != 0 ? newIds[cue.parentId] : parentAtPoint;

            // references inside the pasted set follow the copies (a fade pasted with its target fades the copy)
            if (const auto target = cue.targetId(); ! target.isNull() && newIds.count (target) != 0)
                cue.setTargetId (newIds[target]);

            if (cue.isControl() && newIds.count (cue.control.secondTargetId) != 0)
                cue.control.secondTargetId = newIds[cue.control.secondTargetId];
            cue.hotkey.clear();                    // hotkeys stay unique
            cue.midiTriggers.clear();

            if ((! moving && document.settings.autoNumber) || document.isNumberTaken (cue.number, juce::Uuid::null()))
                cue.number = document.nextCueNumber (index);

            const auto id = cue.id;
            last = document.cues.add (std::move (cue), index);
            index = last + 1;

            const auto& plugins = document.cues.get (last).plugins;
            if (! plugins.empty())
                errors.addArray (engine.getCueChain (id).restore (plugins, engine.makePluginFactory()));
        }

        if (last >= 0)
            document.cues.setSelectedIndex (document.cues.visibleAncestorOrSelf (last));

        inspector.refreshPlugins();

        if (! errors.isEmpty())
            showAlert (ko ("일부 플러그인을 붙여넣지 못했습니다"), errors.joinIntoString ("\n"), false);
    }, { {}, anyPlugins });
}

void MainComponent::pasteCueProperties()
{
    const auto rows = document.cues.getSelectedIndices();

    if (rows.empty() || clipboard.cues.empty() || showMode)
        return;

    const Cue source = clipboard.cues.front();
    juce::Component::SafePointer<MainComponent> safeThis (this);

    PastePropertiesDialog::show (this, source.name, (int) rows.size(),
                                 [safeThis, source] (const PastePropertiesDialog::Selection& sel)
    {
        if (safeThis == nullptr || safeThis->showMode)
            return;

        auto& self = *safeThis;
        const auto targets = self.document.cues.getSelectedIndices();   // re-read: the list may have changed meanwhile

        if (targets.empty())
            return;

        self.document.perform (targets.size() == 1 ? ko ("큐 속성 붙여넣기") : ko ("큐 속성 붙여넣기 (") + juce::String (targets.size()) + ")",
                               [&self, targets, source, sel]
        {
            juce::StringArray errors;

            for (int row : targets)
            {
                self.document.cues.update (row, [&] (Cue& c)
                {
                    PastePropertiesDialog::applyProperties (source, c, sel);

                    if (sel.effects)
                        c.plugins = source.plugins;
                });

                if (sel.effects)
                    errors.addArray (self.engine.getCueChain (self.document.cues.get (row).id)
                                         .restore (source.plugins, self.engine.makePluginFactory()));
            }

            if (sel.effects)
                self.inspector.refreshPlugins();

            if (! errors.isEmpty())
                self.showAlert (ko ("일부 플러그인을 붙여넣지 못했습니다"), errors.joinIntoString ("\n"), false);
        }, { {}, sel.effects });

        self.transport.showStatus (ko ("속성 붙여넣기: ") + juce::String (targets.size()) + ko ("개 큐"), false);
    });
}

void MainComponent::showFindDialog()
{
    if (document.cues.isEmpty())
        return;

    auto* alert = new juce::AlertWindow (ko ("찾기"), ko ("번호·이름·파일 이름·메모에서 찾습니다 (대소문자 무시). F3 = 다음 찾기"),
                                         juce::MessageBoxIconType::NoIcon, this);
    alert->addTextEditor ("text", lastSearch, ko ("찾을 내용"));
    alert->addButton (ko ("찾기"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    alert->addButton (ko ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    alert->setVisible (true);

    juce::Component::SafePointer<MainComponent> safeThis (this);
    ShortcutRouter::watchWindow (alert);
    alert->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, alert] (int result)
    {
        if (safeThis == nullptr || result != 1)
            return;

        safeThis->lastSearch = alert->getTextEditorContents ("text").trim();
        safeThis->commands.commandStatusChanged();
        safeThis->findNext (true);
    }), true);

    focusAlertEditor (*alert, "text");
}

void MainComponent::findNext (bool includeCurrent)
{
    const int n = document.cues.size();

    if (lastSearch.isEmpty() || n == 0)
        return;

    const auto matches = [this] (const Cue& c)
    {
        return c.number.containsIgnoreCase (lastSearch) || c.name.containsIgnoreCase (lastSearch)
            || c.file.getFileName().containsIgnoreCase (lastSearch) || c.notes.containsIgnoreCase (lastSearch);
    };

    const int current = document.cues.getSelectedIndex();
    const int begin = current < 0 ? 0 : (includeCurrent ? current : current + 1);

    for (int step = 0; step < n; ++step)
    {
        const int i = (begin + step) % n;
        const auto& c = document.cues.get (i);

        if (! matches (c))
            continue;

        document.cues.setSelectedIndex (i);
        table.focusTable();
        transport.showStatus (ko ("찾음: ") + (c.number.isNotEmpty() ? c.number + " " : juce::String()) + c.name, false);
        return;
    }

    transport.showStatus (ko ("찾을 수 없음: ") + lastSearch, true);
}

void MainComponent::saveCueTemplate()
{
    const auto* cue = document.cues.getSelected();

    if (cue == nullptr || ! cue->isAudio() || showMode)
        return;

    Cue t = *cue;

    if (auto* chain = engine.findCueChain (cue->id))
        t.plugins = chain->getStates();

    auto s = document.settings;
    s.hasCueTemplate = true;
    s.cueTemplate = t;
    document.setSettings (s);
    commands.commandStatusChanged();
    transport.showStatus (ko ("새 큐 기본값으로 저장: ") + cue->name, false);
}

void MainComponent::clearCueTemplate()
{
    if (showMode || ! document.settings.hasCueTemplate)
        return;

    auto s = document.settings;
    s.hasCueTemplate = false;
    s.cueTemplate = Cue();
    document.setSettings (s);
    commands.commandStatusChanged();
    transport.showStatus (ko ("새 큐 기본값 초기화"), false);
}

void MainComponent::restoreChainsForCues (const std::vector<juce::Uuid>& ids)
{
    juce::StringArray errors;

    for (const auto& id : ids)
    {
        const int index = document.cues.indexOf (id);

        if (index < 0)
            continue;

        const auto& cue = document.cues.get (index);

        if (! cue.plugins.empty())
            errors.addArray (engine.getCueChain (cue.id).restore (cue.plugins, engine.makePluginFactory()));
    }

    if (! ids.empty())
        inspector.refreshPlugins();

    if (! errors.isEmpty())
        showAlert (ko ("일부 플러그인을 기본값에서 복원하지 못했습니다"), errors.joinIntoString ("\n"), false);
}

void MainComponent::fireCloseCueThen (std::function<void()> then)
{
    if (closeContinuation != nullptr)   // already closing
        return;

    bool ambiguous = false;
    const auto* target = document.settings.startOnClose ? document.findCueByNumber (document.settings.startOnCloseCue, &ambiguous) : nullptr;

    if (ambiguous)
    {
        // Closing immediately would hide a transport status before the operator could read it.
        showAlert (ko ("대상 없음"), ko ("프로젝트를 닫을 때 큐 시작:") + " " + document.settings.startOnCloseCue, true, std::move (then));
        return;
    }

    if (target == nullptr || ! target->armed)
    {
        then();
        return;
    }

    closeContinuation = std::move (then);
    closeDeadlineMs = juce::Time::getMillisecondCounterHiRes() + 120000.0;
    closeCueId = target->id;
    controller.fireSequenceById (closeCueId);
    transport.showStatus (ko ("닫을 때 큐 재생 중: ") + document.settings.startOnCloseCue + ko (" (끝나면 종료)"), false);
}

int MainComponent::countBrokenCues (juce::StringArray* details) const
{
    int count = 0;
    const int inputs = engine.getNumDeviceInputs();
    for (int i = 0; i < document.getNumContainers(); ++i)
    {
        const auto& list = document.listAt (i);
        for (int row = 0; row < list.size(); ++row)
        {
            const auto& cue = list.get (row);
            const bool broken = cue.isMic() ? cue.mic.firstInput + cue.mic.numInputs > inputs
                              : cue.hasTarget() ? cue.targetId().isNull() || document.findCueAnywhere (cue.targetId()) == nullptr
                              : cue.isAudio() && (cue.file == juce::File() || cue.fileMissing);
            if (! broken)
                continue;

            ++count;
            if (details == nullptr)
                continue;

            const auto label = "#" + juce::String (row + 1) + (cue.number.isNotEmpty() ? " [" + cue.number + "]" : juce::String()) + " " + cue.name;
            if (cue.isMic())
                details->add (label + ko (" - 장치 입력이 ") + juce::String (cue.mic.firstInput + cue.mic.numInputs) + ko ("개 필요한데 ")
                              + juce::String (inputs) + ko ("개만 열려 있음 (오디오 설정)"));
            else if (cue.hasTarget())
                details->add (label + (cue.targetId().isNull() ? ko (" - 대상 큐가 지정되지 않음") : ko (" - 대상 큐가 없음 (삭제됨)")));
            else if (cue.file == juce::File())
                details->add (label + ko (" - 파일이 지정되지 않음"));
            else
                details->add (ProjectSerializer::missingFileText (label, cue.file));
        }
    }
    return count;
}

void MainComponent::showWarnings()
{
    juce::StringArray lines;
    const int count = countBrokenCues (&lines);
    const bool hasWarnings = ! lines.isEmpty();
    if (! hasWarnings)
        lines.add (ko ("문제 있는 큐가 없습니다."));
    else
        lines.add (juce::String() + "\n" + ko ("큐 > 없어진 파일 찾기... 로 다른 폴더에서 같은 이름의 파일을 다시 연결할 수 있습니다."));

    showAlert (ko ("경고 (") + juce::String (count) + ")", lines.joinIntoString ("\n"), hasWarnings);
}

namespace
{
    juce::String pathPart (const juce::File& file)
    {
        const auto name = file.getFileName();
        return juce::File::areFileNamesCaseSensitive() ? name : name.toLowerCase();
    }

    // Same filename. Compare enclosing folders from the leaf up, stopping at the first difference.
    juce::File uniqueClosestPath (const juce::File& file, const std::set<juce::File>& candidates)
    {
        juce::File best;
        int longest = -1;
        for (const auto& candidate : candidates)
        {
            int length = 0;
            auto a = file.getParentDirectory(), b = candidate.getParentDirectory();
            while (a != a.getParentDirectory() && b != b.getParentDirectory() && pathPart (a) == pathPart (b))
            {
                ++length;
                a = a.getParentDirectory();
                b = b.getParentDirectory();
            }
            if (length > longest)
            {
                best = candidate;
                longest = length;
            }
            else if (length == longest)
                best = juce::File();
        }
        return best;
    }
}

void MainComponent::findMissingFiles()
{
    if (chooser != nullptr || showMode)
        return;

    auto startDir = settings.getLastAudioDirectory();

    if (startDir == juce::File())
        startDir = juce::File::getSpecialLocation (juce::File::userMusicDirectory);

    chooser = std::make_unique<juce::FileChooser> (ko ("없어진 파일을 찾을 폴더 선택 (하위 폴더까지 검색)"), startDir);
    const int browseFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories;

    launchMidiFileChooser (*chooser, browseFlags, [this] (const juce::FileChooser& fc)
    {
        const auto dir = fc.getResult();
        chooser.reset();

        if (dir == juce::File() || ! dir.isDirectory())
            return;

        struct Paths { std::set<juce::File> originals, candidates; };
        std::map<juce::String, Paths> byName;
        std::map<juce::File, std::vector<juce::Uuid>> missing;
        for (int i = 0; i < document.getNumContainers(); ++i)
            for (const auto& cue : document.listAt (i).getAll())
                if (cue.isAudio() && cue.fileMissing && cue.file != juce::File())
                {
                    byName[pathPart (cue.file)].originals.insert (cue.file);
                    missing[cue.file].push_back (cue.id);
                }

        if (! missing.empty())
            for (const auto& item : juce::RangedDirectoryIterator (dir, true, "*", juce::File::findFiles))
                if (auto it = byName.find (pathPart (item.getFile())); it != byName.end())
                    it->second.candidates.insert (item.getFile());

        std::vector<std::pair<juce::Uuid, juce::File>> found;
        bool ambiguous = false;
        for (const auto& [original, ids] : missing)
        {
            const auto& paths = byName.at (pathPart (original));
            if (paths.candidates.empty())
                continue;

            // Require a unique match in both directions. Multiple cues may share one original.
            const auto match = uniqueClosestPath (original, paths.candidates);
            if (match == juce::File() || uniqueClosestPath (match, paths.originals) != original)
            {
                ambiguous = true;
                continue;
            }
            for (const auto& id : ids)
                found.emplace_back (id, match);
        }

        if (found.empty())
        {
            if (ambiguous)
                showWarnings();
            else
                showAlert (ko ("없어진 파일 찾기"), ko ("이 폴더에서 같은 이름의 파일을 찾지 못했습니다."), false);
            return;
        }

        auto& formats = engine.getFormatManager();
        document.perform (ko ("파일 다시 연결"), [this, &found, &formats]
        {
            for (const auto& [id, file] : found)
            {
                int index = -1;
                if (auto* list = document.listContaining (id, &index))
                    list->update (index, [&] (Cue& c) { c.file = file; refreshCueFileInfo (formats, c); });
            }
        });

        showAlert (ko ("없어진 파일 찾기"), juce::String (found.size()) + ko ("개 파일을 다시 연결했습니다."), false);
    });
}

void MainComponent::applyReopenLastProjectPolicy (ReopenLastProjectPolicy policy)
{
    if (! settings.setReopenLastProjectPolicy (policy))
        showAlert (ko ("최근 프로젝트 설정 저장 실패"),
                   ko ("최근 프로젝트 설정을 저장하지 못했습니다. 이전 설정을 유지합니다."), true);
    commands.commandStatusChanged();
}

void MainComponent::rememberLastSessionProject (const juce::File& file)
{
    if (settings.setLastSessionProject (file))
        return;

    // Timer saves are unobserved; suppress only repeated failures of the same desired value.
    const auto desired = file.getFullPathName();
    if (notifiedFailedSession == desired)
        return;

    notifiedFailedSession = desired;
    showAlert (ko ("최근 프로젝트 경로 저장 실패"),
               ko ("프로젝트 파일 저장과 별개로, 최근 프로젝트 경로를 저장하지 못했습니다.\n"
                   "다음 실행에는 이전 프로젝트가 열리고 시작 큐가 실행될 수 있습니다.\n"
                   "프로젝트를 열거나 저장하거나 새로 만들 때 다시 시도합니다."), true);
}

void MainComponent::newProject()
{
    WorkspaceSettingsDialog::closeIfOpen();   // it edits the document that is about to be replaced
    PatchEditorDialog::closeIfOpen();
    AutoLevelDialog::closeIfOpen();
    pendingStartOnOpenCue = juce::Uuid::null();
    controller.resetForNewProject();   // fades, revert history, playlists, waits: nothing of this project survives
    pluginWindows.closeAll();
    engine.stopAll();
    engine.clearCueChains();
    engine.getMasterChain().clear();
    document.newProject();
    rememberLastSessionProject ({});
    engine.setPatches (document.patches, true);
    controller.clearPlayed();
    autoLoadedId = juce::Uuid::null();
    ignorePluginChangesBriefly();
}

void MainComponent::openProjectViaDialog()
{
    if (chooser != nullptr)
        return;

    auto startDir = settings.getLastProjectFile().getParentDirectory();

    if (startDir == juce::File())
        startDir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);

    chooser = std::make_unique<juce::FileChooser> (ko ("프로젝트 열기"), startDir,
                                                   "*" + juce::String (ProjectSerializer::fileExtension) + ";*.gocue");

    const int browseFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

    launchMidiFileChooser (*chooser, browseFlags, [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        chooser.reset();

        if (file != juce::File())
            openProjectFile (file);
    });
}

void MainComponent::openProjectFile (const juce::File& file, bool allowAutoStart)
{
    // Validate first: a broken file must leave the current project (and its plugin chains) untouched.
    juce::StringArray warnings;
    Project candidate;
    const auto result = ProjectDocument::parse (file, candidate, &warnings);

    if (result.failed())
    {
        showAlert (ko ("프로젝트 열기 실패"), result.getErrorMessage(), true);
        return;
    }

    WorkspaceSettingsDialog::closeIfOpen();
    PatchEditorDialog::closeIfOpen();
    AutoLevelDialog::closeIfOpen();
    pendingStartOnOpenCue = juce::Uuid::null();
    controller.resetForNewProject();   // fades, revert history, playlists, waits: nothing of this project survives
    pluginWindows.closeAll();
    engine.stopAll();
    engine.clearCueChains();
    engine.getMasterChain().clear();
    document.adopt (std::move (candidate), file);
    reopenDialog.reset(); // dismiss and invalidate its queued response before any auto-start
    controller.clearPlayed();
    autoLoadedId = juce::Uuid::null();
    document.cues.setLockPlayheadToSelection (document.settings.lockPlayheadToSelection);

    settings.setLastProjectFile (file);
    rememberLastSessionProject (file);
    refreshFileInfoForAllCues();
    restorePluginChainsFromDocument (warnings);
    ignorePluginChangesBriefly();   // restoring saved plugin state is not an edit
    document.markClean();
    nextAutoBackupMs = juce::Time::getMillisecondCounterHiRes() + document.settings.backupIntervalSeconds * 1000.0;
    inspector.refreshPlugins();
    transport.showStatus (ko ("열림: ") + file.getFileName(), false);

    if (! warnings.isEmpty())
        showAlert (ko ("프로젝트를 열었지만 확인이 필요합니다"), warnings.joinIntoString ("\n"), true);

    // never after a warning (a missing file, a cleared hotkey: the operator reads that first), never on a launch that
    // must stay quiet (safe mode, an update restart, a fallback device)
    if (document.settings.startOnOpen && allowAutoStart && autoStartOnOpenAllowed && warnings.isEmpty())
    {
        bool ambiguous = false;
        const auto* target = document.findCueByNumber (document.settings.startOnOpenCue, &ambiguous);
        if (ambiguous)
            transport.showStatus (ko ("대상 없음"), true);
        if (target == nullptr || ! target->armed)
            return;

        // the stop of the previous project owes a chain reset until the audio callback has closed the gate (a large
        // buffer makes that later than this line): the start waits for it in the timer instead of being refused
        pendingStartOnOpenCue = target->id;
        pendingStartOnOpenDeadlineMs = juce::Time::getMillisecondCounterHiRes() + 3000.0;
        tryPendingStartOnOpen();
    }
}

void MainComponent::reopenLastProjectOnStartup (bool openedFromCommandLine, bool reopenedAfterUpdate, bool safeMode)
{
    const auto file = settings.getLastSessionProject();
    const auto decision = decideReopenLastProject (settings.getReopenLastProjectPolicy(),
        { openedFromCommandLine, reopenedAfterUpdate, safeMode,
          file != juce::File(), file.existsAsFile(), document.hasFile() });

    if (decision.clearLastSessionProject)
        rememberLastSessionProject ({});

    if (decision.action == ReopenLastProjectDecision::Action::none)
        return;

    if (decision.action == ReopenLastProjectDecision::Action::open)
    {
        openProjectFile (file, true);
        return;
    }

    if (reopenDialog != nullptr)
        return;

    reopenDialog = std::make_unique<juce::AlertWindow> (ko ("최근 프로젝트 다시 열기"),
        "'" + file.getFileNameWithoutExtension() + ko ("'을(를) 다시 여시겠습니까?") + "\n" + file.getFullPathName(),
        juce::MessageBoxIconType::QuestionIcon, this);
    reopenDialog->addButton (ko ("열기"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    reopenDialog->addButton (ko ("항상 열기"), 2);
    reopenDialog->addButton (ko ("새 프로젝트"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    reopenDialog->setVisible (true);
    ShortcutRouter::watchWindow (reopenDialog.get());

    juce::Component::SafePointer<MainComponent> safeThis (this);
    juce::Component::SafePointer<juce::AlertWindow> prompt (reopenDialog.get());
    reopenDialog->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, prompt, file] (int result)
    {
        if (safeThis == nullptr || prompt == nullptr || safeThis->reopenDialog.get() != prompt.getComponent())
            return;

        safeThis->reopenDialog.reset();
        // Another instance may have delivered a project while the question was up.
        if (safeThis->document.hasFile() || safeThis->document.isDirty())
            return;

        if (result == 1 || result == 2)
        {
            if (result == 2)
                safeThis->applyReopenLastProjectPolicy (ReopenLastProjectPolicy::always);
            safeThis->openProjectFile (file, true);
        }
        else
        {
            safeThis->newProject();
        }
    }));
}

void MainComponent::tryPendingStartOnOpen()
{
    if (pendingStartOnOpenCue.isNull())
        return;

    engine.reapIfNeeded();   // runs the owed reset as soon as the gate is closed

    if (engine.isResetOutstanding() || ! engine.isDeviceRunning() || controller.isPanicLatched())
    {
        if (juce::Time::getMillisecondCounterHiRes() < pendingStartOnOpenDeadlineMs)
            return;   // the timer tries again (the device may still be opening)

        pendingStartOnOpenCue = juce::Uuid::null();
        transport.showStatus (ko ("열 때 시작 취소: 오디오 장치가 준비되지 않았거나 이전 정지 처리가 끝나지 않았습니다"), true);
        return;
    }

    const auto* target = document.findCueAnywhere (pendingStartOnOpenCue);
    if (target == nullptr || ! target->armed)
    {
        pendingStartOnOpenCue = juce::Uuid::null();
        return;
    }

    const auto number = target->number;
    controller.fireSequenceById (pendingStartOnOpenCue);

    if (engine.mayBePlaying() || controller.hasPendingStarts())
    {
        pendingStartOnOpenCue = juce::Uuid::null();
        transport.showStatus (ko ("열 때 시작: ") + number, false);
    }
    else if (engine.isDeviceRunning() && ! engine.isResetOutstanding() && ! controller.isPanicLatched())
    {
        pendingStartOnOpenCue = juce::Uuid::null();   // nothing started for a reason of its own: the controller's message says why
    }
    // else: the device dropped (or a panic landed) between the check and the start - the timer tries again until the deadline
}

void MainComponent::restorePluginChainsFromDocument (juce::StringArray& errors)
{
    const auto factory = engine.makePluginFactory();

    document.forEachList ([&] (CueList& list)   // every list / cart: an inactive list's cues play from hotkeys too
    {
        for (const auto& cue : list.getAll())
            if (! cue.plugins.empty())
                errors.addArray (engine.getCueChain (cue.id).restore (cue.plugins, factory));
    });

    if (! document.masterPlugins.empty())
        errors.addArray (engine.getMasterChain().restore (document.masterPlugins, factory));

    errors.addArray (engine.setPatches (document.patches, true));
}

void MainComponent::captureLivePluginStates (Project& project)
{
    for (auto& patch : project.patches)
        engine.capturePatchInsertStates (patch);

    for (auto& list : project.lists)
        for (auto& cue : list.cues)
            if (auto* chain = engine.findCueChain (cue.id))
                cue.plugins = chain->getStates();

    project.masterPlugins = engine.getMasterChain().getStates();
}

void MainComponent::ignorePluginChangesBriefly()
{
    engine.consumePluginStateChanges();
    ignorePluginChangesUntilMs = juce::Time::getMillisecondCounterHiRes() + pluginChangeGraceMs;
}

void MainComponent::reconcileChainsAfterRestore (const ProjectSnapshot& snapshot, const Project& previous)
{
    const auto factory = engine.makePluginFactory();
    juce::StringArray errors;
    std::set<juce::String> liveIds;

    std::vector<Cue> allCues;   // every list / cart, not only the active one
    document.forEachList ([&allCues] (CueList& list) { for (const auto& c : list.getAll()) allCues.push_back (c); });

    for (const auto& cue : allCues)
    {
        liveIds.insert (cue.id.toString());
        auto* chain = engine.findCueChain (cue.id);

        if (chain == nullptr)
        {
            if (! cue.plugins.empty())
                errors.addArray (engine.getCueChain (cue.id).restore (cue.plugins, factory));
        }
        else if (snapshot.editedChains.count (cue.id) != 0
                 || (! cue.plugins.empty() && previous.findCue (cue.id) == nullptr))   // inspector may already have created an empty chain
        {
            if (chain->matchesStructure (cue.plugins))
                chain->applyStates (cue.plugins);   // same plugins, restored preset / parameters
            else
                errors.addArray (chain->restore (cue.plugins, factory));
        }
    }

    for (const auto& id : engine.getCueChainIds())
        if (liveIds.count (id.toString()) == 0)
            engine.removeCueChain (id);

    if (snapshot.editedChains.count (juce::Uuid::null()) != 0)
    {
        if (engine.getMasterChain().matchesStructure (document.masterPlugins))
            engine.getMasterChain().applyStates (document.masterPlugins);
        else
            errors.addArray (engine.getMasterChain().restore (document.masterPlugins, factory));
    }

    // Compare document values, not the live state: fades can intentionally differ from the document.
    std::set<juce::Uuid> reconciledPlayers;
    for (const auto& p : engine.getPlayingCues())
    {
        if (! reconciledPlayers.insert (p.id).second)
            continue;   // the setters already apply to every instance of this cue

        const auto* cuePtr = document.findCueAnywhere (p.id);

        if (cuePtr == nullptr)
        {
            engine.stop (p.id);
            continue;
        }

        const auto& cue = *cuePtr;
        const auto* before = previous.findCue (p.id);

        // LOAD captures its reader, patch bus and input layout. Rebuild only
        // waiting instances; started players keep their existing routing.
        if (engine.isLoaded (p.id) && (before == nullptr || before->file != cue.file
            || before->patchId != cue.patchId || before->type != cue.type
            || before->numChannels != cue.numChannels
            || before->mic.firstInput != cue.mic.firstInput || before->mic.numInputs != cue.mic.numInputs))
        {
            engine.unload (p.id);

            if (cue.makesSound() && ! cue.fileMissing && (cue.isMic() || cue.file != juce::File()))
                engine.load (cue, 0.0);
        }

        if (before == nullptr || before->gainDb != cue.gainDb)
            engine.setLiveGainDb (p.id, cue.gainDb);

        const bool levelsChanged = before == nullptr || before->levels.inputDb != cue.levels.inputDb
                                    || before->levels.outputDb != cue.levels.outputDb
                                    || before->levels.crosspointDb != cue.levels.crosspointDb;
        const bool trimChanged = before == nullptr || ! (before->trim == cue.trim);

        if (levelsChanged && trimChanged)
            engine.setLiveLevels (p.id, cue.levels, cue.trim);
        else if (levelsChanged)
            engine.setLiveLevelMatrix (p.id, cue.levels);
        else if (trimChanged)
            engine.setLiveTrim (p.id, cue.trim);

        if (before == nullptr || before->audio.rate != cue.audio.rate)
            engine.setLiveRate (p.id, cue.audio.rate);
        if (before == nullptr || before->audio.startSeconds != cue.audio.startSeconds || before->audio.endSeconds != cue.audio.endSeconds)
            engine.setLiveRegion (p.id, cue.audio.startSeconds, cue.audio.endSeconds);
        if (before == nullptr || before->audio.firstSliceCount != cue.audio.firstSliceCount
            || ! std::equal (before->audio.slices.begin(), before->audio.slices.end(), cue.audio.slices.begin(), cue.audio.slices.end(),
                             [] (const Slice& a, const Slice& b) { return a.seconds == b.seconds && a.playCount == b.playCount; }))
            engine.setLiveSlices (p.id, cue.audio.slices, cue.audio.firstSliceCount);
        if (before == nullptr || before->audio.playCount != cue.audio.playCount || before->audio.infiniteLoop != cue.audio.infiniteLoop)
            engine.setLivePlayCount (p.id, cue.audio.playCount, cue.audio.infiniteLoop);

        const auto& envelope = cue.audio.envelope;
        if (before == nullptr || before->audio.envelope.enabled != envelope.enabled
            || before->audio.envelope.linear != envelope.linear || before->audio.envelope.lockToTrim != envelope.lockToTrim
            || ! std::equal (before->audio.envelope.points.begin(), before->audio.envelope.points.end(), envelope.points.begin(), envelope.points.end(),
                             [] (const EnvelopePoint& a, const EnvelopePoint& b) { return a.x == b.x && a.level == b.level; }))
            engine.setLiveEnvelope (p.id, envelope);
    }

    ignorePluginChangesBriefly();   // replaying saved state is not a new edit
    inspector.refreshPlugins();
    PluginDialogs::chainChanged (&engine.getMasterChain());

    if (! errors.isEmpty())
        showAlert (ko ("일부 플러그인을 되돌리지 못했습니다"), errors.joinIntoString ("\n"), false);
}

void MainComponent::openProjectFromCommandLine (const juce::String& commandLine)
{
    const juce::ArgumentList args ("Enqueue", commandLine);

    for (const auto& arg : args.arguments)
    {
        const auto file = arg.resolveAsFile();

        if (file.existsAsFile() && file.hasFileExtension (ProjectSerializer::openableExtensions))
        {
            confirmReplaceProjectThen ([this, file] { openProjectFile (file); });   // never silently over a running show
            return;
        }
    }
}

void MainComponent::backupBeforeSave (const juce::File& file)
{
    const auto& s = document.settings;

    if (! s.backupBeforeSave || ! file.existsAsFile())
        return;

    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    const auto key = file.getFullPathName();

    if (const auto it = lastSaveBackupByPath.find (key); it != lastSaveBackupByPath.end() && nowMs - it->second < 60 * 1000.0)
        return;   // at most one pre-save backup per minute for this file

    const auto result = BackupManager::copyToBackups (file, juce::Time::getCurrentTime());

    if (result.failed())
    {
        transport.showStatus (ko ("백업 실패: ") + result.getErrorMessage(), true);
        return;
    }

    lastSaveBackupByPath[key] = nowMs;

    if (s.rotateBackups)
        BackupManager::rotate (BackupManager::backupDirFor (file), juce::Time::getCurrentTime());
}

void MainComponent::autoBackupIfDue()
{
    const auto& s = document.settings;

    if (! s.autoBackup || ! document.hasFile() || ! document.isDirty())
        return;

    const double nowMs = juce::Time::getMillisecondCounterHiRes();

    if (nowMs < nextAutoBackupMs)
        return;

    // not while cues play or the show mode is on: capturing plugin states holds the callback lock, and the disk write
    // sits on the message thread. It runs at the next idle tick instead.
    if (engine.getNumPlaying() > 0 || showMode)
        return;

    nextAutoBackupMs = nowMs + s.backupIntervalSeconds * 1000.0;

    // the unsaved state itself goes into the backup folder, so a crash loses at most one interval
    auto project = document.toProject();
    captureLivePluginStates (project);

    const auto target = BackupManager::makeUniqueBackupFile (document.getFile(), juce::Time::getCurrentTime());
    const auto result = ProjectSerializer::save (project, target);

    if (result.failed())
    {
        transport.showStatus (ko ("자동 백업 실패: ") + result.getErrorMessage(), true);
        return;
    }

    if (s.rotateBackups)
        BackupManager::rotate (target.getParentDirectory(), juce::Time::getCurrentTime());
}

bool MainComponent::writeProjectToFile (juce::File file)
{
    // Only finish once a file was chosen. Cancelling Save As leaves the recording running.
    if (controller.getNumRecorded() > 0)
        finishSequenceRecording();

    if (! file.hasFileExtension (ProjectSerializer::openableExtensions))
        file = file.withFileExtension (ProjectSerializer::fileExtension);

    backupBeforeSave (file);

    const auto result = document.save (file, [this] (Project& project) { captureLivePluginStates (project); });
    nextAutoBackupMs = juce::Time::getMillisecondCounterHiRes() + document.settings.backupIntervalSeconds * 1000.0;

    if (result.failed())
    {
        showAlert (ko ("저장 실패"), result.getErrorMessage(), true);
        return false;
    }

    settings.setLastProjectFile (file);
    rememberLastSessionProject (file);
    transport.showStatus (ko ("저장됨: ") + file.getFileName(), false);
    return true;
}

void MainComponent::saveProject (bool saveAs, std::function<void (bool)> then)
{
    table.finishEditing();       // what is being typed is what gets saved
    inspector.finishEditing();

    auto writeTo = [this, then] (juce::File file)
    {
        const bool ok = writeProjectToFile (file);

        if (then)
            then (ok);
    };

    if (! saveAs && document.hasFile())
    {
        writeTo (document.getFile());
        return;
    }

    if (chooser != nullptr)
    {
        if (then)
            then (false);

        return;
    }

    juce::File suggested;

    if (document.hasFile())
    {
        suggested = document.getFile();
    }
    else
    {
        auto dir = settings.getLastProjectFile().getParentDirectory();

        if (dir == juce::File())
            dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);

        suggested = dir.getChildFile (ko ("새 프로젝트") + juce::String (ProjectSerializer::fileExtension));
    }

    chooser = std::make_unique<juce::FileChooser> (ko ("프로젝트 저장"), suggested,
                                                   "*" + juce::String (ProjectSerializer::fileExtension));

    const int browseFlags = juce::FileBrowserComponent::saveMode
                          | juce::FileBrowserComponent::canSelectFiles
                          | juce::FileBrowserComponent::warnAboutOverwriting;

    launchMidiFileChooser (*chooser, browseFlags, [this, writeTo, then] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        chooser.reset();

        if (file == juce::File())
        {
            if (then)
                then (false);

            return;
        }

        writeTo (file);
    });
}

void MainComponent::confirmReplaceProjectThen (std::function<void()> action, const juce::String& question)
{
    const int playing = engine.getNumPlaying();

    const bool pendingStarts = controller.hasPendingStarts();

    if (playing == 0 && ! showMode && ! pendingStarts)
    {
        confirmDiscardChangesThen (std::move (action));
        return;
    }

    const auto what = question.isNotEmpty() ? question : ko ("다른 프로젝트를 열까요?");
    const auto message = playing > 0 ? ko ("재생 중인 큐 ") + juce::String (playing) + ko ("개가 모두 멈춥니다. ") + what
                       : pendingStarts ? ko ("예약된 시작(대기·자동 진행)이 취소됩니다. ") + what
                                       : ko ("쇼 모드입니다. ") + what;

    juce::Component::SafePointer<MainComponent> safeThis (this);
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::WarningIcon)
                                      .withTitle (playing > 0 ? ko ("재생 중인 큐가 있습니다") : ko ("쇼 모드"))
                                      .withMessage (message)
                                      .withButton (playing > 0 ? ko ("모두 멈추고 계속") : ko ("계속"))
                                      .withButton (ko ("취소"))
                                      .withAssociatedComponent (this),
                                  [safeThis, action] (int result)
                                  {
                                      if (safeThis != nullptr && result == 1)
                                          safeThis->confirmDiscardChangesThen (action);
                                  });
}

void MainComponent::askSaveBeforeUpdate (std::function<void (bool)> reply)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    if (updateSavePending)
    {
        if (updateSaveDialog != nullptr)
            updateSaveDialog->toFront (true);
        reply (false);
        return;
    }

    discardForUpdate = false;
    if (controller.isRecording() || ! isIdleForInterruptions())
    {
        reply (false);
        return;
    }

    table.finishEditing();
    inspector.finishEditing();
    if (! document.isDirty())
    {
        reply (true);
        return;
    }

    if (auto* window = dynamic_cast<juce::ResizableWindow*> (getTopLevelComponent()))
    {
        window->setVisible (true);
        window->setMinimised (false);
        window->toFront (true);
    }

    auto* alert = new juce::AlertWindow (ko ("업데이트 설치"),
        "\"" + document.getDisplayName() + "\"" + ko ("에 저장하지 않은 변경 사항이 있습니다. 저장하시겠습니까?"),
        juce::MessageBoxIconType::QuestionIcon, this);
    alert->addButton (ko ("예"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    alert->addButton (ko ("아니오"), 2);
    alert->setVisible (true);
    updateSaveDialog = alert;
    updateSavePending = true;

    juce::Component::SafePointer<MainComponent> safeThis (this);
    auto finish = [safeThis, reply = std::move (reply)] (bool proceed)
    {
        if (safeThis != nullptr)
            safeThis->updateSavePending = false;
        reply (safeThis != nullptr && proceed);
    };
    ShortcutRouter::watchWindow (alert);
    alert->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, finish] (int result)
    {
        if (safeThis == nullptr)
        {
            finish (false);
            return;
        }

        safeThis->updateSaveDialog = nullptr;
        if (result == 1)
            safeThis->saveProject (false, finish);
        else
        {
            safeThis->discardForUpdate = result == 2;
            finish (result == 2);
        }
    }), true);
    alert->toFront (true);
}

void MainComponent::applyUpdateDecisionBeforeQuit()
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    // Only the installer's shutdown request consumes this, never a manual close.
    if (std::exchange (discardForUpdate, false))
        document.markClean();
}

void MainComponent::confirmDiscardChangesThen (std::function<void()> action)
{
    table.finishEditing();
    inspector.finishEditing();

    if (! document.isDirty())
    {
        if (action)
            action();

        return;
    }

    if (discardDialog != nullptr)   // already asking (a second close request while the dialog is up)
    {
        discardDialog->toFront (true);
        return;
    }

    auto* alert = new juce::AlertWindow (ko ("변경 사항 저장"),
                                         "\"" + document.getDisplayName() + "\"" + ko ("에 저장하지 않은 변경 사항이 있습니다. 저장할까요?"),
                                         juce::MessageBoxIconType::QuestionIcon, this);
    alert->addButton (ko ("저장"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    alert->addButton (ko ("저장 안 함"), 2);
    alert->addButton (ko ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    alert->setVisible (true);
    discardDialog = alert;

    juce::Component::SafePointer<MainComponent> safeThis (this);
    ShortcutRouter::watchWindow (alert);
    alert->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, action] (int result)
    {
        if (safeThis == nullptr)
            return;

        if (result == 1)
            safeThis->saveProject (false, [action] (bool ok) { if (ok && action) action(); });
        else if (result == 2 && action)
            action();
    }), true);
}

void MainComponent::refreshFileInfoForAllCues()
{
    const bool wasDirty = document.isDirty();
    auto& formats = engine.getFormatManager();

    document.forEachList ([&formats] (CueList& list)
    {
        for (int i = 0; i < list.size(); ++i)
            list.update (i, [&formats] (Cue& c) { refreshCueFileInfo (formats, c); });
    });

    if (! wasDirty)
        document.markClean();
}

void MainComponent::showPluginManager()
{
    if (pluginManagerWindow == nullptr)
    {
        pluginManagerWindow = std::make_unique<PluginManagerWindow> (engine.getPluginHost(), settings);
        pluginManagerWindow->centreAroundComponent (this, pluginManagerWindow->getWidth(), pluginManagerWindow->getHeight());
    }

    pluginManagerWindow->setLocked (showMode);
    pluginManagerWindow->open();
}

void MainComponent::showYouTubeWindow()
{
    if (youtubeWindow == nullptr)
    {
        youtubeWindow = std::make_unique<YouTubeWindow> (settings, juce::JUCEApplication::getInstance()->getApplicationVersion());
        youtubeWindow->onAddToQueue = [this] (const juce::File& file)
        {
            if (showMode)
                return false;   // editing is locked: the file stays in the folder

            addCuesFromFiles (juce::StringArray (file.getFullPathName()), -1);   // the end of the list (or cart)
            return true;
        };
    }

    youtubeWindow->open();
}

void MainComponent::showAbout()
{
    juce::String text;
    text << "Enqueue " << juce::JUCEApplication::getInstance()->getApplicationVersion() << ko (" (앤큐)") << "\n"
         << ko ("Windows용 오디오 큐 플레이어") << "\n\n"
         << "JUCE " << JUCE_MAJOR_VERSION << "." << JUCE_MINOR_VERSION << "." << JUCE_BUILDNUMBER << "\n"
         << ko ("ASIO: ") << (JUCE_ASIO ? ko ("지원") : ko ("미포함 (WASAPI 전용)")) << "\n"
         << ko ("자동 업데이트: ") << (Updater::isAvailable() ? Updater::getAppcastUrl() : ko ("비활성 (빌드 시 appcast 미설정)"));

    showAlert (ko ("앤큐 정보"), text, false);
}

void MainComponent::showAlert (const juce::String& title, const juce::String& message, bool isError, std::function<void()> then)
{
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (isError ? juce::MessageBoxIconType::WarningIcon
                                                             : juce::MessageBoxIconType::InfoIcon)
                                      .withTitle (title)
                                      .withMessage (message)
                                      .withButton (ko ("확인"))
                                      .withAssociatedComponent (this),
                                  [then = std::move (then)] (int) { if (then) then(); });
}

void MainComponent::updateTransportStandby()
{
    transport.setStandbyCue (document.cues.getPlayheadIndex(), document.cues.getPlayhead());
    auto context = document.getContainerInfo (document.getActiveContainer()).name;
    if (document.settings.lockPlayheadToSelection)
        context << ko (" · 플레이헤드 잠금");
    transport.setContextText (context);
    auto number = [this] (int index)
    {
        if (! document.cues.isValidIndex (index))
            return juce::String ("--");
        const auto& cue = document.cues.get (index);
        return cue.number.isNotEmpty() ? cue.number : "#" + juce::String (index + 1);
    };
    auto goKeysHint = [this]
    {
        // 설정 > 스페이스바 재생/일시정지: a plain Space is no longer plain GO - the hint says what it does now
        const juce::KeyPress space (juce::KeyPress::spaceKey);
        auto goKeys = shortcuts->getKeys ("transport.go");
        if (! (settings.getSpaceBarPlayPause() && (goKeys.contains (space) || shortcuts->getKeys ("transport.pauseToggle").contains (space))))
            return ShortcutDisplay::currentKeys (shortcuts.get(), CommandIDs::go) + " = GO";
        goKeys.removeAllInstancesOf (space);
        return ko ("Space = 재생/일시정지") + (goKeys.isEmpty() ? juce::String() : ko (" · ") + ShortcutDisplay::keys (goKeys) + " = GO");
    };
    containerTabs.setInfoText (document.isActiveCart() ? ko ("카트: 버튼 클릭 = 실행")
                                : ko ("선택 ") + number (document.cues.getSelectedIndex())
                                    + ko (" · 다음 ") + number (document.cues.getPlayheadIndex()) + ko (" · ") + goKeysHint());
}

void MainComponent::updateAudioStatus()
{
    auto& devices = engine.getDeviceManager();
    auto* device = devices.getCurrentAudioDevice();
    if (device == nullptr || ! device->isOpen())
    {
        footer.setAudioStatus (ko ("오디오 장치 없음"));
        return;
    }

    const double rate = device->getCurrentSampleRate();
    const int buffer = device->getCurrentBufferSizeSamples();
    const int reportedLatency = device->getOutputLatencyInSamples();
    const auto deviceText = devices.getCurrentAudioDeviceType() + ko (" · ") + device->getName();
    juce::StringArray deviceSettings, measurements;
    if (rate > 0.0 && std::isfinite (rate))
    {
        deviceSettings.add (juce::String (rate / 1000.0, std::fmod (rate, 1000.0) == 0.0 ? 0 : 1) + " kHz");
        deviceSettings.add (juce::String (buffer) + " samples");
        const int latencySamples = reportedLatency > 0 ? reportedLatency : juce::jmax (0, buffer);
        deviceSettings.add (ko ("출력 지연 ") + juce::String ((double) latencySamples / rate * 1000.0, 1) + " ms");
    }
    measurements.add ("CPU " + juce::String (devices.getCpuUsage() * 100.0, 1) + "%");

    // what went out since the last second: the peak, the blocks over 0 dBFS (an ASIO driver clips there) and the xruns
    const auto diag = engine.takeOutputDiagnostics();
    juce::String peak = ko ("피크 ");

    if (diag.peak > 0.0f)
    {
        const float db = juce::Decibels::gainToDecibels (diag.peak, -100.0f);
        peak << (db > 0.0f ? "+" : "") << juce::String (db, 1) << " dB";
    }
    else
    {
        peak << "--";
    }
    measurements.add (peak);

    if (diag.clippedBlocks > 0)
        measurements.add (ko ("클립 ") + juce::String (diag.clippedBlocks) + ko ("회"));

    if (diag.readShortfalls > 0)
        measurements.add (ko ("읽기 끊김 ") + juce::String (diag.readShortfalls) + ko ("회"));

    measurements.add ("xrun " + juce::String (diag.xruns));
    juce::StringArray parts { deviceText };
    parts.addArray (deviceSettings);
    parts.addArray (measurements);
    const auto status = parts.joinIntoString (ko (" · "));
    footer.setAudioStatusParts (deviceText, deviceSettings, measurements, diag.clippedBlocks > 0 || diag.xruns > 0 || diag.readShortfalls > 0,
                           status + "\n" + ko ("피크 = 최근 갱신(약 1초) 구간에서 앱 출력이 낸 최고 샘플 레벨")
                                  + "\n" + ko ("클립 = 장치를 연 뒤 앱 출력이 0 dBFS를 넘은 블록 수(누적, 장치의 변환 전 값)")
                                  + "\n" + ko ("읽기 끊김 = 장치를 연 뒤 큐 파일을 제때 읽지 못해 소리가 비었던 블록 수(누적, 위치를 옮긴 직후는 빼고)")
                                  + "\n" + ko ("xrun = 장치를 연 뒤 드라이버가 보고한 끊김 + 시간 예산을 넘긴 콜백 수(누적). 0이어도 끊김이 없다는 뜻은 아닙니다"));
}

//==============================================================================
void MainComponent::panicFromAnywhere (double eventTimeMs, bool hardStop)
{
    juce::ignoreUnused (eventTimeMs); // gesture was decided from observation times, before message-queue delay
    if (engine.mayBePlaying() || showMode || controller.hasPendingStarts() || controller.getFadeRunner().getNumRunning() > 0)
    {
        controller.panicAll (hardStop);
        return;
    }
    // With no cue, a self-generating plugin still needs the output gate closed.
    if (hardStop)
        engine.stopAll();
    else
        engine.silenceOutput();
}

void MainComponent::installEscapePolicy (juce::Component& root)
{
    // Every text field cancels its edit on Esc. Panic belongs to the current
    // mapping's hook/router path, independently of this cancellation callback.
    for (auto* child : root.getChildren())
    {
        if (auto* editor = dynamic_cast<juce::TextEditor*> (child))
        {
            if (! editor->onEscapeKey)
            {
                juce::Component::SafePointer<juce::TextEditor> safeEditor (editor);
                editor->onEscapeKey = [safeEditor]
                {
                    if (safeEditor != nullptr)
                        safeEditor->giveAwayKeyboardFocus();
                };
            }
        }
        else if (child != nullptr)
            installEscapePolicy (*child);
    }
}

void MainComponent::timerCallback()
{
    if (remoteService != nullptr) remoteService->dispatchPending();
    if (loudnessScan != nullptr)
        loudnessScan->setBusy (engine.mayBePlaying());   // cues playing: the scan reads slowly, playback's reads first

    if (releaseGoWhenSpaceUp && ! juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::spaceKey) && ! shortcutRouter->anyGoKeyHeld())
    {
        releaseGoWhenSpaceUp = false;
        shortcuts->activations().consumeRelease();
        controller.goKeyReleased();
    }

    if (midiInput != nullptr && midiRouter != nullptr)
    {
        const auto summary = ShortcutDisplay::midiSummary (*midiInput, shortcuts.get());
        const int waiting = midiRouter->waitingBindings();
        auto detail = summary;
        if (waiting > 0) detail += ko ("\n규칙 준비 대기 ") + juce::String (waiting);
        const auto counts = midiInput->counters();
        footer.setMidiStatus (summary, detail + ko ("\nCC는 연결 뒤 첫 값은 기준값이라 실행되지 않음. 페달·버튼은 노트 권장.")
            + ko ("\n과부하 누계: 손실 ") + juce::String (counts.dropped) + ko (" / 패닉 손실 ") + juce::String (counts.panicDropped)
            + ko (" / 100ms 초과 ") + juce::String (counts.stale), midiInput->hasInputFault());
    }
    auto& meter = engine.getLoudnessMeter();
    meter.poll();
    const auto& stats = meter.getStats();
    const auto subBlockCount = stats.getSubBlockCount();
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    if (subBlockCount > lastLoudnessSubBlockCount)
        lastLoudnessSubBlockMs = nowMs;
    lastLoudnessSubBlockCount = subBlockCount;
    // A stopped device leaves the last readings in the meter. Hide them without clearing its average history. The
    // sub-block counter jumps once a callback (a burst of 100 ms sub-blocks), so a large ASIO buffer can leave it
    // still for over a second between callbacks - the "no audio" wait must clear the whole callback interval plus a
    // timer tick, not a flat second.
    const double sr = engine.getSampleRate();
    const double callbackMs = sr > 0.0 ? engine.getBlockSize() * 1000.0 / sr : 0.0;
    const double staleAfterMs = juce::jmax (1000.0, callbackMs * 2.5 + 200.0);
    const bool receivingAudio = subBlockCount > 0 && nowMs - lastLoudnessSubBlockMs < staleAfterMs;
    const auto momentary = stats.momentary();
    const int windowSeconds = settings.getLufsAverageSeconds();
    const auto average = stats.windowed (windowSeconds);
    transport.setLoudness (receivingAudio && momentary.valid, momentary.value,
                           receivingAudio && average.valid, average.value, windowSeconds);

    if (--windowScanCountdown <= 0)
    {
        windowScanCountdown = 30;   // once a second
        installEscapePolicy (inspector);
        updateAudioStatus();
    }

    engine.reapIfNeeded();   // finished players are destroyed here, never from the audio thread's callback
    tryPendingStartOnOpen();

    // nothing in this window holds the keyboard (a field gave the focus away on Enter): the list view takes it back,
    // or the cue hotkeys and shortcuts - which live on this component - would be unreachable until the next click
    if (auto* peer = getPeer(); peer != nullptr && peer->isFocused() && juce::Component::getCurrentlyFocusedComponent() == nullptr)
    {
        if (document.isActiveCart())
            cart.grabKeyboardFocus();
        else
            table.focusTable();
    }
    if (activeCuesWindow != nullptr && activeCuesWindow->isVisible())
        if (auto* peer = activeCuesWindow->getPeer(); peer != nullptr && peer->isFocused()
            && juce::Component::getCurrentlyFocusedComponent() == nullptr)
            activeCuesWindow->focusContent();

    auto playback = remote::PlaybackSnapshot::capture (engine, controller);
    auto& playing = playback.playing;
    const auto& fades = playback.fades;
    const auto volumeBadges = VolumeCue::badgesFor (playing, fades, activeCues.findCue);
    transport.setPlayingCount (playback.running, playback.paused);
    activeCues.setPlayingCount (playback.running, playback.paused);
    transport.setGoLocked (playback.goLocked);
    inspector.setPlayback (playing);

    if (closeContinuation != nullptr)   // "start on close" cue: quit once its run has finished (or after the deadline)
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        const bool runOver = ! controller.isCueActive (closeCueId) && ! controller.hasPendingFor (closeCueId);   // a fade / group counts too

        if (runOver || now > closeDeadlineMs)
        {
            auto then = std::move (closeContinuation);
            closeContinuation = nullptr;
            then();
            return;
        }
    }

    // the waits counting down (pre-waits to a scheduled start, post-waits, wait cues): the table's wait cells and the
    // active cues panel show them against the controller's clock
    auto& waits = playback.waits;
    const double waitClock = playback.waitClock;
    if (remoteService != nullptr) remoteService->publish (playback);

    if (activeCuesVisible)
        activeCues.setPlayingCues (playing, waits, waitClock, volumeBadges);

    if (activeCuesWindow != nullptr && activeCuesWindow->isVisible())
    {
        activeCuesWindow->getPanel().setNewestFirst (activeCues.isNewestFirst());
        activeCuesWindow->setPlayingCues (playing, waits, waitClock, volumeBadges);
    }

    if (cart.isVisible())
        cart.setPlayingCues (playing);

    table.setRunningWaits (std::move (waits), waitClock);
    table.setPlayingCues (std::move (playing), volumeBadges);
    footer.setCueCount (document.cues.size());
    footer.setWarningCount (countBrokenCues());
    controller.checkWallClock (juce::Time::getCurrentTime());

    // a knob moved in a plugin editor: the project needs saving (but not right after a restore)
    const bool changed = engine.consumePluginStateChanges();

    if (changed && juce::Time::getMillisecondCounterHiRes() >= ignorePluginChangesUntilMs)
        document.markDirty();

    autoBackupIfDue();
}

void MainComponent::cueListStructureChanged()
{
    updateTransportStandby();
    commands.commandStatusChanged();
    refreshLoudnessMatches();   // a new cue is measured, a removed one forgotten
}

void MainComponent::cueChanged (int index)
{
    updateTransportStandby();
    refreshLoudnessMatches();   // a new file or region is measured

    // a loaded instance holds a copy of the cue: after an edit it would play the old settings
    if (document.cues.isValidIndex (index))
    {
        const auto& cue = document.cues.get (index);

        if (engine.isLoaded (cue.id))
        {
            engine.unload (cue.id);

            if (cue.makesSound() && ! cue.fileMissing && (cue.isMic() || cue.file != juce::File()))
                engine.load (cue, 0.0);
        }
    }
}

void MainComponent::cueSelectionChanged (int)
{
    updateTransportStandby();
    commands.commandStatusChanged();
}

void MainComponent::playheadChanged (int index)
{
    updateTransportStandby();
    commands.commandStatusChanged();

    // auto-load: the standby cue is prepared as soon as the playhead lands on it; the previous one is let go
    const juce::Uuid standbyId = document.cues.isValidIndex (index) ? document.cues.get (index).id : juce::Uuid::null();

    if (! autoLoadedId.isNull() && autoLoadedId != standbyId)
    {
        engine.unload (autoLoadedId);
        autoLoadedId = juce::Uuid::null();
    }

    if (document.cues.isValidIndex (index))
    {
        const auto& cue = document.cues.get (index);

        if (cue.autoLoad && ! cue.fileMissing && cue.file != juce::File() && ! engine.isLoaded (cue.id) && ! engine.isPlaying (cue.id))
            if (engine.load (cue, 0.0))
                autoLoadedId = cue.id;
    }
}

void MainComponent::addContainer (bool isCart)
{
    if (showMode)
        return;

    const juce::String name = (isCart ? ko ("카트 ") : ko ("큐 리스트 ")) + juce::String (document.getNumContainers() + 1);
    document.perform (isCart ? ko ("카트 추가") : ko ("큐 리스트 추가"), [this, name, isCart]
    {
        document.setActiveContainer (document.addContainer (name, isCart));
    });
}

void MainComponent::renameContainer (int index)
{
    if (showMode || index < 0 || index >= document.getNumContainers())
        return;

    auto* alert = new juce::AlertWindow (ko ("이름 바꾸기"), ko ("리스트 / 카트 이름"), juce::MessageBoxIconType::NoIcon, this);
    alert->addTextEditor ("name", document.getContainerInfo (index).name);
    alert->addButton (ko ("확인"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    alert->addButton (ko ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<MainComponent> safeThis (this);
    ShortcutRouter::watchWindow (alert);
    alert->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, alert, index] (int result)
    {
        if (safeThis == nullptr || result != 1)
            return;

        const auto name = alert->getTextEditorContents ("name").trim();

        if (name.isEmpty() || index >= safeThis->document.getNumContainers())
            return;

        safeThis->document.perform (ko ("이름 바꾸기"), [safeThis, index, name] { safeThis->document.renameContainer (index, name); });
    }), true);
    focusAlertEditor (*alert, "name");
}

void MainComponent::removeContainer (int index)
{
    if (showMode || index < 0 || index >= document.getNumContainers() || document.getNumContainers() <= 1)
        return;

    const auto info = document.getContainerInfo (index);
    const auto ids = document.cueIdsOf (index);   // active or not: hotkeys / control cues may have started them

    document.perform (ko ("리스트/카트 삭제: ") + info.name, [this, index, ids]
    {
        // perform() captures the live plugin states before any chain is removed.
        for (const auto& id : ids)
        {
            controller.stopCue (id);
            engine.removeCueChain (id);
        }

        document.removeContainer (index);
    }, { {}, true });
}

void MainComponent::moveContainer (int from, int to)
{
    const int count = document.getNumContainers();

    if (showMode || from == to || ! juce::isPositiveAndBelow (from, count) || ! juce::isPositiveAndBelow (to, count))
        return;

    document.perform (ko ("탭 순서 변경"), [this, from, to] { document.moveContainer (from, to); });
}

void MainComponent::toggleContainerCart (int index)
{
    if (showMode || index < 0 || index >= document.getNumContainers())
        return;

    const auto info = document.getContainerInfo (index);
    document.perform (info.isCart ? ko ("큐 리스트로 전환") : ko ("카트로 전환"), [this, index, info]
    {
        document.setContainerCart (index, ! info.isCart, info.cartRows, info.cartCols);
    });
}

void MainComponent::setContainerGrid (int index)
{
    if (showMode || index < 0 || index >= document.getNumContainers())
        return;

    const auto info = document.getContainerInfo (index);
    auto* alert = new juce::AlertWindow (ko ("카트 격자 크기"), ko ("행 x 열 (1~15)"), juce::MessageBoxIconType::NoIcon, this);
    alert->addTextEditor ("rows", juce::String (info.cartRows), ko ("행"));
    alert->addTextEditor ("cols", juce::String (info.cartCols), ko ("열"));
    alert->addButton (ko ("확인"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    alert->addButton (ko ("취소"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<MainComponent> safeThis (this);
    ShortcutRouter::watchWindow (alert);
    alert->enterModalState (true, juce::ModalCallbackFunction::create ([safeThis, alert, index] (int result)
    {
        if (safeThis == nullptr || result != 1 || index >= safeThis->document.getNumContainers())
            return;

        const int rows = juce::jlimit (1, CueContainer::maxGrid, alert->getTextEditorContents ("rows").getIntValue());
        const int cols = juce::jlimit (1, CueContainer::maxGrid, alert->getTextEditorContents ("cols").getIntValue());
        const auto current = safeThis->document.getContainerInfo (index);
        safeThis->document.perform (ko ("카트 격자 크기"), [safeThis, index, current, rows, cols]
        {
            safeThis->document.setContainerCart (index, current.isCart, rows, cols);
        });
    }), true);
    focusAlertEditor (*alert, "rows");
}

void MainComponent::updateContainerView()
{
    const bool isCart = document.isActiveCart();
    const auto info = document.getContainerInfo (document.getActiveContainer());
    cart.setGrid (info.cartRows, info.cartCols);
    cart.setVisible (isCart);
    table.setVisible (! isCart);
    containerTabs.refresh();
    updateTransportStandby();
    commands.commandStatusChanged();

    if (remoteInput) return;
    if (isCart)
        cart.grabKeyboardFocus();
    else
        table.focusTable();
}

void MainComponent::containersChanged()
{
    updateContainerView();
    refreshLoudnessMatches();   // a list switched or removed: counted again once it is done
}

void MainComponent::refreshLoudnessMatches()
{
    const bool on = document.settings.autoLevelEnabled && loudnessScan != nullptr;
    engine.clearLoudnessMatches();
    matchAudioCues = matchMatched = matchWaiting = 0;

    if (on)
    {
        const double target = document.settings.autoLevelTargetLufs;
        std::set<juce::Uuid> seen;   // a list being switched is briefly in two places: each cue once

        document.forEachList ([this, target, &seen] (CueList& list)
        {
            for (const auto& c : list.getAll())
            {
                // slices that skip, repeat or loop a part play something else than the region: the leveler rides those
                if (! c.isAudio() || c.file == juce::File()
                    || ! c.audio.playsStraightThrough (c.regionStart(), c.regionEnd() > c.regionStart() ? c.regionEnd() : -1.0)
                    || ! seen.insert (c.id).second)
                    continue;

                ++matchAudioCues;

                if (const auto measured = loudnessScan->lookup (c.file, c.audio.startSeconds, c.audio.endSeconds))
                {
                    if (measured->valid)   // too short or silent: no match, the leveler rides it like any sound
                    {
                        engine.setLoudnessMatchDb (c.id, loudnessMatchDb (*measured, target));
                        ++matchMatched;
                    }
                }
                else
                {
                    ++matchWaiting;
                }
            }
        });
    }

    engine.setLoudnessMatchActive (on);
}

void MainComponent::documentStateChanged()
{
    refreshLoudnessMatches();   // first: switched on, the cues know their matches before the master's switch turns
    engine.setAutoLevel (document.settings.autoLevelEnabled, document.settings.autoLevelTargetLufs);
    unsavedChanges.store (document.isDirty(), std::memory_order_relaxed);
    updateInputsWanted();
    commands.commandStatusChanged();   // undo / redo names and availability
    document.cues.setLockPlayheadToSelection (document.settings.lockPlayheadToSelection);
    table.setRowSize (document.settings.rowSize);
    transport.setPanicSeconds (document.settings.panicSeconds);
    transport.setFadeOutSeconds (document.settings.fadeOutSeconds);
    transport.setAuditionMode (document.settings.alwaysAudition);
    updateTransportStandby();

    if (onWindowTitleChanged)
        onWindowTitleChanged (document.getWindowTitle());
}

} // namespace gocue
