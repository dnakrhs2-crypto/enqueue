#include "Startup.h"
#import <AppKit/NSEvent.h>

namespace gocue::livemix
{
bool shiftHeldAtLaunch() noexcept
{
    // JUCE's realtime modifier provider isn't installed until the first peer.
    return ([NSEvent modifierFlags] & NSEventModifierFlagShift) != 0;
}
}
