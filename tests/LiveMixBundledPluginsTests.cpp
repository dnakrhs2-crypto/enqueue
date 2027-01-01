#include "BundledPlugins.h"

#if JUCE_WINDOWS
 #include <windows.h>
#elif JUCE_MAC
 #include "model/ProjectSerializer.h"
#endif

namespace gocue::tests
{
namespace
{
    using namespace livemix;

    struct Scratch
    {
        juce::File directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                   .getChildFile ("livemix-bundled-" + juce::Uuid().toString());
        Scratch() { directory.createDirectory(); }
        ~Scratch() { directory.deleteRecursively(); }
    };

    bool copyBundle (const juce::File& source, const juce::File& target)
    {
        if (! source.copyDirectoryTo (target)) return false;
       #if JUCE_MAC
        return true;  // Info.plist references the original binary even after a bundle rename
       #else
        if (source.getFileName() == target.getFileName()) return true;
        const auto binaries = target.getChildFile ("Contents/x86_64-win");
        return binaries.getChildFile (source.getFileName()).moveFileTo (binaries.getChildFile (target.getFileName()));
       #endif
    }

   #if JUCE_MAC
    bool writeManifest (const juce::File& app, const juce::String& id)
    {
        const auto resources = app.getChildFile ("Contents/Resources");
        return resources.createDirectory().wasOk()
            && resources.getChildFile ("bundled_plugins.json").replaceWithText ("{\"schema\":1,\"id\":\"" + id + "\"}");
    }
   #endif

    struct Fixture
    {
        Scratch scratch;
       #if JUCE_MAC
        juce::File app = scratch.directory.getChildFile ("LiveMix.app");
        juce::File directory = app.getChildFile ("Contents/PlugIns/VST3");
       #else
        juce::File directory = scratch.directory.getChildFile ("VST3");
       #endif
        LiveMixSettings settings { scratch.directory.getChildFile ("settings") };
        PluginHost host;
        juce::File bundle = directory.getChildFile ("LiveMix Test Shell.vst3");
        Fixture() { directory.createDirectory(); }
        void stamp (const juce::String& id)
        {
           #if JUCE_MAC
            writeManifest (app, id);
           #else
            directory.getChildFile ("bundled_plugins.json").replaceWithText ("{\"schema\":1,\"id\":\"" + id + "\"}");
           #endif
        }
        BundledPluginsResult sync()
        {
            return syncBundledPlugins (host, settings, directory, juce::File (LM_SCAN_WORKER_EXE));
        }
    };

    struct SettingsEnvironment
    {
        juce::String old = juce::SystemStats::getEnvironmentVariable ("LIVEMIX_SETTINGS_DIR", {});
        explicit SettingsEnvironment (const juce::File& directory)
       #if JUCE_MAC
        { ::setenv ("LIVEMIX_SETTINGS_DIR", directory.getFullPathName().toRawUTF8(), 1); }
        ~SettingsEnvironment()
        {
            if (old.isEmpty()) ::unsetenv ("LIVEMIX_SETTINGS_DIR");
            else ::setenv ("LIVEMIX_SETTINGS_DIR", old.toRawUTF8(), 1);
        }
       #else
        { SetEnvironmentVariableW (L"LIVEMIX_SETTINGS_DIR", directory.getFullPathName().toWideCharPointer()); }
        ~SettingsEnvironment()
        { SetEnvironmentVariableW (L"LIVEMIX_SETTINGS_DIR", old.isEmpty() ? nullptr : old.toWideCharPointer()); }
       #endif
    };
}

class LiveMixBundledPluginsTests : public juce::UnitTest
{
public:
    LiveMixBundledPluginsTests() : UnitTest ("LiveMix bundled plugins", "LiveMix") {}

    void runTest() override
    {
        beginTest ("first registration scans in the worker; the same stamp does no scans");
        Fixture f;
        expect (copyBundle (juce::File (LM_VST3_SHELL), f.bundle));
        const auto other = f.directory.getChildFile ("Second Shell.vst3");
        expect (copyBundle (juce::File (LM_VST3_SHELL), other));
        f.stamp ("one");
        auto result = f.sync();
        expect (result.allRegistered);
        expectEquals (result.scanned, 2);
        expectEquals (f.host.getKnownPlugins().getNumTypes(), 6);
        expectEquals (f.settings.getBundledPluginsStamp(), juce::String ("one"));
        const auto scanLog = f.settings.getSettingsDirectory().getChildFile ("logs/plugin-scan.log");
        const auto firstScanLog = scanLog.loadFileAsString();
        expect (firstScanLog.contains ("bundled-plugins\ttotal\t2 scanned\t"));
        // Even an unavailable worker executable is irrelevant when every bundle is already listed.
        result = syncBundledPlugins (f.host, f.settings, f.directory, f.scratch.directory.getChildFile ("unused.exe"));
        expect (result.allRegistered);
        expectEquals (result.scanned, 0);
        expectEquals (scanLog.loadFileAsString(), firstScanLog);

        beginTest ("same stamp skips a blacklisted bundle; a new stamp retries all bundles");
        auto& list = f.host.getKnownPlugins();
        for (const auto& type : list.getTypes())
            if (juce::File (type.fileOrIdentifier) == other || juce::File (type.fileOrIdentifier).isAChildOf (other)) list.removeType (type);
        list.addToBlacklist (other.getFullPathName());
        result = f.sync();
       #if JUCE_MAC
        logMessage ("MANIFEST same id=" + f.settings.getBundledPluginsStamp() + " scanned=" + juce::String (result.scanned));
       #endif
        expectEquals (result.scanned, 0);
        expect (! result.allRegistered);
        expectEquals (scanLog.loadFileAsString(), firstScanLog);
        const auto outside = f.scratch.directory.getChildFile ("outside.vst3").getFullPathName();
        list.addToBlacklist (outside);
        f.stamp ("two");
        result = f.sync();
        expectEquals (result.scanned, 2);
        expect (result.allRegistered);
        expect (! list.getBlacklistedFiles().contains (other.getFullPathName()));
        expect (list.getBlacklistedFiles().contains (outside));

       #if JUCE_MAC
        logMessage ("MANIFEST changed id=" + f.settings.getBundledPluginsStamp() + " scanned=" + juce::String (result.scanned)
                    + " blocked=" + juce::String ((int) list.getBlacklistedFiles().contains (other.getFullPathName())));
        expectEquals (f.settings.getBundledPluginsStamp(), juce::String ("two"));
        for (const juce::String scenario : { "move", "parent", "rename", "translocation" })
        {
            beginTest ("bundled registration and saved session after app " + scenario);
            Fixture moved;
            const auto from = moved.scratch.directory.getChildFile ("Downloads/LiveMix");
            const auto to = moved.scratch.directory.getChildFile ("Applications/LiveMix");
            const auto first = scenario == "translocation"
                ? moved.scratch.directory.getChildFile ("T/AppTranslocation/" + juce::Uuid().toString() + "/d/LiveMix.app")
                : from.getChildFile ("LiveMix.app");
            const auto second = to.getChildFile (scenario == "rename" ? "Renamed.app" : "LiveMix.app");
            moved.app = first;
            moved.directory = first.getChildFile ("Contents/PlugIns/VST3");
            moved.bundle = moved.directory.getChildFile ("G Test.vst3");
            const auto single = juce::File (LM_VST3_SHELL).getSiblingFile ("LiveMix Test Params.vst3");
            expect (copyBundle (single, moved.bundle));
            moved.stamp ("same");
            expect (moved.sync().allRegistered);
            auto& original = moved.host.getKnownPlugins();
            if (original.getNumTypes() != 1) return;
            const auto saved = original.getTypes()[0];
            PluginSlotState slot;
            juce::String error;
            PluginChain chain;
            chain.prepare (48000, 128);
            {
                auto effect = moved.host.createInstance (saved, 48000, 128, error);
                expect (effect != nullptr && ! effect->getParameters().isEmpty(), error);
                if (! effect || effect->getParameters().isEmpty()) return;
                chain.addPlugin (std::move (effect));
                chain.getSlot (0).plugin->getParameters()[0]->setValue (0.75f);
                slot = chain.getState (0);
                expect (slot.stateBase64.isNotEmpty());
                chain.clear();
            }
            const auto session = moved.scratch.directory.getChildFile ("session.json");
            expect (session.replaceWithText (juce::JSON::toString (ProjectSerializer::pluginSlotsToVar ({ slot }))));
            const auto skipped = moved.bundle.getFullPathName();
            const auto unrelated = moved.directory.getChildFile ("Failed.vst3").getFullPathName();
            const auto external = moved.scratch.directory.getChildFile ("G Test.vst3").getFullPathName();
            original.addToBlacklist (skipped);
            original.addToBlacklist (unrelated);
            original.addToBlacklist (external);
            const auto diagnostic = moved.settings.getSettingsDirectory().getChildFile ("logs/plugin-scan-runtime-missing.txt");
            expect (diagnostic.replaceWithText (skipped + "\n" + unrelated + "\n" + external + "\n"));
            moved.settings.setPluginList (moved.host.createKnownPluginsXml().get());
            moved.settings.saveIfNeeded();
            expect (to.getParentDirectory().createDirectory().wasOk());
            if (scenario == "parent")
                expect (from.moveFileTo (to));
            else if (scenario == "translocation")
                expect (first.copyDirectoryTo (second));
            else
                expect (to.createDirectory().wasOk() && first.moveFileTo (second));
            expect (first.exists() == (scenario == "translocation"));
            LiveMixSettings reopened (moved.settings.getSettingsDirectory());
            PluginHost opened;
            opened.loadKnownPluginsFromXml (reopened.getPluginList().get());
            expectEquals (opened.getKnownPlugins().getNumTypes(), 1);
            const auto dir = second.getChildFile ("Contents/PlugIns/VST3");
            const auto sync = syncBundledPlugins (opened, reopened, dir, juce::File (LM_SCAN_WORKER_EXE));
            expect (sync.allRegistered && sync.scanned == 1);
            auto& after = opened.getKnownPlugins();
            const auto diagnostics = juce::StringArray::fromLines (diagnostic.loadFileAsString());
            logMessage ("MOVE app=" + scenario + " oldExists=" + juce::String ((int) first.exists())
                        + " known=" + juce::String (after.getNumTypes())
                        + " oldBlocked=" + juce::String ((int) after.getBlacklistedFiles().contains (skipped))
                        + " oldDiagnostic=" + juce::String ((int) diagnostics.contains (skipped)));
            expectEquals (after.getNumTypes(), 1);
            expectEquals (opened.getAllEffectTypes().size(), 1);
            expectEquals (opened.getEffectTypes().size(), 1);
            for (const auto& files : { after.getBlacklistedFiles(), diagnostics })
                expect (! files.contains (skipped) && files.contains (unrelated) && files.contains (external));
            const auto states = ProjectSerializer::pluginSlotsFromVar (juce::JSON::parse (session));
            expect (states.size() == 1);
            if (states.size() != 1) return;
            const auto errors = chain.restore (states, opened.makeFactory (48000, 128));
            expect (errors.isEmpty(), errors.joinIntoString (", "));
            auto* instance = chain.getSlot (0).plugin.get();
            expect (instance != nullptr && chain.getSlot (0).state.slotId == slot.slotId);
            if (instance)
            {
                const auto desc = instance->getPluginDescription();
                expectEquals (desc.uniqueId, saved.uniqueId);
                expectEquals (desc.fileOrIdentifier, dir.getChildFile ("G Test.vst3").getFullPathName());
                expect (! instance->getParameters().isEmpty());
                if (! instance->getParameters().isEmpty())
                {
                    const auto value = instance->getParameters()[0]->getValue();
                    logMessage ("MOVE restored uid=" + juce::String (desc.uniqueId) + " Drive=" + juce::String (value)
                                + " slot=" + chain.getSlot (0).state.slotId.toString());
                    expectWithinAbsoluteError (value, 0.75f, 0.0001f);
                }
            }
            for (const auto& type : after.getTypes())
                if (opened.isBundledPluginFile (type.fileOrIdentifier)) PluginScanCoordinator::removeType (after, type);
            logMessage ("MOVE removed manager=" + juce::String (opened.getAllEffectTypes().size())
                        + " add=" + juce::String (opened.getEffectTypes().size()));
            expect (opened.getAllEffectTypes().isEmpty() && opened.getEffectTypes().isEmpty());

            if (scenario == "translocation")
            {
                beginTest ("manually scanning the previous app cannot reintroduce a duplicate");
                opened.loadKnownPluginsFromXml (reopened.getPluginList().get());
                PluginScanCoordinator::Options options;
                options.executable = juce::File (LM_SCAN_WORKER_EXE);
                options.bundledDirectory = dir;
                auto scanner = std::make_unique<PluginScanCoordinator> (options);
                auto& manual = *scanner;
                after.setCustomScanner (std::move (scanner));
                manual.prepareForScan (after);
                expectEquals (manual.scanFiles (after, *opened.getVST3Format(), { skipped }, {},
                                                [] (double, const juce::String&) {}), 1);
                expectEquals (after.getNumTypes(), 1);
                if (after.getNumTypes() == 1) expect (opened.isBundledPluginFile (after.getTypes()[0].fileOrIdentifier));

                beginTest ("a cached bundle supersedes only its class in a different app");
                after.addType (saved);
                auto different = saved;
                ++different.uniqueId;
                after.addType (different);
                auto separate = saved;
                separate.fileOrIdentifier = external;
                expect (copyBundle (single, juce::File (external)));
                after.addType (separate);
                const auto cached = syncBundledPlugins (opened, reopened, dir, juce::File (LM_SCAN_WORKER_EXE));
                expect (cached.allRegistered && cached.scanned == 0);
                expectEquals (after.getNumTypes(), 3);
                for (const auto& type : after.getTypes())
                    if (type.fileOrIdentifier == saved.fileOrIdentifier)
                        expectEquals (type.uniqueId, different.uniqueId);
            }
        }

        beginTest ("a failed bundle upgrade keeps the last good classes and retries a new stamp");
        Fixture update;
        expect (copyBundle (juce::File (LM_VST3_SHELL), update.bundle));
        update.stamp ("initial");
        expect (update.sync().allRegistered);
        const auto executableInBundle = update.bundle.getChildFile ("Contents/MacOS/LiveMix Test Shell");
        const auto original = juce::File (LM_VST3_SHELL).getChildFile ("Contents/MacOS/LiveMix Test Shell");
        expect (executableInBundle.replaceWithText ("broken"));
        update.stamp ("upgrade");
        result = update.sync();
        expectEquals (result.scanned, 1);
        expect (! result.allRegistered);
        expectEquals (update.host.getKnownPlugins().getNumTypes(), 3);
        PluginHost kept;
        kept.loadKnownPluginsFromXml (update.settings.getPluginList().get());
        expectEquals (kept.getKnownPlugins().getNumTypes(), 3);
        expectEquals (update.sync().scanned, 0);
        expect (original.copyFileTo (executableInBundle));
        update.stamp ("fixed");
        expect (update.sync().allRegistered);
        expectEquals (update.host.getKnownPlugins().getNumTypes(), 3);
        expectEquals (update.sync().scanned, 0);
        expect (original.copyFileTo (executableInBundle));
        expectEquals (update.sync().scanned, 1, "executable replacement with unchanged manifest");
       #endif

        beginTest ("new stamp removes retired bundles; unchanged stamp also removes missing bundles");
        expect (other.deleteRecursively());
        f.stamp ("three");
        result = f.sync();
        expectEquals (result.scanned, 1);
        expect (result.allRegistered);
        expectEquals (list.getNumTypes(), 3);
        expect (f.bundle.deleteRecursively());
        result = f.sync();
        expectEquals (result.scanned, 0);
        expectEquals (list.getNumTypes(), 0);

        beginTest ("an absent bundled directory does not write settings or scan logs");
        Scratch absent;
        LiveMixSettings absentSettings (absent.directory.getChildFile ("settings"));
        PluginHost absentHost;
        result = syncBundledPlugins (absentHost, absentSettings, absent.directory.getChildFile ("absent"));
        expect (result.allRegistered);
        expectEquals (result.scanned, 0);
        expect (absentSettings.getPluginList() == nullptr);
        expect (! absentSettings.getSettingsDirectory().getChildFile ("logs").exists());

        beginTest ("removing the bundled directory clears its entries and blacklist; reinstalling the same stamp registers every bundle");
        Fixture removed;
        const auto secondBundle = removed.directory.getChildFile ("Second Shell.vst3");
        expect (copyBundle (juce::File (LM_VST3_SHELL), removed.bundle));
        expect (copyBundle (juce::File (LM_VST3_SHELL), secondBundle));
        removed.stamp ("same-payload");
        expect (removed.sync().allRegistered);
        auto& removedList = removed.host.getKnownPlugins();
        auto outsideType = removedList.getTypes()[0];
        outsideType.fileOrIdentifier = LM_VST3_SHELL;
        removedList.addType (outsideType);
        removedList.addToBlacklist (removed.bundle.getFullPathName());
        removedList.addToBlacklist (secondBundle.getFullPathName());
        removedList.addToBlacklist (outside);
        removed.settings.setPluginList (removed.host.createKnownPluginsXml().get());
        const auto removedLog = removed.settings.getSettingsDirectory().getChildFile ("logs/plugin-scan.log");
        const auto beforeRemovalLog = removedLog.loadFileAsString();
        expect (removed.directory.deleteRecursively());
        result = removed.sync();
        expect (result.allRegistered);
        expectEquals (result.scanned, 0);
        expectEquals (removedList.getNumTypes(), 1);
        expectEquals (removedList.getTypes()[0].fileOrIdentifier, outsideType.fileOrIdentifier);
        expectEquals (removedList.getBlacklistedFiles().size(), 1);
        expect (removedList.getBlacklistedFiles().contains (outside));
        expectEquals (removed.settings.getBundledPluginsStamp(), juce::String ("same-payload"));
        expectEquals (removedLog.loadFileAsString(), beforeRemovalLog);
        PluginHost persisted;
        persisted.loadKnownPluginsFromXml (removed.settings.getPluginList().get());
        expectEquals (persisted.getKnownPlugins().getNumTypes(), 1);
        expectEquals (persisted.getKnownPlugins().getBlacklistedFiles().size(), 1);
        expect (persisted.getKnownPlugins().getBlacklistedFiles().contains (outside));
        expect (copyBundle (juce::File (LM_VST3_SHELL), removed.bundle));
        expect (copyBundle (juce::File (LM_VST3_SHELL), secondBundle));
        removed.stamp ("same-payload");
        result = removed.sync();
        expect (result.allRegistered);
        expectEquals (result.scanned, 2);
        expectEquals (removedList.getNumTypes(), 7);
        expect (removedList.getBlacklistedFiles().contains (outside));

        beginTest ("bundled copies win both lists and a session saved with the outside path");
        Fixture copies;
        expect (copyBundle (juce::File (LM_VST3_SHELL), copies.bundle));
        copies.stamp ("copies");
        expect (copies.sync().allRegistered);
        auto& copiesList = copies.host.getKnownPlugins();
        const auto insideTypes = copiesList.getTypes();
        for (auto description : insideTypes)
        {
            description.fileOrIdentifier = LM_VST3_SHELL;
            copiesList.addType (description);
        }
        expectEquals (copies.host.getEffectTypes().size(), 3);
        expectEquals (copies.host.getAllEffectTypes().size(), 3);
        copies.host.setBundledPluginsDirectory ({});
        expectEquals (copies.host.getEffectTypes().size(), 6);
        expectEquals (copies.host.getAllEffectTypes().size(), 6);
        copies.host.setBundledPluginsDirectory (copies.directory);
        for (auto description : insideTypes)
        {
            const auto bundledFile = description.fileOrIdentifier;
            description.fileOrIdentifier = LM_VST3_SHELL;
            PluginSlotState state;
            state.descriptionXml = description.createXml()->toString();
            juce::String error;
            auto instance = copies.host.createInstance (state, 48000.0, 256, error);
            expect (instance != nullptr, error);
            if (instance != nullptr)
            {
                expectEquals (instance->getPluginDescription().fileOrIdentifier, bundledFile);
                expectEquals (instance->getPluginDescription().name, description.name);
            }
        }

        beginTest ("list reset keeps bundled descriptions and clears the blacklist");
        copiesList.addToBlacklist (outside);
        resetPluginListKeepingBundled (copies.host);
        expectEquals (copiesList.getNumTypes(), 3);
        expect (copiesList.getBlacklistedFiles().isEmpty());
        for (const auto& description : copiesList.getTypes())
            expect (copies.host.isBundledPluginFile (description.fileOrIdentifier));

        beginTest ("headless registration persists its list in an isolated settings directory and returns status");
        Scratch command;
       #if JUCE_MAC
        const juce::File worker (LM_SCAN_WORKER_EXE);
        const auto app = worker.getParentDirectory().getParentDirectory().getParentDirectory();
        const auto copy = command.directory.getChildFile (app.getFileName());
        expect (app.hasFileExtension ("app"));
        if (! app.hasFileExtension ("app")) return;
        expect (app.copyDirectoryTo (copy));
        const auto executable = copy.getChildFile ("Contents/MacOS").getChildFile (worker.getFileName());
        expect (executable.setExecutePermission (true));
        const auto bundled = copy.getChildFile ("Contents/PlugIns/VST3");
        expect (bundled.deleteRecursively());
       #else
        const auto executable = command.directory.getChildFile ("LiveMix.exe");
        expect (juce::File (LM_SCAN_WORKER_EXE).copyFileTo (executable));
        for (const auto& dll : juce::File (LM_SCAN_WORKER_EXE).getParentDirectory().findChildFiles (juce::File::findFiles, false, "*.dll"))
            expect (dll.copyFileTo (command.directory.getChildFile (dll.getFileName())));
        const auto bundled = command.directory.getChildFile ("VST3");
       #endif
        const auto settingsDirectory = command.directory.getChildFile ("settings");
        SettingsEnvironment environment (settingsDirectory);
        const auto run = [&]
        {
            juce::ChildProcess child;
            expect (child.start (juce::StringArray { executable.getFullPathName(), "--register-bundled-plugins" }));
            // On macOS waitForProcessToFinish already collected the exit status with waitpid.
            const auto finished = child.waitForProcessToFinish (30000);
            expect (finished);
            if (! finished) child.kill();
            return (int) child.getExitCode();
        };
        expectEquals (run(), 0); // no bundled directory
        const auto commandBundle = bundled.getChildFile ("LiveMix Test Shell.vst3");
        expect (copyBundle (juce::File (LM_VST3_SHELL), commandBundle));
       #if JUCE_MAC
        expect (writeManifest (copy, "command"));
       #else
        commandBundle.getSiblingFile ("bundled_plugins.json").replaceWithText ("{\"id\":\"command\"}");
       #endif
        expectEquals (run(), 0);
        expectEquals (run(), 0);
        {
            LiveMixSettings saved (settingsDirectory);
            PluginHost restored;
            restored.loadKnownPluginsFromXml (saved.getPluginList().get());
            expectEquals (restored.getKnownPlugins().getNumTypes(), 3);
            expectEquals (saved.getBundledPluginsStamp(), juce::String ("command"));
        }
        expect (copyBundle (juce::File (LM_VST3_EMPTY), bundled.getChildFile ("LiveMix Test Empty.vst3")));
        expectEquals (run(), 1);
    }
};

static LiveMixBundledPluginsTests liveMixBundledPluginsTests;
} // namespace gocue::tests
