#include "Localisation.h"
#include "LiveMixSettings.h"
#include "AppRestart.h"
#include "AudioBackends.h"
#include "Startup.h"
#include <utility>
#include "BundledPlugins.h"
#include "CollabSession.h"
#include "ControlServer.h"
#include "MixDocument.h"
#include "MixEngine.h"
#include "ObsPluginInstaller.h"
#include "audio/PluginScan.h"
#include "app/AppVersion.h"
#include "app/Updater.h"
#include "ui/LiveMixLookAndFeel.h"
#include "ui/MainComponent.h"

#include <juce_gui_extra/juce_gui_extra.h>

#if JUCE_WINDOWS
 #include <windows.h>
 #include <shellapi.h>
#elif JUCE_MAC
 #include "desktop/LoginItem.h"
 #include "desktop/MacWindow.h"
 #include <LiveMixMenuIcon.h>
#endif

namespace gocue::livemix
{

/** The ON tile in the notification area or macOS menu bar. */
class TrayIcon : public juce::SystemTrayIconComponent,
                 private juce::Timer
{
public:
    TrayIcon ([[maybe_unused]] MainComponent& main, std::function<void (int)> onMenu) : menuHandler (std::move (onMenu))
    {
       #if JUCE_MAC
        mixer = &main;
        commands = installMacCommands (main, menuHandler);
        const auto icon = juce::ImageFileFormat::loadFrom (LiveMixMenuIcon::menubar_on_template_png,
                                                           LiveMixMenuIcon::menubar_on_template_pngSize);
        setIconImage ({}, icon);
       #else
        // drawn at the size the notification area shows (16 px at 100 %, 24 at 150 %, ...): a larger icon is
        // scaled down by the shell and comes out as a black tile (its transparency is lost on the way)
        double scale = 1.0;

        if (auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            scale = display->scale;

        const int size = juce::jlimit (16, 64, juce::roundToInt (16.0 * scale));
        juce::Image image (juce::Image::ARGB, size, size, true);
        juce::Graphics g (image);
        g.setColour (Palette::brand);
        g.fillRoundedRectangle (juce::Rectangle<float> (0.0f, 0.0f, (float) size, (float) size), (float) size * 0.19f);
        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions ((float) size * 0.5f, juce::Font::bold)));
        g.drawText ("ON", image.getBounds(), juce::Justification::centred, false);
        setIconImage (image, image);
        setIconTooltip ("LiveMix");
        useExecutableIcon();
        startTimer (15000);   // an Explorer restart makes JUCE re-add its own (black) picture: ours goes back within a few seconds
       #endif
    }

    ~TrayIcon() override
    {
       #if JUCE_WINDOWS
        if (shellIcon != nullptr)
            DestroyIcon (shellIcon);
       #endif
    }

    /** Windows 11's notification area draws an icon made from a bitmap in memory (JUCE's HICON) as a black square;
        the app's own icon resource, extracted the way the shell does it, is drawn right. JUCE's tray entry is kept -
        this only swaps its picture for the executable's small icon. */
    void useExecutableIcon()
    {
       #if JUCE_WINDOWS
        HICON smallIcon = nullptr;
        const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
        ExtractIconExW (exe.toWideCharPointer(), 0, nullptr, &smallIcon, 1);

        if (smallIcon == nullptr)
            return;

        NOTIFYICONDATA data = {};
        data.cbSize = sizeof (data);
        data.hWnd = (HWND) getWindowHandle();
        data.uID = (UINT) (juce::pointer_sized_int) data.hWnd;   // the id JUCE registered the entry under
        data.uFlags = NIF_ICON;
        data.hIcon = smallIcon;

        if (! Shell_NotifyIcon (NIM_MODIFY, &data))
        {
            DestroyIcon (smallIcon);
            return;
        }

        shellIcon = smallIcon;
       #endif
    }

    void timerCallback() override
    {
       #if JUCE_WINDOWS
        if (shellIcon == nullptr)
            return;

        NOTIFYICONDATA data = {};
        data.cbSize = sizeof (data);
        data.hWnd = (HWND) getWindowHandle();
        data.uID = (UINT) (juce::pointer_sized_int) data.hWnd;
        data.uFlags = NIF_ICON;
        data.hIcon = shellIcon;
        Shell_NotifyIcon (NIM_MODIFY, &data);   // idempotent
       #endif
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
       #if JUCE_MAC
        // One click restores a hidden mixer. With the mixer visible, either button opens the menu.
        if (e.mods.isPopupMenu() || macWindowIsShowing (*mixer))
       #else
        if (e.mods.isPopupMenu())
       #endif
        {
            juce::PopupMenu menu;
            menu.addItem (1, tr ("LiveMix 열기"));
            menu.addItem (7, tr ("창 숨기기/불러오기"));
            menu.addSeparator();
            menu.addItem (2, tr ("마이크 전부 ON"));
            menu.addItem (3, tr ("마이크 전부 OFF"));
            menu.addSeparator();
            menu.addItem (5, tr ("마이크 뮤트그룹 뮤트/해제"));
            menu.addItem (6, tr ("FX 뮤트그룹 뮤트/해제"));
            menu.addSeparator();
            menu.addItem (4, tr ("종료"));
           #if JUCE_MAC
            showDropdownMenu (menu);
           #else
            menu.showMenuAsync (juce::PopupMenu::Options(), [this] (int result) { if (result != 0 && menuHandler) menuHandler (result); });
           #endif
        }
        else if (menuHandler)
        {
            menuHandler (1);
        }
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (menuHandler)
            menuHandler (1);
    }

private:
    std::function<void (int)> menuHandler;
   #if JUCE_WINDOWS
    HICON shellIcon = nullptr;
   #elif JUCE_MAC
    MainComponent* mixer = nullptr;
    std::unique_ptr<juce::MenuBarModel> commands;
   #endif
};

class LiveMixApplication : public juce::JUCEApplication,
                           private juce::ChangeListener,
                           private juce::Timer
{
public:
    const juce::String getApplicationName() override { return "LiveMix"; }
    const juce::String getApplicationVersion() override { return appVersionString(); }
    bool moreThanOneInstanceAllowed() override
    {
        if (! restartParentWaited)
        {
            restartParentWaited = true;
            waitForRestartParent (getCommandLineParameters());
        }
        return PluginScanWorker::isWorkerCommandLine (getCommandLineParameters())
            || isRegisterBundledPluginsCommand (getCommandLineParameters())
            || juce::SystemStats::getEnvironmentVariable ("LIVEMIX_ALLOW_MULTI", {}) == "1"
            || ObsPluginInstaller::isInstallCommandLine (getCommandLineParameters());
    }

    void initialise (const juce::String& commandLine) override
    {
        if (PluginScanWorker::isWorkerCommandLine (commandLine))
        {
            PluginScanWorker::suppressCrashDialogs();
            scanWorker = std::make_unique<PluginScanWorker>();
            if (! scanWorker->start (commandLine))
            {
                setApplicationReturnValue (1);
                quit();
            }
            return;
        }

        if (ObsPluginInstaller::isInstallCommandLine (commandLine))
        {
            // An elevated helper must return messages in the caller's language, even under another account.
            initialiseLanguage (chooseLanguage (juce::ArgumentList ("LiveMix", commandLine).getValueForOption ("--ui-language"),
                                true, 0, juce::SystemStats::getEnvironmentVariable ("LIVEMIX_LANGUAGE", {})).language);
            juce::String message;
            bool reported = false;
            const auto result = ObsPluginInstaller::runInstallCommandLine (commandLine, ObsPluginInstaller::systemRoots(), message, reported);
            using Result = ObsPluginInstaller::Result;
            setApplicationReturnValue (reported && (result == Result::alreadyCurrent || result == Result::installed
                                                    || result == Result::installedRestartObs) ? 0 : 1);
            quit();
            return; // no window, audio device, settings, session, tray or updater in this process
        }

        if (isRegisterBundledPluginsCommand (commandLine))
        {
            LiveMixSettings registrationSettings;
            PluginHost host;
            host.loadKnownPluginsFromXml (registrationSettings.getPluginList().get());
            const auto result = syncBundledPlugins (host, registrationSettings);
            registrationSettings.saveIfNeeded();
            setApplicationReturnValue (result.allRegistered ? 0 : 1);
            quit();
            return;
        }

       #if JUCE_MAC
        safeMode = wantsSafeMode (commandLine, shiftHeldAtLaunch());
        PluginHost::setSafeMode (safeMode);
       #endif
        settings = std::make_unique<LiveMixSettings>();
        initialiseLanguage (settings->resolveLanguage (systemDisplayLanguage(),
                            juce::SystemStats::getEnvironmentVariable ("LIVEMIX_LANGUAGE", {})));
        lookAndFeel = std::make_unique<LiveMixLookAndFeel>();
        juce::LookAndFeel::setDefaultLookAndFeel (lookAndFeel.get());

        // tests only (as the OBS plugin's LIVEMIX_OBS_RING): two copies on one PC write their own rings, <name>.Peer too
        engine = std::make_unique<MixEngine> (juce::SystemStats::getEnvironmentVariable ("LIVEMIX_OBS_RING", {}));
        collabSession = std::make_unique<collab::CollabSession> (*engine, *settings);
        engine->setSkipChainWhenOff (settings->getSkipPluginsWhenOff());
        engine->setMonitorMuted (settings->getMonitorOffButton() && settings->getMonitorOff());
        engine->setSendTransport (settings->getSendTransport());
        engine->getPluginHost().setVst2Enabled (settings->getVst2Enabled());          // before the session's chains come back
        engine->getPluginHost().setDisabledPlugins (settings->getDisabledPlugins());
        auto& host = engine->getPluginHost();
        host.loadKnownPluginsFromXml (settings->getPluginList().get());
        host.onKnownPluginsChanged = [this]
        {
            if (engine != nullptr && settings != nullptr)
                settings->setPluginList (engine->getPluginHost().createKnownPluginsXml().get());
        };

        // safe mode (Shift held at launch, or --safe-mode): the saved device is not opened (a hung driver would keep the
        // window from ever appearing) and plugins are not instantiated (a plugin that crashes on load would otherwise
        // take every launch down with it); the session's plugin settings survive untouched
       #if ! JUCE_MAC
        safeMode = wantsSafeMode (commandLine, juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown());
        PluginHost::setSafeMode (safeMode);
       #endif
        host.setBundledPluginsDirectory (bundledPluginsDirectory());
        if (! safeMode) syncBundledPlugins (host, *settings);

        startupFiles.add (commandLine);
       #if JUCE_MAC
        // Ask from the normal application only, before either the last device or
        // the session can start I/O. The OS calls its completion on a private queue.
        if (! safeMode && ! AudioBackends::coreAudioEndpoints (true).isEmpty()
            && AudioBackends::requestMicrophoneIfNeeded ([this]
            {
                if (getInstance() == this && engine != nullptr) startMixer();
            }))
            return;
       #endif
        startMixer();
    }

    void startMixer()
    {
        const auto savedDevice = settings->getLastDevice();
        const auto deviceError = safeMode ? juce::String() : engine->initialise (savedDevice ? &*savedDevice : nullptr);
        engine->getDeviceManager().addChangeListener (this);

        document = std::make_unique<MixDocument> (*engine);
        mainWindow = std::make_unique<MainWindow> (*this, *document, *settings);
        auto& main = mainWindow->getMainComponent();
        tray = std::make_unique<TrayIcon> (main, [this] (int item) { trayMenu (item); });
        main.setCollabSession (collabSession.get());
        main.onToggleWindow = [this] { toggleWindow(); };
        main.onRestartApp = [this]
        {
            restartRequested = true;
            systemRequestedQuit();
        };
        main.setSafeMode (safeMode);

        // a session named on the command line that could not be opened keeps its notice: loading the last session
        // instead would look as if the double-clicked file had opened
        const auto files = std::exchange (startupFiles, {});
        const bool sessionNamed = main.openSessionFiles (files);

        if (! sessionNamed && ! document->hasFile())
        {
            const auto last = settings->getLastSessionFile();

            if (last.existsAsFile())
                main.openSession (last);
           #if JUCE_MAC
            else if (files.recording == juce::File()) // a Finder recording can use the in-memory mix
           #else
            else
           #endif
                createDefaultSession (main);
        }

        if (! document->hasAppliedGraph())
            document->applyToEngine();   // every path above failed to bring a session in: the in-memory default runs (its notice stays)

        // The first snapshot sees the restored session and its applied graph. This getter is called only on
        // the message thread, and the server is stopped before either the window or engine can be destroyed.
        controlServer = std::make_unique<ControlServer> (*document, main.getMuteGroups(), [mixEngine = engine.get()]
        {
            jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
            return mixEngine->isDeviceRunning();
        }, [&main] (const ControlDispatcher::PluginGroupWindowsRequest& request)
        {
            return main.controlPluginGroupWindows (request);
        }, [&main] { return main.isApplyingSession(); });
        main.attachControlServer (controlServer.get());
        main.onExternalControlEnabled = [this] (bool on)
        {
            settings->setExternalControlEnabled (on);
            controlServer->setEnabled (on);
        };
        ControlServer::Options controlOptions;
        controlOptions.enabled = settings->getExternalControlEnabled();
        controlOptions.appVersion = getApplicationVersion();
        controlOptions.useDefaultDirectories();
        controlServer->start (std::move (controlOptions));

        // in the window, not a modal alert: a modal would freeze the frame (no resizing) and the mic buttons until
        // dismissed. Its own line under a session warning, never replacing it.
        if (safeMode)
            main.setStartupNote (tr ("안전 모드로 시작했습니다 (Shift): 저장된 오디오 장치와 플러그인을 불러오지 않았습니다. 플러그인 설정은 세션에 그대로 남습니다. 설정에서 장치를 고르세요."), false, true);
        else if (deviceError.isNotEmpty())
            main.setStartupNote (trf ("오디오 장치를 열지 못했습니다: {0} 설정에서 장치를 고르거나 오디오 인터페이스 연결을 확인하세요.", deviceError), true, false);

       #if JUCE_MAC
        if (const auto message = LoginItem::system().refreshAfterMove (*settings); message.isNotEmpty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                    tr ("로그인할 때 LiveMix 실행"), message, tr ("확인"));

        // The copy that quit started this one itself, not LaunchServices, so macOS has put another app in front.
        if (restartAfterPid (getCommandLineParameters()))
            juce::MessageManager::callAsync ([this] { if (getInstance() == this) showWindow(); });
       #endif

        Updater::Callbacks callbacks;
       #if JUCE_MAC
        callbacks.prepareForInstall = [this] (auto reply)
        {
            if (mainWindow == nullptr)
                reply (false);
            else
                mainWindow->getMainComponent().askSaveBeforeUpdate (std::move (reply));
        };
        callbacks.showMoveNotice = [this]
        {
            if (mainWindow != nullptr)
                mainWindow->getMainComponent().setStartupNote (tr ("LiveMix를 응용 프로그램 폴더로 옮긴 뒤 다시 열어 주세요."), true, false);
        };
       #else
        callbacks.canShutdown = [this]
        {
            return Updater::askOnMessageThread ([this] (auto reply)
            {
                if (mainWindow == nullptr)
                    reply (document == nullptr || ! document->isDirty());
                else
                    mainWindow->getMainComponent().askSaveBeforeUpdate (std::move (reply));
            });
        };
        callbacks.requestShutdown = [this]
        {
            juce::MessageManager::callAsync ([this]
            {
                if (mainWindow != nullptr)
                    mainWindow->getMainComponent().applyUpdateDecisionBeforeQuit();
                if (auto* app = juce::JUCEApplication::getInstance())
                    app->systemRequestedQuit();
            });
        };
       #endif
        Updater::initialise ("Gomtwigim", getApplicationName(), getApplicationVersion(), std::move (callbacks), "Software\\Gomtwigim\\LiveMix\\WinSparkle",
                             languageCode (currentLanguage()));
       #if JUCE_MAC
        if (Updater::isAvailable())
       #endif
        {
            launchedAt = juce::Time::getCurrentTime();
            startTimer (30 * 1000);
        }

        if (settings->getLastRunVersion() != getApplicationVersion())
            settings->setLastRunVersion (getApplicationVersion());
    }

    void createDefaultSession (MainComponent& main)
    {
        auto folder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("LiveMix");
        folder.createDirectory();
        // Keep finding the pre-localisation default before choosing a name for a new file.
        const auto legacy = folder.getChildFile (ko ("기본 세션") + juce::String (MixSession::fileExtension));
        const auto file = legacy.existsAsFile() ? legacy
            : folder.getChildFile (defaultSessionName() + juce::String (MixSession::fileExtension));

        if (file.existsAsFile())
        {
            main.openSession (file);
            return;
        }

        document->applyToEngine();   // the constructor left the graph empty on purpose (the file below names the session)

        if (document->save (file).wasOk())
        {
            settings->setLastSessionFile (file);
            settings->addRecentSession (file);
        }
    }

    void shutdown() override
    {
        scanWorker = nullptr;
        stopTimer();

        // A second normal instance or the headless OBS installer owns none of the regular app objects.
        if (settings == nullptr)
            return;

        Updater::shutdown();
        tray = nullptr;

        if (controlServer != nullptr)
            controlServer->beginShutdown();   // also protects an OS-forced shutdown, before the final save

        if (mainWindow != nullptr)
        {
            settings->setWindowState (mainWindow->getWindowStateAsString());
            mainWindow->getMainComponent().saveIfDirty();
            mainWindow->getMainComponent().saveRecordingIfDirty();
        }

        if (controlServer != nullptr)
            controlServer->stop();
        if (mainWindow != nullptr)
            mainWindow->getMainComponent().detachControlServer();
        controlServer = nullptr;
        mainWindow = nullptr;

        if (engine != nullptr)
        {
            engine->getDeviceManager().removeChangeListener (this);
            if (engine->isDeviceRunning()) settings->setLastDevice (engine->getOpenDevice());
            engine->shutdown();
        }

        // shutdown has stopped input, joined the callback and finished all recording files.
        if (collabSession != nullptr) collabSession->leave();
        collabSession = nullptr;

        document = nullptr;
        engine = nullptr;
        settings->saveIfNeeded();
        settings = nullptr;
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        lookAndFeel = nullptr;
    }

    void systemRequestedQuit() override
    {
        const bool restarting = std::exchange (restartRequested, false);
        if (mainWindow == nullptr || document == nullptr)
        {
            quit();
            return;
        }

       #if JUCE_MAC
        // Take the request first: an install quit stopped below must not turn the next ordinary quit into one.
        const bool installing = Updater::takeInstallRequest() && ! restarting;
        if (auto* modal = juce::Component::getCurrentlyModalComponent())
        {
            activateMacWindow (*modal);
            return;
        }
        // AppKit cancels this quit when we return without calling quit(). Do
        // not open a second save path over the install question or file panel.
        if (mainWindow->getMainComponent().isUpdateSavePending())
            return;
       #else
        constexpr bool installing = false;
       #endif
        if (document->isDirty())
            showWindow();   // the question below must be seen, also from the tray

        mainWindow->getMainComponent().secureBeforeQuit ([restarting]
        {
            // This continuation runs only after any save/quit question has succeeded. Cancellation leaves
            // control live. No remote edit can slip between confirmed quit and shutdown's final save.
            if (auto* app = dynamic_cast<LiveMixApplication*> (juce::JUCEApplication::getInstance()))
            {
                if (restarting && ! launchRestart (app->safeMode))
                {
                   #if JUCE_MAC
                    app->document->restoreDiscardedChangesAfterQuitAborted();
                   #endif
                    app->mainWindow->getMainComponent().setStartupNote (tr ("LiveMix를 다시 시작하지 못했습니다."), true, false);
                    return;
                }
                if (app->controlServer != nullptr)
                    app->controlServer->beginShutdown();
                app->quit();
            }
        }, installing);
       #if JUCE_MAC
        // A recording or an unpolled plugin edit can also have opened a save question.
        if (auto* modal = juce::Component::getCurrentlyModalComponent())
            activateMacWindow (*modal);
       #endif
    }

    void anotherInstanceStarted (const juce::String& commandLine) override
    {
        if (scanWorker != nullptr || PluginScanWorker::isWorkerCommandLine (commandLine)) return;
       #if JUCE_MAC
        if (mainWindow == nullptr)
        {
            startupFiles.add (commandLine);
            return;
        }
       #endif
        if (mainWindow != nullptr)
        {
            showWindow();
            mainWindow->getMainComponent().openFromCommandLine (commandLine);

            if (auto* modal = juce::Component::getCurrentlyModalComponent())
                modal->toFront (true);   // a question that was open stays in front of the window that just came forward
        }
    }

    void showWindow()
    {
        if (mainWindow == nullptr)
            return;

        mainWindow->setVisible (true);
        mainWindow->setMinimised (false);
       #if JUCE_MAC
        activateMacWindow (*mainWindow);
        if (auto* modal = juce::Component::getCurrentlyModalComponent())
            modal->toFront (true);
       #else
        mainWindow->toFront (true);
       #endif
    }

    void hideToTray()
    {
        if (mainWindow != nullptr)
            mainWindow->setVisible (false);
    }

    void toggleWindow()
    {
       #if JUCE_MAC
        if (mainWindow != nullptr && macWindowIsShowing (*mainWindow))
       #else
        if (mainWindow != nullptr && mainWindow->isVisible() && ! mainWindow->isMinimised())
       #endif
            hideToTray();
        else
            showWindow();
    }

    class MainWindow : public juce::DocumentWindow,
                       private juce::AsyncUpdater
    {
    public:
        MainWindow (LiveMixApplication& a, MixDocument& document, LiveMixSettings& settings)
            : DocumentWindow ("LiveMix", Palette::background, DocumentWindow::allButtons), app (a), prefs (settings)
        {
            setUsingNativeTitleBar (true);
            setResizable (true, false);
            updateDisplayBounds (false);   // before the content: its corner grip takes this constrainer
            auto* content = new MainComponent (document, settings);
            mainComponent = content;
            setContentOwned (content, true);
            addKeyListener (content);   // Ctrl+S / Ctrl+Shift+S / Ctrl+N from anywhere in the window

            const auto& displays = juce::Desktop::getInstance().getDisplays();

            const auto frame = getPeer() != nullptr ? getPeer()->getFrameSize() : juce::BorderSize<int> (31, 8, 8, 8);   // the native title bar and borders sit outside the bounds

            if (! restoreWindowStateFromString (settings.getWindowState()))
            {
                // the first window fits the screen it opens on, frame included (a portrait or a small monitor gets a smaller one)
                const auto screen = displays.getPrimaryDisplay() != nullptr ? displays.getPrimaryDisplay()->userBounds.toNearestInt() : juce::Rectangle<int> (0, 0, 1920, 1080);
                centreWithSize (juce::jmin (1440, screen.getWidth() - frame.getLeftAndRight() - 24), juce::jmin (900, screen.getHeight() - frame.getTopAndBottom() - 24));
            }

            updateDisplayBounds (true);   // keep the restored outer bounds on their display, with the current limits

            setVisible (true);
            document.onValueChanged = [this, original = document.onValueChanged, &document]
            {
                if (original)
                    original();

                setName ("LiveMix - " + document.getDisplayName() + (document.isDirty() ? " *" : ""));
            };
            setName ("LiveMix - " + document.getDisplayName());
        }

        ~MainWindow() override
        {
            cancelPendingUpdate();
            if (mainComponent != nullptr)
                removeKeyListener (mainComponent);   // before the content goes
        }

        MainComponent& getMainComponent() { return *mainComponent; }

        void moved() override
        {
            DocumentWindow::moved();
            triggerAsyncUpdate();
        }

        void resized() override
        {
            DocumentWindow::resized();
            triggerAsyncUpdate();
        }

        void parentSizeChanged() override
        {
            DocumentWindow::parentSizeChanged();
            triggerAsyncUpdate();
        }

        void closeButtonPressed() override
        {
            if (! prefs.getCloseAsk())
            {
                if (prefs.getCloseToTray())
                    app.hideToTray();
                else
                    juce::JUCEApplication::getInstance()->systemRequestedQuit();

                return;
            }

            // 3 buttons: JUCE returns 1 for the first (종료), 2 for the second (트레이로), 0 for the third (취소)
            juce::Component::SafePointer<MainWindow> safe (this);
            juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                              .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                              .withTitle (tr ("LiveMix 닫기"))
               #if JUCE_MAC
                                              .withMessage (tr ("종료할까요, 메뉴 막대로 보낼까요?\n\n메뉴 막대에 있어도 소리와 뮤트그룹 핫키는 계속 동작합니다. (설정에서 '닫을 때 물어보기'를 끄면 이 창 없이 바로 처리합니다)"))
                                              .withButton (tr ("종료"))
                                              .withButton (tr ("메뉴 막대로"))
               #else
                                              .withMessage (tr ("종료할까요, 트레이로 보낼까요?\n\n트레이에 있어도 소리와 뮤트그룹 핫키는 계속 동작합니다. (설정에서 '닫을 때 물어보기'를 끄면 이 창 없이 바로 처리합니다)"))
                                              .withButton (tr ("종료"))
                                              .withButton (tr ("트레이로"))
               #endif
                                              .withButton (tr ("취소")),
                                          [safe] (int result)
            {
                if (safe == nullptr)
                    return;

                if (result == 1)
                    juce::JUCEApplication::getInstance()->systemRequestedQuit();   // 종료
                else if (result == 2)
                    safe->app.hideToTray();                                        // 트레이로
                // 0 = 취소: the window stays
            });
        }

        void minimiseButtonPressed() override
        {
            if (prefs.getMinimiseToTray())
                app.hideToTray();
            else
                setMinimised (true);
        }

        void minimisationStateChanged (bool isNowMinimised) override
        {
            if (! isNowMinimised)
                updateDisplayBounds (true);

            // the native title bar's minimise button never reaches minimiseButtonPressed(): the window is already
            // minimised when this arrives, so it goes to the tray from here (not inside the peer's callback)
            if (isNowMinimised && prefs.getMinimiseToTray())
                juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainWindow> (this)]
                {
                    if (safe != nullptr && safe->isMinimised())
                        safe->app.hideToTray();
                });
        }

    private:
        void handleAsyncUpdate() override { updateDisplayBounds (false); }

        void updateDisplayBounds (bool fitWindow)
        {
            const auto frame = getPeer() != nullptr ? getPeer()->getFrameSize() : juce::BorderSize<int> (31, 8, 8, 8);
            const auto& displays = juce::Desktop::getInstance().getDisplays();
            const auto* display = displays.getDisplayForRect (frame.addedTo (getBounds()));
            const auto screen = display != nullptr ? display->userBounds.getLargestIntegerWithin() : juce::Rectangle<int> (0, 0, 1920, 1080);

            const int minimumHeight = juce::jmin (600, screen.getHeight() - 24);
            if (getConstrainer() == nullptr || getConstrainer()->getMinimumWidth() != 420
                || getConstrainer()->getMinimumHeight() != minimumHeight)
                setResizeLimits (420, minimumHeight, 10000, 10000);

            // only at start-up and when restored: moving or resizing (a drag onto another monitor included) only
            // updates the limits, so the window never jumps under the mouse
            auto framed = frame.addedTo (getBounds());
            if (fitWindow && ! isFullScreen() && ! isMinimised())
            {
                framed = framed.withSize (juce::jmin (framed.getWidth(), screen.getWidth()),
                                          juce::jmin (framed.getHeight(), screen.getHeight())).constrainedWithin (screen);
                setBounds (frame.subtractedFrom (framed));
            }
        }

        LiveMixApplication& app;
        LiveMixSettings& prefs;
        MainComponent* mainComponent = nullptr;
        juce::NativeScaleFactorNotifier scaleNotifier { this, [this] (float) { triggerAsyncUpdate(); } };
    };

private:
    void trayMenu (int item)
    {
        switch (item)
        {
            case 1: showWindow(); break;
            case 7: toggleWindow(); break;
            case 2: if (document != nullptr) document->setAllChannelsOn (true); break;
            case 3: if (document != nullptr) document->setAllChannelsOn (false); break;
            case 5: if (mainWindow != nullptr) mainWindow->getMainComponent().toggleMuteGroup (MuteGroups::Group::mic); break;
            case 6: if (mainWindow != nullptr) mainWindow->getMainComponent().toggleMuteGroup (MuteGroups::Group::fx); break;
            case 4: systemRequestedQuit(); break;
            default: break;
        }
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (mainWindow != nullptr)
            mainWindow->getMainComponent().deviceChanged();
    }

    void timerCallback() override
    {
        // the update check: once 20 s after the launch, then daily
        const auto now = juce::Time::getCurrentTime();

        if (lastQuietCheck == juce::Time() ? (now - launchedAt).inSeconds() >= 20.0 : (now - lastQuietCheck).inHours() >= 24.0)
        {
            lastQuietCheck = now;
            Updater::checkQuietly();
        }
    }

    std::unique_ptr<PluginScanWorker> scanWorker;
    std::unique_ptr<LiveMixLookAndFeel> lookAndFeel;
    std::unique_ptr<LiveMixSettings> settings;
    std::unique_ptr<MixEngine> engine;
    std::unique_ptr<collab::CollabSession> collabSession;
    std::unique_ptr<MixDocument> document;
    std::unique_ptr<MainWindow> mainWindow;
    std::unique_ptr<ControlServer> controlServer;
    std::unique_ptr<TrayIcon> tray;
    juce::Time launchedAt, lastQuietCheck;
    SessionFiles startupFiles;
    bool safeMode = false;
    bool restartRequested = false, restartParentWaited = false;
};

} // namespace gocue::livemix

START_JUCE_APPLICATION (gocue::livemix::LiveMixApplication)
