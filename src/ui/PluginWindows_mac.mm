#include "ui/PluginWindows.h"

#import <AppKit/AppKit.h>

namespace gocue
{
namespace
{
    NSWindow* editorWindow (const PluginEditorWindow& editor)
    {
        // setResizable may replace the peer. JUCE's native handle is the final peer's view.
        if (auto* peer = editor.getPeer())
            return [(__bridge NSView*) peer->getNativeHandle() window];
        return nil;
    }
}

void PluginEditorWindow::orderFrontOnMac (bool focusIfActive)
{
    // External control may also request the non-activating fallback during restore.
    if (raiseAfterRestore)
        return;

    auto* window = editorWindow (*this);
    if (window.miniaturized)
    {
        raiseAfterRestore = true;
        [window deminiaturize:nil];
    }
    else if (focusIfActive && NSApp.active)
        toFront (true);
    else
        [window orderFrontRegardless];
}

void PluginEditorWindow::visibilityChanged()
{
    juce::DocumentWindow::visibilityChanged();
    // Restore finishes asynchronously. JUCE's normal ordering runs first and
    // puts an inactive window behind the active app, even if raised earlier.
    if (raiseAfterRestore && isShowing())
    {
        raiseAfterRestore = false;
        [editorWindow (*this) orderFrontRegardless];
    }
}

bool PluginEditorWindow::isInFrontOnMac() const
{
    auto* window = editorWindow (*this);
    if (! window.visible || window.miniaturized)
        return false;

    if (NSApp.active)
    {
        for (auto* key = NSApp.keyWindow; key != nil; key = key.parentWindow)
            if (key == window)
                return true;
        return false;
    }

    // orderFrontRegardless doesn't activate the app. Occlusion state alone counts even
    // a sliver of the editor as visible. Stay inside the screen and rounded corners.
    const auto area = NSIntersectionRect (window.frame, window.screen.visibleFrame);
    if (NSIsEmptyRect (area))
        return false;

    const auto bounds = NSInsetRect (area, std::min (10.0, NSWidth (area) / 4),
                                         std::min (10.0, NSHeight (area) / 4));
    const auto isOnTop = [number = window.windowNumber] (NSPoint point)
    {
        return [NSWindow windowNumberAtPoint:point belowWindowWithWindowNumber:0] == number;
    };
    const auto centre = NSMakePoint (NSMidX (bounds), NSMidY (bounds));
    if (! isOnTop (centre))
        return false;

    // Subdivide each half so a window can cover controls between the centre and
    // either edge. Small editors still need only the original nine points.
    const auto stepsPerHalf = [] (CGFloat length)
    {
        constexpr CGFloat maxGap = 160.0;
        return std::max (1, (int) std::ceil (length / (2 * maxGap)));
    };
    const auto nx = stepsPerHalf (NSWidth (bounds)), ny = stepsPerHalf (NSHeight (bounds));
    const auto dx = NSWidth (bounds) / (2 * nx), dy = NSHeight (bounds) / (2 * ny);
    for (int y = -ny; y <= ny; ++y)
        for (int x = -nx; x <= nx; ++x)
            if ((x != 0 || y != 0) && ! isOnTop (NSMakePoint (centre.x + x * dx, centre.y + y * dy)))
                return false;
    return true;
}
} // namespace gocue
