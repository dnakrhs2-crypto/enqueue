// Opt-in: a real installed plugin module (Waves' WaveShell, say) through LiveMix's own scan worker and PluginHost:
// the scan as the plugin manager runs it (a pool thread asking the worker process, which scans on its message thread),
// then instances made on the message thread, 20 blocks through each, and each editor shown in a window.
// Runs only when LIVEMIX_REAL_VST3 names a module; LIVEMIX_REAL_LOAD picks the instances ("name:Rhapsody|first:2",
// default "first:2"). 2026-09-30: Waves 17 crashed LiveMix when its WaveShell was scanned on a background thread.
#include "audio/PluginHost.h"
#include "audio/PluginScan.h"

#if JUCE_MAC
 #include <CoreFoundation/CoreFoundation.h>
 #include <mach-o/dyld.h>
 #include <unistd.h>
#else
 #include <windows.h>
#endif

namespace gocue::tests
{
namespace
{
    template <typename Predicate>
    bool pumpMessagesUntil (Predicate done, double timeoutMs)
    {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
        do
        {
           #if JUCE_MAC
            CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.005, false);
           #else
            MSG message;
            for (int n = 0; n < 64 && PeekMessageW (&message, nullptr, 0, 0, PM_REMOVE); ++n)
            {
                TranslateMessage (&message);
                DispatchMessageW (&message);
            }
           #endif
            if (done()) return true;
            juce::Thread::sleep (5);
        } while (juce::Time::getMillisecondCounterHiRes() < deadline);
        return done();
    }

    struct RealScanJob final : public juce::ThreadPoolJob
    {
        RealScanJob (PluginHost& h, juce::String path) : ThreadPoolJob ("LiveMix real plugin scan"), host (h), file (std::move (path)) {}
        JobStatus runJob() override
        {
            found = host.getKnownPlugins().scanAndAddFile (file, false, types, *host.getVST3Format());
            done = true;
            return jobHasFinished;
        }
        PluginHost& host;
        juce::String file;
        juce::OwnedArray<juce::PluginDescription> types;
        std::atomic<bool> done { false };
        bool found = false;
    };
}

class LiveMixRealPluginScanTests : public juce::UnitTest
{
public:
    LiveMixRealPluginScanTests() : juce::UnitTest ("LiveMix real plugin scan", "LiveMix") {}

    void runTest() override
    {
        const auto module = juce::SystemStats::getEnvironmentVariable ("LIVEMIX_REAL_VST3", {});
        if (module.isEmpty())
            return;

        beginTest ("real module scans through the worker and every picked instance loads, plays and shows its editor");
        const auto workDir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("livemix-real-" + juce::Uuid().toString());
        workDir.createDirectory();

        PluginHost host;
        PluginScanCoordinator::Options options;
       #if JUCE_MAC
        options.executable = juce::File (LM_SCAN_WORKER_EXE);
       #else
        // LIVEMIX_REAL_WORKER=enqueue runs the same check through Enqueue.exe's worker
        const bool enqueueWorker = juce::SystemStats::getEnvironmentVariable ("LIVEMIX_REAL_WORKER", {}) == "enqueue";
        options.executable = juce::File (enqueueWorker ? ENQUEUE_SCAN_WORKER_EXE : LM_SCAN_WORKER_EXE);
       #endif
        logMessage ("worker: " + options.executable.getFullPathName());
        options.logFile = workDir.getChildFile ("plugin-scan.log");
        options.timeoutMs = 60 * 60 * 1000;
        auto owned = std::make_unique<PluginScanCoordinator> (options);
        auto* coordinator = owned.get();
        host.getKnownPlugins().setCustomScanner (std::move (owned));

        juce::ThreadPool pool (juce::ThreadPoolOptions{}.withNumberOfThreads (1));
        auto job = std::make_unique<RealScanJob> (host, module);
        const auto start = juce::Time::getMillisecondCounterHiRes();
        pool.addJob (job.get(), false);
        expect (pumpMessagesUntil ([&job] { return job->done.load(); }, 70.0 * 60.0 * 1000.0), "scan did not finish");
        pool.removeAllJobs (true, -1);
        const auto seconds = (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
        logMessage ("scan: " + juce::String (job->types.size()) + " types in " + juce::String (seconds, 1) + " s, found=" + juce::String ((int) job->found)
                    + ", log: " + options.logFile.loadFileAsString().trim());
        for (const auto& r : coordinator->getResults())
        {
            expect (r.onMessageThread);
           #if JUCE_MAC
            expect (r.workerPid != 0 && r.workerPid != (juce::uint32) ::getpid());
           #endif
            logMessage ("scan result: outcome " + juce::String ((int) r.outcome) + " exit 0x" + juce::String::toHexString ((int) r.exitCode)
                        + " worker " + juce::String (r.workerPid) + " messageThread " + juce::String ((int) r.onMessageThread) + " types " + juce::String (r.numTypes));
        }
       #if JUCE_MAC
        bool loadedDuringScan = false;
        for (uint32_t i = 0; i < _dyld_image_count(); ++i)
            if (juce::String::fromUTF8 (_dyld_get_image_name (i)).startsWith (module + "/")) loadedDuringScan = true;
        expect (! loadedDuringScan, "the coordinator must not load the scanned plugin");
       #endif
        expect (job->found && job->types.size() > 0, "the worker found no types");

        juce::OwnedArray<juce::PluginDescription> types;
        types.swapWith (job->types);
        host.getKnownPlugins().scanFinished();

        juce::Array<int> picks;
        const auto spec = juce::SystemStats::getEnvironmentVariable ("LIVEMIX_REAL_LOAD", "first:2");
        for (const auto& s : juce::StringArray::fromTokens (spec, "|", ""))
        {
            if (s.startsWith ("first:"))
                for (int i = 0; i < juce::jmin (s.fromFirstOccurrenceOf (":", false, false).getIntValue(), types.size()); ++i) picks.addIfNotAlreadyThere (i);
            else if (s.startsWith ("name:"))
                for (int i = 0; i < types.size(); ++i)
                    if (types[i]->name.containsIgnoreCase (s.fromFirstOccurrenceOf (":", false, false))) picks.addIfNotAlreadyThere (i);
        }

        for (const int i : picks)
        {
            const auto& d = *types[i];
            juce::String error;
            auto instance = host.createInstance (d, 48000.0, 512, error);
            expect (instance != nullptr, "could not create " + d.name + ": " + error);
            if (instance == nullptr)
                continue;

            const auto got = instance->getPluginDescription();
            expectEquals (got.name, d.name, "wrong plugin for " + d.name);
            expectEquals (got.uniqueId, d.uniqueId, "wrong plugin id for " + d.name);

            instance->prepareToPlay (48000.0, 512);
            juce::AudioBuffer<float> buffer (juce::jmax (2, instance->getTotalNumInputChannels(), instance->getTotalNumOutputChannels()), 512);
            juce::MidiBuffer midi;
            float peak = 0.0f;
            for (int block = 0; block < 20; ++block)
            {
                buffer.clear();
                midi.clear();
                if (d.isInstrument)
                {
                    if (block == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.75f), 0);
                    if (block == 16) midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
                }
                else
                    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                        buffer.setSample (ch, 0, 0.25f);
                instance->processBlock (buffer, midi);
                peak = juce::jmax (peak, buffer.getMagnitude (0, buffer.getNumSamples()));
            }
            instance->releaseResources();

            const bool showEditor = juce::SystemStats::getEnvironmentVariable ("LIVEMIX_REAL_NO_EDITOR", {}) != "1";
            if (showEditor && instance->hasEditor())
            {
                auto* editor = instance->createEditorAndMakeActive();
                expect (editor != nullptr, "no editor for " + d.name);
                if (editor != nullptr)
                {
                    juce::DocumentWindow window (d.name, juce::Colours::black, juce::DocumentWindow::closeButton);
                    window.setUsingNativeTitleBar (true);
                    window.setContentOwned (editor, true);
                    window.setVisible (true);
                    pumpMessagesUntil ([] { return false; }, 2000.0);
                    window.clearContentComponent();
                }
            }

            logMessage ("loaded: " + d.name + " uid=" + juce::String (d.uniqueId) + " instrument="
                        + juce::String ((int) d.isInstrument) + " 20x512 peak=" + juce::String (peak, 7));
            instance.reset();
            pumpMessagesUntil ([] { return false; }, 300.0);
        }

        workDir.deleteRecursively();
    }
};

static LiveMixRealPluginScanTests liveMixRealPluginScanTests;

} // namespace gocue::tests
