#pragma once

#include "StudioButtons.h"
#include "StudioText.h"
#include "studio/StudioEngine.h"

#include <functional>

namespace gocue::livemix::studio
{

/** The 레코딩 window's top bar (82 px): the time, ■ ▶ ●, 합방으로 보낼 소리 [플러그인 소리 | 원음], a status line and
    내보내기 at the right end. Buttons only report clicks; the window decides. */
class StudioToolbar : public juce::Component, private juce::Timer
{
public:
    StudioToolbar();
    ~StudioToolbar() override;

    std::function<void()> onStop, onPlay, onRecord, onExport;
    std::function<void (StudioEngine::CollabSource)> onCollabSource;

    /** The counter (repaints only when the shown milliseconds change). */
    void setTime (double seconds);
    void setTransport (bool playing, bool recording);
    void setCollabSource (StudioEngine::CollabSource);

    /** The status line beside 내보내기, two lines at most (a path at its end gets the second line, shortened in the
        middle). A warning (a take that did not start or stopped, a failed save) stays until clearWarning() - the next
        take or playback - or the next line; any other line goes after four seconds. The whole text is the tooltip. */
    void showMessage (const juce::String& text, bool warning);
    void clearWarning();

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void setMessageText (const juce::String&);

    juce::String time;
    const juce::String caption;
    TransportButton stop { TransportButton::Kind::stop }, play { TransportButton::Kind::play }, record { TransportButton::Kind::record };
    PtTextButton plugin, raw, exportButton;
    text::TwoLineMessage message;
    bool messageIsWarning = false;
    juce::Rectangle<int> counterBox, captionBox, wellBox;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioToolbar)
};

} // namespace gocue::livemix::studio
