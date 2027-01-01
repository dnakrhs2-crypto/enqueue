#include "audio/PluginHost.h"
#include "audio/PluginScan.h"
#include "ui/PluginScanListComponent.h"
#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>

#if JUCE_MAC
 #include <CoreFoundation/CoreFoundation.h>
 #include <cerrno>
 #include <cstring>
 #include <libproc.h>
 #include <map>
 #include <set>
 #include <signal.h>
 #include <sys/stat.h>
 #include <thread>
 #include <unistd.h>
#else
 #include <windows.h>
 #include <tlhelp32.h>
#endif

namespace gocue::tests
{
namespace
{
    using Scanner = PluginScanCoordinator;
    using Outcome = Scanner::Outcome;

    struct ScanFixture
    {
        juce::File directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                   .getChildFile ("livemix-scan-" + juce::Uuid().toString());
        PluginHost host;
        Scanner* scanner = nullptr;
        explicit ScanFixture (int timeout = 15000)
        {
            directory.createDirectory();
            Scanner::Options options;
            options.executable = juce::File (LM_SCAN_WORKER_EXE);
            options.logFile = logFile();
            options.timeoutMs = timeout;
            auto owned = std::make_unique<Scanner> (options);
            scanner = owned.get();
            host.getKnownPlugins().setCustomScanner (std::move (owned));
        }
        ~ScanFixture()
        {
            host.getKnownPlugins().scanFinished();
            directory.deleteRecursively();
        }
        juce::File logFile() const { return directory.getChildFile ("logs/plugin-scan.log"); }
        bool scan (const juce::String& file, juce::OwnedArray<juce::PluginDescription>& types)
        { return host.getKnownPlugins().scanAndAddFile (file, false, types, *host.getVST3Format()); }
    };

   #if JUCE_MAC
    bool processRunning (juce::uint32 pid) { return pid != 0 && ::kill ((pid_t) pid, 0) == 0; }

    int workerCount()
    {
        pid_t children[128];
        const auto numChildren = proc_listchildpids (::getpid(), children, sizeof (children));
        if (numChildren < 0) return -1;
        int count = 0;
        for (int i = 0; i < numChildren; ++i)
        {
            char path[PROC_PIDPATHINFO_MAXSIZE];
            if (proc_pidpath (children[i], path, sizeof (path)) > 0 && juce::File (path) == juce::File (LM_SCAN_WORKER_EXE))
                ++count;
        }
        return count;
    }
   #else
    bool processRunning (DWORD pid)
    {
        if (pid == 0) return false;
        const auto process = OpenProcess (SYNCHRONIZE, FALSE, pid);
        if (process == nullptr) return false;
        const bool running = WaitForSingleObject (process, 0) == WAIT_TIMEOUT;
        CloseHandle (process);
        return running;
    }

    int workerCount()
    {
        int count = 0;
        const auto snapshot = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return -1;
        PROCESSENTRY32W entry {};
        entry.dwSize = sizeof (entry);
        if (Process32FirstW (snapshot, &entry))
            do
            {
                if (entry.th32ParentProcessID == GetCurrentProcessId()
                    && _wcsicmp (entry.szExeFile, L"LiveMix.exe") == 0 && processRunning (entry.th32ProcessID)) ++count;
            } while (Process32NextW (snapshot, &entry));
        CloseHandle (snapshot);
        return count;
    }
   #endif

    template <typename Predicate>
    bool pumpUntil (Predicate done, int timeoutMs = 4000)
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
            juce::Thread::sleep (2);
        } while (juce::Time::getMillisecondCounterHiRes() < deadline);
        return done();
    }

    juce::StringArray identities (const juce::OwnedArray<juce::PluginDescription>& descriptions)
    {
        juce::StringArray result;
        for (const auto* d : descriptions)
            result.add (d->name + "|" + juce::String (d->uniqueId) + "|" + d->pluginFormatName
                        + "|" + d->fileOrIdentifier + "|" + d->manufacturerName + "|" + d->version
                        + "|" + juce::String (d->numInputChannels) + "|" + juce::String (d->numOutputChannels));
        result.sort (false);
        return result;
    }

    class ScanJob final : public juce::ThreadPoolJob
    {
    public:
        ScanJob (ScanFixture& f, juce::String path) : ThreadPoolJob ("LiveMix scan test"), fixture (f), file (std::move (path)) {}
        JobStatus runJob() override
        {
            started.signal();
            succeeded = fixture.scan (file, types);
            finished.signal();
            return jobHasFinished;
        }
        ScanFixture& fixture;
        juce::String file;
        juce::OwnedArray<juce::PluginDescription> types;
        juce::WaitableEvent started, finished;
        bool succeeded = false;
    };
}

class LiveMixShellIdentityTests : public juce::UnitTest
{
public:
    LiveMixShellIdentityTests() : UnitTest ("LiveMix shell class identity", "LiveMix") {}
    void runTest() override
    {
        beginTest ("shell discovery lists the effects the factory lists before any host context");
        PluginHost host;
        juce::OwnedArray<juce::PluginDescription> descriptions;
        expect (host.getKnownPlugins().scanAndAddFile (LM_VST3_SHELL, false, descriptions, *host.getVST3Format()));
        expectEquals (descriptions.size(), 3, "Shell must enumerate Alpha, Beta and Gamma");
        juce::StringArray names;
        for (const auto* d : descriptions) names.add (d->name);
        logMessage ("Discovered shell classes: " + names.joinIntoString (", "));
        // Waves 17's WaveShell only repeats its classes once the host context is set (718 -> 1436, same names and ids,
        // measured 2026-09-30), so the scan keeps JUCE's context-free listing and a context-only class is not listed.
        expect (! names.contains ("Delta"), "the scan lists the classes without a host context");

        for (const auto* description : descriptions)
        {
           #if JUCE_MAC
            beginTest (description->name + " from a Windows session resolves to the installed class");
            auto moved = *description;
            moved.fileOrIdentifier = "C:\\Program Files\\Common Files\\VST3\\LiveMix Test Shell.vst3";
            moved.deprecatedUid = 0;
            PluginSlotState windows;
            windows.descriptionXml = moved.createXml()->toString();
            juce::String loadError;
            auto installed = host.createInstance (windows, 48000.0, 128, loadError);
            checkIdentity (installed.get(), *description, loadError);
            if (installed != nullptr)
            {
                expectEquals (installed->getPluginDescription().fileOrIdentifier, description->fileOrIdentifier);
                expectEquals (installed->getPluginDescription().uniqueId, description->uniqueId);
                logMessage (description->name + " uid=" + juce::String (description->uniqueId)
                            + " latency=" + juce::String (installed->getLatencySamples()));
            }
           #endif
            beginTest (description->name + " direct description instantiation");
            juce::String error;
            {
                auto instance = host.createInstance (*description, 48000.0, 128, error);
                checkIdentity (instance.get(), *description, error);
            }
            beginTest (description->name + " saved PluginSlotState descriptionXml instantiation");
            PluginSlotState state;
            state.descriptionXml = description->createXml()->toString();
            // Empty known list forces the saved XML path without any catalogue fallback.
            PluginHost restoredHost;
            auto restored = restoredHost.createInstance (state, 48000.0, 128, error);
            checkIdentity (restored.get(), *description, error);
        }
    }
private:
    void checkIdentity (juce::AudioPluginInstance* instance, const juce::PluginDescription& d, const juce::String& error)
    {
        expect (instance != nullptr, d.name + " createInstance returned null: " + error);
        if (instance == nullptr) return;
        const juce::StringArray names { "Alpha", "Beta", "Gamma", "Delta" };
        instance->prepareToPlay (48000.0, 128);
        expectEquals (instance->getName(), d.name, d.name + " instance name");
        expectEquals (instance->getLatencySamples(), 101 + names.indexOf (d.name), d.name + " latency identifies the actual component");
        expectEquals (instance->getParameters().size(), 1);
        if (! instance->getParameters().isEmpty())
        {
            auto* parameter = instance->getParameters()[0];
            expectEquals (parameter->getName (128), d.name, d.name + " parameter identifies the actual component");
            parameter->setValue (0.75f);
            juce::MemoryBlock state;
            instance->getStateInformation (state);
            parameter->setValue (0.25f);
            instance->setStateInformation (state.getData(), (int) state.getSize());
            expectWithinAbsoluteError (parameter->getValue(), 0.75f, 0.0001f);
        }
        juce::AudioBuffer<float> audio (2, 128);
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < 128; ++s) audio.setSample (c, s, (float) (c * 128 + s) / 512.0f);
        juce::MidiBuffer midi;
        instance->processBlock (audio, midi);
        logMessage (d.name + " L64=" + juce::String (audio.getSample (0, 64)) + " R64=" + juce::String (audio.getSample (1, 64)));
        expectWithinAbsoluteError (audio.getSample (0, 64), 0.125f, 0.0001f);
        expectWithinAbsoluteError (audio.getSample (1, 64), 0.375f, 0.0001f);
        instance->releaseResources();
    }
};

class LiveMixShellFixtureTests : public juce::UnitTest
{
public:
    LiveMixShellFixtureTests() : UnitTest ("LiveMix shell fixture contract", "LiveMix") {}
    void runTest() override
    {
        beginTest ("raw factory exports, changing class order, idempotent context and controller rejection");
        juce::DynamicLibrary library;
       #if JUCE_MAC
        const auto module = juce::File (LM_VST3_SHELL).getChildFile ("Contents/MacOS/LiveMix Test Shell");
       #else
        const auto module = juce::File (LM_VST3_SHELL).getChildFile ("Contents/x86_64-win/LiveMix Test Shell.vst3");
       #endif
        expect (library.open (module.getFullPathName()));
        using FactoryFn = Steinberg::IPluginFactory* (PLUGIN_API*)();
        using ModuleFn = bool (PLUGIN_API*)();
        const auto getFactory = (FactoryFn) library.getFunction ("GetPluginFactory");
       #if JUCE_MAC
        const auto init = (bool (*) (CFBundleRef)) library.getFunction ("bundleEntry");
        const auto exit = (ModuleFn) library.getFunction ("bundleExit");
       #else
        const auto init = (ModuleFn) library.getFunction ("InitDll");
        const auto exit = (ModuleFn) library.getFunction ("ExitDll");
       #endif
        expect (getFactory != nullptr && init != nullptr && exit != nullptr);
        if (getFactory == nullptr || init == nullptr || exit == nullptr) return;
       #if JUCE_MAC
        expect (init (nullptr));
       #else
        expect (init());
       #endif
        auto* base = getFactory();
        Steinberg::IPluginFactory3* factory = nullptr;
        expectEquals<Steinberg::tresult> (base->queryInterface (Steinberg::IPluginFactory3_iid, (void**) &factory), Steinberg::kResultOk);
        if (factory != nullptr)
        {
            expectEquals (factory->countClasses(), 3);
            factory->setHostContext (base);
            expectEquals (factory->countClasses(), 7);
            factory->setHostContext (base);
            expectEquals (factory->countClasses(), 7);
            const juce::StringArray expected { "Alpha", "AlphaCtrl", "Beta", "BetaCtrl", "Gamma", "GammaCtrl", "Delta" };
            for (int i = 0; i < 7; ++i)
            {
                Steinberg::PClassInfo info {};
                expectEquals<Steinberg::tresult> (factory->getClassInfo (i, &info), Steinberg::kResultOk);
                expectEquals (juce::String::fromUTF8 (info.name), expected[i]);
                Steinberg::Vst::IComponent* component = nullptr;
                const auto result = factory->createInstance (info.cid, Steinberg::Vst::IComponent_iid, (void**) &component);
                if (i % 2 != 0)
                {
                    expectEquals<Steinberg::tresult> (result, Steinberg::kNoInterface);
                    expect (component == nullptr);
                }
                else
                {
                    expectEquals<Steinberg::tresult> (result, Steinberg::kResultOk);
                    if (component != nullptr)
                    {
                        Steinberg::Vst::IAudioProcessor* processor = nullptr;
                        expectEquals<Steinberg::tresult> (component->queryInterface (Steinberg::Vst::IAudioProcessor_iid, (void**) &processor), Steinberg::kResultOk);
                        if (processor != nullptr)
                        {
                            expectEquals ((int) processor->getLatencySamples(), 101 + i / 2);
                            processor->release();
                        }
                        component->release();
                    }
                }
            }
            factory->setHostContext (nullptr);
            factory->setHostContext (nullptr);
            expectEquals (factory->countClasses(), 3);
            factory->setHostContext (base);
            expectEquals (factory->countClasses(), 7);
            factory->release();
        }
        base->release();
        expect (exit());
    }
};

class LiveMixPluginScanTests : public juce::UnitTest
{
public:
    LiveMixPluginScanTests() : UnitTest ("LiveMix plugin scan subprocess", "LiveMix") {}
    void runTest() override
    {
        beginTest ("worker command line does not enter the normal application");
        expect (PluginScanWorker::isWorkerCommandLine ("--plugin-scan-worker:p123"));
        expect (PluginScanWorker::isWorkerCommandLine ("--plugin-scan-worker"));
        expect (! PluginScanWorker::isWorkerCommandLine ("--safe-mode"));
        expect (juce::File (LM_SCAN_WORKER_EXE).existsAsFile());
        expectEquals (workerCount(), 0);

        beginTest ("background scan returns the same shell descriptions using the worker message thread");
        ScanFixture f;
        PluginHost local;
        juce::OwnedArray<juce::PluginDescription> inProcess;
        local.getVST3Format()->findAllTypesForFile (inProcess, LM_VST3_SHELL);
        juce::ThreadPool pool (1);
        ScanJob shell (f, LM_VST3_SHELL);
        pool.addJob (&shell, false);
        expect (shell.finished.wait (20000), "shell worker did not finish");
        pool.removeJob (&shell, true, 5000);
        expect (shell.succeeded);
        expect (identities (inProcess) == identities (shell.types));
        auto results = f.scanner->getResults();
        expectEquals ((int) results.size(), 1);
        if (results.empty()) return;
        expect (results.back().outcome == Outcome::completed);
        expect (results.back().onMessageThread);
       #if JUCE_MAC
        expect (results.back().workerPid != 0 && results.back().workerPid != (juce::uint32) ::getpid());
        expect (! processRunning (results.back().workerPid));
       #else
        expect (results.back().workerPid != GetCurrentProcessId());
        expect (processRunning (results.back().workerPid));
       #endif

        beginTest ("crasher is blacklisted, logged with the exit code, and the next file restarts the worker");
        juce::OwnedArray<juce::PluginDescription> crashed;
        expect (! f.scan (LM_VST3_CRASHER, crashed));
        results = f.scanner->getResults();
        const auto crash = results.back();
        expect (crash.outcome == Outcome::crashed);
       #if JUCE_MAC
        expectEquals ((int) crash.exitCode, 128 + SIGABRT);
        logMessage ("coordinator=" + juce::String (::getpid()) + " crashed worker=" + juce::String (crash.workerPid)
                    + " exit=" + juce::String (crash.exitCode));
       #else
        expect (crash.exitCode != 0 && crash.exitCode != STILL_ACTIVE);
       #endif
        expect (! processRunning (crash.workerPid));
        expect (f.host.getKnownPlugins().getBlacklistedFiles().contains (LM_VST3_CRASHER));
        expect (f.logFile().loadFileAsString().contains (juce::String::fromUTF8 ("튕김(종료 코드 0x")));
        expect (f.scanner->getSkippedMessage().contains (juce::String::fromUTF8 ("1개는 건너뛰었습니다")));
        expect (f.scanner->getSkippedMessage().contains ("LiveMix Test Crasher.vst3"));
        juce::OwnedArray<juce::PluginDescription> afterCrash;
        expect (f.scan (LM_VST3_SHELL, afterCrash));
        expect (identities (afterCrash) == identities (inProcess));
        expect (f.scanner->getResults().back().workerPid != crash.workerPid);
        f.host.getKnownPlugins().scanFinished();
        expectEquals (workerCount(), 0);

        beginTest ("a user rescan clears both blacklist and stale crash marker and retries the crasher");
        const auto marker = f.directory.getChildFile ("scan.crashed");
        expect (marker.replaceWithText (LM_VST3_CRASHER));
        const auto previousCount = f.scanner->getResults().size();
        juce::OwnedArray<juce::PluginDescription> skipped;
        expect (! f.scan (LM_VST3_CRASHER, skipped));
        expectEquals ((int) f.scanner->getResults().size(), (int) previousCount);
        f.scanner->prepareForScan (f.host.getKnownPlugins(), marker);
        expect (f.host.getKnownPlugins().getBlacklistedFiles().isEmpty());
        {
            juce::PluginDirectoryScanner directory (f.host.getKnownPlugins(), *f.host.getVST3Format(), {}, false, marker, true);
            directory.setFilesOrIdentifiersToScan ({ LM_VST3_CRASHER });
            juce::String scannedName;
            directory.scanNextFile (false, scannedName);
        }
        results = f.scanner->getResults();
        expectEquals ((int) results.size(), 1);
        expect (results.back().outcome == Outcome::crashed);
        expectEquals (workerCount(), 0);

        beginTest ("empty shell yields zero types and JUCE's failed-to-load list, without blacklisting");
        {
            juce::PluginDirectoryScanner directory (f.host.getKnownPlugins(), *f.host.getVST3Format(), {}, false, marker, true);
            directory.setFilesOrIdentifiersToScan ({ LM_VST3_EMPTY });
            juce::String scannedName;
            directory.scanNextFile (false, scannedName);
            expect (directory.getFailedFiles().contains (LM_VST3_EMPTY));
        }
        results = f.scanner->getResults();
        expect (results.back().outcome == Outcome::completed);
        expectEquals (results.back().numTypes, 0);
        expect (! f.host.getKnownPlugins().getBlacklistedFiles().contains (LM_VST3_EMPTY));
        expect (f.logFile().loadFileAsString().contains (juce::String::fromUTF8 ("0개")));
        expectEquals (workerCount(), 0);

       #if JUCE_PLUGINHOST_VST
        beginTest ("VST2 requests use the worker's VST2 format, independently of the main host switch");
        f.host.setVst2Enabled (true);
        juce::OwnedArray<juce::PluginDescription> vst2Types;
        f.host.getKnownPlugins().scanAndAddFile (LM_OBS_TEST_CURRENT_DLL, false, vst2Types, *f.host.getFormat ("VST"));
        expect (f.scanner->getResults().back().outcome == Outcome::completed);
        expectEquals (f.scanner->getResults().back().format, juce::String ("VST"));
        expect (f.scanner->getResults().back().onMessageThread);
        f.host.getKnownPlugins().scanFinished();
        expectEquals (workerCount(), 0);
       #endif

        beginTest ("hung initialize times out, is logged, and leaves no worker");
        {
            ScanFixture timeout (1800);
            juce::OwnedArray<juce::PluginDescription> types;
            expect (! timeout.scan (LM_VST3_HANG, types));
            const auto r = timeout.scanner->getResults().back();
            expect (r.outcome == Outcome::timedOut);
            expect (r.workerPid != 0, "timeout must reach the plugin, not worker startup");
            expect (r.elapsedMs >= 1800 && r.elapsedMs < 5000);
            expect (! processRunning (r.workerPid));
            expect (timeout.host.getKnownPlugins().getBlacklistedFiles().contains (LM_VST3_HANG));
            expect (timeout.logFile().loadFileAsString().contains (juce::String::fromUTF8 ("시간 초과")));
            juce::OwnedArray<juce::PluginDescription> next;
            expect (timeout.scan (LM_VST3_SHELL, next));
            timeout.host.getKnownPlugins().scanFinished();
            expectEquals (workerCount(), 0);
        }

        beginTest ("JUCE ThreadPoolJob cancellation kills the hung worker promptly without blacklisting");
        {
            ScanFixture cancel;
            juce::OwnedArray<juce::PluginDescription> warmup;
            expect (cancel.scan (LM_VST3_EMPTY, warmup) == false); // successful zero-type scan
            ScanJob hanging (cancel, LM_VST3_HANG);
            pool.addJob (&hanging, false);
            expect (hanging.started.wait (3000));
            juce::Thread::sleep (150);
            const auto started = juce::Time::getMillisecondCounterHiRes();
            expect (pool.removeJob (&hanging, true, 3000));
            expect (juce::Time::getMillisecondCounterHiRes() - started < 2000);
            const auto pid = cancel.scanner->getResults().back().workerPid;
            logMessage ("cancelled worker=" + juce::String (pid) + " cancel ms="
                        + juce::String (juce::Time::getMillisecondCounterHiRes() - started, 2));
            expect (cancel.scanner->getResults().back().outcome == Outcome::cancelled);
            expect (! cancel.host.getKnownPlugins().getBlacklistedFiles().contains (LM_VST3_HANG));
            expect (! processRunning (pid));
            expect (cancel.logFile().loadFileAsString().contains (juce::String::fromUTF8 ("취소")));
            expectEquals (workerCount(), 0);
        }

       #if ! defined (LM_SCAN_HEADLESS)
        beginTest ("dismissing the real JUCE scan dialog cancels a hanging file before its timeout");
        {
            ScanFixture cancel;
            juce::OwnedArray<juce::PluginDescription> warmup;
            cancel.scan (LM_VST3_EMPTY, warmup);
            cancel.scanner->prepareForScan (cancel.host.getKnownPlugins());
            PluginScanListComponent list (cancel.host.getFormatManager(), cancel.host.getKnownPlugins(),
                                          cancel.directory.getChildFile ("scan.crashed"), *cancel.scanner,
                                          juce::String::fromUTF8 ("LiveMix 플러그인 스캔"));
            list.scanFor (*cancel.host.getVST3Format(), { LM_VST3_HANG });
            auto* progress = juce::Component::getCurrentlyModalComponent();
            expect (progress != nullptr);
            juce::Thread::sleep (150);
            const auto started = juce::Time::getMillisecondCounterHiRes();
            if (progress != nullptr) progress->exitModalState (0); // same path as Cancel / Escape
            expect (pumpUntil ([&] { return ! list.isScanning(); }));
            expect (juce::Time::getMillisecondCounterHiRes() - started < 2000);
            const auto cancelled = cancel.scanner->getResults();
            expectEquals ((int) cancelled.size(), 1);
            if (! cancelled.empty())
            {
                expect (cancelled.back().outcome == Outcome::cancelled);
                expect (! processRunning (cancelled.back().workerPid));
            }
            expectEquals (workerCount(), 0);
            // JUCE may display its existing failed-file notice for the interrupted file.
            juce::ModalComponentManager::getInstance()->cancelAllModalComponents();
            pumpUntil ([] { return juce::Component::getCurrentlyModalComponent() == nullptr; });
        }

       #endif
        beginTest ("UTF-8 log rotates at one MiB and preserves one record per attempted file");
        logMessage ("Scan log before rotation:\n" + f.logFile().loadFileAsString());
        const auto oldLog = juce::String::repeatedString ("x", 1024 * 1024 + 1);
        expect (f.logFile().replaceWithText (oldLog));
        juce::OwnedArray<juce::PluginDescription> empty;
        f.scan (LM_VST3_EMPTY, empty);
        expectEquals (f.logFile().getSiblingFile ("plugin-scan.log.1").getSize(), (juce::int64) (1024 * 1024 + 1));
        auto lines = juce::StringArray::fromLines (f.logFile().loadFileAsString());
        lines.removeEmptyStrings();
        expectEquals (lines.size(), 1);
        expect (lines[0].contains ("\tVST3\t"));
        expect (lines[0].contains ("LiveMix Test Empty.vst3"));
        expect (lines[0].contains (juce::String::fromUTF8 ("\t0개\t")));
        expect (lines[0].endsWith (" ms"));
        f.host.getKnownPlugins().scanFinished();
        expectEquals (workerCount(), 0);
    }
};

#if JUCE_MAC
class MacVst3ScanTests final : public juce::UnitTest
{
public:
    MacVst3ScanTests() : UnitTest ("LiveMix macOS VST3 scan", "LiveMix") {}
    void runTest() override
    {
        testExternalProducts();
        testMovedPlugin();
        beginTest ("default and selected folders, unchanged shell, retry and replacement inside Contents/MacOS");
        expectEquals (Scanner::Options().timeoutMs, 60 * 60 * 1000);
        ScanFixture f;
        auto& list = f.host.getKnownPlugins();
        auto& format = *f.host.getVST3Format();
        const auto defaults = format.getDefaultLocationsToSearch();
        logMessage ("default paths: " + defaults.toString());
        juce::Array<juce::File> paths;
        for (int i = 0; i < defaults.getNumPaths(); ++i) paths.add (defaults[i]);
        expect (paths.contains (juce::File ("/Library/Audio/Plug-Ins/VST3")));
        expect (paths.contains (juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                                .getChildFile ("Library/Audio/Plug-Ins/VST3")));
        const auto folder = f.directory.getChildFile (juce::String::fromUTF8 ("사용자 폴더"));
        const auto bundle = folder.getChildFile (juce::String::fromUTF8 ("한글 셸 1.vst3"));
        expect (juce::File (LM_VST3_SHELL).copyDirectoryTo (bundle));
        const auto files = format.searchPathsForPlugins (juce::FileSearchPath (folder.getFullPathName()), true, false);
        expectEquals (files.size(), 1);
        if (files.size() != 1) return;
        const auto marker = f.directory.getChildFile ("scan.crashed");
        const auto scan = [&]
        {
            f.scanner->prepareForScan (list, marker);
            return f.scanner->scanFiles (list, format, files, marker, [] (double, const juce::String&) {});
        };
        expectEquals (scan(), 3);
        expectEquals (list.getNumTypes(), 3);
        expect (f.scanner->getResults().size() == 1);
        expectEquals (scan(), 3);
        expect (f.scanner->getResults().size() == 1, "unchanged multi-class shell must be queried");
        if (list.getNumTypes() != 3) return;
        Scanner::removeType (list, list.getTypes()[1]);
        expectEquals (list.getNumTypes(), 2);
        expectEquals (scan(), 3);
        expectEquals (list.getNumTypes(), 3);
        const auto module = bundle.getChildFile ("Contents/MacOS/LiveMix Test Shell");
        const auto originalTime = bundle.getLastModificationTime();
        const auto replace = [&] (const juce::String& fixture)
        {
            const juce::File source (fixture);
            return source.getChildFile ("Contents/MacOS").getChildFile (source.getFileNameWithoutExtension()).copyFileTo (module);
        };
        for (const auto& path : { LM_VST3_EMPTY, LM_VST3_CRASHER })
        {
            expect (replace (path));
            expectEquals (scan(), 0);
            expectEquals (list.getNumTypes(), 3);
            expectEquals (scan(), 0);
            expect (f.scanner->getResults().size() == 1);
            expectEquals (list.getNumTypes(), 3);
        }
        beginTest ("an active effect keeps processing while a second file hangs and is cancelled");
        auto playing = list.getTypes()[0];
        playing.fileOrIdentifier = LM_VST3_SHELL;
        juce::String error;
        auto effect = f.host.createInstance (playing, 48000.0, 128, error);
        expect (effect != nullptr, error);
        if (effect == nullptr) return;
        effect->prepareToPlay (48000.0, 128);
        expect (replace (LM_VST3_HANG));
        juce::WaitableEvent started;
        f.scanner->prepareForScan (list, marker);
        std::thread background ([&]
        {
            f.scanner->scanFiles (list, format, files, marker, [&] (double, const juce::String&) { started.signal(); });
        });
        expect (started.wait (5000));
        juce::Thread::sleep (1000);
        expectEquals (workerCount(), 1);
        juce::AudioBuffer<float> audio (2, 128);
        juce::MidiBuffer events;
        int passed = 0;
        for (int i = 0; i < 375; ++i)
        {
            audio.clear();
            audio.setSample (0, i % 128, 0.125f);
            effect->processBlock (audio, events);
            if (audio.getSample (0, i % 128) == 0.125f) ++passed;
        }
        logMessage ("audio during scan: " + juce::String (passed) + "/375 offline blocks of 128 at 48000 Hz");
        expectEquals (passed, 375);
        f.scanner->cancel();
        background.join();
        effect->releaseResources();
        effect.reset();
        expectEquals (list.getNumTypes(), 3);
        expect (list.getBlacklistedFiles().isEmpty() && ! marker.exists());
        const auto cancelled = f.scanner->getResults();
        expect (cancelled.size() == 1 && cancelled[0].outcome == Outcome::cancelled && ! processRunning (cancelled[0].workerPid));
        const auto single = juce::File (LM_VST3_SHELL).getSiblingFile ("LiveMix Test Params.vst3");
        expect (replace (single.getFullPathName()));
        expect (bundle.getLastModificationTime() == originalTime);
        expectEquals (scan(), 1);
        expectEquals (list.getNumTypes(), 1);
        expectEquals (scan(), 1);
        expect (f.scanner->getResults().empty());
        beginTest ("the same id after an update is saved and skipped on the next launch");
        list.dispatchPendingMessages();
        std::unique_ptr<juce::XmlElement> savedList;
        f.host.onKnownPluginsChanged = [&] { savedList = f.host.createKnownPluginsXml(); };
        const auto binaryTime = module.getLastModificationTime();
        expect (replace (single.getFullPathName()));
        expect (module.setLastModificationTime (binaryTime));
        f.scanner->prepareForScan (list);
        expectEquals (f.scanner->scanFiles (list, format, { files[0], files[0] }, {}, [] (double, const juce::String&) {}), 1);
        expect (f.scanner->getResults().size() == 1);
        list.dispatchPendingMessages();
        f.host.onKnownPluginsChanged = nullptr;
        expect (savedList != nullptr);
        if (savedList != nullptr)
        {
            ScanFixture reopened;
            reopened.host.loadKnownPluginsFromXml (savedList.get());
            expectEquals (reopened.scanner->scanFiles (reopened.host.getKnownPlugins(), *reopened.host.getVST3Format(), files,
                                                       {}, [] (double, const juce::String&) {}), 1);
            expect (reopened.scanner->getResults().empty());

            // A catalogue saved before the host recorded its CPU needs one fresh scan.
            ScanFixture legacy;
            legacy.host.loadKnownPluginsFromXml (list.createXml().get());
            expectEquals (legacy.scanner->scanFiles (legacy.host.getKnownPlugins(), *legacy.host.getVST3Format(), files,
                                                     {}, [] (double, const juce::String&) {}), 1);
            expect (legacy.scanner->getResults().size() == 1);
        }
        logMessage (f.logFile().loadFileAsString());

        beginTest ("distinguish missing or unreadable files, incompatible slices and zero classes");
        using Problem = PluginRuntimeResult::Problem;
        const auto problem = [&] (const juce::String& file, Problem expected)
        {
            f.scanner->prepareForScan (list, marker);
            juce::OwnedArray<juce::PluginDescription> types;
            expect (! f.scan (file, types));
            const auto results = f.scanner->getRuntimeResults();
            expect (results.size() == 1 && results.front().problem == expected, file);
            expect (f.scanner->getRuntimeCheckFiles ({}).contains (file));
            if (! results.empty()) logMessage (file + " problem=" + juce::String ((int) results.front().problem));
        };
        problem (LM_VST3_EMPTY, Problem::loadFailed);
        expect (::chmod (module.getFullPathName().toRawUTF8(), 0000) == 0);
        problem (files[0], Problem::unreadable);
        expect (::chmod (module.getFullPathName().toRawUTF8(), 0755) == 0);
        expect (module.deleteFile());
        problem (files[0], Problem::damaged);
        expect (module.replaceWithText ("not a Mach-O file"));
        problem (files[0], Problem::damaged);
       #if defined (LM_VST3_INTEL) && JUCE_ARM
        problem (LM_VST3_INTEL, Problem::intelOnly);
       #elif defined (LM_VST3_ARM) && defined (LM_VST3_INTEL)
        problem (LM_VST3_ARM, Problem::incompatible);
        juce::OwnedArray<juce::PluginDescription> nativeTypes;
        expect (f.scan (LM_VST3_INTEL, nativeTypes), "an x86_64 coordinator must launch an x86_64 worker");
        expectEquals (nativeTypes.size(), 1);
       #endif
       #if defined (LM_VST3_LARGE)
        beginTest ("718 classes in one worker result, unchanged rescan and exact last class");
        ScanFixture large;
        juce::OwnedArray<juce::PluginDescription> types;
        expect (large.scan (LM_VST3_LARGE, types));
        expectEquals (types.size(), 718);
        std::set<int> ids;
        for (const auto* type : types) ids.insert (type->uniqueId);
        expectEquals ((int) ids.size(), 718);
        const auto results = large.scanner->getResults();
        expect (results.size() == 1 && results[0].onMessageThread && ! processRunning (results[0].workerPid));
        if (types.size() != 718) return;
        for (int i : { 1, 359, 717 })
        {
            const auto& type = *types[i];
            PluginSlotState saved;
            saved.descriptionXml = type.createXml()->toString();
            juce::String error;
            auto instance = large.host.createInstance (saved, 48000.0, 128, error);
            expect (instance != nullptr, error);
            if (! instance) continue;
            instance->prepareToPlay (48000.0, 128);
            expectEquals (instance->getName(), "Large " + juce::String (i));
            expectEquals (instance->getLatencySamples(), 101 + i);
            expectEquals (instance->getPluginDescription().uniqueId, type.uniqueId);
            juce::AudioBuffer<float> buffer (2, 128);
            juce::MidiBuffer midi;
            buffer.clear();
            buffer.setSample (1, 42, 0.25f);
            instance->processBlock (buffer, midi);
            expectEquals (buffer.getSample (1, 42), 0.25f);
            logMessage (type.name + " uid=" + juce::String (type.uniqueId) + " latency=" + juce::String (instance->getLatencySamples())
                        + " R42=" + juce::String (buffer.getSample (1, 42)));
            instance->releaseResources();
        }
        auto& known = large.host.getKnownPlugins();
        large.scanner->prepareForScan (known);
        expectEquals (large.scanner->scanFiles (known, *large.host.getVST3Format(), { LM_VST3_LARGE }, {},
                                                [] (double, const juce::String&) {}), 718);
        const auto rescan = large.scanner->getResults();
        expect (rescan.size() == 1 && rescan[0].numTypes == 718 && rescan[0].onMessageThread
                && ! processRunning (rescan[0].workerPid), "718 classes must be enumerated again");
        expectEquals (known.getNumTypes(), 718);
        for (const auto& type : known.getTypes()) ids.erase (type.uniqueId);
        expect (ids.empty());
        logMessage (large.logFile().loadFileAsString());
       #endif
    }

private:
    void testExternalProducts()
    {
        beginTest ("one installed product, additions, reordering and removal without touching the shell");
        ScanFixture f;
        auto& list = f.host.getKnownPlugins();
        auto shell = f.directory.getChildFile ("WaveShell1-VST3 Test.vst3");
        expect (juce::File (LM_VST3_SHELL).copyDirectoryTo (shell));
        auto time = vst3BundleChangeTime (shell);
        const auto scan = [&] (const char* products)
        {
            ::setenv ("LM_TEST_SHELL_PRODUCTS", products, 1);
            f.scanner->prepareForScan (list);
            const auto n = f.scanner->scanFiles (list, *f.host.getVST3Format(), { shell.getFullPathName() }, {},
                                                 [] (double, const juce::String&) {});
            ::unsetenv ("LM_TEST_SHELL_PRODUCTS");
            const auto results = f.scanner->getResults();
            logMessage ("installed=" + juce::String (products) + " effects=" + juce::String (n)
                        + " workers=" + juce::String ((int) results.size()));
            expectEquals (n, (int) std::strlen (products));
            expectEquals (list.getNumTypes(), n);
            expect (results.size() == 1 && results.front().onMessageThread);
            expect (time == vst3BundleChangeTime (shell));
        };
        scan ("1");
        if (list.getNumTypes() != 1) return;
        auto beta = list.getTypes()[0];
        expectEquals (beta.name, juce::String ("Beta"));
        expect (! beta.hasSharedContainer);
        scan ("120");
        std::map<juce::String, int> ids;
        for (const auto& type : list.getTypes()) ids.emplace (type.name, type.uniqueId);
        scan ("201");
        for (const auto& type : list.getTypes()) expectEquals (type.uniqueId, ids[type.name]);
        scan ("01");
        for (const auto& type : list.getTypes())
        {
            expect (type.name != "Gamma");
            if (type.name == "Beta") expectEquals (type.uniqueId, beta.uniqueId);
        }
        beta.fileOrIdentifier = R"(C:\Plugins\WaveShell1-VST3 Test.vst3)";
        PluginSlotState saved;
        saved.descriptionXml = beta.createXml()->toString();
        ::setenv ("LM_TEST_SHELL_PRODUCTS", "01", 1);
        juce::String error;
        auto instance = f.host.createInstance (saved, 48000, 128, error);
        PluginSlotState legacy;
        legacy.name = beta.name;
        legacy.fileOrIdentifier = beta.fileOrIdentifier;
        legacy.uniqueId = beta.uniqueId;
        auto restored = f.host.createInstance (legacy, 48000, 128, error);
        ::unsetenv ("LM_TEST_SHELL_PRODUCTS");
        expect (restored && restored->getPluginDescription().uniqueId == beta.uniqueId && restored->getName() == beta.name, error);
        expect (instance != nullptr, error);
        if (instance)
        {
            instance->prepareToPlay (48000, 128);
            expectEquals (instance->getPluginDescription().uniqueId, beta.uniqueId);
            expectEquals (instance->getName(), beta.name);
            expectEquals (instance->getLatencySamples(), 102);
            logMessage ("restored Beta uid=" + juce::String (beta.uniqueId));
            instance->releaseResources();
        }

        beginTest ("a single shared container is queried even without a shell filename");
        list.clear();
        shell = shell.getSiblingFile ("Other.vst3");
        expect (juce::File (LM_VST3_SHELL).copyDirectoryTo (shell));
        time = vst3BundleChangeTime (shell);
        scan ("012");
        scan ("1");
        expect (list.getNumTypes() == 1 && list.getTypes()[0].hasSharedContainer);
        scan ("210");
    }

    void testMovedPlugin()
    {
        const auto single = juce::File (LM_VST3_SHELL).getSiblingFile ("LiveMix Test Params.vst3");
        ScanFixture f;
        auto& list = f.host.getKnownPlugins();
        auto& format = *f.host.getVST3Format();
        const auto scan = [&] (const juce::StringArray& files, bool cancelSecond = false)
        {
            f.scanner->prepareForScan (list);
            return f.scanner->scanFiles (list, format, files, {}, [&] (double progress, const juce::String&)
            {
                if (cancelSecond && progress > 0) f.scanner->cancel();
            });
        };
        const auto paths = [&]
        {
            juce::StringArray result;
            for (const auto& type : list.getTypes()) result.add (type.fileOrIdentifier);
            return result;
        };
        beginTest ("move and remove the last effect under a connected VST3 folder link");
        const auto external = f.directory.getChildFile ("External");
        const auto link = f.directory.getChildFile ("VST3");
        const auto comp = link.getChildFile ("Comp.vst3");
        const auto nested = link.getChildFile ("EQ/Comp.vst3");
        const auto rescan = [&] { return scan (format.searchPathsForPlugins (juce::FileSearchPath (link.getFullPathName()), true, false)); };
        expect (external.createDirectory().wasOk() && external.createSymbolicLink (link, false));
        expect (single.copyDirectoryTo (comp));
        expectEquals (rescan(), 1);
        expect (paths().contains (comp.getFullPathName()));
        expect (nested.getParentDirectory().createDirectory().wasOk() && comp.moveFileTo (nested));
        expectEquals (rescan(), 1);
        const auto effects = f.host.getEffectTypes();
        expectEquals (f.host.getAllEffectTypes().size(), 1);
        expect (effects.size() == 1 && effects[0].fileOrIdentifier == nested.getFullPathName());
        if (effects.size() == 1)
        {
            juce::String error;
            expect (f.host.createInstance (effects[0], 48000, 128, error) != nullptr, error);
        }
        expect (nested.getParentDirectory().deleteRecursively());
        expectEquals (rescan(), 0);
        logMessage ("LINK after move=" + juce::String (effects.size()) + " after deletion=" + juce::String (list.getNumTypes()));
        expectEquals (list.getNumTypes(), 0);
        list.clear();

        beginTest ("reopen a catalogue with two installations, remove one, skip or rescan the other");
        const auto personal = f.directory.getChildFile ("User/Params.vst3");
        const auto common = f.directory.getChildFile ("Shared/Params.vst3");
        expect (single.copyDirectoryTo (personal) && single.copyDirectoryTo (common));
        expectEquals (scan ({ personal.getFullPathName(), common.getFullPathName() }), 2);
        expectEquals (f.host.getEffectTypes().size(), 2);
        if (list.getNumTypes() != 2) return;
        const auto catalogue = f.directory.getChildFile ("plugins.xml");
        expect (f.host.createKnownPluginsXml()->writeTo (catalogue));
        auto saved = list.getTypes()[0];
        saved.fileOrIdentifier = personal.getFullPathName();
        PluginSlotState slot;
        slot.descriptionXml = saved.createXml()->toString();
        expect (personal.deleteRecursively());
        for (bool updated : { false, true })
        {
            f.host.loadKnownPluginsFromXml (juce::parseXML (catalogue).get());
            expectEquals (list.getNumTypes(), 2);
            if (updated)
            {
                const auto module = common.getChildFile ("Contents/MacOS/LiveMix Test Params");
                expect (module.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::minutes (1)));
            }
            expectEquals (scan ({ common.getFullPathName() }), 1);
            const auto workers = (int) f.scanner->getResults().size();
            const auto menu = f.host.getEffectTypes();
            logMessage ("MOVE copies updated=" + juce::String ((int) updated) + " workers=" + juce::String (workers)
                        + " manager=" + juce::String (f.host.getAllEffectTypes().size()) + " add=" + juce::String (menu.size()));
            expectEquals (workers, updated ? 1 : 0);
            expectEquals (list.getNumTypes(), 1);
            expectEquals (f.host.getAllEffectTypes().size(), 1);
            expectEquals (menu.size(), 1);
            for (const auto& type : menu)
            {
                expectEquals (type.fileOrIdentifier, common.getFullPathName());
                juce::String error;
                auto instance = f.host.createInstance (type, 48000, 128, error);
                expect (instance != nullptr, error);
                if (instance) expectEquals (instance->getPluginDescription().uniqueId, saved.uniqueId);
            }
            juce::String error;
            auto restored = f.host.createInstance (slot, 48000, 128, error);
            expect (restored != nullptr, error);
            if (restored) expectEquals (restored->getPluginDescription().fileOrIdentifier, common.getFullPathName());
        }

        beginTest ("cancel after discovering a new path, then finish scanning a renamed folder");
        list.clear();
        expectEquals (scan ({ common.getFullPathName() }), 1);
        f.host.setPluginEnabled (saved, false);
        const auto moved = f.directory.getChildFile ("Renamed/Params.vst3");
        expect (common.getParentDirectory().moveFileTo (moved.getParentDirectory()));
        expectEquals (scan ({ LM_VST3_HANG, moved.getFullPathName() }, true), 1);
        const auto results = f.scanner->getResults();
        expect (results.size() == 2 && results.back().outcome == Outcome::cancelled);
        logMessage ("MOVE cancelled old=" + juce::String ((int) paths().contains (common.getFullPathName())));
        expect (paths().contains (common.getFullPathName()));
        expectEquals (scan ({ moved.getFullPathName(), LM_VST3_SHELL }), 4);
        logMessage ("MOVE renamed manager=" + juce::String (f.host.getAllEffectTypes().size())
                    + " add=" + juce::String (f.host.getEffectTypes().size()));
        expect (! paths().contains (common.getFullPathName()));
        expectEquals (list.getNumTypes(), 4);
        expectEquals (f.host.getEffectTypes().size(), 3);
        for (const auto& type : list.getTypes())
            if (type.fileOrIdentifier == moved.getFullPathName())
                expect (type.uniqueId == saved.uniqueId && f.host.isPluginSwitchedOff (type));
            else if (type.name == saved.name)
                expect (type.uniqueId != saved.uniqueId && ! f.host.isPluginSwitchedOff (type));

        beginTest ("an empty search clears a deleted last copy but preserves unknown locations");
        const auto alias = f.directory.getChildFile ("Linked");
        expect (::symlink (f.directory.getChildFile ("Disconnected").getFullPathName().toRawUTF8(),
                           alias.getFullPathName().toRawUTF8()) == 0);
        // Create an empty, unsearchable test directory without changing any existing permissions.
        const auto restricted = f.directory.getChildFile ("Restricted");
        expect (::mkdir (restricted.getFullPathName().toRawUTF8(), 0000) == 0);
        const auto denied = restricted.getChildFile ("Params.vst3").getFullPathName();
        struct stat info {};
        expect (::lstat (denied.toRawUTF8(), &info) != 0 && errno == EACCES);
        const juce::StringArray keep {
            "/Volumes/LiveMixTestOffline/Plugins/Params.vst3",
            alias.getChildFile ("Plugins/Params.vst3").getFullPathName(),
            denied,
            f.directory.getChildFile ("Other.app/Contents/PlugIns/VST3/Params.vst3").getFullPathName()
        };
        for (const auto& path : keep)
        {
            auto stored = saved;
            stored.fileOrIdentifier = path;
            list.addType (stored);
        }
        expect (moved.deleteRecursively());
        expectEquals (scan ({}), 0);
        const auto remaining = paths();
        logMessage ("MOVE empty deletedPath=" + juce::String ((int) remaining.contains (moved.getFullPathName()))
                    + " offline=" + juce::String ((int) remaining.contains (keep[0]))
                    + " brokenLink=" + juce::String ((int) remaining.contains (keep[1]))
                    + " EACCES=" + juce::String ((int) remaining.contains (denied))
                    + " otherApp=" + juce::String ((int) remaining.contains (keep[3])));
        expect (! remaining.contains (moved.getFullPathName()));
        for (const auto& path : keep) expect (remaining.contains (path), path);
        expectEquals (list.getNumTypes(), keep.size() + 3);
        expect (::rmdir (restricted.getFullPathName().toRawUTF8()) == 0);
    }
};
static MacVst3ScanTests macVst3ScanTests;
#endif

static LiveMixShellIdentityTests liveMixShellIdentityTests;
static LiveMixShellFixtureTests liveMixShellFixtureTests;
static LiveMixPluginScanTests liveMixPluginScanTests;
} // namespace gocue::tests
