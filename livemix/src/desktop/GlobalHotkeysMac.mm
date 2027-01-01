#include "GlobalHotkeys.h"
#import <AppKit/AppKit.h>
#include <Carbon/Carbon.h>
#include <map>
#include <utility>

namespace gocue::livemix
{
namespace
{
    // Virtual key codes are positions, independent of the active input method.
    using Key = juce::KeyPress;
    const struct Mapping { int key; UInt32 position; } positions[] {
        { 'A', kVK_ANSI_A }, { 'B', kVK_ANSI_B }, { 'C', kVK_ANSI_C }, { 'D', kVK_ANSI_D },
        { 'E', kVK_ANSI_E }, { 'F', kVK_ANSI_F }, { 'G', kVK_ANSI_G }, { 'H', kVK_ANSI_H },
        { 'I', kVK_ANSI_I }, { 'J', kVK_ANSI_J }, { 'K', kVK_ANSI_K }, { 'L', kVK_ANSI_L },
        { 'M', kVK_ANSI_M }, { 'N', kVK_ANSI_N }, { 'O', kVK_ANSI_O }, { 'P', kVK_ANSI_P },
        { 'Q', kVK_ANSI_Q }, { 'R', kVK_ANSI_R }, { 'S', kVK_ANSI_S }, { 'T', kVK_ANSI_T },
        { 'U', kVK_ANSI_U }, { 'V', kVK_ANSI_V }, { 'W', kVK_ANSI_W }, { 'X', kVK_ANSI_X },
        { 'Y', kVK_ANSI_Y }, { 'Z', kVK_ANSI_Z }, { '0', kVK_ANSI_0 }, { '1', kVK_ANSI_1 },
        { '2', kVK_ANSI_2 }, { '3', kVK_ANSI_3 }, { '4', kVK_ANSI_4 }, { '5', kVK_ANSI_5 },
        { '6', kVK_ANSI_6 }, { '7', kVK_ANSI_7 }, { '8', kVK_ANSI_8 }, { '9', kVK_ANSI_9 },
        { Key::spaceKey, kVK_Space },
        { Key::numberPad0, kVK_ANSI_Keypad0 }, { Key::numberPad1, kVK_ANSI_Keypad1 },
        { Key::numberPad2, kVK_ANSI_Keypad2 }, { Key::numberPad3, kVK_ANSI_Keypad3 },
        { Key::numberPad4, kVK_ANSI_Keypad4 }, { Key::numberPad5, kVK_ANSI_Keypad5 },
        { Key::numberPad6, kVK_ANSI_Keypad6 }, { Key::numberPad7, kVK_ANSI_Keypad7 },
        { Key::numberPad8, kVK_ANSI_Keypad8 }, { Key::numberPad9, kVK_ANSI_Keypad9 },
        { Key::F1Key, kVK_F1 }, { Key::F2Key, kVK_F2 }, { Key::F3Key, kVK_F3 }, { Key::F4Key, kVK_F4 },
        { Key::F5Key, kVK_F5 }, { Key::F6Key, kVK_F6 }, { Key::F7Key, kVK_F7 }, { Key::F8Key, kVK_F8 },
        { Key::F9Key, kVK_F9 }, { Key::F10Key, kVK_F10 }, { Key::F11Key, kVK_F11 }, { Key::F12Key, kVK_F12 },
        { Key::F13Key, kVK_F13 }, { Key::F14Key, kVK_F14 }, { Key::F15Key, kVK_F15 }, { Key::F16Key, kVK_F16 },
        { Key::F17Key, kVK_F17 }, { Key::F18Key, kVK_F18 }, { Key::F19Key, kVK_F19 }, { Key::F20Key, kVK_F20 }
    };
}

bool GlobalHotkeys::toMacHotkey (const Key& key, unsigned int& modifiers, unsigned int& virtualKey)
{
    const auto mods = key.getModifiers();
    modifiers = (mods.isCtrlDown() ? controlKey : 0u) | (mods.isAltDown() ? optionKey : 0u)
              | (mods.isShiftDown() ? shiftKey : 0u) | (mods.isCommandDown() ? cmdKey : 0u);
    const auto code = key.getKeyCode();
    for (auto mapping : positions)
        if (mapping.key == (code >= 'a' && code <= 'z' ? code - 'a' + 'A' : code))
        {
            virtualKey = mapping.position; // kVK_ANSI_A == 0
            return true;
        }
    return false;
}

Key GlobalHotkeys::fromMacKeyCode (const Key& key, unsigned int virtualKey)
{
    for (auto mapping : positions)
        if (mapping.position == virtualKey)
            return Key (mapping.key, key.getModifiers().withoutMouseButtons(), 0);
    return key;
}

Key GlobalHotkeys::physicalKey (const Key& key)
{
    // Only the keyDown already delivered to our focused component. In particular,
    // Shift+1 is still the number row, and a Korean consonant still names its Latin key.
    NSEvent* event = NSApp.currentEvent;
    return event.type == NSEventTypeKeyDown ? fromMacKeyCode (key, event.keyCode) : key;
}

bool GlobalHotkeys::isKeypadEnter()
{
    auto* event = NSApp.currentEvent;
    return event.type == NSEventTypeKeyDown && event.keyCode == kVK_ANSI_KeypadEnter;
}

juce::String GlobalHotkeys::displayName (const juce::String& description)
{
    const auto key = Key::createFromDescription (description);
    const auto mods = key.getModifiers();
    juce::String name;
    if (mods.isCtrlDown())    name += juce::String::charToString (0x2303);
    if (mods.isAltDown())     name += juce::String::charToString (0x2325);
    if (mods.isShiftDown())   name += juce::String::charToString (0x21e7);
    if (mods.isCommandDown()) name += juce::String::charToString (0x2318);
    return name + Key (key.getKeyCode()).getTextDescription();
}

class GlobalHotkeys::Window
{
public:
    explicit Window (GlobalHotkeys& o) : owner (o)
    {
        const EventTypeSpec events[] { { kEventClassKeyboard, kEventHotKeyPressed },
                                       { kEventClassKeyboard, kEventHotKeyReleased } };
        status = InstallApplicationEventHandler (handle, 2, events, this, &handler);
    }

    ~Window()
    {
        for (auto& pair : registered)
            UnregisterEventHotKey (pair.second.ref);
        if (handler != nullptr)
            RemoveEventHandler (handler);
    }

    OSStatus registerKey (int id, UInt32 modifiers, UInt32 code)
    {
        if (status != noErr)
            return status;

        // The Carbon id belongs to one registration, even when a settings row is rebound.
        static UInt32 nextToken = 0;
        Entry entry { ++nextToken };
        const auto result = RegisterEventHotKey (code, modifiers, { signature, entry.token },
                                                 GetApplicationEventTarget(), kEventHotKeyExclusive, &entry.ref);
        if (result == noErr)
            registered.emplace (id, entry);
        return result;
    }

    void unregisterKey (int id)
    {
        if (const auto it = registered.find (id); it != registered.end())
        {
            UnregisterEventHotKey (it->second.ref);
            registered.erase (it);
        }
    }

private:
    static OSStatus handle (EventHandlerCallRef, EventRef event, void* context)
    {
        EventHotKeyID key {};
        if (GetEventParameter (event, kEventParamDirectObject, typeEventHotKeyID, nullptr,
                               sizeof (key), nullptr, &key) != noErr || key.signature != signature)
            return eventNotHandledErr;

        auto& self = *static_cast<Window*> (context);
        for (auto& [id, entry] : self.registered)
            if (entry.token == key.id)
            {
                const bool down = GetEventKind (event) == kEventHotKeyPressed;
                if (! std::exchange (entry.down, down) && down && self.owner.onHotkey)
                    self.owner.onHotkey (id);
                return noErr;
            }
        return eventNotHandledErr;
    }

    static constexpr OSType signature = 0x4c4d484b; // LMHK
    struct Entry
    {
        UInt32 token;
        EventHotKeyRef ref = nullptr;
        bool down = false;
    };
    GlobalHotkeys& owner;
    std::map<int, Entry> registered;
    EventHandlerRef handler = nullptr;
    OSStatus status = noErr;
};

GlobalHotkeys::GlobalHotkeys() : window (std::make_unique<Window> (*this)) {}
GlobalHotkeys::~GlobalHotkeys() = default;

bool GlobalHotkeys::set (int id, const Key& key, juce::String& error)
{
    clear (id);
    error.clear();
    if (! key.isValid())
        return false;
    error = reasonToRefuse (key); // also validate restored settings before registering
    if (error.isNotEmpty())
        return false;

    unsigned int modifiers = 0, code = 0;
    toMacHotkey (key, modifiers, code);
    const auto status = window->registerKey (id, modifiers, code);
    if (status != noErr)
        error = registrationError (status, status == eventHotKeyExistsErr);
    return status == noErr;
}

void GlobalHotkeys::clear (int id) { window->unregisterKey (id); }
}
