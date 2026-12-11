#pragma once

#include "StudioText.h"
#include "ui/Widgets.h"
#include "studio/StudioController.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>

namespace gocue::livemix::studio
{

/** The big 내보내기 button: the 간단 레코딩 window's 녹음 button in the accent colour; while an export runs, its bar and
    percent. 'secondary' (솔로 채널 바운싱 beside it) has the 변경 button's face until it runs. */
class ExportGoButton : public juce::Button
{
public:
    explicit ExportGoButton (bool secondary = false);
    void setProgress (std::optional<double>);
    void paintButton (juce::Graphics&, bool over, bool down) override;

private:
    std::optional<double> progress;
    const bool secondary;
};

/** The export window's content (the 간단 레코딩 window's layout without its 비트레이트 row, as the mock has it): 형식
    WAV / MP3, 저장 위치 and 변경, 내보내기 with 솔로 채널 바운싱 beside it (gom 2026-12-11 "A로가자"). MP3 takes the
    bitrate picked in the 간단 레코딩 window. 내보내기 writes one file per track with regions, 솔로 채널 바운싱 one file of
    the soloed tracks mixed (off while no soloed, unmuted track has regions), into a new dated folder there
    (StudioExport.h); after it went well, that folder and 폴더 열기 below. The format is kept while LiveMix runs; the
    folder is the controller's. */
class StudioExportPanel : public juce::Component
{
public:
    StudioExportPanel (StudioController&, LiveMixSettings&, std::function<void()> hide);

    /** The session or the transport changed (내보내기 needs regions and no take running). */
    void refresh();

    void resized() override;
    void paint (juce::Graphics&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    void start (bool soloBounce);
    void finished (const ExportResult&);
    void chooseFolder();
    juce::File folder() const;

    StudioController& controller;
    LiveMixSettings& settings;
    std::function<void()> hide;
    recording::Format format = recording::Format::wav;
    juce::File picked, pickedFor;    // chosen with 변경 for the session file pickedFor (the controller keeps it once an export used it)
    double progress = 0.0;
    bool bouncing = false;   // the export running (or the last one) is 솔로 채널 바운싱: its bar is on that button
    juce::String failure;
    std::optional<ExportResult> done;   // the last export that went well
    int generation = -1;   // the session (StudioController::getSessionGeneration) 'picked' and 'done' belong to
    std::array<Chip, 2> formats;
    juce::Label formatCaption, directoryCaption, directory, resultFolder;
    text::TwoLineMessage error;   // two lines: the reason, then the file it failed on
    juce::TextButton change, openFolder;
    ExportGoButton go, bounce { true };
    juce::Rectangle<int> cardBounds;
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioExportPanel)
};

/** 내보내기: a small window over the 레코딩 window. Closing it (or Esc) only hides it; an export goes on. */
class StudioExportWindow : public juce::DocumentWindow
{
public:
    StudioExportWindow (StudioController&, LiveMixSettings&);
    ~StudioExportWindow() override;

    /** Shows it in front, the first time centred on 'over'. */
    void open (juce::Component* over);
    void refresh();
    void closeButtonPressed() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    StudioExportPanel* panel = nullptr;
    bool placed = false;
    juce::TooltipWindow tooltips { this, 700 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioExportWindow)
};

} // namespace gocue::livemix::studio
