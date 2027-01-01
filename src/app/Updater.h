#pragma once

#include <juce_core/juce_core.h>

#include <functional>

namespace gocue
{

/** Auto-update through WinSparkle or Sparkle. Builds without an updater, feed or public key do nothing. */
class Updater
{
public:
    struct Callbacks
    {
        /** May the app close after securing unsaved work? Called from a WinSparkle thread. */
        std::function<bool()> canShutdown;
        /** Close the app so the installer can run. Called from a WinSparkle thread. */
        std::function<void()> requestShutdown;
       #if JUCE_MAC
        /** Sparkle asks on the main thread and accepts an asynchronous answer. */
        std::function<void (std::function<void (bool)>)> prepareForInstall;
        std::function<void()> showMoveNotice;
       #endif
    };

    static bool isAvailable();
    static juce::String getAppcastUrl();

    /** Runs question on the message thread and waits for its single reply on the calling WinSparkle thread.
        A message-thread caller runs inline and must reply synchronously; it cannot wait on its own UI. */
    static bool askOnMessageThread (std::function<void (std::function<void (bool)> reply)> question);

    /** Call once the main window is visible. The app schedules its own background checks.
        'language': WinSparkle's own windows speak it ("ko", "en", "ja"); empty leaves them in Windows' display language. */
    static void initialise (const juce::String& companyName, const juce::String& appName,
                            const juce::String& version, Callbacks callbacks,
                            const juce::String& registryPath = "Software\\GoCue\\GoCue\\WinSparkle",
                            const juce::String& language = {});

    /** Manual check with the updater's own UI (menu item). */
    static void checkForUpdatesWithUI();
    /** Checks in the background. A dialog appears only when an update exists. */
    static void checkQuietly();

   #if JUCE_MAC
    /** Called from JUCE's systemRequestedQuit. Only Sparkle's approved relaunch may use the save answers. */
    static bool takeInstallRequest();
    /** An installation may have been cancelled while the last save question was open. */
    static bool confirmInstallQuit();
   #endif

    /** Call before the main window goes away. */
    static void shutdown();
};

} // namespace gocue
