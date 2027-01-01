#pragma once
#include "app/UiTranslation.h"
#include "audio/PluginScan.h"

namespace gocue
{
/** JUCE's PluginListComponent has a private scanFinished() that reports every empty
    result as a failed load. Use the same folder and progress controls, with the
    worker's actual outcomes for the summary shared by both plugin managers. */
class PluginScanListComponent final : public juce::Component, private juce::ThreadWithProgressWindow
{
public:
    PluginScanListComponent (juce::AudioPluginFormatManager&, juce::KnownPluginList& list,
                             const juce::File& crashMarker, PluginScanCoordinator& c,
                             juce::String title, juce::PropertiesFile* properties = nullptr)
        : ThreadWithProgressWindow (title, true, true, 60000, {}, this),
          known (list), marker (crashMarker), coordinator (c), prefs (properties)
    {
        juce::PluginDirectoryScanner::applyBlacklistingsFromDeadMansPedal (known, marker);
        if (marker != juce::File()) marker.deleteFile();
        // The folder chooser uses Return to start. The progress dialog only cancels on Escape.
        auto* cancel = getAlertWindow()->getButton (0);
        cancel->clearShortcuts();
        cancel->addShortcut (juce::KeyPress (juce::KeyPress::escapeKey));
    }

    ~PluginScanListComponent() override
    {
        coordinator.cancel();
        stopThread (-1);
    }

    bool isScanning() const noexcept { return scanning; }
    std::optional<int> getEffectCount() const { return completedCount; }
   #if JUCE_MAC
    /** Called only once the folder chooser and any broad-path warning are accepted. */
    std::function<void()> onScanStart;
   #endif

    void scanFor (juce::AudioPluginFormat& format, const juce::StringArray& files = {},
                  const juce::File& additionalFolder = {})
    {
        if (scanning) return;
        scanning = true;
       #if ! JUCE_MAC
        completedCount.reset();
       #endif
        current = &format;
        targets = files;
        auto path = format.getDefaultLocationsToSearch();
        if (! files.isEmpty() || path.getNumPaths() == 0)
        {
            startScan (path);
            return;
        }

        if (prefs != nullptr) path = juce::PluginListComponent::getLastSearchPath (*prefs, format);
        if (additionalFolder.isDirectory()) path.addIfNotAlreadyThere (additionalFolder);
        paths.setSize (500, 300);
        paths.setPath (path);
        chooser = std::make_unique<juce::AlertWindow> (TRANS ("Select folders to scan..."), juce::String(),
                                                      juce::MessageBoxIconType::NoIcon, this);
        chooser->addCustomComponent (&paths);
        chooser->addButton (TRANS ("Scan"), 1, juce::KeyPress (juce::KeyPress::returnKey));
        chooser->addButton (TRANS ("Cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<PluginScanListComponent> safe (this);
        chooser->enterModalState (true, juce::ModalCallbackFunction::create ([safe] (int result)
        {
            if (safe == nullptr) return;
            safe->chooser.reset();
            if (result == 0) safe->scanning = false;
            else safe->confirmPaths();
        }));
    }

private:
    // Preserve JUCE's warning before searching a drive or a broad system/user directory.
    void confirmPaths()
    {
        juce::Array<juce::File> roots;
        juce::File::findFileSystemRoots (roots);
        const auto path = paths.getPath();
        for (int i = 0; i < path.getNumPaths(); ++i)
        {
            const auto folder = path[i];
            bool broad = roots.contains (folder);
            for (const auto location : { juce::File::globalApplicationsDirectory, juce::File::userHomeDirectory,
                                         juce::File::userDocumentsDirectory, juce::File::userDesktopDirectory,
                                         juce::File::tempDirectory, juce::File::userMusicDirectory,
                                         juce::File::userMoviesDirectory, juce::File::userPicturesDirectory })
            {
                const auto special = juce::File::getSpecialLocation (location);
                broad = broad || special == folder || special.isAChildOf (folder);
            }
            if (! broad) continue;
            auto warning = juce::MessageBoxOptions::makeOptionsOkCancel (juce::MessageBoxIconType::WarningIcon,
                TRANS ("Plugin Scanning"),
                TRANS ("If you choose to scan folders that contain non-plugin files, then scanning may take a long time, and can cause crashes when attempting to load unsuitable files.")
                    + juce::newLine + TRANS ("Are you sure you want to scan the folder \"XYZ\"?").replace ("XYZ", folder.getFullPathName()),
                TRANS ("Scan"));
            juce::Component::SafePointer<PluginScanListComponent> safe (this);
            message = juce::AlertWindow::showScopedAsync (warning, [safe, path] (int result)
            {
                if (safe == nullptr) return;
                if (result == 0) safe->scanning = false;
                else safe->startScan (path);
            });
            return;
        }
        startScan (path);
    }

    void startScan (juce::FileSearchPath path)
    {
       #if JUCE_MAC
        completedCount.reset();
        if (onScanStart) onScanStart();
       #endif
        if (targets.isEmpty())
        {
            if (prefs != nullptr)
            {
                juce::PluginListComponent::setLastSearchPath (*prefs, *current, path);
                prefs->saveIfNeeded();
            }
            path.removeRedundantPaths();
            targets = current->searchPathsForPlugins (path, true, false);
        }
        targets.removeDuplicates (true);
        setProgress (0);
        setStatusMessage (sharedTr ("플러그인을 찾는 중입니다."));
        launchThread();
    }

    void run() override
    {
        effectCount = coordinator.scanFiles (known, *current, targets, marker, [this] (double fraction, const juce::String& file)
        {
            setProgress (fraction);
            setStatusMessage (TRANS ("Testing") + ":\n\n" + file);
        });
    }

    void threadComplete (bool cancelled) override
    {
        using Outcome = PluginScanCoordinator::Outcome;
        juce::StringArray fatal, failed, warnings;
        for (const auto& result : coordinator.getResults())
        {
            if (result.outcome == Outcome::cancelled)
                cancelled = true;
            else if (result.outcome != Outcome::completed)
                fatal.add (juce::File (result.file).getFileName());
            else if (result.numTypes == 0)
                failed.add (juce::File (result.file).getFileName());
        }
        if (! cancelled) completedCount = effectCount;
        scanning = false;
        if (! fatal.isEmpty())
            warnings.add (TRANS ("The following files encountered fatal errors during validation") + ":\n\n" + fatal.joinIntoString (", "));
        if (! failed.isEmpty())
            warnings.add (TRANS ("The following files appeared to be plugin files, but failed to load correctly") + ":\n\n" + failed.joinIntoString (", "));
        if (! warnings.isEmpty())
            message = juce::AlertWindow::showScopedAsync (juce::MessageBoxOptions::makeOptionsOk (
                juce::MessageBoxIconType::InfoIcon, TRANS ("Scan complete"), warnings.joinIntoString ("\n\n")), nullptr);
    }

    juce::KnownPluginList& known;
    juce::File marker;
    PluginScanCoordinator& coordinator;
    juce::PropertiesFile* prefs;
    juce::AudioPluginFormat* current = nullptr;
    juce::StringArray targets;
    juce::FileSearchPathListComponent paths;
    std::unique_ptr<juce::AlertWindow> chooser;
    juce::ScopedMessageBox message;
    bool scanning = false;
    int effectCount = 0;
    std::optional<int> completedCount;
};
} // namespace gocue
