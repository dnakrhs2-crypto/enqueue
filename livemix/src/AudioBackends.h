#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

namespace gocue::livemix::AudioBackends
{
juce::StringArray availableTypes (juce::AudioDeviceManager& manager);
juce::String label (const juce::String& typeName);
/** Message thread only. Unknown names/properties conservatively select the split monitor. */
bool sameContainer (const juce::String& inputName, const juce::String& outputName);
bool isWindows (const juce::String& typeName) noexcept;

#if JUCE_MAC
struct CoreAudioEndpoint
{
    juce::String name;
    juce::uint32 id = 0;
    int channels = 0, bits = 0;
    bool floatingPoint = false;
    double rate = 0; // physical stream format for display
    double nominalRate = 0; // clock of the device I/O callback
    int bufferFrames = 0, outputLatency = 0;
    void refreshFormat (bool input);
};
juce::Array<CoreAudioEndpoint> coreAudioEndpoints (bool input);
CoreAudioEndpoint coreAudioEndpoint (const juce::String& name, bool input);
bool microphoneAllowed();
/** Only the normal application calls this. True means the continuation will run on the message thread. */
bool requestMicrophoneIfNeeded (std::function<void()> continuation);
#endif
}
