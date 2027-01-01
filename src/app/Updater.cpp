#include "app/Updater.h"

#include <juce_events/juce_events.h>

#if GOCUE_HAS_WINSPARKLE
 #include <winsparkle.h>
#endif

#ifndef GOCUE_APPCAST_URL
 #define GOCUE_APPCAST_URL ""
#endif

#ifndef GOCUE_EDDSA_PUBLIC_KEY
 #define GOCUE_EDDSA_PUBLIC_KEY ""
#endif

namespace gocue
{

#if ! defined (GOCUE_HAS_SPARKLE)
namespace
{
    Updater::Callbacks storedCallbacks;
    bool initialised = false;

    bool isConfigured()
    {
        return juce::String (GOCUE_APPCAST_URL).isNotEmpty() && juce::String (GOCUE_EDDSA_PUBLIC_KEY).isNotEmpty();
    }

   #if GOCUE_HAS_WINSPARKLE
    int __cdecl canShutdownThunk()
    {
        return (! storedCallbacks.canShutdown || storedCallbacks.canShutdown()) ? 1 : 0;
    }

    void __cdecl shutdownRequestThunk()
    {
        if (storedCallbacks.requestShutdown)
            storedCallbacks.requestShutdown();
    }
   #endif
}

bool Updater::isAvailable()
{
    return GOCUE_HAS_WINSPARKLE != 0 && isConfigured();
}

#if JUCE_MAC
bool Updater::takeInstallRequest() { return false; }
bool Updater::confirmInstallQuit() { return false; }
#endif
#endif

juce::String Updater::getAppcastUrl()
{
    return GOCUE_APPCAST_URL;
}

bool Updater::askOnMessageThread (std::function<void (std::function<void (bool)> reply)> question)
{
    struct Answer
    {
        juce::WaitableEvent ready;
        bool proceed = false;
    };
    auto answer = std::make_shared<Answer>();
    auto ask = [answer, question = std::move (question)]
    {
        question ([answer] (bool proceed)
        {
            answer->proceed = proceed;
            answer->ready.signal();
        });
    };

    if (juce::MessageManager::getInstance()->isThisTheMessageThread())
    {
        ask();
        const bool answered = answer->ready.wait (0);
        jassert (answered);
        return answered && answer->proceed;
    }

    if (! juce::MessageManager::callAsync (std::move (ask)))
        return false;

    answer->ready.wait();
    return answer->proceed;
}

#if ! defined (GOCUE_HAS_SPARKLE)
void Updater::initialise (const juce::String& companyName, const juce::String& appName,
                          const juce::String& version, Callbacks callbacks, const juce::String& registryPath,
                          const juce::String& language)
{
   #if GOCUE_HAS_WINSPARKLE
    if (initialised || ! isConfigured())
        return;

    storedCallbacks = std::move (callbacks);

    win_sparkle_set_appcast_url (GOCUE_APPCAST_URL);
    win_sparkle_set_registry_path (registryPath.toRawUTF8());   // Enqueue keeps the path of the GoCue days: the settings survive the rename
    win_sparkle_set_app_details (companyName.toWideCharPointer(), appName.toWideCharPointer(), version.toWideCharPointer());
    if (win_sparkle_set_eddsa_public_key (GOCUE_EDDSA_PUBLIC_KEY) != 1)
    {
        // without a key WinSparkle would accept an unsigned appcast: no updates at all is the safe answer
        juce::Logger::writeToLog ("Updater disabled: the EdDSA public key was not accepted");
        return;
    }

    win_sparkle_set_can_shutdown_callback (canShutdownThunk);
    win_sparkle_set_shutdown_request_callback (shutdownRequestThunk);
    win_sparkle_set_automatic_check_for_updates (0);   // no built-in timer: the app checks at idle moments (Main.cpp), never during a show
    if (language.isNotEmpty())
        win_sparkle_set_lang (language.toRawUTF8());   // the language picked in the app, not the one Windows shows
    win_sparkle_init();
    initialised = true;
   #else
    juce::ignoreUnused (companyName, appName, version, callbacks, language);
   #endif
}

void Updater::checkForUpdatesWithUI()
{
   #if GOCUE_HAS_WINSPARKLE
    if (initialised)
        win_sparkle_check_update_with_ui();
   #endif
}

void Updater::checkQuietly()
{
   #if GOCUE_HAS_WINSPARKLE
    if (initialised)
        win_sparkle_check_update_without_ui();
   #endif
}

void Updater::shutdown()
{
   #if GOCUE_HAS_WINSPARKLE
    if (initialised)
    {
        win_sparkle_cleanup();
        initialised = false;
    }
   #endif

    storedCallbacks = {};
}
#endif

} // namespace gocue
