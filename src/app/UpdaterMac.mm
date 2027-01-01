#include "app/Updater.h"

#import <AppKit/AppKit.h>
#import <DiskArbitration/DiskArbitration.h>
#import <Sparkle/Sparkle.h>

namespace
{
enum class InstallState { idle, asking, approved, relaunching, quitting };
using UpdateReply = void (^)(SPUUserUpdateChoice);

bool needsMove (NSURL* bundle)
{
    if ([bundle.pathComponents containsObject:@"AppTranslocation"])
        return true;

    // A mounted image can be writable. Conversely a normal external disk
    // under /Volumes is a legitimate place to keep the app.
    NSURL* volume = nil;
    if (! [bundle getResourceValue:&volume forKey:NSURLVolumeURLKey error:nil] || volume == nil)
        return false;

    DASessionRef session = DASessionCreate (nullptr);
    if (session == nullptr)
        return false;
    DADiskRef disk = DADiskCreateFromVolumePath (nullptr, session, (__bridge CFURLRef) volume);
    CFRelease (session);
    if (disk == nullptr)
        return false;

    NSDictionary* info = CFBridgingRelease (DADiskCopyDescription (disk));
    CFRelease (disk);
    return [info[(__bridge NSString*) kDADiskDescriptionDeviceModelKey] isEqualToString:@"Disk Image"];
}
}

// SPUUserDriver runs on the main thread. Keep Sparkle's UI and wrap only the
// choices that can immediately send a quit event (including a resumed install).
@interface LMUpdateDriver : SPUStandardUserDriver <SPUUpdaterDelegate, SPUStandardUserDriverDelegate>
{
@public
    gocue::Updater::Callbacks callbacks;
    InstallState installState;
}
@end

@implementation LMUpdateDriver

- (NSString*)feedURLStringForUpdater:(SPUUpdater*)updater
{
    // Do not let a previously saved feed override this build's feed.
    return @GOCUE_APPCAST_URL;
}

- (void)prepareInstallation:(UpdateReply)reply
{
    if (! callbacks.prepareForInstall)
    {
        reply (SPUUserUpdateChoiceSkip);
        return;
    }
    // At the ready prompt, Dismiss can still install at the next ordinary
    // quit. Skip cancels the pending installation.
    installState = InstallState::asking;
    __weak LMUpdateDriver* weakDriver = self;
    callbacks.prepareForInstall ([weakDriver, reply] (bool proceed)
    {
        LMUpdateDriver* driver = weakDriver;
        if (driver == nil || driver->installState != InstallState::asking)
            return;
        driver->installState = proceed ? InstallState::approved : InstallState::idle;
        reply (proceed ? SPUUserUpdateChoiceInstall : SPUUserUpdateChoiceSkip);
    });
}

- (UpdateReply)askingBeforeInstall:(UpdateReply)reply
{
    __weak LMUpdateDriver* weakDriver = self;
    return ^(SPUUserUpdateChoice choice)
    {
        if (choice == SPUUserUpdateChoiceInstall)
            [weakDriver prepareInstallation:reply];
        else
            reply (choice);
    };
}

- (void)showReadyToInstallAndRelaunch:(UpdateReply)reply
{
    [super showReadyToInstallAndRelaunch:[self askingBeforeInstall:reply]];
}

- (void)showUpdateFoundWithAppcastItem:(SUAppcastItem*)item state:(SPUUserUpdateState*)state
                                reply:(UpdateReply)reply
{
    // A normal offer just starts a download. Only an already installing
    // update can go straight from this choice to relaunch.
    [super showUpdateFoundWithAppcastItem:item state:state
                                   reply:state.stage == SPUUserUpdateStageInstalling ? [self askingBeforeInstall:reply] : reply];
}

// Sparkle keeps an offer found by the quiet check until the app is next activated.
// The click that brings LiveMix back then raises the mixer window over the offer, so
// show it here: at once while LiveMix is in front, otherwise just after that click.
- (BOOL)supportsGentleScheduledUpdateReminders
{
    return YES;
}

- (BOOL)standardUserDriverShouldHandleShowingScheduledUpdate:(SUAppcastItem*)item andInImmediateFocus:(BOOL)immediateFocus
{
    return immediateFocus;
}

- (void)standardUserDriverWillHandleShowingUpdate:(BOOL)handledBySparkle forUpdate:(SUAppcastItem*)item
                                            state:(SPUUserUpdateState*)state
{
    if (! handledBySparkle)
        [self showOffer];
}

- (void)showOffer
{
    if (NSApp.active)
        [self showUpdateInFocus];
    else
        [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(appReturned:)
                                                   name:NSApplicationDidBecomeActiveNotification object:NSApp];
}

- (void)appReturned:(NSNotification*)notification
{
    [NSNotificationCenter.defaultCenter removeObserver:self name:NSApplicationDidBecomeActiveNotification object:NSApp];
    [self performSelector:@selector(showOffer) withObject:nil afterDelay:0.3];
}

- (void)updaterWillRelaunchApplication:(SPUUpdater*)updater
{
    // Sparkle sends the quit event. Do not quit from here or on willInstallUpdate:
    // the installer can still fail and the user can still cancel termination.
    if (installState == InstallState::approved)
        installState = InstallState::relaunching;
}

- (void)updater:(SPUUpdater*)updater didAbortWithError:(NSError*)error
{
    installState = InstallState::idle;
}

- (void)dismissUpdateInstallation
{
    installState = InstallState::idle;
    [super dismissUpdateInstallation];
}

@end

namespace gocue
{
namespace
{
    SPUUpdater* updater;
    LMUpdateDriver* driver;
    std::function<void()> moveNotice;
}

bool Updater::isAvailable()
{
    return moveNotice || updater.canCheckForUpdates;
}

void Updater::initialise (const juce::String&, const juce::String&, const juce::String&,
                          Callbacks callbacks, const juce::String&, const juce::String&)
{
    if (updater != nil || moveNotice || ! callbacks.prepareForInstall)
        return;

    NSBundle* bundle = NSBundle.mainBundle;
    if (getAppcastUrl().isEmpty() || ! [@GOCUE_EDDSA_PUBLIC_KEY length]
        || ! [[bundle objectForInfoDictionaryKey:@"SUFeedURL"] isEqualToString:@GOCUE_APPCAST_URL]
        || ! [[bundle objectForInfoDictionaryKey:@"SUPublicEDKey"] isEqualToString:@GOCUE_EDDSA_PUBLIC_KEY])
        return;

    // Check before starting even the first update cycle. Sparkle would
    // otherwise present its own read-only volume alert.
    if (needsMove (bundle.bundleURL))
    {
        moveNotice = std::move (callbacks.showMoveNotice);
        return;
    }

    LMUpdateDriver* created = [LMUpdateDriver alloc];
    driver = [created initWithHostBundle:bundle delegate:created];
    driver->callbacks = std::move (callbacks);
    updater = [[SPUUpdater alloc] initWithHostBundle:bundle applicationBundle:bundle userDriver:driver delegate:driver];
    NSError* error = nil;
    if (! [updater startUpdater:&error])
    {
        juce::Logger::writeToLog ("Sparkle: " + juce::String::fromUTF8 (error.localizedDescription.UTF8String));
        shutdown();
    }
}

void Updater::checkForUpdatesWithUI()
{
    if (moveNotice)
        moveNotice();
    else if (updater.canCheckForUpdates)
        [updater checkForUpdates];
}

void Updater::checkQuietly()
{
    if (moveNotice)
        moveNotice();
    else if (updater != nil && ! updater.sessionInProgress)
        [updater checkForUpdatesInBackground];
}

bool Updater::takeInstallRequest()
{
    if (driver == nil || driver->installState != InstallState::relaunching)
        return false;
    driver->installState = InstallState::quitting;
    return true;
}

bool Updater::confirmInstallQuit()
{
    // didAbortWithError: and dismissUpdateInstallation invalidate a pending quit.
    if (driver == nil || driver->installState != InstallState::quitting)
        return false;
    driver->installState = InstallState::idle;
    return true;
}

void Updater::shutdown()
{
    moveNotice = {};
    if (driver != nil)
    {
        driver->installState = InstallState::idle;
        driver->callbacks = {};
        if (updater.sessionInProgress)
            [driver dismissUpdateInstallation];
    }
    updater = nil;
    driver = nil;
}
} // namespace gocue
