#pragma once

#include "StudioButtons.h"
#include "studio/StudioController.h"
#include "studio/StudioEngine.h"

#include <functional>
#include <optional>
#include <vector>

namespace gocue::livemix::studio
{

/** The ruler and the track lanes: the regions with their waveforms and fades, the selection, a take as it records and
    the playhead. The smart tool (gom 2026-12-09, Pro Tools'): in a region the top corners set the fades, the ends below
    them trim, the upper half selects a range and the lower half grabs the region and moves it along its track - free,
    nothing else moves (a cut leaves a gap; gom: "자동으로 붙이는 기능 넣지마"). An empty part of a lane selects; a click
    on the ruler moves the playhead. It also holds the view (zoom, scroll) that the headers and the scroll bars follow. */
class StudioTimeline : public juce::Component
{
public:
    StudioTimeline (StudioController&, StudioEngine&);
    ~StudioTimeline() override;

    //==============================================================================
    double getPixelsPerSecond() const noexcept { return pps; }
    double getStart() const noexcept { return start; }       // seconds at the lanes' left edge
    int getScrollY() const noexcept { return scrollY; }
    double visibleSeconds() const;
    /** What the horizontal bar scrolls over: the session, the playhead (a take as it runs) and one more screen. */
    double contentSeconds() const;
    int lanesHeight() const;                                   // the height below the ruler
    int contentHeight() const;                                 // the tracks' lanes
    void setStart (double seconds);
    void setScrollY (int);
    /** By 'factor' about the x given (the mouse), else about the playhead when it shows, else the middle. */
    void zoom (double factor, std::optional<float> aboutX = std::nullopt);
    /** The session or the tracks changed: the view stays inside them. */
    void contentChanged();
    /** Brings the playhead into sight (a session opened, a take stopped off screen). */
    void revealPlayhead();
    std::function<void()> onViewChanged;

    /** The window's timer: the playhead (a page on when it runs off the right while playing), a take growing, peaks
        read since the last tick. */
    void tick (bool peaksChanged);

    /** Wheel handling shared with the headers and the scroll bars: plain = the lanes up and down (or along when all
        lanes show), Shift or a sideways wheel = along, Ctrl = zoom about 'x'. */
    void wheel (const juce::MouseEvent&, const juce::MouseWheelDetails&, std::optional<float> x);

    //==============================================================================
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scaleFactor) override;

private:
    enum class Zone { none, ruler, lane, select, grab, trimStart, trimEnd, fadeIn, fadeOut };
    struct Hit
    {
        Zone zone = Zone::none;
        int row = -1;
        juce::Uuid clip;
    };
    struct Drag
    {
        Zone zone = Zone::none;
        int row = -1;
        juce::Uuid clip;
        Frames anchor = 0;   // the timeline frame under the mouse when it went down (may be < 0 left of zero)
        Frames clipPosition = 0, clipEnd = 0, fadeIn = 0, fadeOut = 0;
        bool gesture = false;
    };

    double rate() const noexcept;
    double xOf (Frames) const noexcept;
    int xi (Frames) const noexcept;
    Frames frameAt (double x) const noexcept;
    Frames framesPerPixel() const noexcept;
    int laneTop (int row) const noexcept;
    int rowAt (int y) const noexcept;    // -1 over the ruler or below the last lane
    int rowFor (int y) const noexcept;   // the nearest row (-1 with no tracks)
    int rowOf (const juce::Uuid& channelId) const noexcept;
    Hit zoneAt (juce::Point<int>) const;
    juce::MouseCursor cursorFor (Zone) const;
    void selectRows (Frames a, Frames b, int rowA, int rowB);
    void selectClip (const juce::Uuid& clip);
    void dragTo (juce::Point<float>);
    void autoScroll (juce::Point<int>);
    bool clampView();
    void viewChanged();
    int playheadX() const;
    void repaintPlayhead (int x);

    void paintRuler (juce::Graphics&, juce::Rectangle<int> area);
    void paintLane (juce::Graphics&, const Track&, int row, juce::Rectangle<int> area, const Clip* take);
    void paintRegion (juce::Graphics&, const Clip&, Frames from, Frames to, int laneY, const look::RegionLook&, bool named,
                      juce::Rectangle<int> area);
    void paintFade (juce::Graphics&, double x0, double x1, int laneY, bool fadeIn);
    void paintTake (juce::Graphics&, const Clip& take, int laneY, juce::Rectangle<int> area);
    void paintRange (juce::Graphics&, juce::Rectangle<int> area);
    void paintPlayhead (juce::Graphics&);

    StudioController& controller;
    StudioEngine& engine;
    double pps = 10.0, start = 0.0;   // the mock's 10 px a second
    int scrollY = 0;
    Drag drag;
    int lastPlayheadX = -100000;
    bool wasPlaying = false, wasRecording = false;
    Frames lastTakeEnd = -1;
    juce::uint32 lastFullRepaint = 0;
    std::vector<float> mins, maxs;
    juce::Path caret;
    juce::MouseCursor selectCursor, grabCursor, trimStartCursor, trimEndCursor, fadeInCursor, fadeOutCursor;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioTimeline)
};

//==============================================================================
/** The lanes' vertical scroll bar (11 px); its top 18 px are the corner beside the ruler. */
class StudioVScroll : public juce::Component
{
public:
    explicit StudioVScroll (StudioTimeline&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    juce::Rectangle<int> thumbBounds() const;
    StudioTimeline& timeline;
    juce::Path up, down;
    int dragFrom = -1, scrollFrom = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioVScroll)
};

//==============================================================================
/** The bottom bar: ◀ the horizontal scroll bar ▶ and − + (zoom). */
class StudioBottomBar : public juce::Component
{
public:
    explicit StudioBottomBar (StudioTimeline&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    juce::Rectangle<int> thumbBounds() const;
    StudioTimeline& timeline;
    BarIconButton left { look::icon::caretLeft, true }, right { look::icon::caretRight, true },
                  zoomOut { look::icon::minus, false }, zoomIn { look::icon::plus, false };
    juce::Rectangle<int> track;
    float dragFrom = -1.0f;
    double startFrom = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioBottomBar)
};

} // namespace gocue::livemix::studio
