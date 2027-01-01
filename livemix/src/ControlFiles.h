#pragma once

#include <juce_core/juce_core.h>

#if JUCE_MAC
 #include <cerrno>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace gocue::livemix::controlFiles
{
inline juce::File dataDirectory()
{
   #if JUCE_MAC
    const auto profile = juce::SystemStats::getEnvironmentVariable ("LIVEMIX_SETTINGS_DIR", {});
    if (profile.isNotEmpty()) return juce::File (profile);
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Application Support/LiveMix");
   #else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("LiveMix");
   #endif
}

inline juce::File discoveryDirectory() { return dataDirectory().getChildFile ("control"); }
inline juce::File logDirectory()       { return dataDirectory().getChildFile ("logs"); }

inline bool ensureDirectory (const juce::File& directory)
{
   #if JUCE_MAC
    // Only set permissions on newly created directories. Callers may supply an existing folder.
    if (directory.isDirectory()) return true;
    if (directory.getParentDirectory().createDirectory().failed()) return false;
    return ::mkdir (directory.getFullPathName().toRawUTF8(), 0700) == 0
        || (errno == EEXIST && directory.isDirectory());
   #else
    return directory.createDirectory().wasOk();
   #endif
}

#if JUCE_MAC
inline bool writeAndClose (int fd, const juce::String& text)
{
    const char* data = text.toRawUTF8();
    auto left = text.getNumBytesAsUTF8();
    while (left > 0)
    {
        const auto count = ::write (fd, data, left);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        data += count;
        left -= (size_t) count;
    }
    const bool complete = left == 0 && ::fsync (fd) == 0;
    return ::close (fd) == 0 && complete;
}
#endif
} // namespace gocue::livemix::controlFiles
