#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace gocue::livemix
{

/** System-wide hotkeys (RegisterHotKey or RegisterEventHotKey): they fire whatever has the focus, the window minimised or in the
    tray included. A registered key no longer reaches other programs while LiveMix runs, so the settings only take
    keys that make sense for that (F keys, the number pad, or a letter / digit with a modifier). */
class GlobalHotkeys
{
public:
    GlobalHotkeys();
    ~GlobalHotkeys();

    /** Registers 'key' under 'id' (replacing what that id had). False, with the reason, when the key cannot be a
        system-wide hotkey or the OS refuses it (another program holds it). An invalid key clears the id. */
    bool set (int id, const juce::KeyPress& key, juce::String& error);
    void clear (int id);

    /** Message thread. */
    std::function<void (int id)> onHotkey;

    //==============================================================================
    /** The Windows modifier flags and virtual key for a JUCE key; false when it cannot be a system-wide hotkey. */
    static bool toWindowsHotkey (const juce::KeyPress& key, unsigned int& modifiers, unsigned int& virtualKey);

   #if JUCE_MAC
    static bool toMacHotkey (const juce::KeyPress&, unsigned int& modifiers, unsigned int& virtualKey);
    static juce::KeyPress fromMacKeyCode (const juce::KeyPress&, unsigned int virtualKey);
    static juce::KeyPress physicalKey (const juce::KeyPress&);
    static bool isKeypadEnter();
    static juce::String displayName (const juce::String& description);
   #endif

    /** Why 'key' is not accepted as a global hotkey (a bare letter or digit would hijack typing everywhere; an
        unmappable key), or an empty string when it is fine. */
    static juce::String reasonToRefuse (const juce::KeyPress& key);

    /** The key pressed, the number pad told apart from the top row. With Ctrl or Alt held Windows sends no character
        for a number pad digit, and JUCE then names the key after the character its virtual key maps to: Alt + numpad 9
        arrives as alt + '9', the top row's 9, a hotkey the number pad never fires (user report, 2026-12-02). When the
        digit is down on the number pad and not on the top row, this gives the number pad key back. 'isDown' says
        whether a virtual key is held; left empty it reads the keyboard state of the key message being handled
        (GetKeyState), so call it from keyPressed(). */
    static juce::KeyPress withNumberPad (const juce::KeyPress& key, const std::function<bool (int virtualKey)>& isDown = {});

private:
   #if JUCE_MAC
    static juce::String registrationError (int status, bool duplicate);
   #endif
    class Window;
    std::unique_ptr<Window> window;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlobalHotkeys)
};

} // namespace gocue::livemix
