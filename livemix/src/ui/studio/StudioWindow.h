#pragma once

#include "MixModel.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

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
    소리, 트랙 크기, 녹음 모니터, 내보내기), the track headers, the lanes and the bottom scroll bar. The main window owns it (made on first use)
    and keeps it, hidden, while LiveMix runs. */
class StudioWindow : public juce::DocumentWindow
{
public:
    StudioWindow (MixDocument&, LiveMixSettings&);
    ~StudioWindow() override;

    /** Shows the window in front, with the keyboard (Space stops a take at once); the first time 1200 x 800, centred
        on 'over' (LiveMix's window). Also used directly to secure unsaved changes on shutdown. */
    void open (juce::Component* over = nullptr);
    /** [레코딩] (gom 2026-12-10 "레코딩 누르면 세션 새로만들기 OR 불러오기 버튼이 나와야됨"; of the three shown, the menu:
        "C로가자"): sessionMenu() hanging from 'item'; the dialogs then go over 'over'. 'closed' when the menu goes away,
        an item picked or not. */
    void showSessionMenu (juce::Component& item, juce::Component* over, std::function<void()> closed = {});
    /** Its two items with Tabler's folder icons: 1 새로 만들기, 2 불러오기. */
    static juce::PopupMenu sessionMenu();

    /** 녹음 모니터's menu (gom 2026-12-10): 기본, then the ASIO devices besides the main one, by name. The device playing
        now ('running') lists its output pairs when it has more than one; another device opens on 1-2. A chosen device
        that is gone stays listed, ticked and off. What each item picks goes into 'choices' (item id = index + 1;
        choices[0] is 기본). */
    static juce::PopupMenu playbackMonitorMenu (const PlaybackMonitorChoice& chosen, bool running, const juce::StringArray& devices,
                                                const juce::StringArray& channelNames, std::vector<PlaybackMonitorChoice>& choices);
    /** 녹음 모니터's value: 기본, or the device and its output pair ('FlexASIO 1-2'). */
    static juce::String playbackMonitorText (const PlaybackMonitorChoice&);
    /** What picking an item in 녹음 모니터's menu does: the device opens (a chosen one that does not play is tried at
        once), why not goes to the top bar; what already plays, picked again, only takes that reason off. */
    void pickPlaybackMonitor (const PlaybackMonitorChoice&);
    /** 새로 만들기 (also 새 세션, Ctrl+N): a folder, then a new session in it - in a new dated folder there when the folder
        is not empty; an older session in it is never opened. The window shows it; cancelled, nothing changes. */
    void chooseSessionFolder (juce::Component* over);
    /** 불러오기: the open dialog in the last session's folder with the newest session there picked. */
    void loadSession (juce::Component* over);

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
