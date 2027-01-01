#pragma once
#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <winsock2.h>
 #include <windows.h>
#else
 #include <CoreFoundation/CoreFoundation.h>
 #include <cstdlib>
#endif
#include <juce_core/juce_core.h>

namespace gocue::tests::collabtest
{
inline void dispatchMessages (int count)
{
   #if JUCE_WINDOWS
    MSG message {};
    for (int n = 0; n < count && PeekMessageW (&message, nullptr, 0, 0, PM_REMOVE); ++n)
    {
        TranslateMessage (&message); DispatchMessageW (&message);
    }
   #else
    for (int n = 0; n < count; ++n)
        if (CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0, true) != kCFRunLoopRunHandledSource) break;
   #endif
}

inline void setEnvironment (const char* key, const juce::String& value)
{
   #if JUCE_WINDOWS
    SetEnvironmentVariableW (juce::String (key).toWideCharPointer(), value.isEmpty() ? nullptr : value.toWideCharPointer());
   #else
    if (value.isEmpty()) unsetenv (key);
    else setenv (key, value.toRawUTF8(), 1);
   #endif
}
}
