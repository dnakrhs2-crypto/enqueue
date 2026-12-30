#pragma once

#include "audio/AutoLeveler.h"

#include "audio/CuePlayer.h"
#include "audio/LoudnessMeter.h"
#include "audio/PluginChain.h"
#include "audio/PluginHost.h"
#include "model/AudioPatch.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include <array>
#include <functional>
#include <optional>
#include <atomic>
#include <map>
#include <memory>
#include <vector>

namespace gocue
{

/** Owns the audio output device, streams cue files, runs each cue through its own plugin
    chain, mixes everything, runs the master chain and writes the first two output channels.
    Message-thread API unless stated otherwise. */
class AudioEngine : private juce::AudioIODeviceCallback,
                    private juce::AsyncUpdater
{
public:
    /** Device outputs 1-2 after the master inserts and output gate; poll from the message thread. */
    livemix::LoudnessMeter& getLoudnessMeter() noexcept { return loudness; }

    /** What the device outputs did, for the footer: the highest sample peak since the last take (linear, 0 = silence), how
        many blocks went over 0 dBFS before the device's own conversion (an integer-format ASIO driver clips there, a Float32
        one passes it on, Windows Audio's shared mode handles it on its side) and the xruns the manager counted (the driver's
        reports plus the callbacks over budget - a cumulative figure, and 0 is no proof of an unbroken output). The counts
        start again when a device starts. */
    struct OutputDiagnostics
    {
        float peak = 0.0f;
        int clippedBlocks = 0;
        int xruns = 0;
        int readShortfalls = 0;   // blocks a cue's disk read-ahead had not filled in time (ReadAheadSource), since the device started
    };

    OutputDiagnostics takeOutputDiagnostics() noexcept;

    struct PlayingCue
    {
        juce::Uuid id;
        double positionSeconds = 0.0;       // elapsed wall-clock seconds into the cue (all passes, paused time excluded)
        double lengthSeconds = 0.0;         // total wall-clock length at the current rate / trim; -1 = looping forever
        double remainingSeconds = 0.0;      // wall-clock seconds left at the current rate; -1 = looping forever
        double filePositionSeconds = 0.0;   // audible position inside the file (waveform playhead)
        int passIndex = 0;                  // 0-based loop pass
        bool fadingOut = false;
        double fadeOutProgress = -1.0;      // 0..1 through a stop fade under way (페이드아웃, ×, 전체 페이드 정지); -1 = none
        double fadeOutRemainingSeconds = 0.0;
        bool paused = false;
        bool loaded = false;                // prepared but not started yet (QLab "loaded")
        bool audition = false;              // started by an audition GO / preview
        double progress = 0.0;              // 0..1 through the total length (all passes); -1 while looping forever
        juce::int64 startOrder = 0;         // increases with every start (ordering the active-cues list)
        double liveGainDb = 0.0;            // this instance's main level, before the separate duck / boost gain
        bool fadeCue = false;               // progress supplied by FadeRunner, with no player to pause or seek
    };

    struct PlayOptions
    {
        double startSeconds = 0.0;          // file seconds after the region start to begin at (pass 0)
        bool explicitStart = false;         // true: startSeconds was chosen by the user (a waveform click) and wins over a loaded position
        bool audition = false;              // mark the instance as an audition
        bool silent = false;                // audition "출력 없음": plays (timing, sequences) but reaches no output
        juce::Uuid patchOverride = juce::Uuid::null();   // audition "대체 패치": play through this patch instead of the cue own patch
        bool hasStartGain = false;          // 페이드 인: the instance starts at startGainDb (the fade lifts it from there)
        double startGainDb = 0.0;
        double duckDb = 0.0;                // the duck the running duck cues put on it: the instance begins at this level (no dip from full)
    };

    /** @param readAheadSamples  disk read-ahead per cue; 0 = synchronous reads (offline tests). */
    explicit AudioEngine (int readAheadSamples = 65536);
    ~AudioEngine() override;

    /** Opens the output device (0 in / up to maxDeviceOutputs out) from a saved state or the system default.
        Returns an error message, or an empty string on success. */
    juce::String initialise (const juce::XmlElement* savedDeviceState);
    static constexpr int maxDeviceOutputs = 64;
    static constexpr int maxPlayers = 256;   // simultaneous instances; play() refuses beyond it (no growth under the audio lock)
    /** Outputs beyond a stereo pair are for ASIO only (gom, 2026-09-03): the Windows Audio modes stay at 1-2. */
    static constexpr int stereoOnlyOutputs = 2;
    /** True for a device type that may open more than two outputs (ASIO). */
    static bool typeAllowsMultichannel (const juce::String& deviceTypeName) { return deviceTypeName.containsIgnoreCase ("ASIO"); }
    /** True when the current device type may open more than two outputs (ASIO). */
    bool currentTypeAllowsMultichannel() const;
    /** How many outputs the current device type may open: maxDeviceOutputs on ASIO, 2 elsewhere. */
    int outputLimitForCurrentType() const { return currentTypeAllowsMultichannel() ? maxDeviceOutputs : stereoOnlyOutputs; }
    /** Applies the policy to the open device: a non-ASIO device is trimmed to outputs 1-2; an ASIO device whose channels
        were never chosen is widened back to everything it has (JUCE keeps the last explicit count as its default, so
        after a trim elsewhere it would open ASIO with 1-2 only). Returns the device error when the reopen failed (the
        device is closed then). Message thread. */
    juce::String enforceOutputLimit();
    /** The saved device state with the policy applied before the first open: a non-ASIO type asks for 1-2 straight
        away instead of opening wide and being trimmed (an exclusive-mode device may refuse the wide request). A state
        without a type is judged by the type that lists its output device. */
    std::unique_ptr<juce::XmlElement> normaliseDeviceState (const juce::XmlElement* saved);
    /** The device state to save for the next start: JUCE's, at the buffer the saved ASIO device last ran at. JUCE's own
        keeps the size the app opened it with, so a buffer chosen in the driver's window was gone at the next start.
        Message thread: after every device change and at shutdown. */
    std::unique_ptr<juce::XmlElement> createDeviceState();
    /** What the running device may carry: channels at or beyond this index are silenced in the callback. */
    int getOutputChannelLimit() const noexcept { return outputChannelLimit.load (std::memory_order_relaxed); }
    static constexpr int maxDeviceInputs = 32;
    /** Mic cues need device inputs: opens the first 'channels' input channels (the mic cue rows are the *first*
        open inputs, so inputs 1..N must be the ones open); 0 leaves the device as is. Restarts the device when it
        has to open more, so call it while nothing plays if possible. Returns an error message when the device
        could not be reconfigured (the previous setup is restored). */
    juce::String setInputsWanted (int channels);
    /** The engine noticed finished players: called from the UI timer (never from the audio thread). */
    void reapIfNeeded();
    /** Input channels the open device delivers (0 offline). */
    int getNumDeviceInputs() const noexcept { return numDeviceInputs.load (std::memory_order_relaxed); }
    void shutdown();

    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }
    juce::AudioFormatManager& getFormatManager() noexcept { return formatManager; }
    PluginHost& getPluginHost() noexcept { return pluginHost; }

    //==========================================================================
    // Transport

    /** Fires a cue. If the same cue is already running it is restarted from the top.
        Returns false (with a message) when the file cannot be opened. */
    bool play (const Cue& cue, juce::String* errorMessage = nullptr) { return play (cue, PlayOptions(), errorMessage); }
    bool play (const Cue& cue, const PlayOptions& options, juce::String* errorMessage = nullptr);
    /** Prepares a player at 'startSeconds' without starting it; the next play() of this cue starts it at once.
        Replaces an earlier loaded instance. */
    bool load (const Cue& cue, double startSeconds = 0.0, juce::String* errorMessage = nullptr);
    bool isLoaded (const juce::Uuid& cueId) const;
    /** Synchronise a waiting LOAD with a document edit, retaining its file position when possible. */
    void refreshLoadedCue (const Cue& cue);
    /** Drops loaded (not started) instances of the cue, or of every cue when null. */
    void unload (const juce::Uuid& cueId = juce::Uuid::null());
    /** De-clicked immediate stop of every instance of this cue (no plugin tail). */
    void stop (const juce::Uuid& cueId);
    void stopAll();
    /** The final output gate: closes over 'rampMilliseconds' and clears the plugin chains once silent; play()/resume() reopen it. */
    void closeOutputGate (int rampMilliseconds, bool resetChains);
    void openOutputGate();
    /** Esc with no cue at all: the gate closes and the chains reset, so a self-generating plugin goes quiet. */
    void silenceOutput() { closeOutputGate (200, true); }
    /** Lock-free: instances that rendered as running in the last block (loaded-not-started ones excluded). */
    int getNumPlayingLockFree() const noexcept { return runningPlayers.load (std::memory_order_relaxed); }
    /** Lock-free and conservative: true from a committed start until a reap found nothing running. */
    bool mayBePlaying() const noexcept { return runningPlayers.load (std::memory_order_relaxed) > 0 || committedRunning.load (std::memory_order_relaxed); }
    /** True when only stopping instances or insert tails remain. */
    bool isStopping (const juce::Uuid& cueId) const;
    /** True from a panic that armed a chain reset until that reset ran (message thread): play() and resume() refuse
        meanwhile, so the gate never reopens over tails the reset has not cleared. */
    bool isResetOutstanding() const noexcept { return resetGeneration.load (std::memory_order_acquire) != resetAcknowledged.load (std::memory_order_acquire); }
    bool isDeviceRunning() const noexcept { return deviceRunning.load (std::memory_order_relaxed); }
    /** Fades the cue out over its own fadeOutMs, then stops it. */
    void fadeOutAndStop (const juce::Uuid& cueId);
    void fadeOutAndStopAll();
    /** Fades the cue out over 'milliseconds', then stops it (panic). */
    void fadeOutAndStop (const juce::Uuid& cueId, int milliseconds);
    void fadeOutAndStopAll (int milliseconds);
    /** De-clicked pause / resume. */
    void pause (const juce::Uuid& cueId);
    void resume (const juce::Uuid& cueId);
    void pauseAll();
    void resumeAll();
    bool isPaused (const juce::Uuid& cueId) const;
    /** Lets a looping cue finish the pass that is audible now, then go on (or stop when 'stopAfter'). */
    /** Devamp on the newest running instance: ends its current loop pass. Returns the seconds until that
        boundary at the current rate, or -1 when the cue is not running or has no loop pass to finish. */
    double finishCurrentPass (const juce::Uuid& cueId, bool stopAfter = false);
    /** Virtual position (file samples on the newest running instance's timeline); -1 when not running. */
    juce::int64 getVirtualPosition (const juce::Uuid& cueId) const;
    /** Live rate / file sample rate of the newest running instance (1.0 / 44100 when not running). */
    double getLiveRate (const juce::Uuid& cueId) const;
    double getFileSampleRate (const juce::Uuid& cueId) const;
    /** Seconds (at the current rate) until the running cue reaches the end of its current pass; -1 when none. */
    double getSecondsToPassEnd (const juce::Uuid& cueId) const;
    /** Live trim / rate for a running cue (the inspector while it plays). */
    void setLiveRegion (const juce::Uuid& cueId, double startSeconds, double endSeconds);
    /** Live fade-envelope edit for the running instances of a cue. */
    void setLiveEnvelope (const juce::Uuid& cueId, const Envelope& envelope);
    void setLiveRate (const juce::Uuid& cueId, double rate);
    /** Play count / infinite loop of every running instance of the cue, applied at once (message thread). */
    void setLivePlayCount (const juce::Uuid& cueId, int playCount, bool infiniteLoop);
    /** Live slice markers for a running cue. */
    void setLiveSlices (const juce::Uuid& cueId, const std::vector<Slice>& slices, int firstSliceCount);
    void setLiveGainDb (const juce::Uuid& cueId, double gainDb);
    void setLiveStopFadeMs (const juce::Uuid& cueId, int milliseconds);
    /** Live level matrix / trim for every unfinished instance, including LOAD (ramped over ~10 ms). Message thread. */
    void setLiveLevels (const juce::Uuid& cueId, const LevelMatrix& levels, const TrimLevels& trim);
    /** Change only the matrix, preserving each instance's own trim. Message thread. */
    void setLiveLevelMatrix (const juce::Uuid& cueId, const LevelMatrix& levels);
    /** Apply a partial edit to each instance's own matrix (a running fade and a LOAD can differ). */
    void editLiveLevelMatrix (const juce::Uuid& cueId, const std::function<void (LevelMatrix&)>& edit);
    /** Change only the trim, preserving each instance's own matrix. Message thread. */
    void setLiveTrim (const juce::Uuid& cueId, const TrimLevels& trim);

    struct LiveState
    {
        double gainDb = 0.0;
        LevelMatrix levels;
        TrimLevels trim;
        double rate = 1.0;
    };
    /** Current live values of the most recently started running instance of the cue (fade cues start from here). */
    bool getLiveState (const juce::Uuid& cueId, LiveState& out) const;
    /** Start order of the most recently started running (not loaded, not finished) instance; -1 when none.
        A fade / devamp remembers it so a restart of the same cue is a different instance to them. */
    juce::int64 getStartOrder (const juce::Uuid& cueId) const;
    /** Scrub: jump to a fraction (0..1) of the cue's total length. */
    void seekToFraction (const juce::Uuid& cueId, double fraction);
    /** Jumps the running instances of a cue to a file position (seconds from the file start), inside their current pass. */
    void seekToFileSeconds (const juce::Uuid& cueId, double fileSeconds);
    /** Duck / boost (dB on top of the cue gain) reached over 'rampSeconds'; 0 = none. */
    void setDuckDb (const juce::Uuid& cueId, double duckDb, double rampSeconds);
    double getDuckDb (const juce::Uuid& cueId) const;
    /** Ids of the cues that are paused right now. */
    std::vector<juce::Uuid> getPausedCues() const;

    bool isPlaying (const juce::Uuid& cueId) const;
    /** True when a running instance of the cue was started as an audition. */
    bool isAuditioning (const juce::Uuid& cueId) const;
    std::vector<PlayingCue> getPlayingCues() const;
    /** The running cue that was started last (null Uuid if none).
        @param ignoreFadingOut  skip cues that are already fading out. */
    juce::Uuid getMostRecentlyStartedCue (bool ignoreFadingOut) const;
    int getNumPlaying() const;

    //==========================================================================
    // Audio patches: cue outputs (level matrix columns) -> inserts -> routing -> device outputs

    /** Installs the project's patches: routing, main levels, output counts and insert chains (restored from
        their saved states where the live chain differs; errors returned). Players keep running; players of a
        removed patch move to the default (first) patch. Without patches the engine mixes straight to outputs 1-2. */
    /** Installs the patch list. Plugin instances of patches that keep their structure survive; with
        'applySavedStates' (project open) their saved parameter states are pushed in, otherwise the live state stays. */
    juce::StringArray setPatches (const std::vector<AudioPatch>& patches, bool applySavedStates = false);
    /** Live routing / main level / stereo-pair / name changes of one patch (same output count). */
    void updatePatchLevels (const AudioPatch& patch);
    /** The patch a cue plays through: its own, or the default when the id is null / unknown. Null without patches. */
    const AudioPatch* findPatchForCue (const Cue& cue) const noexcept;
    const AudioPatch* findPatch (const juce::Uuid& patchId) const noexcept;
    /** Active device output channels (2 offline / before a device opened). */
    int getNumDeviceOutputs() const noexcept { return numDeviceOutputs.load (std::memory_order_relaxed); }
    /** Insert chains of a patch, created on demand. A stereo pair's chain lives on the first output of the pair. */
    PluginChain& getPatchCueOutputChain (const juce::Uuid& patchId, int cueOutput);
    PluginChain* findPatchCueOutputChain (const juce::Uuid& patchId, int cueOutput) const;
    PluginChain& getPatchDeviceOutputChain (const juce::Uuid& patchId, int deviceOutput);
    PluginChain* findPatchDeviceOutputChain (const juce::Uuid& patchId, int deviceOutput) const;
    /** Writes the live insert chain states into the patch (for saving). */
    void capturePatchInsertStates (AudioPatch& patch) const;

    //==========================================================================
    // Plugin chains (all owned by the engine so they outlive the players that use them)

    PluginChain& getMasterChain() noexcept { return masterChain; }
    /** 자동 레벨 on or off and its target. A switch moves the generation the cues re-adopt their match by (also when it
        goes off and on again before a block sees it); switching off also sizes the release's wait: the latency of the
        inserts after the cues (patch and master chains). Message thread. */
    void setAutoLevel (bool enabled, double targetLufs);
    double getAutoLevelGainDb() const noexcept { return autoLeveler.getGainDb(); }
    /** The last rendered block held the auto level (a fade, duck, volume change or panic was under way). */
    bool isAutoLevelHeld() const noexcept { return autoLeveler.isHeld(); }
    /** 자동 레벨's loudness match: the gain that puts a measured audio cue at the target (0 dB when it is there already).
        A start gets that less what the master leveler applies at that moment, so the two together are exactly the match
        and the leveler, finding the cue where it should be, does not move (it may still be up for a quiet mic, say). An
        instance already playing keeps what it started with - a later measurement or target is for its next start (the
        leveler has been riding it meanwhile: two hands on one fader would overshoot). Message thread. */
    void setLoudnessMatchDb (const juce::Uuid& cueId, double matchDb);
    void clearLoudnessMatches();
    /** The measured match of a cue, or nothing when it has none (not measured, or matching is not running for it). */
    std::optional<double> getLoudnessMatchDb (const juce::Uuid& cueId) const;
    /** Matching on or off, with 자동 레벨 - the main component sets this before the master's switch. On, the instances
        playing are handed their cue's match now and take it once the switch reaches the audio thread; off, they go back
        to the file with the switch (CuePlayer). Message thread. */
    void setLoudnessMatchActive (bool active);
    bool isLoudnessMatchActive() const noexcept { return matchActive; }
    /** The cue's insert chain, created on demand. */
    PluginChain& getCueChain (const juce::Uuid& cueId);
    PluginChain* findCueChain (const juce::Uuid& cueId) const;
    /** Ids of every cue that currently owns a chain (including empty ones). */
    std::vector<juce::Uuid> getCueChainIds() const;
    /** Detaches the chain from any running player, then destroys it. */
    void removeCueChain (const juce::Uuid& cueId);
    void clearCueChains();
    /** Listener applied to the master chain and every cue chain (editor windows, dirty tracking). */
    void setChainListener (PluginChain::Listener* listener);
    /** Factory bound to the current sample rate / block size, for PluginChain::restore(). */
    PluginChain::Factory makePluginFactory();
    /** True when any chain's plugin reported a parameter / state change since the previous call. */
    bool consumePluginStateChanges();

    double getSampleRate() const noexcept { return sampleRate.load (std::memory_order_relaxed); }
    int getBlockSize() const noexcept     { return blockSize.load (std::memory_order_relaxed); }

    //==========================================================================
    // Normally driven by the device; public so the engine can be exercised offline.

    /** Sets the render sample rate / block size (and the device output count when >= 1) and re-prepares
        every player, patch and chain. */
    void prepare (double newSampleRate, int newBlockSize, int newNumDeviceOutputs = -1);

    /** Renders one block into 'output' (device outputs; channels beyond the prepared count are cleared).
        'inputs' (device input channels, may be null) feed the mic cues. Audio thread, or the test harness. */
    /** 'meteredChannels' = how many of output's channels the output diagnostics look at (-1 = all): the device callback
        passes what it really copies out, so a silenced device does not report a peak. */
    void renderBlock (juce::AudioBuffer<float>& output, int numSamples, const float* const* inputs = nullptr, int numInputs = 0,
                      int meteredChannels = -1);
    /** Tests only: run on the audio thread as each block begins, before the engine lock is taken - where a switch and a
        start from the message thread can land in a block. Empty in the app. */
    std::function<void()> onBlockStartForTests;

    /** Destroys players that have finished. Called automatically on the message thread. */
    void reapFinishedPlayers();

private:
    /** Under lock, immediately before committing a fresh or loaded player. */
    void handOverCueChain (CuePlayer& next);
    /** Visit playing and loaded instances on the message thread, outside the audio lock. */
    void forEachUnfinishedPlayer (const juce::Uuid& cueId, const std::function<void (CuePlayer&)>& apply);

    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples, const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    void audioDeviceError (const juce::String& errorMessage) override;
    void handleAsyncUpdate() override;

    juce::AudioDeviceManager deviceManager;
    juce::AudioFormatManager formatManager;
    PluginHost pluginHost;
    juce::TimeSliceThread readAheadThread { "Enqueue disk read-ahead" };
    const int readAheadSamples;
    bool callbackAdded = false;

    /** Runtime state of one patch. Structure changes only on the message thread under 'lock'. */
    struct PatchRuntime
    {
        AudioPatch patch;
        std::vector<float> currentRouting, targetRouting;   // [cueOutput * routingOutputs + deviceOutput]
        int routingOutputs = 0;
        juce::AudioBuffer<float> bus;          // cue outputs (K x block)
        juce::AudioBuffer<float> routed;       // device outputs after routing (M x block)
        juce::AudioBuffer<float> pairScratch;  // 2 x block: mono inserts run through the stereo chain
        std::map<int, std::unique_ptr<PluginChain>> cueOutputChains, deviceOutputChains;
    };

    PatchRuntime* findRuntime (const juce::Uuid& patchId) const noexcept;
    PatchRuntime* runtimeForCue (const Cue& cue) const noexcept;
    /** Sizes buffers / routing tables for the current block size and device outputs (allocates: call under 'lock' or before publishing). */
    void prepareRuntimeBuffers (PatchRuntime& r);
    void computeRouting (const PatchRuntime& r, std::vector<float>& out) const;
    void renderPatch (PatchRuntime& r, int numSamples) noexcept;
    static void processInsert (PluginChain& chain, juce::AudioBuffer<float>& buffer, int firstChannel, bool stereo,
                               juce::AudioBuffer<float>& scratch, int numSamples) noexcept;
    template <typename Fn> void forEachPatchChain (Fn&& fn) const;

    mutable juce::CriticalSection lock;               // guards 'players' and the patch runtimes' audio state
    std::vector<std::unique_ptr<CuePlayer>> players;
    std::vector<std::unique_ptr<PatchRuntime>> patchRuntimes;   // [0] = default patch; empty = legacy stereo mix
    std::unique_ptr<PatchRuntime> muteRuntime;                   // audition "출력 없음": a bus that is never routed
    juce::int64 startCounter = 0;
    std::atomic<int> numDeviceOutputs { 2 };
    // --- the final output gate: whatever the players and plugin chains do, a closed gate means silence at the device
    std::atomic<bool> hardPanicRequested { false };    // set before the lock is taken: the callback mutes at once, even while the lock is busy
    std::atomic<int> outputGateTarget { 1 };            // 1 open, 0 closed
    std::atomic<int> outputGateRampSamples { 220 };     // ramp length of the next move (5 ms at 44.1 k by default)
    std::atomic<juce::int64> outputGateCloseCountdown { -1 };   // samples until a scheduled close (soft panic), -1 = none
    std::atomic<bool> resetChainsWhenClosed { false };  // plugin tails are cleared once the gate reaches silence
    std::atomic<bool> outputGateSnapOpen { false };     // a closed gate reopens at once for a new cue (nothing audible is behind it)
    float outputGateGain = 1.0f;                        // audio thread only
    int outputGateRemaining = 0;                 // audio thread: samples left in the current ramp
    int outputGateSeenTarget = 1;                // audio thread: the target the current ramp heads for
    std::atomic<bool> chainResetPending { false };   // set by the audio thread once the gate closed after a panic; the UI timer polls it
    std::atomic<bool> resetInProgress { false };     // the message thread runs the plugins' reset(): the callback outputs silence meanwhile
    std::atomic<int> resetGeneration { 0 };          // bumped by every panic that arms a chain reset (message thread)
    std::atomic<int> resetAcknowledged { 0 };        // the generation whose reset ran: starts are refused while the two differ
    std::atomic<int> runningPlayers { 0 };           // written by the audio thread each block
    std::atomic<bool> committedRunning { false };     // set when a start is committed, cleared by a reap that finds nothing running
    void settlePendingChainReset();                  // message thread: a pending post-panic reset runs before a start reopens the gate
    std::atomic<bool> deviceRunning { false };
    bool deviceExpected = false;                        // initialise() ran: a stopped device refuses new cues (offline tests never initialise)
    void applyOutputGate (juce::AudioBuffer<float>& output, int numSamples) noexcept;
    void applyGateRange (juce::AudioBuffer<float>& output, int start, int numSamples) noexcept;
    bool resetAllChainsForPanic();   // message thread; false = a pre-panic instance still rings, try again
    std::atomic<int> outputChannelLimit { maxDeviceOutputs };   // set when a device starts, read by the callback
    std::atomic<bool> outputMaskOutOfRange { false };           // a non-ASIO device runs on channels past the limit: nothing goes out until the trim
    juce::String lastPolicyType;                                // device type seen by the last enforceOutputLimit(): a switch that lost its device gets a stereo retry
    /** Opens the current type's device (the setup's, else the type's default) with outputs 1-2 only. */
    juce::String openStereoDefault();
    juce::String bufferDevice;                                  // message thread: the ASIO device last seen open...
    int bufferRunning = 0;                                      // ...and the buffer it ran at (createDeviceState)
    bool formatPrepared = false;                                // prepare() ran once: a restart at the same format keeps the players' state
    double previousSampleRate = 0.0;
    int previousBlockSize = 0;
    std::atomic<int> numDeviceInputs { 0 };
    std::atomic<bool> reapNeeded { false };
    std::array<const float*, maxDeviceInputs> inputPointers {};   // >=32-output path: input block pointers, no allocation

    PluginChain masterChain;
    AutoLeveler autoLeveler;
    std::map<juce::Uuid, double> matchByCue;   // message thread
    bool matchActive = false;                  // message thread
    // bit 31: 자동 레벨 on; the rest: switches so far (the cues re-adopt their match by it) - one atomic, so a block never
    // pairs one switch's state with another switch's generation
    std::atomic<juce::uint32> switchState { 0 };
    static constexpr juce::uint32 switchOnBit = 0x80000000u;
    /** The latency the inserts after the cues add (a patch's cue-output and device-output chains, the master inserts). */
    /** Callback, under the engine lock: how long the inserts after the cues (master, every patch's cue and device outputs)
        may still give out what went in, as their caches tell; 'version' changes with any of them. */
    double ringAfterCues (juce::uint32& version) const noexcept;
    /** The cue's measured match, or nothing (matching off, not measured, no audio cue): what its instances are handed -
        they make up for the master's hand themselves, on the audio thread, with the switch of the very block. */
    std::optional<double> fullMatchFor (const Cue& cue) const;
    livemix::LoudnessMeter loudness;
    std::atomic<float> outputPeakHold { 0.0f };      // the device outputs' sample peak since the last takeOutputDiagnostics()
    std::atomic<int> outputClippedBlocks { 0 };      // blocks with a device output over 0 dBFS since the device started
    std::atomic<int> xrunBaseline { 0 };             // the manager's count when the device started: the footer shows the increase since
    std::atomic<int> shortfallBaseline { 0 };        // the same for the read-ahead shortfalls
    std::map<juce::String, std::unique_ptr<PluginChain>> cueChains;   // keyed by Uuid string
    PluginChain::Listener* chainListener = nullptr;

    std::atomic<double> sampleRate { 44100.0 };
    std::atomic<int> blockSize { 512 };
    juce::AudioBuffer<float> mixBuffer, playerBuffer;  // audio-thread scratch
    juce::AudioBuffer<float> deviceScratch;            // >32 device outputs: juce::AudioBuffer would heap-allocate its channel table per callback

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};

} // namespace gocue
