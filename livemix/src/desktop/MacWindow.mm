#include "MacWindow.h"
#include "ui/MainComponent.h"
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>

using gocue::livemix::MainComponent;

@interface LMWindowCommands : NSObject <NSMenuItemValidation>
{
@public
    MainComponent* main;
}
@end

@implementation LMWindowCommands
- (void)reopen:(NSAppleEventDescriptor*)event reply:(NSAppleEventDescriptor*)reply
{
    juce::ignoreUnused (event, reply);
    if (auto* app = juce::JUCEApplication::getInstance())
        app->anotherInstanceStarted ({});
}

- (void)hideMixer:(id)sender
{
    juce::ignoreUnused (sender);
    main->getTopLevelComponent()->setVisible (false);
}

- (BOOL)validateMenuItem:(NSMenuItem*)item
{
    if (juce::Component::getCurrentlyModalComponent() != nullptr)
        return NO;
    if (item.action == @selector (hideMixer:))
        return gocue::livemix::macWindowIsShowing (*main);

    // Only an editor can fall back to the mixer's shortcuts. The recording
    // window and text fields retain their own responder chain.
    auto* keyWindow = NSApp.keyWindow;
    for (int i = 0; keyWindow != nil && i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
        if (auto* window = dynamic_cast<gocue::PluginEditorWindow*> (juce::TopLevelWindow::getTopLevelWindow (i)))
            if (static_cast<NSView*> (window->getWindowHandle()).window == keyWindow)
                return YES;
    return NO;
}

- (void)sessionCommand:(NSMenuItem*)item
{
    if (! [self validateMenuItem:item])
        return;
    const int flags = juce::ModifierKeys::commandModifier
                    | ((item.keyEquivalentModifierMask & NSEventModifierFlagShift) ? juce::ModifierKeys::shiftModifier : 0);
    main->keyPressed (juce::KeyPress ((int) [item.keyEquivalent characterAtIndex:0], flags, 0), nullptr);
}
@end

namespace gocue::livemix
{
namespace
{
    // JUCE's status-item dropdown dispatches through the installed main-menu model.
    // Leave the existing in-window menu intact.
    class Commands final : public juce::MenuBarModel
    {
    public:
        Commands (MainComponent& main, std::function<void (int)> onItem)
            : handler (std::move (onItem))
        {
            target->main = &main;
            setMacMainMenu (this);
            auto* menu = NSApp.mainMenu.itemArray.firstObject.submenu;
            for (NSMenuItem* item in menu.itemArray)
                if (item.action == @selector (hide:))
                {
                    item.target = target;
                    item.action = @selector (hideMixer:);
                }

            // Key equivalents reach native editors too, without monitoring key events.
            auto bind = [menu] (NSString* key, SEL action, id receiver, bool shift)
            {
                auto* item = [menu addItemWithTitle:@"" action:action keyEquivalent:key];
                item.target = receiver;
                item.keyEquivalentModifierMask = NSEventModifierFlagCommand | (shift ? NSEventModifierFlagShift : 0);
                item.hidden = YES;
                item.allowsKeyEquivalentWhenHidden = YES;
            };
            bind (@"w", @selector (performClose:), nil, false);
            bind (@"n", @selector (sessionCommand:), target, false);
            bind (@"s", @selector (sessionCommand:), target, false);
            bind (@"s", @selector (sessionCommand:), target, true);
            [NSAppleEventManager.sharedAppleEventManager setEventHandler:target andSelector:@selector (reopen:reply:)
                                                         forEventClass:kCoreEventClass andEventID:kAEReopenApplication];
        }

        ~Commands() override
        {
            [NSAppleEventManager.sharedAppleEventManager removeEventHandlerForEventClass:kCoreEventClass
                                                                             andEventID:kAEReopenApplication];
            setMacMainMenu (nullptr);
            [target release];
        }

        juce::StringArray getMenuBarNames() override { return {}; }
        juce::PopupMenu getMenuForIndex (int, const juce::String&) override { return {}; }
        void menuItemSelected (int item, int) override { handler (item); }

    private:
        LMWindowCommands* target = [[LMWindowCommands alloc] init];
        std::function<void (int)> handler;
    };
}

std::unique_ptr<juce::MenuBarModel> installMacCommands (MainComponent& main, std::function<void (int)> handler)
{
    return std::make_unique<Commands> (main, std::move (handler));
}

bool macWindowIsShowing (const juce::Component& window)
{
    // Hide Others in another application leaves JUCE's visible flags set.
    return ! NSApp.hidden && window.isShowing();
}

void activateMacWindow (juce::Component& window)
{
    if (NSApp.hidden)
        [NSApp unhideWithoutActivation];
    juce::Process::makeForegroundProcess();
    window.toFront (true);
}
}
