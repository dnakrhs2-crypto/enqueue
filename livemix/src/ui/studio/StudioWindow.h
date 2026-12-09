#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace gocue::livemix
{
class MixDocument;
class LiveMixSettings;
}

namespace gocue::livemix::studio
{
class StudioController;
class StudioExportWindow;

/** 레코딩 (gom 2026-12-09): the DVW edit window inside LiveMix - the mic channels (up to 8) recorded raw, before any
    plugin, and cut-edited (Ctrl+E, cut / copy / paste, delete, fades, the smart tool; nothing moves by itself), then
    exported one file per track. A window of its own, any size: the 세션 menu, the top bar (time, ■ ▶ ●, 합방으로 보낼
    소리, 내보내기), the track headers, the lanes and the bottom scroll bar. The main window owns it (made on first use)
    and keeps it, hidden, while LiveMix runs. */
class StudioWindow : public juce::DocumentWindow
{
public:
    StudioWindow (MixDocument&, LiveMixSettings&);
    ~StudioWindow() override;

    /** Shows the window in front, with the keyboard (Space stops a take at once); the first time 1200 x 800, centred
        on 'over' (LiveMix's window). Also used directly to secure unsaved changes on shutdown. */
    void open (juce::Component* over = nullptr);
    void chooseSessionFolder (juce::Component* over);

    /** The close button: a take running stops, then a session with unsaved changes is secured as for 새 세션 (a
        file: saved; never saved: 저장 / 저장 안 함 / 취소). 취소 keeps the window open. 저장 안 함 drops the changes
        (the recorded files stay in their folder) and the next opening shows a new session. */
    void closeButtonPressed() override;

    StudioController& getController() noexcept;

    /** The LiveMix session's mic channels changed (added, removed, renamed, stereo): the tracks follow. */
    void mixChannelsChanged();

    /** Before LiveMix quits: a take running stops; a recording session with unsaved changes is saved to its file, or
        the window shows and asks (one never saved: 저장 / 저장 안 함 / 취소). then (true) to go on, then (false) when
        cancelled - at once when nothing needs saving. */
    void secureSession (std::function<void (bool proceed)> then);

    /** Saves the session: to its file, or through the save dialog when it has none. A failure shows in the window's
        top bar. then (saved). */
    void saveSession (std::function<void (bool saved)> then);

    /** Drops the unsaved changes (the update installer's 아니오, once it asks LiveMix to quit): a new session. */
    void discardChanges();

private:
    class Content;
    void hideWindow();

    std::unique_ptr<StudioController> controller;
    std::unique_ptr<StudioExportWindow> exportWindow;
    Content* content = nullptr;   // owned by the window
    bool placed = false;
    juce::TooltipWindow tooltips { this, 700 };   // LiveMix has no app-wide one: this window's tips (a long track name)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioWindow)
};

} // namespace gocue::livemix::studio
