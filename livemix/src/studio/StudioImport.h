#pragma once

#include "StudioModel.h"
#include <atomic>
#include <functional>

namespace gocue::livemix::studio
{
/** Owns the new WAVs until the message thread places the whole batch as one edit.
    Dropping the batch (including after conversion but before placement) removes them. */
class StudioImport
{
public:
    StudioImport (double rate, Frames at) : sampleRate (rate), position (at) {}
    ~StudioImport();

    static juce::String wildcard();
    double getSampleRate() const noexcept { return sampleRate; }
    void convert (const juce::Array<juce::File>& files, const std::vector<juce::Uuid>& rows,
                  const juce::File& folder, const std::function<void (int)>& progress,
                  const std::function<void (const juce::String&)>& warn);
    bool placeIn (Session&);
    std::atomic<bool> cancelled { false };
    juce::StringArray warnings;

private:
    double sampleRate;
    Frames position;
    std::vector<std::pair<juce::Uuid, Clip>> takes;
};
}
