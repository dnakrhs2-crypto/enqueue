#pragma once

#include "StudioButtons.h"
#include "StudioText.h"
#include "studio/StudioEngine.h"

#include <functional>

namespace gocue::livemix::studio
{

/** The 레코딩 window's top bar (82 px): the time, ■ ▶ ● with the stop position under ▶, 합방으로 보낼 소리 [플러그인 소리 | 원음],
    트랙 크기 [+ | −], a status line and 내보내기 at the right end. Buttons only report clicks; the window decides. */
class StudioToolbar : public juce::Component, private juce::Timer
{
public:
    StudioToolbar();
    ~StudioToolbar() override;

    std::function<void()> onStop, onPlay, onRecord, onExport;
    std::function<void (StudioEngine::CollabSource)> onCollabSource;
    std::function<void (bool)> onReturnToStart;   // the button under ▶ clicked: lit = back to where playing started
    std::function<void (bool)> onTrackSize;       // 트랙 크기 + (true) or − (false): every track's region taller / shorter

    /** The counter (repaints only when the shown milliseconds change). */
    void setTime (double seconds);
    void setTransport (bool playing, bool recording);
    void setCollabSource (StudioEngine::CollabSource);
    void setReturnToStart (bool);

    /** The status line beside 내보내기, two lines at most (a path at its end gets the second line, shortened in the
        middle). A warning (a take that did not start or stopped, a failed save) stays until clearWarning() - the next
        take or playback - or the next line. Progress stays until cleared, other messages expire after four seconds. */
    void showMessage (const juce::String& text, bool warning, bool persistent = false);
    void clearWarning();

    /** The narrowest the bar may be: the status line still holds the reason a take did not start in two whole lines
        (트랙 크기 took its room, review 2026-12-10). The 레코딩 window is never narrower. */
    int minimumWidth() const;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    /** The cells left of the status line: none moves with the bar's width. */
    struct Cells
    {
        juce::Rectangle<int> caption, well, sizeCaption, sizeWell;
        int pluginWidth = 0, rawWidth = 0;
        int statusLeft() const { return juce::jmax (sizeWell.getRight(), sizeCaption.getRight()) + 16; }
    };
    Cells cells() const;

    void timerCallback() override;
    void setMessageText (const juce::String&);

    juce::String time;
    const juce::String caption, sizeCaption;
    TransportButton stop { TransportButton::Kind::stop }, play { TransportButton::Kind::play }, record { TransportButton::Kind::record };
    ReturnButton returnToStart;
    PtTextButton plugin, raw, sizeUp, sizeDown, exportButton;
    text::TwoLineMessage message;
    bool messageIsWarning = false;
    juce::Rectangle<int> counterBox, captionBox, wellBox, sizeCaptionBox, sizeWellBox;
    int sizeDivider = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioToolbar)
};

} // namespace gocue::livemix::studio
