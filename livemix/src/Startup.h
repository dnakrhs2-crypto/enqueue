#pragma once

#include "studio/StudioModel.h"

namespace gocue::livemix
{
#if JUCE_MAC
bool shiftHeldAtLaunch() noexcept;
#endif

inline bool wantsSafeMode (const juce::String& commandLine, bool shiftHeld)
{
    return shiftHeld || juce::ArgumentList ("LiveMix", commandLine).containsOption ("--safe-mode");
}

// Finder can supply the file separately from the launch arguments while the
// application is still waiting for microphone permission. Keep the first of each.
struct SessionFiles
{
    juce::File mix, recording;

    void add (const juce::String& commandLine)
    {
        const juce::ArgumentList args ("LiveMix", commandLine);
        for (const auto& arg : args.arguments)
        {
            const auto file = arg.resolveAsFile();
            if (mix == juce::File() && file.hasFileExtension (MixSession::fileExtension))
                mix = file;
            else if (recording == juce::File() && file.hasFileExtension (studio::Session::fileExtension))
                recording = file;
        }
    }
};
}
