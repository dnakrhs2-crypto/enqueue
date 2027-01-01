#pragma once

#include "LiveMixSettings.h"
#include "audio/PluginHost.h"
#include "audio/PluginScan.h"

namespace gocue::livemix
{
inline juce::File bundledPluginsDirectory()
{
   #if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::currentApplicationFile).getChildFile ("Contents/PlugIns/VST3");
   #else
    return juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("VST3");
   #endif
}

inline juce::File bundledPluginsManifest (const juce::File& directory)
{
   #if JUCE_MAC
    // PlugIns contains signed code only. The bundle ID stamp is an app resource.
    return directory.getParentDirectory().getParentDirectory().getChildFile ("Resources/bundled_plugins.json");
   #else
    return directory.getChildFile ("bundled_plugins.json");
   #endif
}

inline bool isRegisterBundledPluginsCommand (const juce::String& commandLine)
{
    return juce::ArgumentList ("LiveMix", commandLine).containsOption ("--register-bundled-plugins");
}

struct BundledPluginsResult
{
    int scanned = 0;
    bool allRegistered = true;
};

/** Called on the message thread before restoring a session, or by the headless installer command.
    Waiting here needs no nested message loop. Plugin code runs on the worker's message thread. */
inline BundledPluginsResult syncBundledPlugins (PluginHost& host, LiveMixSettings& settings,
                                               const juce::File& directory = bundledPluginsDirectory(),
                                               const juce::File& executable = juce::File::getSpecialLocation (juce::File::currentExecutableFile))
{
    BundledPluginsResult result;
    host.setBundledPluginsDirectory (directory);
    auto& list = host.getKnownPlugins();
    if (! directory.isDirectory())
    {
        bool removed = false;
        for (const auto& type : list.getTypes())
            if (host.isBundledPluginFile (type.fileOrIdentifier))
            {
                list.removeType (type);
                removed = true;
            }
        const auto blacklisted = list.getBlacklistedFiles();
        for (const auto& file : blacklisted)
            if (host.isBundledPluginFile (file))
            {
                list.removeFromBlacklist (file);
                removed = true;
            }
        if (removed) settings.setPluginList (host.createKnownPluginsXml().get());
        return result;
    }

    const auto started = juce::Time::getMillisecondCounterHiRes();
    const auto stamp = juce::JSON::parse (bundledPluginsManifest (directory))
                          .getProperty ("id", "").toString();
    bool changed = stamp != settings.getBundledPluginsStamp();
   #if JUCE_MAC
    // An incompatible slice is blacklisted on startup. On a CPU change retry
    // the bundled set and clear only its diagnostics, even with the same manifest.
    if (! changed)
        if (const auto saved = settings.getPluginList())
            changed = ! PluginHost::matchesVst3ScanCpu (*saved);
    constexpr bool discardOldStamp = false;  // replace each bundle only after successful discovery
   #else
    const bool discardOldStamp = changed;
   #endif
    for (const auto& type : list.getTypes())
        if (host.isBundledPluginFile (type.fileOrIdentifier)
            && (discardOldStamp || ! juce::File (type.fileOrIdentifier).exists()))
            list.removeType (type);
    if (changed)
    {
        const auto blacklisted = list.getBlacklistedFiles();
        for (const auto& file : blacklisted)
            if (host.isBundledPluginFile (file)) list.removeFromBlacklist (file);
    }

    const auto belongsToBundle = [] (const juce::String& path, const juce::File& bundle)
    {
        return juce::File::isAbsolutePath (path)
            && (juce::File (path) == bundle || juce::File (path).isAChildOf (bundle));
    };
    const auto typesForBundle = [&] (const juce::File& bundle)
    {
        juce::Array<juce::PluginDescription> types;
        for (const auto& type : list.getTypes())
            if (belongsToBundle (type.fileOrIdentifier, bundle))
                types.add (type);
        return types;
    };
    const auto isBlacklisted = [&] (const juce::File& bundle)
    {
        for (const auto& file : list.getBlacklistedFiles())
            if (belongsToBundle (file, bundle)) return true;
        return false;
    };
    auto bundles = directory.findChildFiles (juce::File::findFilesAndDirectories, false, "*.vst3");
    std::sort (bundles.begin(), bundles.end());
    PluginScanCoordinator::Options options;
    options.executable = executable;
    options.logFile = settings.getSettingsDirectory().getChildFile ("logs/plugin-scan.log");
    options.timeoutMs = 20000;
   #if JUCE_MAC
    options.bundledDirectory = directory;
   #endif
    // A separate list leaves the manager's CustomScanner and its 60 minute timeout untouched.
    juce::KnownPluginList scanned;
    auto coordinator = std::make_unique<PluginScanCoordinator> (options);
   #if JUCE_MAC
    const auto& registrar = *coordinator;  // owned by scanned until the end of this function
   #endif
    if (changed) coordinator->clearRuntimeMissingFiles (directory);
    scanned.setCustomScanner (std::move (coordinator));
    for (const auto& bundle : bundles)
    {
        const auto previous = typesForBundle (bundle);
        bool needsScan = changed || previous.isEmpty();
       #if JUCE_MAC
        const auto modified = vst3BundleChangeTime (bundle);
        for (const auto& type : previous)
            if (modified == juce::Time() || type.lastFileModTime != modified) needsScan = true;
       #endif
        if (! needsScan) continue;
        if (isBlacklisted (bundle))
        {
            result.allRegistered = false;
            continue;
        }
        juce::OwnedArray<juce::PluginDescription> types;
        scanned.scanAndAddFile (bundle.getFullPathName(), false, types, *host.getVST3Format());
        ++result.scanned;
        if (types.isEmpty())
        {
            list.addToBlacklist (bundle.getFullPathName());
            result.allRegistered = false;
            // A manual scan must retry even if only the manifest changed.
            for (auto type : previous)
            {
                type.lastFileModTime = {};
                list.addType (type);
            }
            continue;
        }
        for (const auto& type : previous) list.removeType (type);
        for (const auto* type : types) list.addType (*type);
    }
    scanned.scanFinished();
   #if JUCE_MAC
    registrar.removeOtherAppCopies (list);
   #endif
    settings.setBundledPluginsStamp (stamp);
    settings.setPluginList (host.createKnownPluginsXml().get());
    if (result.scanned > 0)
    {
        options.logFile.getParentDirectory().createDirectory();
        options.logFile.appendText ("bundled-plugins\ttotal\t" + juce::String (result.scanned) + " scanned\t"
            + juce::String (juce::Time::getMillisecondCounterHiRes() - started, 1) + " ms\n", false, false, "\n");
    }
    return result;
}

inline void resetPluginListKeepingBundled (PluginHost& host)
{
    auto& list = host.getKnownPlugins();
    for (const auto& type : list.getTypes())
        if (! host.isBundledPluginFile (type.fileOrIdentifier)) list.removeType (type);
    list.clearBlacklistedFiles();
}
} // namespace gocue::livemix
