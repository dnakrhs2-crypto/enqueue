#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginRuntimeCheck.h"
#include <mutex>
#include <optional>
#include <queue>
#include <vector>

namespace gocue
{
/** Installed on the application's PluginHost list; plugin code runs in its scan worker. */
class PluginScanCoordinator final : public juce::KnownPluginList::CustomScanner
{
public:
    struct Options
    {
        juce::File executable;
        juce::File logFile;
        int timeoutMs = 60 * 60 * 1000;   // Waves 17's WaveShell (718 plugins) took about 6 minutes on 2026-09-30; the scan window cancels
        PluginRuntimeCheck::Options runtimeCheck;
       #if JUCE_MAC
        juce::File bundledDirectory;
       #endif
    };
    enum class Outcome { completed, crashed, timedOut, cancelled, workerFailed };
    struct Result
    {
        juce::String format, file;
        Outcome outcome = Outcome::workerFailed;
        int numTypes = 0;
        juce::uint32 exitCode = 0, workerPid = 0;
        juce::int64 elapsedMs = 0;
        bool onMessageThread = false;
        std::optional<PluginRuntimeResult> runtime;
    };

    explicit PluginScanCoordinator (Options);
    ~PluginScanCoordinator() override;
    bool findPluginTypesFor (juce::AudioPluginFormat&, juce::OwnedArray<juce::PluginDescription>&,
                             const juce::String& file) override;
    void scanFinished() override;
    void cancel() noexcept { cancelRequested = true; }
    /** Before constructing the directory scanner: a stale crash marker can re-blacklist files. */
    void prepareForScan (juce::KnownPluginList&, const juce::File& crashMarker = {});
    /** Re-check a shared file even if removing a class left just one registered effect. */
    static void removeType (juce::KnownPluginList&, const juce::PluginDescription&);
   #if JUCE_MAC
    void removeOtherAppCopies (juce::KnownPluginList&) const;
   #endif
    /** Returns the non-instrument count for the selected files, including unchanged ones. */
    int scanFiles (juce::KnownPluginList&, juce::AudioPluginFormat&, const juce::StringArray& files,
                   const juce::File& crashMarker, std::function<void (double, const juce::String&)> progress);
    std::vector<Result> getResults() const;
    std::vector<PluginRuntimeResult> getRuntimeResults() const;
    /** Paths are kept separately from the blacklist, including completed scans with zero types. */
    juce::File getRuntimeMissingFile() const;
    juce::StringArray getRuntimeCheckFiles (const juce::StringArray& blacklistedFiles) const;
    void clearRuntimeMissingFiles (const juce::File& directory = {});
    juce::String getSkippedMessage() const;

private:
    class Connection;
    void record (const Result&);
    Options options;
    PluginRuntimeCheck runtimeCheck;
    std::unique_ptr<Connection> connection;
    mutable std::mutex resultsMutex;
    std::vector<Result> results;
    std::atomic<bool> cancelRequested { false };
};

/** No application services. Every format call runs in handleAsyncUpdate. */
class PluginScanWorker final :
   #if JUCE_WINDOWS
    private juce::ChildProcessWorker,
   #endif
    private juce::AsyncUpdater
{
public:
    static bool isWorkerCommandLine (const juce::String&);
    static void suppressCrashDialogs();
    bool start (const juce::String& commandLine);

private:
   #if JUCE_WINDOWS
    void handleMessageFromCoordinator (const juce::MemoryBlock&) override;
    void handleConnectionLost() override;
   #endif
    void handleAsyncUpdate() override;
    void send (const juce::XmlElement&);
    juce::AudioPluginFormatManager formats;
    std::mutex mutex;
    std::queue<juce::MemoryBlock> pending;
    bool readySent = false;
};
} // namespace gocue
