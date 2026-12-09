#include "StudioToolbar.h"

namespace gocue::livemix::studio
{

StudioToolbar::StudioToolbar()
    : time (look::timeText (0.0)), caption (tr ("합방으로 보낼 소리")),
      plugin (tr ("플러그인 소리")), raw (tr ("원음")), exportButton (tr ("내보내기"))
{
    stop.onClick = [this] { if (onStop) onStop(); };
    play.onClick = [this] { if (onPlay) onPlay(); };
    record.onClick = [this] { if (onRecord) onRecord(); };
    returnToStart.onClick = [this] { if (onReturnToStart) onReturnToStart (returnToStart.getToggleState()); };
    plugin.onClick = [this] { if (onCollabSource) onCollabSource (StudioEngine::CollabSource::plugin); };
    raw.onClick = [this] { if (onCollabSource) onCollabSource (StudioEngine::CollabSource::raw); };
    exportButton.onClick = [this] { if (onExport) onExport(); };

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
    exportButton.setComponentID ("studio-export");
    message.setComponentID ("studio-message");

    for (auto* button : { static_cast<juce::Component*> (&stop), static_cast<juce::Component*> (&play),
                          static_cast<juce::Component*> (&record), static_cast<juce::Component*> (&returnToStart),
                          static_cast<juce::Component*> (&plugin),
                          static_cast<juce::Component*> (&raw), static_cast<juce::Component*> (&exportButton) })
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

    const int pluginWidth = plugin.widthFor (12), rawWidth = raw.widthFor (12);
    captionBox = { 350, 12, juce::GlyphArrangement::getStringWidthInt (look::words (11.0f), caption) + 4, 16 };
    wellBox = { 350, 32, 1 + 3 + pluginWidth + 1 + rawWidth + 3 + 1, 32 };
    plugin.setBounds (354, 36, pluginWidth, 24);
    raw.setBounds (354 + pluginWidth + 1, 36, rawWidth, 24);

    const int exportWidth = exportButton.widthFor (14);
    exportButton.setBounds (getWidth() - 12 - exportWidth, 27, exportWidth, 24);

    // the status line: two lines at most, centred on the buttons' middle (y 39) like one line was
    const int left = juce::jmax (wellBox.getRight(), captionBox.getRight()) + 16, height = message.heightFor (2);
    message.setBounds (left, 39 - height / 2, juce::jmax (0, exportButton.getX() - 16 - left), height);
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

    g.setColour (counterFace);
    g.fillRect (counterBox);
    bevel (g, counterBox, counterDark, counterLight, counterLight, counterDark, 3);
    g.setColour (counterText);
    g.setFont (counter());
    g.drawText (time, counterBox.reduced (3), juce::Justification::centred, false);

    g.setColour (captionText);
    g.setFont (words (11.0f));
    g.drawText (caption, captionBox, juce::Justification::centredLeft, false);

    g.setColour (wellFace);
    g.fillRect (wellBox);
    bevel (g, wellBox, wellDark, wellLight, wellLight, wellDark);
}

} // namespace gocue::livemix::studio
