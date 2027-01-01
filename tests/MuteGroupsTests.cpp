#include "GlobalHotkeys.h"
#include "MixDocument.h"
#include "MixEngine.h"
#include "MuteGroups.h"
#include "ui/Widgets.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <map>
#include <set>

namespace gocue::livemix
{

/** The mute groups: the hotkey mapping, the session marks, and the engine's behaviour when a group is muted. */
class MuteGroupsTests : public juce::UnitTest
{
public:
    MuteGroupsTests() : juce::UnitTest ("LiveMix mute groups", "LiveMix") {}

    static constexpr double sampleRate = 48000.0;
    static constexpr int blockSize = 256;
    static constexpr int numIns = 4, numOuts = 4;

    struct Io
    {
        juce::AudioBuffer<float> in { numIns, blockSize }, out { numOuts, blockSize };

        void setInput (int channel, float value) { juce::FloatVectorOperations::fill (in.getWritePointer (channel), value, blockSize); }
        float last (int channel) const { return out.getSample (channel, blockSize - 1); }
    };

    static void render (MixEngine& engine, Io& io, int blocks = 1)
    {
        for (int i = 0; i < blocks; ++i)
            engine.renderBlock (io.in.getArrayOfReadPointers(), numIns, io.out.getArrayOfWritePointers(), numOuts, blockSize);
    }

    void runTest() override
    {
        beginTest ("a global hotkey: F keys and the number pad stand alone, letters and digits need a modifier, the rest is refused");
        {
            unsigned int mods = 0, vk = 0;
            expect (GlobalHotkeys::toWindowsHotkey (juce::KeyPress::createFromDescription ("F9"), mods, vk));
            expectEquals ((int) vk, 0x78);   // VK_F9
            expectEquals ((int) mods, 0);

            expect (GlobalHotkeys::toWindowsHotkey (juce::KeyPress::createFromDescription ("ctrl + alt + M"), mods, vk));
            expectEquals ((int) vk, (int) 'M');
            expectEquals ((int) mods, 0x0002 | 0x0001);   // MOD_CONTROL | MOD_ALT

            expect (GlobalHotkeys::toWindowsHotkey (juce::KeyPress::createFromDescription ("shift + 5"), mods, vk));
            expectEquals ((int) vk, (int) '5');
            expectEquals ((int) mods, 0x0004);   // MOD_SHIFT

            expect (GlobalHotkeys::toWindowsHotkey (juce::KeyPress (juce::KeyPress::numberPad3), mods, vk));
            expectEquals ((int) vk, 0x63);   // VK_NUMPAD3

            expect (GlobalHotkeys::toWindowsHotkey (juce::KeyPress ('m', juce::ModifierKeys::ctrlModifier, 0), mods, vk));   // a lower-case code
            expectEquals ((int) vk, (int) 'M');

            expect (! GlobalHotkeys::toWindowsHotkey (juce::KeyPress (juce::KeyPress::escapeKey), mods, vk));
            expect (! GlobalHotkeys::toWindowsHotkey (juce::KeyPress (juce::KeyPress::leftKey), mods, vk));
            expect (! GlobalHotkeys::toWindowsHotkey (juce::KeyPress(), mods, vk));

            expect (GlobalHotkeys::reasonToRefuse (juce::KeyPress::createFromDescription ("F9")).isEmpty());
            expect (GlobalHotkeys::reasonToRefuse (juce::KeyPress::createFromDescription ("ctrl + M")).isEmpty());
            expect (GlobalHotkeys::reasonToRefuse (juce::KeyPress (juce::KeyPress::numberPad0)).isEmpty());
            expect (GlobalHotkeys::reasonToRefuse (juce::KeyPress::createFromDescription ("M")).isNotEmpty());        // would hijack typing
            expect (GlobalHotkeys::reasonToRefuse (juce::KeyPress::createFromDescription ("7")).isNotEmpty());
            expect (GlobalHotkeys::reasonToRefuse (juce::KeyPress (juce::KeyPress::spaceKey)).isNotEmpty());
            expect (GlobalHotkeys::reasonToRefuse (juce::KeyPress (juce::KeyPress::escapeKey)).isNotEmpty());
        }

       #if JUCE_MAC
        beginTest ("Mac hotkeys preserve the physical A key, modifier flags and number pad across settings");
        {
            using Key = juce::KeyPress;
            unsigned int modifiers = 0, position = 0;
            std::set<unsigned int> positions;
            auto check = [&] (int code)
            {
                const Key key (code, juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier, 0);
                const auto saved = Key::createFromDescription (key.getTextDescription());
                expect (saved == key);
                expect (GlobalHotkeys::toMacHotkey (saved, modifiers, position));
                expect (positions.insert (position).second);
                expect (GlobalHotkeys::fromMacKeyCode (Key ('?', key.getModifiers(), 0), position) == key);
            };
            for (int i = 'A'; i <= 'Z'; ++i) check (i);
            for (int i = '0'; i <= '9'; ++i) check (i);
            for (int i = Key::numberPad0; i <= Key::numberPad9; ++i) check (i);
            for (int i = Key::F1Key; i <= Key::F20Key; ++i) check (i);
            check (Key::spaceKey);
            for (const auto& [name, expected] : std::map<juce::String, unsigned int> {
                    { "command", 0x100 }, { "shift", 0x200 }, { "option", 0x800 }, { "ctrl", 0x1000 } })
            {
                const auto key = Key::createFromDescription (name + " + A");
                expectEquals (Key::createFromDescription (key.getTextDescription()).getModifiers().getRawFlags(),
                              key.getModifiers().getRawFlags());
                expect (GlobalHotkeys::toMacHotkey (key, modifiers, position));
                expectEquals ((int) modifiers, (int) expected);
                expectEquals ((int) position, 0);
            }
            expectEquals (GlobalHotkeys::displayName ("ctrl + shift + option + command + M"),
                          juce::String::fromUTF8 ("⌃⌥⇧⌘M"));
            expect (GlobalHotkeys::reasonToRefuse (Key::createFromDescription ("command + M")).isEmpty());
            expect (GlobalHotkeys::reasonToRefuse (Key::createFromDescription ("command + S")).isNotEmpty());
            expect (GlobalHotkeys::reasonToRefuse (Key::createFromDescription ("command + shift + S")).isNotEmpty());
            expect (GlobalHotkeys::reasonToRefuse (Key::createFromDescription ("ctrl + S")).isEmpty());
            expect (GlobalHotkeys::reasonToRefuse (Key::createFromDescription ("F24")).isNotEmpty());
        }
       #endif

        beginTest ("Ctrl / Alt + a number pad digit is taken as the number pad key, not the top row's digit");
        {
            // With Ctrl or Alt held Windows sends no character for a number pad digit, and JUCE then names the key after
            // the character its virtual key maps to: Alt + numpad 9 reaches keyPressed as alt + '9', the top row's 9 - a
            // hotkey the number pad never fires (user report, 2026-12-02). Which of the two is held tells them apart. The
            // held key is handed in: a hidden desktop's thread (where these tests run) cannot set the keyboard state of
            // anything but the modifier keys - the real keyboard state is checked with real keys on the real screen.
            constexpr int numpad0 = 0x60;   // VK_NUMPAD0

            const auto capture = [this] (int heldKey, const juce::KeyPress& reported)
            {
                HotkeyButton button;
                juce::String chosen, refused;
                button.keyIsDown = [heldKey] (int virtualKey) { return virtualKey == heldKey; };
                button.validate = [] (const juce::KeyPress& key) { return GlobalHotkeys::reasonToRefuse (key); };
                button.onRejectionChanged = [&refused] (const juce::String& reason) { refused = reason; };
                button.onHotkeyChanged = [&chosen] (const juce::String& description) { chosen = description; };
                button.clicked();
                expect (button.keyPressed (reported));
                expect (refused.isEmpty(), refused);
                return chosen;
            };

            const juce::KeyPress altNine ('9', juce::ModifierKeys::altModifier, 0);   // what JUCE hands over for either 9
           #if JUCE_MAC
            const juce::String option = "option";
           #else
            const juce::String option = "alt";
           #endif
            expectEquals (capture (numpad0 + 9, altNine), option + " + numpad 9");
            expectEquals (capture ('9', altNine), option + " + 9");   // the top row stays the top row
            expectEquals (capture (numpad0, juce::KeyPress ('0', juce::ModifierKeys::ctrlModifier, 0)), juce::String ("ctrl + numpad 0"));
            expectEquals (capture (numpad0 + 8, juce::KeyPress ('8', juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier, 0)),
                          "ctrl + " + option + " + numpad 8");
            expectEquals (capture (numpad0 + 9, juce::KeyPress (juce::KeyPress::numberPad9, juce::ModifierKeys(), '9')),
                          juce::String ("numpad 9"));   // the number pad alone came named right already

            // and the key kept is registered as the number pad's
            unsigned int mods = 0, vk = 0;
            expect (GlobalHotkeys::toWindowsHotkey (juce::KeyPress::createFromDescription ("alt + numpad 9"), mods, vk));
            expectEquals ((int) vk, 0x69);       // VK_NUMPAD9
            expectEquals ((int) mods, 0x0001);   // MOD_ALT
        }

        beginTest ("the mute-group marks are saved with the session and default to off");
        {
            MixChannel c;
            MixFx f;
            expect (! c.muteGroup && ! f.muteGroup);

            MixSession s;
            s.addChannel ("A");
            s.addChannel ("B");
            s.addFx ("R");
            s.channels[0].muteGroup = true;
            s.fx[0].muteGroup = true;

            MixSession q;
            expect (MixSession::fromJson (s.toJson(), q).wasOk());
            expect (q.channels.size() == 2 && q.fx.size() == 1);
            expect (q.channels[0].muteGroup);
            expect (! q.channels[1].muteGroup);
            expect (q.fx[0].muteGroup);
        }

        beginTest ("a group has members only while a mic / FX carries its mark (the top bar switch asks before muting)");
        {
            MixEngine engine;
            MixDocument doc (engine);
            doc.newSession();   // one mic, one FX, no marks
            MuteGroups groups (doc);
            const auto mic = doc.getSession().channels[0].id;
            const auto fx = doc.getSession().fx[0].id;
            expect (! groups.hasMembers (MuteGroups::Group::mic));
            expect (! groups.hasMembers (MuteGroups::Group::fx));

            doc.setFxMuteGroup (fx, true);
            expect (groups.hasMembers (MuteGroups::Group::fx));
            expect (! groups.hasMembers (MuteGroups::Group::mic));

            doc.setChannelMuteGroup (mic, true);
            expect (groups.hasMembers (MuteGroups::Group::mic));

            doc.setFxMuteGroup (fx, false);
            expect (! groups.hasMembers (MuteGroups::Group::fx));
            expect (groups.hasMembers (MuteGroups::Group::mic));
        }

        beginTest ("the mic group mutes its members only and hands their switches back; the FX group silences the return");
        {
            MixEngine engine;
            engine.prepare (sampleRate, blockSize);
            MixDocument doc (engine);
            doc.newSession();   // one mic, one FX
            doc.applyToEngine();
            const auto a = doc.getSession().channels[0].id;
            const auto b = doc.addChannel();
            const auto fx = doc.getSession().fx[0].id;
            doc.setChannelInput (a, 0, false);
            doc.setChannelInput (b, 1, false);

            Io io;
            io.setInput (0, 0.5f);
            io.setInput (1, 0.25f);
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.75f, 1e-6f);   // both mics on the master

            MuteGroups groups (doc);
            int changes = 0;
            groups.onChanged = [&changes] { ++changes; };

            doc.setChannelMuteGroup (a, true);
            groups.toggle (MuteGroups::Group::mic);
            expect (groups.isMuted (MuteGroups::Group::mic));
            expectEquals (changes, 1);
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.25f, 1e-6f);   // A is gone (ramped), B is not in the group
            expect (doc.getSession().channels[0].on);                 // A's own switch is untouched

            doc.setChannelMuteGroup (b, true);   // joins while the group is muted
            groups.apply();
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.0f, 1e-6f);

            doc.setChannelMuteGroup (b, false);
            groups.apply();
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.25f, 1e-6f);

            groups.toggle (MuteGroups::Group::mic);
            expect (! groups.isMuted (MuteGroups::Group::mic));
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.75f, 1e-6f);   // back as it was

            // the FX group
            doc.setSend (a, fx, 1.0, false);   // A's 0.5 into the FX, returned in full
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 1.25f, 1e-6f);

            doc.setFxMuteGroup (fx, true);
            groups.toggle (MuteGroups::Group::fx);
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.75f, 1e-6f);   // the return is silent, the mics stay
            expectWithinAbsoluteError (doc.getSession().fx[0].returnAmount, 1.0, 1e-9);

            groups.reset();
            expect (! groups.isMuted (MuteGroups::Group::fx));
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 1.25f, 1e-6f);

            // a session applied again to the engine keeps the group state consistent
            groups.set (MuteGroups::Group::mic, true);
            doc.applyToEngine();
            groups.apply();
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.25f + 0.0f, 1e-6f);   // A muted: its send is cut with it, B remains
        }

        beginTest ("every mic / every FX (the top bar's switches) mutes with no mark set and hands each switch back");
        {
            MixEngine engine;
            engine.prepare (sampleRate, blockSize);
            MixDocument doc (engine);
            doc.newSession();   // one mic, one FX, no marks
            doc.applyToEngine();
            const auto a = doc.getSession().channels[0].id;
            const auto b = doc.addChannel();
            const auto fx = doc.getSession().fx[0].id;
            doc.setChannelInput (a, 0, false);
            doc.setChannelInput (b, 1, false);
            doc.setSend (a, fx, 1.0, false);   // A's 0.5 into the FX, returned in full

            Io io;
            io.setInput (0, 0.5f);
            io.setInput (1, 0.25f);
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 1.25f, 1e-6f);   // both mics and the FX

            MuteGroups groups (doc);
            int changes = 0;
            groups.onChanged = [&changes] { ++changes; };

            groups.setAll (MuteGroups::Group::fx, true);
            expectEquals (changes, 1);
            expect (groups.isAllMuted (MuteGroups::Group::fx) && groups.isAnyMuted (MuteGroups::Group::fx));
            expect (! groups.isMuted (MuteGroups::Group::fx));   // the group itself is not
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.75f, 1e-6f);   // every return silent, the mics stay
            expect (doc.getSession().fx[0].on);
            expectWithinAbsoluteError (doc.getSession().fx[0].returnAmount, 1.0, 1e-9);

            groups.setAll (MuteGroups::Group::mic, true);
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.0f, 1e-6f);   // nothing left
            expect (doc.getSession().channels[0].on && doc.getSession().channels[1].on);
            expect (engine.areAllChannelsMuted() && engine.areAllFxMuted());

            // a mic added while every mic is muted is silent from its very first block - before the app applies the
            // groups again after the structure change
            io.setInput (2, 0.5f);
            const auto c = doc.addChannel();
            doc.setChannelInput (c, 2, false);
            render (engine, io, 1);
            expectWithinAbsoluteError (io.out.getMagnitude (0, 0, blockSize), 0.0f, 1e-6f);
            expectWithinAbsoluteError (io.out.getMagnitude (1, 0, blockSize), 0.0f, 1e-6f);
            io.setInput (2, 0.0f);   // out of the sums below

            groups.setAll (MuteGroups::Group::mic, false);
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.75f, 1e-6f);

            // a mic switched OFF before stays OFF after
            doc.setChannelOn (b, false);
            groups.setAll (MuteGroups::Group::mic, true);
            groups.setAll (MuteGroups::Group::mic, false);
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.5f, 1e-6f);   // A only, the FX still muted
            doc.setChannelOn (b, true);
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.75f, 1e-6f);

            // release: everything of that kind and its group together, one change
            doc.setFxMuteGroup (fx, true);
            groups.set (MuteGroups::Group::fx, true);
            changes = 0;
            groups.release (MuteGroups::Group::fx);
            expectEquals (changes, 1);
            expect (! groups.isAnyMuted (MuteGroups::Group::fx));
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 1.25f, 1e-6f);
            groups.release (MuteGroups::Group::fx);
            expectEquals (changes, 1);   // nothing to release: no change

            // the engine rebuilt (a session applied again) keeps everything muted
            groups.setAll (MuteGroups::Group::fx, true);
            doc.applyToEngine();
            groups.apply();
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 0.75f, 1e-6f);

            groups.reset();   // a session opened
            expect (! groups.isAnyMuted (MuteGroups::Group::fx) && ! groups.isAnyMuted (MuteGroups::Group::mic));
            render (engine, io, 3);
            expectWithinAbsoluteError (io.last (0), 1.25f, 1e-6f);
        }
    }
};

static MuteGroupsTests muteGroupsTests;

} // namespace gocue::livemix
