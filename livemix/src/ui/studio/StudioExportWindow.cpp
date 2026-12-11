#include "StudioExportWindow.h"

#include "LiveMixSettings.h"

namespace gocue::livemix::studio
{
namespace
{
constexpr int panelWidth = 420, panelHeight = 235, cardHeight = 158, errorGap = 3 + 1, resultRow = 10 + 36;

/** A folder path in its field (text::folderText: the drive, then as many of the last folders as fit). */
void showPath (juce::Label& label, const juce::String& path)
{
    label.setText (text::folderText (label.getFont(), path, label.getWidth()), juce::dontSendNotification);
    label.setTooltip (path);
}
} // namespace

//==============================================================================
ExportGoButton::ExportGoButton (bool secondaryFace) : juce::Button ({}), secondary (secondaryFace)
{
    setWantsKeyboardFocus (false);
}

void ExportGoButton::setProgress (std::optional<double> p)
{
    if (p != progress)
    {
        progress = p;
        repaint();
    }
}

void ExportGoButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    g.setFont (titleFont());

    if (progress)
    {
        const auto done = juce::jlimit (0.0, 1.0, *progress);
        g.setColour (Palette::card2);
        g.fillRoundedRectangle (bounds, Palette::controlRadius);
        {
            juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (bounds.withWidth (bounds.getWidth() * (float) done).getSmallestIntegerContainer());
            g.setColour (Palette::accent);
            g.fillRoundedRectangle (bounds, Palette::controlRadius);
        }
        g.setColour (Palette::line);
        g.drawRoundedRectangle (bounds, Palette::controlRadius, 1.0f);
        g.setColour (juce::Colours::white);
        g.drawText (juce::String ((int) (done * 100.0)) + "%", getLocalBounds(), juce::Justification::centred, false);
        return;
    }

    auto fill = secondary ? Palette::card2 : Palette::accent;
    if (down)
        fill = fill.darker (0.15f);
    else if (over)
        fill = fill.brighter (0.08f);
    g.setColour (fill);
    g.fillRoundedRectangle (bounds, Palette::controlRadius);
    if (secondary)
    {
        g.setColour (Palette::line);
        g.drawRoundedRectangle (bounds, Palette::controlRadius, 1.0f);
    }
    g.setColour (secondary ? Palette::text : juce::Colours::white);
    g.drawText (getButtonText(), getLocalBounds(), juce::Justification::centred, false);
}

//==============================================================================
StudioExportPanel::StudioExportPanel (StudioController& c, LiveMixSettings& s, std::function<void()> hideWindow)
    : controller (c), settings (s), hide (std::move (hideWindow))
{
    auto label = [this] (juce::Label& l, const char* id, const juce::String& text, juce::Font font, juce::Colour colour)
    {
        l.setComponentID (id);
        l.setText (text, juce::dontSendNotification);
        l.setFont (font);
        l.setBorderSize (juce::BorderSize<int> (0));
        l.setMinimumHorizontalScale (1.0f);
        l.setColour (juce::Label::textColourId, colour);
        addAndMakeVisible (l);
    };
    label (formatCaption, "export-format-caption", tr ("형식"), captionFont(), Palette::dimText);
    label (directoryCaption, "export-directory-caption", tr ("저장 위치"), captionFont(), Palette::dimText);
    label (directory, "export-directory", {}, bodyFont (15), Palette::text);
    label (error, "export-error", {}, bodyFont (14), Palette::danger);
    label (resultFolder, "export-result", {}, bodyFont (15), Palette::dimText);

    for (size_t i = 0; i < formats.size(); ++i)
    {
        auto& chip = formats[i];
        chip.setComponentID (i == 0 ? "export-wav" : "export-mp3");
        chip.setButtonText (i == 0 ? "WAV" : "MP3");
        chip.setClickingTogglesState (false);
        chip.onClick = [this, i] { format = i == 0 ? recording::Format::wav : recording::Format::mp3; refresh(); };
        addAndMakeVisible (chip);
    }

    change.setComponentID ("export-change-directory");
    change.setButtonText (tr ("변경"));
    change.setWantsKeyboardFocus (false);
    change.onClick = [this] { chooseFolder(); };
    addAndMakeVisible (change);

    openFolder.setComponentID ("export-open-folder");
    openFolder.setButtonText (tr ("폴더 열기"));
    openFolder.setWantsKeyboardFocus (false);
    openFolder.onClick = [this]
    {
        // the folder opens with the first file chosen: the tracks' files show at once
        if (done && ! done->files.isEmpty())
            done->files.getFirst().revealToUser();
        else if (done)
            done->folder.revealToUser();
    };
    addChildComponent (openFolder);
    resultFolder.setVisible (false);

    go.setComponentID ("export-start");
    go.setButtonText (tr ("내보내기"));
    go.onClick = [this] { start (false); };
    addAndMakeVisible (go);

    bounce.setComponentID ("export-solo-bounce");
    bounce.setButtonText (tr ("솔로 채널 바운싱"));
    bounce.onClick = [this] { start (true); };
    addAndMakeVisible (bounce);

    setWantsKeyboardFocus (true);
    setSize (panelWidth, panelHeight);
    refresh();
}

juce::File StudioExportPanel::folder() const
{
    return picked != juce::File() && pickedFor == controller.getFile() ? picked : controller.getExportFolder();
}

void StudioExportPanel::refresh()
{
    if (generation != controller.getSessionGeneration())
    {
        // another session, or the same one opened again: its own folder, and nothing picked or exported for the last
        generation = controller.getSessionGeneration();
        picked = pickedFor = juce::File();
        done.reset();
        failure.clear();
        progress = 0.0;
    }

    const bool running = controller.isExporting();
    for (size_t i = 0; i < formats.size(); ++i)
    {
        formats[i].setEnabled (! running);
        formats[i].setAlpha (running ? 0.38f : 1.0f);
        formats[i].setToggleState ((int) format == (int) i, juce::dontSendNotification);
    }

    change.setEnabled (! running);
    change.setAlpha (running ? 0.38f : 1.0f);
    directory.setAlpha (running ? 0.38f : 1.0f);

    error.setText (failure.replaceCharacters ("\r\n", "  "), juce::dontSendNotification);
    error.setTooltip (failure);
    error.setVisible (failure.isNotEmpty() && ! running);
    resultFolder.setVisible (done.has_value());
    openFolder.setVisible (done.has_value());

    // regions to export, and no take running (the toolbar's 내보내기 is off then too); 솔로 채널 바운싱 needs a soloed,
    // unmuted track with regions. The one running shows its bar, the other is off meanwhile
    const bool idle = ! running && ! controller.isRecording();
    const bool ready = idle && controller.getSession().length() > 0;
    const bool bounceReady = idle && controller.canSoloBounce();
    go.setProgress (running && ! bouncing ? std::optional<double> (progress) : std::nullopt);
    go.setEnabled (ready);
    go.setAlpha (ready || (running && ! bouncing) ? 1.0f : 0.38f);
    bounce.setProgress (running && bouncing ? std::optional<double> (progress) : std::nullopt);
    bounce.setEnabled (bounceReady);
    bounce.setAlpha (bounceReady || (running && bouncing) ? 1.0f : 0.38f);

    // the failure takes one line or two (the reason, then the file: 'C:\…\메인 마이크.wav')
    const int errorRow = error.isVisible() ? errorGap + error.heightFor (juce::jmax (1, error.linesAt (panelWidth - 32))) : 0;
    const int height = panelHeight + errorRow + (done ? resultRow : 0);
    if (getHeight() != height)
        setSize (panelWidth, height);   // the window follows
    else
        resized();
    repaint();
}

void StudioExportPanel::resized()
{
    // RecordingPanel::resized's places without the bitrate row (the mock); a failure adds its line under the card
    const bool failed = error.isVisible();
    const int gap = 10;
    auto area = getLocalBounds().reduced (16);
    cardBounds = area.removeFromTop (cardHeight);
    auto inner = cardBounds.reduced (14);

    formatCaption.setBounds (inner.removeFromTop (15));
    inner.removeFromTop (gap);
    auto row = inner.removeFromTop (34);
    formats[0].setBounds (row.removeFromLeft ((row.getWidth() - 8) / 2));
    row.removeFromLeft (8);
    formats[1].setBounds (row);

    inner.removeFromTop (gap);
    directoryCaption.setBounds (inner.removeFromTop (15));
    inner.removeFromTop (gap);
    row = inner.removeFromTop (36);
    change.setBounds (row.removeFromRight (textButtonWidth (change, 58, 36)));
    row.removeFromRight (8);
    directory.setBounds (row.reduced (12, 0));
    showPath (directory, folder().getFullPathName());

    if (failed)
    {
        area.removeFromTop (3);
        error.setBounds (area.removeFromTop (error.heightFor (juce::jmax (1, error.linesAt (area.getWidth())))));
        area.removeFromTop (1);
    }
    area.removeFromTop (12);
    row = area.removeFromTop (33);   // 내보내기 | 솔로 채널 바운싱, halves like WAV | MP3
    go.setBounds (row.removeFromLeft ((row.getWidth() - 8) / 2));
    row.removeFromLeft (8);
    bounce.setBounds (row);

    if (done)
    {
        area.removeFromTop (10);
        row = area.removeFromTop (36);
        const auto font = openFolder.getLookAndFeel().getTextButtonFont (openFolder, 36);
        openFolder.setBounds (row.removeFromRight (juce::GlyphArrangement::getStringWidthInt (font, openFolder.getButtonText()) + 28));
        row.removeFromRight (8);
        resultFolder.setBounds (row.reduced (12, 0));
        showPath (resultFolder, done->folder.getFullPathName());
    }
}

void StudioExportPanel::paint (juce::Graphics& g)
{
    g.fillAll (Palette::background);
    g.setColour (Palette::card);
    g.fillRoundedRectangle (cardBounds.toFloat(), Palette::cardRadius);
    g.setColour (Palette::line);
    g.drawRoundedRectangle (cardBounds.toFloat().reduced (0.5f), Palette::cardRadius, 1.0f);

    for (const auto* field : { &directory, &resultFolder })
    {
        if (! field->isVisible())
            continue;
        const auto box = field->getBounds().expanded (12, 0).toFloat().reduced (0.5f);
        g.setColour (Palette::card2);
        g.fillRoundedRectangle (box, Palette::controlRadius);
        g.setColour (Palette::line);
        g.drawRoundedRectangle (box, Palette::controlRadius, 1.0f);
    }
}

bool StudioExportPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        if (hide)
            hide();
        return true;
    }
    return false;
}

void StudioExportPanel::start (bool soloBounce)
{
    if (controller.isExporting() || controller.isRecording())
        return;

    ExportOptions options;
    options.soloBounce = bouncing = soloBounce;
    options.format = format;
    options.mp3Kbps = settings.getRecordingOptions().mp3Kbps;   // the 간단 레코딩 window's bitrate
    options.folder = folder();
    failure.clear();
    progress = 0.0;

    // an export still running when another session opens belongs to the one it started in
    juce::Component::SafePointer<StudioExportPanel> safe (this);
    const int started = controller.getSessionGeneration();
    controller.exportAsync (options,
                            [safe, started] (double p)
                            {
                                if (safe == nullptr || safe->controller.getSessionGeneration() != started)
                                    return;
                                safe->progress = p;
                                (safe->bouncing ? safe->bounce : safe->go).setProgress (p);
                            },
                            [safe, started] (const ExportResult& result)
                            {
                                if (safe != nullptr && safe->controller.getSessionGeneration() == started)
                                    safe->finished (result);
                            });
    refresh();
}

void StudioExportPanel::finished (const ExportResult& result)
{
    if (result.result.wasOk())
    {
        done = result;
        failure.clear();
        picked = juce::File();   // the controller remembers the folder used
    }
    else
    {
        done.reset();
        failure = result.result.getErrorMessage();
    }
    refresh();
}

void StudioExportPanel::chooseFolder()
{
    chooser = std::make_unique<juce::FileChooser> (tr ("저장 위치"), folder(), juce::String(), true, false, this);
    juce::Component::SafePointer<StudioExportPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe] (const juce::FileChooser& selected)
                          {
                              if (safe == nullptr || selected.getResult() == juce::File())
                                  return;
                              safe->picked = selected.getResult();
                              safe->pickedFor = safe->controller.getFile();
                              safe->refresh();
                          });
}

//==============================================================================
StudioExportWindow::StudioExportWindow (StudioController& controller, LiveMixSettings& settings)
    : DocumentWindow (tr ("내보내기"), Palette::background, DocumentWindow::closeButton)
{
    setUsingNativeTitleBar (true);
    panel = new StudioExportPanel (controller, settings, [this] { closeButtonPressed(); });
    setContentOwned (panel, true);
    setResizable (false, false);
}

StudioExportWindow::~StudioExportWindow()
{
    clearContentComponent();
}

void StudioExportWindow::open (juce::Component* over)
{
    panel->refresh();
    if (! placed && over != nullptr)
    {
        placed = true;
        centreAroundComponent (over, getWidth(), getHeight());
    }
    setVisible (true);
    toFront (true);
    panel->grabKeyboardFocus();
}

void StudioExportWindow::refresh()
{
    if (isVisible())
        panel->refresh();
}

void StudioExportWindow::closeButtonPressed()
{
    setVisible (false);
}

bool StudioExportWindow::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        closeButtonPressed();
        return true;
    }
    return false;
}

} // namespace gocue::livemix::studio
