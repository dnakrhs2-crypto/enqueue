#pragma once

#include "StudioButtons.h"
#include "StudioText.h"
#include "studio/StudioEngine.h"

#include <functional>

namespace gocue::livemix::studio
{

/** The 레코딩 window's top bar (82 px): the time, ■ ▶ ● with the stop position under ▶, 합방으로 보낼 소리 [플러그인 소리 | 원음],
    트랙 크기 [+ | −] and 파형 크기 [+ | −] side by side, 녹음 모니터 [기본 ▾], a status line and 내보내기 at the right end.
    Buttons only report clicks; the window decides. */
class StudioToolbar : public juce::Component, private juce::Timer
{
public:
    StudioToolbar();
    ~StudioToolbar() override;

    std::function<void()> onStop, onPlay, onRecord, onExport;
    std::function<void (StudioEngine::CollabSource)> onCollabSource;
    std::function<void (bool)> onReturnToStart;   // the button under ▶ clicked: lit = back to where playing started
    std::function<void (bool)> onTrackSize;       // 트랙 크기 + (true) or − (false): every track's region taller / shorter
    std::function<void (bool)> onWaveSize;        // 파형 크기 + (true) or − (false): the waveforms inside the regions
    std::function<void (juce::Component&)> onPlaybackMonitor;   // 녹음 모니터 clicked: the window's menu opens under it

    /** The counter (repaints only when the shown milliseconds change). */
    void setTime (double seconds);
    void setTransport (bool playing, bool recording);
    void setCollabSource (StudioEngine::CollabSource);
    void setReturnToStart (bool);
    /** 파형 크기's + and − dim at the waveforms' largest and smallest. */
    void setWaveSizeLimits (bool canGrow, bool canShrink);

    /** 녹음 모니터's value ('기본', or an output pair of LiveMix's device: '3-4  Out 3'), the warning triangle when the
        device has no such pair (the recorded regions play on 기본 meanwhile) and the tooltip: the whole value, or why. */
    void setPlaybackMonitor (const juce::String& value, bool warning, const juce::String& tooltip);

    /** The status line beside 내보내기, two lines at most (a path at its end gets the second line, shortened in the
        middle). A warning (a take that did not start or stopped, a failed save) stays until clearWarning() - the next
        take or playback - or the next line. Progress stays until cleared, other messages expire after four seconds. */
    void showMessage (const juce::String& text, bool warning, bool persistent = false);
    void clearWarning();

    /** The line showMessage() last put up, as given ({} once cleared or expired). */
    const juce::String& getMessage() const noexcept { return shownMessage; }

    /** The narrowest the bar may be: the status line still holds the reason a take did not start in two whole lines
        (트랙 크기 and 파형 크기 took their room, review 2026-12-10), 녹음 모니터 at its narrowest. The 레코딩 window is
        never narrower. */
    int minimumWidth() const;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    /** The cells left of the status line. Only 녹음 모니터 moves with the bar's width: narrower than all of them at their
        width, its button gives way first (review 2026-12-10: a 1366 x 768 screen at 125 %). */
    struct Cells
    {
        juce::Rectangle<int> caption, well, sizeCaption, sizeWell, waveCaption, waveWell, monitorCaption, monitorWell;
        int pluginWidth = 0, rawWidth = 0;
        int statusLeft() const { return juce::jmax (monitorWell.getRight(), monitorCaption.getRight()) + 16; }
    };
    Cells cells (int monitorWidth) const;
    int widthFor (const Cells&) const;   // the bar holding these cells and the status line at its narrowest

    void timerCallback() override;
    void setMessageText (const juce::String&);

    juce::String time, shownMessage;
    const juce::String caption, sizeCaption, waveCaption, monitorCaption;
    TransportButton stop { TransportButton::Kind::stop }, play { TransportButton::Kind::play }, record { TransportButton::Kind::record };
    ReturnButton returnToStart;
    PtTextButton plugin, raw, sizeUp, sizeDown, waveUp, waveDown, exportButton;
    PtMenuButton monitor;
    text::TwoLineMessage message;
    bool messageIsWarning = false;
    juce::Rectangle<int> counterBox, captionBox, wellBox, sizeCaptionBox, sizeWellBox, waveCaptionBox, waveWellBox,
                         monitorCaptionBox, monitorWellBox;
    int sizeDivider = 0, monitorDivider = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioToolbar)
};

} // namespace gocue::livemix::studio
