#include "StudioToolbar.h"

namespace gocue::livemix::studio
{
namespace
{
constexpr int sizeButtonWidth = 30;   // 트랙 크기 and 파형 크기: + and −
constexpr int sizeCellGap = 12;       // 트랙 크기 to 파형 크기: one group, no divider between (both size the view)
constexpr int monitorButtonWidth = 132;   // 녹음 모니터: fixed, so the status line never moves with the pair chosen
constexpr int monitorButtonFloor = 64;    // ...unless the bar is too narrow: 기본 whole beside the caret, a pair whole
constexpr int minStatusWidth = 170;   // minimumWidth(): the status line's room in the narrowest window - the longest
                                      // reason a take does not start, whole in two lines (measured: 170 px); with
                                      // 파형 크기 the window still fits a 1366 x 768 screen at 125 % (1093 px)
} // namespace

StudioToolbar::StudioToolbar()
    : time (look::timeText (0.0)), caption (tr ("합방으로 보낼 소리")), sizeCaption (tr ("트랙 크기")),
      waveCaption (tr ("파형 크기")), monitorCaption (tr ("녹음 모니터")),
      plugin (tr ("플러그인 소리")), raw (tr ("원음")), sizeUp ("+"), sizeDown (juce::String::charToString (0x2212)),
      waveUp (tr ("파형 크게")), waveDown (tr ("파형 작게")), exportButton (tr ("내보내기"))
{
    stop.onClick = [this] { if (onStop) onStop(); };
    play.onClick = [this] { if (onPlay) onPlay(); };
    record.onClick = [this] { if (onRecord) onRecord(); };
    returnToStart.onClick = [this] { if (onReturnToStart) onReturnToStart (returnToStart.getToggleState()); };
    plugin.onClick = [this] { if (onCollabSource) onCollabSource (StudioEngine::CollabSource::plugin); };
    raw.onClick = [this] { if (onCollabSource) onCollabSource (StudioEngine::CollabSource::raw); };
    sizeUp.onClick = [this] { if (onTrackSize) onTrackSize (true); };
    sizeDown.onClick = [this] { if (onTrackSize) onTrackSize (false); };
    waveUp.onClick = [this] { if (onWaveSize) onWaveSize (true); };
    waveDown.onClick = [this] { if (onWaveSize) onWaveSize (false); };
    exportButton.onClick = [this] { if (onExport) onExport(); };
    monitor.onClick = [this] { if (onPlaybackMonitor) onPlaybackMonitor (monitor); };
    sizeUp.setIcon (look::icon::plus);
    sizeDown.setIcon (look::icon::minus);
    waveUp.setIcon (look::icon::plus);      // the same + and − as 트랙 크기 (gom 2026-12-10 "트랙크기 옆에 파형크기도 따로")
    waveDown.setIcon (look::icon::minus);

    stop.setComponentID ("studio-stop");
    play.setComponentID ("studio-play");
    record.setComponentID ("studio-record");
    stop.setTitle (tr ("정지"));   // the icon buttons' names for screen readers and UI automation
    play.setTitle (tr ("재생"));
    record.setTitle (tr ("녹음"));
    returnToStart.setComponentID ("studio-return-to-start");
    returnToStart.setTitle (tr ("멈추면 처음 시점으로"));   // a toggle: lit = on
    returnToStart.setTooltip (returnToStart.getTitle());
    plugin.setComponentID ("studio-collab-plugin");
    raw.setComponentID ("studio-collab-raw");
    sizeUp.setComponentID ("studio-track-size-plus");
    sizeDown.setComponentID ("studio-track-size-minus");
    waveUp.setComponentID ("studio-wave-size-plus");
    waveDown.setComponentID ("studio-wave-size-minus");
    waveUp.setTitle (waveUp.getButtonText());   // the bottom bar's wave buttons' names, for screen readers
    waveDown.setTitle (waveDown.getButtonText());
    exportButton.setComponentID ("studio-export");
    monitor.setComponentID ("studio-playback-monitor");
    monitor.setTitle (monitorCaption);
    message.setComponentID ("studio-message");

    for (auto* button : { static_cast<juce::Component*> (&stop), static_cast<juce::Component*> (&play),
                          static_cast<juce::Component*> (&record), static_cast<juce::Component*> (&returnToStart),
                          static_cast<juce::Component*> (&plugin), static_cast<juce::Component*> (&raw),
                          static_cast<juce::Component*> (&sizeUp), static_cast<juce::Component*> (&sizeDown),
                          static_cast<juce::Component*> (&waveUp), static_cast<juce::Component*> (&waveDown),
                          static_cast<juce::Component*> (&monitor), static_cast<juce::Component*> (&exportButton) })
        addAndMakeVisible (button);

    message.setFont (look::words (12.0f, false));
    message.setColour (juce::Label::textColourId, look::messageText);
    message.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (message);

    setCollabSource (StudioEngine::CollabSource::plugin);
    setOpaque (true);
}

StudioToolbar::~StudioToolbar() { stopTimer(); }

void StudioToolbar::setTime (double seconds)
{
    auto text = look::timeText (seconds);

    if (text != time)
    {
        time = std::move (text);
        repaint (counterBox);
    }
}

void StudioToolbar::setTransport (bool playing, bool recording)
{
    play.setLit (playing);
    record.setLit (recording);
    exportButton.setEnabled (! recording);   // the mock's 'off' 내보내기 while a take runs
    monitor.setEnabled (! recording);        // the playback's pair does not change under a take
}

void StudioToolbar::setCollabSource (StudioEngine::CollabSource source)
{
    plugin.setOn (source == StudioEngine::CollabSource::plugin);
    raw.setOn (source == StudioEngine::CollabSource::raw);
}

void StudioToolbar::setReturnToStart (bool on)
{
    returnToStart.setToggleState (on, juce::dontSendNotification);
}

void StudioToolbar::setWaveSizeLimits (bool canGrow, bool canShrink)
{
    waveUp.setEnabled (canGrow);
    waveDown.setEnabled (canShrink);
}

void StudioToolbar::setPlaybackMonitor (const juce::String& value, bool warning, const juce::String& tooltip)
{
    monitor.setValue (value, warning);
    monitor.setTooltip (tooltip);
}

void StudioToolbar::showMessage (const juce::String& text, bool warning, bool persistent)
{
    messageIsWarning = warning && text.isNotEmpty();
    message.setColour (juce::Label::textColourId, messageIsWarning ? look::warningText : look::messageText);
    setMessageText (text);

    if (persistent || messageIsWarning || text.isEmpty())
        stopTimer();
    else
        startTimer (4000);
}

void StudioToolbar::clearWarning()
{
    if (messageIsWarning)
        showMessage ({}, false);
}

void StudioToolbar::timerCallback()
{
    stopTimer();

    if (! messageIsWarning)
        setMessageText ({});
}

void StudioToolbar::setMessageText (const juce::String& text)
{
    // the line breaks of a file system error count as spaces (text::twoLines); the tooltip keeps the text whole
    shownMessage = text;
    message.setText (text.replaceCharacters ("\r\n", "  "), juce::dontSendNotification);
    message.setTooltip (text);
}

void StudioToolbar::resized()
{
    // the mock's absolute places, measured from the bar's top edge (its 1 px top line included); ■ ▶ ● and the stop
    // position under ▶ keep the bar's middle (the B mock, gom 2026-12-09 "추천으로가자")
    counterBox = { 10, 9, 170, 65 };
    stop.setBounds (206, 14, 35, 24);
    play.setBounds (246, 14, 35, 24);
    record.setBounds (286, 14, 35, 24);
    returnToStart.setBounds (246, 42, 35, 24);

    auto c = cells (monitorButtonWidth);
    if (const int lacking = widthFor (c) - getWidth(); lacking > 0)
        c = cells (juce::jmax (monitorButtonFloor, monitorButtonWidth - lacking));
    captionBox = c.caption;
    wellBox = c.well;
    plugin.setBounds (354, 36, c.pluginWidth, 24);
    raw.setBounds (354 + c.pluginWidth + 1, 36, c.rawWidth, 24);

    sizeDivider = c.sizeWell.getX() - 15;
    sizeCaptionBox = c.sizeCaption;
    sizeWellBox = c.sizeWell;
    sizeUp.setBounds (c.sizeWell.getX() + 4, 36, sizeButtonWidth, 24);
    sizeDown.setBounds (c.sizeWell.getX() + 4 + sizeButtonWidth + 1, 36, sizeButtonWidth, 24);

    waveCaptionBox = c.waveCaption;
    waveWellBox = c.waveWell;
    waveUp.setBounds (c.waveWell.getX() + 4, 36, sizeButtonWidth, 24);
    waveDown.setBounds (c.waveWell.getX() + 4 + sizeButtonWidth + 1, 36, sizeButtonWidth, 24);

    monitorDivider = c.monitorWell.getX() - 15;
    monitorCaptionBox = c.monitorCaption;
    monitorWellBox = c.monitorWell;
    monitor.setBounds (c.monitorWell.getX() + 4, 36, c.monitorWell.getWidth() - 8, 24);

    const int exportWidth = exportButton.widthFor (14);
    exportButton.setBounds (getWidth() - 12 - exportWidth, 27, exportWidth, 24);

    // the status line: two lines at most, centred on the buttons' middle (y 39) like one line was
    const int left = c.statusLeft(), height = message.heightFor (2);
    message.setBounds (left, 39 - height / 2, juce::jmax (0, exportButton.getX() - 16 - left), height);
}

StudioToolbar::Cells StudioToolbar::cells (int monitorWidth) const
{
    Cells c;
    c.pluginWidth = plugin.widthFor (12);
    c.rawWidth = raw.widthFor (12);
    c.caption = { 350, 12, juce::GlyphArrangement::getStringWidthInt (look::words (11.0f), caption) + 4, 16 };
    c.well = { 350, 32, 1 + 3 + c.pluginWidth + 1 + c.rawWidth + 3 + 1, 32 };

    // 트랙 크기 [+ | −] in the next cell, built like 합방으로 보낼 소리 (gom 2026-12-10 "합방으로 보낼 소리 옆칸에 넣어
    // 트랙크기 + -"), past a divider like the transport's
    const int sizeLeft = juce::jmax (c.well.getRight(), c.caption.getRight()) + 30;
    c.sizeCaption = { sizeLeft, 12, juce::GlyphArrangement::getStringWidthInt (look::words (11.0f), sizeCaption) + 4, 16 };
    c.sizeWell = { sizeLeft, 32, 1 + 3 + sizeButtonWidth + 1 + sizeButtonWidth + 3 + 1, 32 };

    // 파형 크기 [+ | −] right beside it (gom 2026-12-10 "트랙크기 옆에 파형크기도 따로 넣고"): the same cell, in the same
    // group - both size the view, so no divider between them
    const int waveLeft = juce::jmax (c.sizeWell.getRight(), c.sizeCaption.getRight()) + sizeCellGap;
    c.waveCaption = { waveLeft, 12, juce::GlyphArrangement::getStringWidthInt (look::words (11.0f), waveCaption) + 4, 16 };
    c.waveWell = { waveLeft, 32, 1 + 3 + sizeButtonWidth + 1 + sizeButtonWidth + 3 + 1, 32 };

    // 녹음 모니터 after them, the same kind of cell past a divider (gom 2026-12-10 chose the B mock: "b안")
    const int monitorLeft = juce::jmax (c.waveWell.getRight(), c.waveCaption.getRight()) + 30;
    c.monitorCaption = { monitorLeft, 12, juce::GlyphArrangement::getStringWidthInt (look::words (11.0f), monitorCaption) + 4, 16 };
    c.monitorWell = { monitorLeft, 32, 1 + 3 + monitorWidth + 3 + 1, 32 };
    return c;
}

int StudioToolbar::widthFor (const Cells& c) const
{
    // the status line's room at the narrowest: "녹음 대기 중인 마이크 트랙이 없습니다." and the rate a take needs
    // ("장치 레이트(192000 Hz)가 세션 레이트(44100 Hz)와 다릅니다.") whole in two lines
    return c.statusLeft() + minStatusWidth + 16 + exportButton.widthFor (14) + 12;
}

int StudioToolbar::minimumWidth() const
{
    return widthFor (cells (monitorButtonFloor));
}

void StudioToolbar::paint (juce::Graphics& g)
{
    using namespace look;
    g.fillAll (barFace);
    g.setColour (barTopEdge);
    g.fillRect (0, 0, getWidth(), 1);
    g.setColour (barBottomEdge);
    g.fillRect (0, getHeight() - 3, getWidth(), 3);

    g.setColour (divider);
    g.fillRect (192, 1, 1, getHeight() - 4);
    g.fillRect (335, 1, 1, getHeight() - 4);
    g.fillRect (sizeDivider, 1, 1, getHeight() - 4);
    g.fillRect (monitorDivider, 1, 1, getHeight() - 4);

    g.setColour (counterFace);
    g.fillRect (counterBox);
    bevel (g, counterBox, counterDark, counterLight, counterLight, counterDark, 3);
    g.setColour (counterText);
    g.setFont (counter());
    g.drawText (time, counterBox.reduced (3), juce::Justification::centred, false);

    g.setColour (captionText);
    g.setFont (words (11.0f));
    g.drawText (caption, captionBox, juce::Justification::centredLeft, false);
    g.drawText (sizeCaption, sizeCaptionBox, juce::Justification::centredLeft, false);
    g.drawText (waveCaption, waveCaptionBox, juce::Justification::centredLeft, false);
    g.drawText (monitorCaption, monitorCaptionBox, juce::Justification::centredLeft, false);

    for (const auto& well : { wellBox, sizeWellBox, waveWellBox, monitorWellBox })
    {
        g.setColour (wellFace);
        g.fillRect (well);
        bevel (g, well, wellDark, wellLight, wellLight, wellDark);
    }
}

} // namespace gocue::livemix::studio
