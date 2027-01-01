#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <map>
#include <vector>

namespace gocue
{
#if JUCE_WINDOWS
struct PluginRuntimeEnvironment
{
    juce::File windowsSystemDirectory, applicationDirectory, programFilesX86, programFiles, programData;
    static PluginRuntimeEnvironment current();
};

struct PluginRuntimeEvidence
{
    juce::String dll;
    juce::File importedBy;
};

struct PluginRuntimePackage
{
    juce::String name, url;
    juce::StringArray dlls;
    std::vector<PluginRuntimeEvidence> evidence;
};
#endif

struct PluginRuntimeResult
{
    juce::String file, format;
   #if JUCE_WINDOWS
    std::vector<PluginRuntimePackage> packages;
   #endif
    juce::int64 elapsedMs = 0;
   #if JUCE_MAC
    enum class Problem { none, intelOnly, incompatible, damaged, unreadable, loadFailed };
    Problem problem = Problem::none;
   #endif
};

#if JUCE_MAC
/** Includes changes below Contents/MacOS, even if an updater preserves modification times. */
juce::Time vst3BundleChangeTime (const juce::File&);
#else
/** Reads PE metadata only. Invalid/non-x64 images have no imports; never executes plugin code. */
juce::StringArray readX64PeImports (const juce::File&, juce::int64* bytesRead = nullptr);
const std::vector<PluginRuntimePackage>& pluginRuntimePackages();
#endif

/** One scan/batch owns one instance, so multiple WaveShells reuse the same import cache.
    Use on a background thread. The environment and limits are injectable for temporary fixtures. */
class PluginRuntimeCheck
{
public:
    struct Options
    {
       #if JUCE_WINDOWS
        PluginRuntimeEnvironment environment = PluginRuntimeEnvironment::current();
        int maxFiles = 20000;
       #endif
        int maxMilliseconds = 20000;
       #if JUCE_WINDOWS
        std::function<void (const juce::File&)> onFileRead;
       #endif
    };
    explicit PluginRuntimeCheck (Options);
    PluginRuntimeResult check (const juce::String& file, const juce::String& format,
                               const std::function<bool()>& cancelled = {});

private:
   #if JUCE_WINDOWS
    Options options;
    std::map<juce::String, juce::StringArray> imports;
   #endif
};
} // namespace gocue
