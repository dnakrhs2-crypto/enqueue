#pragma once
#include "MixDocument.h"
#include "livemix017/r5/RecorderChecks.h"
#include <type_traits>

namespace gocue::livemix::studio
{
// Offline equivalent of the graph-locked part of one callback. No collab transport.
struct StudioEngineTestAccess
{
    static_assert (! std::is_convertible_v<collab::contracts::AudioSourceView, PartnerRawBlock>);
    static_assert (! std::is_invocable_v<decltype (&StudioEngine::capturePartnerRaw), StudioEngine&,
                                         const collab::contracts::RenderedSources&>);
    static void prepare (StudioEngine& engine, double rate, int block)
    {
        engine.prepare (rate, block, juce::BigInteger (3));
    }
    static void chunk (StudioEngine& engine, const MixSession& mixer, const juce::AudioBuffer<float>& mic,
                       const PartnerRawBlocks& raw, juce::AudioBuffer<float>& playback)
    {
        const int n = mic.getNumSamples();
        engine.beginChunk (mic.getArrayOfReadPointers(), 2, 0, n);
        for (const auto& ch : mixer.channels) engine.captureRaw (ch.id, mic);
        engine.captureRaw (juce::Uuid::null(), mic);
        engine.renderPlaybackChunk (playback, n);
        engine.capturePartnerRaw (raw);
        engine.commitChunk (n);
    }
    // A simulated device renders minutes in seconds, but the take writer is a real thread behind a four second
    // queue and holds back the partner's last second. Call this every half second of simulated audio: it waits
    // until the files are at most two seconds behind, so a busy PC cannot fill the queue and end the take.
    static void waitForTakeWriter (StudioEngine& engine, double rate)
    {
        std::vector<float> low, high;
        for (const auto& take : engine.takesInProgress())
            if (const auto due = take.second.length - (int) (2 * rate); due > 0)
                recording::checks::waitFor ([&] { return engine.getPeaks().get (take.second.file, due - 1, 1, 1, 0, low, high); });
    }
    static void removeNullChannel (StudioEngine& e) { e.stopIfRecordingChannel (juce::Uuid::null()); }
};
}
