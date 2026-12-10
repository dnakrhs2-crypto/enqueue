#pragma once

#include "StudioModel.h"

#include <functional>
#include <memory>
#include <vector>

namespace gocue::livemix::studio
{

/** Waveform overviews for drawing the clips: min / max per 'framesPerPeak' frames of each audio file, read on a
    background thread the first time a file is asked for, and grown live (by StudioEngine) while a take records into
    it. A file that changes on disk is read again. */
class PeakStore
{
public:
    static constexpr int framesPerPeak = 256;

    PeakStore();
    ~PeakStore();

    /** Message thread. Fills mins / maxs (resized to 'width') with the min and max of file frames
        [start, start + frames) for each of 'width' pixel columns, channel 0 or 1 (a mono file has only 0), values
        -1..1. False while that part of the file is not read yet - onChange says when to ask again. */
    bool get (const juce::File& file, Frames start, Frames frames, int width, int channel,
              std::vector<float>& mins, std::vector<float>& maxs);

    /** Message thread: the file's own samples [start, start + count) of channel 0 or 1, for drawing closer than the
        peaks reach (gom 2026-12-10 "트랙 확대 더 크게"). Read in blocks kept for the next paint; the file is not held
        open (a save moves it). False while the take still records, for a channel the file lacks or past its end. */
    bool readSamples (const juce::File& file, Frames start, int count, int channel, std::vector<float>& out);

    /** Message thread: newly read or recorded peaks are ready (repaint). */
    std::function<void()> onChange;

    /** Any thread (the take writer): frames [firstFrame, firstFrame + numFrames) of a file being recorded, so its clip
        draws while the take runs. 'right' is null for a mono file. */
    void appendLive (const juce::File& file, int channels, Frames firstFrame, const float* left, const float* right, int numFrames);
    /** The take's file is closed: its live peaks stay as the file's overview. */
    void finishLive (const juce::File& file);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PeakStore)
};

} // namespace gocue::livemix::studio
