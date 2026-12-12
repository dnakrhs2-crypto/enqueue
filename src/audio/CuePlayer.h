#pragma once

#include <array>
#include <optional>

#include "audio/FadeEnvelope.h"
#include "audio/HighQualityResampler.h"
#include "audio/PluginChain.h"
#include "audio/ReadAheadSource.h"
#include "audio/RegionLoopSource.h"
#include "audio/StretchSource.h"
#include "model/Cue.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <memory>

namespace gocue
{

/** One playing instance of a cue:
    file region / loops / integrated envelope (RegionLoopSource, file time) -> disk read-ahead ->
    resampling to the device rate at the cue's playback rate -> stop-fade / pause gates -> cue gain ->
    duck / boost -> cue plugin chain.

    Created, prepared and started on the message thread; renderNextBlock() runs on the audio thread.
    Control requests (stop / fade-out / pause / rate / gain / duck / trim) are passed through atomics.
    A "loaded" player sits in the engine rendering silence until start() (QLab load).
    After the last pass ends (or a fade-out completes) the chain keeps running for its reported
    tail so reverbs and delays are not cut off; a hard stop skips the tail. */
class CuePlayer
{
public:
    /** Every stop / pause is de-clicked with a ramp of at least this length. */
    static constexpr int stopDeclickMs = 5;

    /** Opens the cue's file; check isValid() afterwards.
        @param readAheadThread    thread used for disk read-ahead; ignored when readAheadSamples == 0
                                  (synchronous reads, used by the offline tests).
        @param startOffsetSeconds where to begin, in file seconds after the region start (pass 0). */
    CuePlayer (const Cue& cue, juce::AudioFormatManager& formats,
               juce::TimeSliceThread* readAheadThread, int readAheadSamples,
               double startOffsetSeconds = 0.0, int numOutputs = 2);
    ~CuePlayer();

    /** File channels rendered (1..maxChannels); the level matrix rows. */
    static constexpr int maxChannels = LevelMatrix::maxInputs;
    int getNumChannels() const noexcept { return numChannels; }
    /** Cue outputs (bus channels) this player mixes into; the level matrix columns. */
    int getNumOutputs() const noexcept  { return numOutputs; }

    bool isValid() const noexcept                        { return resampler != nullptr || micMode; }
    /** A mic cue: the rows come from the device input instead of a file. */
    bool isMic() const noexcept                          { return micMode; }
    /** Audio thread, before renderNextBlock(): the device input block (null / 0 = silence) for mic players. */
    void setInputBlock (const float* const* data, int numInputChannels, int offset) noexcept
    {
        inputData = data;
        inputChannels = numInputChannels;
        inputOffset = offset;
    }
    const juce::String& getErrorMessage() const noexcept { return errorMessage; }

    /** Must be called before the first render and again whenever the device settings change.
        Not audio-thread safe. */
    void prepare (double sampleRate, int blockSize);

    /** Arms playback (from the start offset given to the constructor).
        Call after prepare(); may also be called later on a loaded player to start it. */
    void start();
    /** Marks the player as "loaded": it sits in the engine rendering silence until start(). */
    void armLoaded() noexcept { loadedNotStarted.store (true, std::memory_order_relaxed); }
    /** Update settings that do not affect the prepared audio of a waiting instance. */
    void updateLoadedSettings (const Cue& edited);
    bool isLoadedNotStarted() const noexcept { return loadedNotStarted.load (std::memory_order_relaxed); }

    /** The insert chain this player runs through (may be null). Any thread. */
    void setChain (PluginChain* newChain) noexcept   { chain.store (newChain, std::memory_order_release); }
    PluginChain* getChain() const noexcept           { return chain.load (std::memory_order_acquire); }

    /** De-clicked immediate stop, no plugin tail. Any thread. */
    void requestStop() noexcept;
    /** Under the engine lock: stop on the processed signal and release the shared inserts. */
    void stopAndReleaseChain() noexcept;
    /** Under the engine lock. Only the inserts are still producing sound. */
    bool isInTail() const noexcept { return inTail && ! hasFinished(); }
    /** The next ordinary stop uses this value. A fade already requested owns its duration. */
    void setStopFadeMs (int milliseconds) noexcept { cue.fadeOutMs = milliseconds; }
    /** Fade to silence over 'milliseconds', then stop (plugin tail still rings out). Any thread. */
    void requestFadeOut (int milliseconds) noexcept;
    /** A panic: the fade-out, then finished at once (no plugin tail: the chains are reset behind the closed gate). */
    void requestPanicFadeOut (int milliseconds) noexcept;
    /** Ends the instance at once without rendering anything (the device is gone: there is nothing to fade). Terminal:
        a live edit that was on its way cannot revive it. */
    void abandon() noexcept
    {
        pendingVirtualPosition.store (-1, std::memory_order_relaxed);
        endedNaturally.store (false, std::memory_order_relaxed);
        finished.store (true, std::memory_order_release);
    }
    /** De-clicked pause: the position freezes; plugins keep running on silence. Any thread. */
    void requestPause() noexcept;
    void requestResume() noexcept;
    /** Finish the pass that is audible now, then go on with what follows (or stop there). Message thread. */
    /** Devamp: ends the current loop pass; returns the virtual position where it ends, -1 when nothing to finish. */
    juce::int64 requestFinishCurrentPass (bool stopAfter = false) noexcept;
    /** Virtual position (file samples on the timeline) where the current pass ends; -1 when unknown. Message thread. */
    juce::int64 getCurrentPassEnd() const noexcept;

    /** Live trim from the inspector. The audible file position is kept (the pass / offset are
        re-derived from the new region); a new end before that position ends the cue at once (with the
        plugin tail). The read-ahead is flushed so the new region is heard after a few milliseconds.
        Message thread. */
    void setLiveRegion (double startSeconds, double endSeconds) noexcept;
    /** Jumps to a fraction (0..1) of the cue's total length (scrubbing in the active-cues panel). Message thread. */
    void seekToFraction (double fraction) noexcept;
    /** Jumps to a file position (seconds from the file start) inside the current pass: loops and slices keep their
        place, an endless loop works too. False when the position is not played by this cue. */
    bool seekToFileSeconds (double fileSeconds) noexcept;
    /** Live slice edit: the audible file position is kept. Message thread. */
    void setLiveSlices (const std::vector<Slice>& slices, int firstSliceCount) noexcept;
    /** Whole-sequence play count / infinite loop while playing: the audible place and the current pass are kept.
        Finite after endless = this pass plays to its end, then the remaining passes (if any) or the stop. */
    void setLivePlayCount (int playCount, bool infiniteLoop) noexcept;
    /** Live fade-envelope edit (the 재생 tab's points): heard from the next block. Message thread. */
    void setLiveEnvelope (const Envelope& cueEnvelope) noexcept;
    /** Live playback rate (varispeed). Any thread. */
    void setLiveRate (double rate) noexcept;
    /** Live cue gain (dB); ramps over one block so the change is click-free. Any thread. */
    void setLiveGainDb (double gainDb) noexcept;
    /** Before start(): the level the instance begins at (a fade-in starts at the fade floor). Message thread. */
    void setInitialGainDb (double gainDb) noexcept;
    /** Duck / boost applied on top of the cue gain, reached over 'rampSeconds'. 0 dB = none. Any thread. */
    void setDuckDb (double duckDb, double rampSeconds) noexcept;
    /** Before start(): the duck the instance begins at (a cue that starts while a duck cue runs). Message thread. */
    void setInitialDuckDb (double duckDb) noexcept;
    /** 자동 레벨's loudness match: the cue measured beforehand and brought to the target - a gain apart from the cue's own
        levels, applied as the block is mixed into the bus (after the inserts: a plugin hears the file as it is). Whether
        it applies is decided on the audio thread with the master leveler's switch of that very block (setMatchContext),
        so the cue and the master always agree: started while on, it is there from the first sample, made up for the
        master's hand at that moment; switched off it goes back to the file, switched on again to its match (made up for
        the hand then) - both at most 40 dB a second, no step. This is the cue's measured match (dB), or nothing (not
        measured). Message thread: before start(), or before the master is switched on. */
    void setFullMatch (std::optional<double> matchDb) noexcept;
    /** play(): the next mix is this instance's start. Message thread. */
    void startMatch() noexcept { matchStartPending.store (true, std::memory_order_release); }
    /** The device restarted, and the master leveler with it (its hand back at 0 dB): the next mix puts the instance at
        its cue's own match at once (the output was interrupted anyway). Under the engine lock. */
    void rebaseMatch() noexcept { matchRebasePending.store (true, std::memory_order_release); }
    /** Audio thread, before mixIntoBus: the master's switch for this block and its hand's gain at the block's start. */
    void setMatchContext (bool on, double handDb, juce::uint32 generation) noexcept
    {
        contextOn = on;
        contextHand = (float) juce::Decibels::decibelsToGain (juce::jlimit (-40.0, 40.0, handDb), -1000.0);
        contextGeneration = generation;
    }
    /** Audio thread: the instance plays at its match, or is still on its way back to 0 dB. */
    bool isMatchApplied() const noexcept { return matchActive || matchLevel != 1.0f; }
    /** After mixIntoBus: the block played above 0 dB of match at some point (what the master's limiter must take). */
    bool wasMatchBoosted() const noexcept { return matchBoosted; }
    double getDuckDb() const noexcept { return duckDb.load (std::memory_order_relaxed); }
    /** Audio thread, after rendering, under the engine lock: intentional level changes in this block. */
    bool isAutoLevelHeld() const noexcept { return autoLevelHeld; }
    /** Engine, audio thread, before renderNextBlock: whether the auto level listens (off = no envelope query at all). */
    void setAutoLevelWatch (bool on) noexcept { autoLevelWatch = on; }
    /** The cue's own level (its gainDb) the auto level compares the live gain with: a fade-in cue, a volume cue or a
        live edit moves the live gain away from it (held); the end of a fade-in brings it back (released). Engine,
        under its lock or before the instance renders. */
    void setBaseGainDb (double gainDb) noexcept { baseGainDb = juce::jlimit (Cue::minGainDb, Cue::maxGainDb, gainDb); }
    /** Live level matrix / trim from the inspector; the audio thread ramps to the new gains over ~10 ms. Message thread. */
    void setLiveLevels (const LevelMatrix& levels, const TrimLevels& trim);
    /** The values last given to setLiveGainDb / setLiveLevels (or the cue's own at start). Message thread. */
    double getLiveGainDb() const noexcept          { return liveGainDb; }
    const LevelMatrix& getLiveLevels() const noexcept { return liveLevels; }
    const TrimLevels& getLiveTrim() const noexcept    { return liveTrim; }
    double getLiveRate() const noexcept            { return liveRate.load (std::memory_order_relaxed); }

    /** Audio thread. Overwrites channels 0..getNumChannels()-1 of buffer[0, numSamples) with this player's
        output (before the level matrix). 'buffer' needs at least max (2, getNumChannels()) channels.
        Returns false once the player has finished; the block still contains its final audio. */
    bool renderNextBlock (juce::AudioBuffer<float>& buffer, int numSamples);
    /** Audio thread. Adds the block just rendered into bus channels 0..getNumOutputs()-1 through the
        level matrix and trim (input + crosspoint + output + trim; the main level was applied in renderNextBlock). */
    void mixIntoBus (juce::AudioBuffer<float>& bus, const juce::AudioBuffer<float>& rendered, int numSamples) noexcept;

    const juce::Uuid& getCueId() const noexcept   { return cue.id; }
    const Cue& getCue() const noexcept            { return cue; }
    bool hasFinished() const noexcept             { return finished.load (std::memory_order_relaxed); }
    /** The stream ran out (not a stop): a live edit that adds material may revive the player. */
    bool hasEndedNaturally() const noexcept       { return endedNaturally.load (std::memory_order_relaxed); }
    /** A live edit published a seek that the audio thread has not consumed yet. */
    bool hasPendingLiveEdit() const noexcept      { return pendingVirtualPosition.load (std::memory_order_relaxed) >= 0.0; }
    bool isFadingOut() const noexcept             { return fadingOut.load (std::memory_order_relaxed); }
    /** A stop fade under way (페이드아웃, ×, 전체 페이드 정지): 0..1 through it, -1 when there is none. Any thread. */
    double getFadeOutFraction() const noexcept
    {
        if (! isFadingOut())
            return -1.0;

        const int total = fadeOutTotalSamples.load (std::memory_order_relaxed);
        return total > 0 ? juce::jlimit (0.0, 1.0, 1.0 - (double) fadeOutLeftSamples.load (std::memory_order_relaxed) / total) : 1.0;
    }
    /** Seconds left of that stop fade (0 when there is none). Any thread. */
    double getFadeOutRemainingSeconds() const noexcept
    {
        return isFadingOut() && currentSampleRate > 0.0 ? fadeOutLeftSamples.load (std::memory_order_relaxed) / currentSampleRate : 0.0;
    }
    bool isPaused() const noexcept                { return pausedFlag.load (std::memory_order_relaxed); }
    /** A stop / fade-out has been requested (the instance is on its way out). */
    bool isStopPending() const noexcept           { return stopRequested.load (std::memory_order_relaxed) || hardStopRequested.load (std::memory_order_relaxed) || pendingFadeOutMs.load (std::memory_order_relaxed) >= 0; }
    /** 0..1 through the cue's total length (all passes); -1 while looping forever. */
    double getProgressFraction() const noexcept;
    /** Elapsed wall-clock seconds since the start (paused time excluded) plus the start offset. */
    double getPositionSeconds() const noexcept    { return positionSeconds.load (std::memory_order_relaxed); }
    /** Total wall-clock length of the cue at the current rate and trim; -1 while looping forever. */
    double getLengthSeconds() const noexcept;
    /** Wall-clock seconds left at the current rate; -1 while looping forever. */
    double getRemainingSeconds() const noexcept;
    /** Absolute position inside the file (for the waveform playhead). */
    double getFilePositionSeconds() const noexcept { return filePositionSeconds.load (std::memory_order_relaxed); }
    int getPassIndex() const noexcept             { return passIndex.load (std::memory_order_relaxed); }
    double getVirtualPosition() const noexcept    { return virtualPosition.load (std::memory_order_relaxed); }
    /** The position the next control edit should reason from: a jump the audio thread has not adopted yet counts. */
    juce::int64 controlPosition() const noexcept
    {
        const auto pending = pendingVirtualPosition.load (std::memory_order_acquire);
        return pending >= 0 ? pending : (juce::int64) virtualPosition.load (std::memory_order_relaxed);
    }
    double getFileSampleRate() const noexcept     { return fileSampleRate; }

    juce::int64 getStartOrder() const noexcept    { return startOrder; }
    void setStartOrder (juce::int64 order) noexcept { startOrder = order; }

    /** Opaque tag the engine uses to remember which patch bus this player mixes into. Any thread. */
    void setBusTag (void* tag) noexcept { busTag.store (tag, std::memory_order_release); }
    void* getBusTag() const noexcept    { return busTag.load (std::memory_order_acquire); }
    /** Started as an audition (silent / alternate patch / marked): a normal GO restarts it normally. */
    void setAudition (bool shouldBeAudition) noexcept { audition.store (shouldBeAudition, std::memory_order_relaxed); }
    bool isAudition() const noexcept { return audition.load (std::memory_order_relaxed); }

private:
    void updatePositionInfo (double rate) noexcept;
    /** Resampler ratio: with pitch preserved the stretcher takes the rate, the resampler only the sample-rate change. */
    /** The speed stage's ratio: the sample-rate change is done by srcConverter, so this is just the rate (1 with the stretcher). */
    double ratioFor (double rate) const noexcept { return stretch != nullptr ? 1.0 : rate; }
    /** File samples consumed per output sample at 'rate'. */
    double advanceFor (double rate) const noexcept { return fileSampleRate * effectiveRate (rate) / currentSampleRate; }
    double effectiveRate (double rate) const noexcept { return stretch != nullptr ? juce::jlimit (AudioCueData::minStretchRate, AudioCueData::maxStretchRate, rate) : rate; }
    /** Moves the whole chain (read-ahead, stretcher, source) to a virtual position; adopted by the audio thread. */
    void jumpTo (juce::int64 newPosition) noexcept;
    void seekToPosition (juce::int64 newPosition) noexcept;
    void computeGains (const LevelMatrix& levels, const TrimLevels& trim, std::vector<float>& out) const;
    void processChain (PluginChain& chain, juce::AudioBuffer<float>& fullBuffer, int numSamples) noexcept;
    /** Copies newly published gains into targetGains (seqlock read; keeps the old ones on a torn read). */
    void adoptPublishedGains() noexcept;

    Cue cue;
    int numChannels = 2;
    int numOutputs = 2;
    double liveGainDb = 0.0;          // message-thread mirrors of the live levels (for fade cues)
    double baseGainDb = 0.0;          // the cue's own level: a live gain away from it is the user's move (auto level holds)
    bool autoLevelHeld = false;
    bool autoLevelWatch = false;
    LevelMatrix liveLevels;
    TrimLevels liveTrim;
    std::vector<float> currentGains, targetGains, publishedGains;   // [input * numOutputs + output]
    std::atomic<unsigned int> gainsVersion { 0 };                   // even = stable, odd = being written
    unsigned int adoptedGainsVersion = 0;
    juce::SpinLock gainsLock;   // guards publishedGains between the message thread (writer) and the audio thread (reader)
    juce::String errorMessage;
    std::unique_ptr<RegionLoopSource> source;
    std::unique_ptr<ReadAheadSource> readAhead;                // null on the synchronous (test) path
    std::unique_ptr<StretchSource> stretch;                    // only when the cue preserves pitch
    std::unique_ptr<HighQualityResampler> srcConverter;        // file rate -> device rate (windowed sinc)
    std::unique_ptr<juce::ResamplingAudioSource> resampler;    // the playback speed only (1:1 at normal speed = untouched)
    FadeEnvelope envelope;        // stop fades and de-clicks
    std::array<float, maxChannels> lastOutput {};
    bool rampLastOutput = false;
    FadeEnvelope pauseGate;       // pause / resume ramps
    float gainLinear = 1.0f;
    float duckLevel = 1.0f;       // audio thread
    float duckGoalSeen = 1.0f;    // audio thread: the goal the current linear ramp heads to
    juce::int64 duckSamplesLeft = 0;
    double fileSampleRate = 44100.0;
    double currentSampleRate = 44100.0;
    double startOffsetSeconds = 0.0;
    juce::int64 startOffsetSamples = 0;
    juce::int64 startOrder = 0;

    std::atomic<PluginChain*> chain { nullptr };
    std::atomic<void*> busTag { nullptr };
    std::atomic<bool> audition { false };
    std::atomic<int> pendingFadeOutMs { -1 };
    std::atomic<bool> hardStopRequested { false };
    std::atomic<bool> skipTailOnStop { false };
    std::atomic<int> pendingTailFadeMs { -1 };    // a soft panic while the insert tail rings: the tail fades over this time (ms)
    std::atomic<bool> stopRequested { false };
    std::atomic<bool> finished { false };
    std::atomic<bool> endedNaturally { false };   // finished because the stream ended (a live edit that adds material undoes it)
    std::atomic<bool> fadingOut { false };
    std::atomic<int> fadeOutTotalSamples { 0 };   // the stop fade's length and what is left of it: published by the audio thread
    std::atomic<int> fadeOutLeftSamples { 0 };    // for the remote's 페이드아웃 progress (the envelope itself is audio-thread only)
    std::atomic<bool> pauseRequested { false };
    std::atomic<bool> resumeRequested { false };
    std::atomic<bool> pausedFlag { false };
    std::atomic<bool> loadedNotStarted { false };
    std::atomic<double> liveRate { 1.0 };
    std::atomic<float> targetGain { 1.0f };
    std::atomic<float> duckTarget { 1.0f };
    std::atomic<float> matchFull { 0.0f };          // the cue's measured match (linear); 0 = not measured
    std::atomic<bool> matchStartPending { false };  // startMatch(): the next mix is the instance's start
    std::atomic<bool> matchRebasePending { false }; // rebaseMatch(): the master leveler started again
    bool contextOn = false;                         // audio thread: this block's master switch (setMatchContext) ...
    float contextHand = 1.0f;                       // ... its hand's gain (linear) ...
    juce::uint32 contextGeneration = 0;             // ... and the switch's generation (AudioEngine::setAutoLevel)
    bool matchOn = false;                           // audio thread: the switch the last mix saw ...
    juce::uint32 matchGeneration = 0;               // ... and its generation
    float matchAdopted = 1.0f;                      // audio thread: the cue's match taken at the start / the last switch
    bool matchActive = false;                       // audio thread: the instance plays at its match
    float matchComp = 1.0f;                         // audio thread: what its activation made up for the hand (linear)
    float matchLevel = 1.0f;                        // audio thread: the match the last mix ended at
    bool matchBoosted = false;                      // audio thread: the last mix went above 0 dB of match
    std::atomic<bool> duckJump { false };      // setInitialDuckDb(): the audio thread puts duckInitial in place at once (a start, nothing to click) ...
    std::atomic<float> duckInitial { 1.0f };   // ... and then ramps to whatever goal came in since (a release sent before the first block)
    std::atomic<double> duckRampSeconds { 0.0 };
    std::atomic<double> duckDb { 0.0 };
    std::atomic<double> positionSeconds { 0.0 };
    std::atomic<double> filePositionSeconds { 0.0 };
    std::atomic<int> passIndex { 0 };
    std::atomic<double> virtualPosition { 0.0 };        // file samples on the source's virtual timeline (audible); written by the audio thread
    std::atomic<juce::int64> pendingVirtualPosition { -1 };   // set by setLiveRegion / seek, adopted by the audio thread
    std::atomic<double> pendingElapsedSamples { -1.0 };       // set by seek, adopted with the position

    // mic cues
    bool micMode = false;
    const float* const* inputData = nullptr;   // audio thread: the device input block for this render
    int inputChannels = 0;
    int inputOffset = 0;

    // audio-thread state
    double elapsedOutputSamples = 0.0;
    double lastRatio = 0.0;
    bool pausing = false;
    bool paused = false;
    bool inTail = false;
    juce::int64 tailSamplesLeft = 0;
    float tailFadeGain = 1.0f;              // audio thread: the post-chain fade of a ringing tail on a soft panic
    juce::int64 tailFadeSamplesLeft = -1;   // -1 = no tail fade running
    juce::int64 panicFadeSamplesLeft = -1;  // audio thread: samples left of a soft panic's fade while the source still streams

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CuePlayer)
};

} // namespace gocue
