#include "AudioBackends.h"
#import <AVFoundation/AVFoundation.h>
#include <CoreAudio/CoreAudio.h>
#include <vector>

namespace gocue::livemix::AudioBackends
{
namespace
{
    bool readProperty (AudioObjectID id, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope,
                       void* data, UInt32 size)
    {
        const AudioObjectPropertyAddress address { selector, scope, kAudioObjectPropertyElementMain };
        return AudioObjectGetPropertyData (id, &address, 0, nullptr, &size, data) == noErr;
    }

    template <typename Item>
    std::vector<Item> readList (AudioObjectID id, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope)
    {
        const AudioObjectPropertyAddress address { selector, scope, kAudioObjectPropertyElementMain };
        UInt32 size = 0;
        if (AudioObjectGetPropertyDataSize (id, &address, 0, nullptr, &size) != noErr
            || size == 0 || size % sizeof (Item) != 0) return {};
        std::vector<Item> items (size / sizeof (Item));
        if (! readProperty (id, selector, scope, items.data(), size)) return {};
        return items;
    }

    int channelCount (AudioDeviceID id, AudioObjectPropertyScope scope)
    {
        // JUCE enumerates by stream configuration even if the individual
        // streams' physical formats aren't available.
        const AudioObjectPropertyAddress address { kAudioDevicePropertyStreamConfiguration, scope, kAudioObjectPropertyElementMain };
        UInt32 size = 0;
        if (AudioObjectGetPropertyDataSize (id, &address, 0, nullptr, &size) != noErr || size == 0) return 0;
        juce::MemoryBlock storage (size);
        if (AudioObjectGetPropertyData (id, &address, 0, nullptr, &size, storage.getData()) != noErr) return 0;
        const auto& buffers = *static_cast<const AudioBufferList*> (storage.getData());
        int count = 0;
        for (UInt32 i = 0; i < buffers.mNumberBuffers; ++i)
            count += (int) buffers.mBuffers[i].mNumberChannels;
        return count;
    }
}

void CoreAudioEndpoint::refreshFormat (bool input)
{
    bits = 0;
    floatingPoint = false;
    rate = 0;
    nominalRate = 0;
    bufferFrames = outputLatency = 0;
    if (id == 0) return;
    const auto scope = input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput;
    const auto streams = readList<AudioStreamID> (id, kAudioDevicePropertyStreams, scope);
    readProperty (id, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal,
                  &nominalRate, sizeof (nominalRate));
    if (! input)
    {
        // JUCE's cached output latency includes one buffer, which may still
        // have been the old size when reopen() sampled the device.
        UInt32 frames = 0, latency = 0, safety = 0, streamLatency = 0;
        if (readProperty (id, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal,
                          &frames, sizeof (frames)) && frames > 0)
        {
            readProperty (id, kAudioDevicePropertyLatency, scope, &latency, sizeof (latency));
            readProperty (id, kAudioDevicePropertySafetyOffset, scope, &safety, sizeof (safety));
            if (! streams.empty())
                readProperty (streams.front(), kAudioStreamPropertyLatency, scope, &streamLatency, sizeof (streamLatency));
            bufferFrames = (int) frames;
            outputLatency = (int) (latency + safety + frames + streamLatency);
        }
    }
    for (const auto stream : streams)
    {
        AudioStreamBasicDescription format {};
        if (readProperty (stream, kAudioStreamPropertyPhysicalFormat, kAudioObjectPropertyScopeGlobal,
                          &format, sizeof (format)) && format.mBitsPerChannel != 0)
        {
            bits = (int) format.mBitsPerChannel;
            floatingPoint = (format.mFormatFlags & kAudioFormatFlagIsFloat) != 0;
            rate = format.mSampleRate;
            break;
        }
    }
    if (rate <= 0.0) rate = nominalRate;
}

juce::Array<CoreAudioEndpoint> coreAudioEndpoints (bool input)
{
    // Match JUCE's per-direction order and duplicate suffixes. Equal labels on two
    // different devices need drift correction. Different labels can share one clock.
    juce::Array<CoreAudioEndpoint> endpoints;
    juce::StringArray names;
    const auto scope = input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput;
    for (const auto id : readList<AudioDeviceID> (kAudioObjectSystemObject, kAudioHardwarePropertyDevices,
                                                  kAudioObjectPropertyScopeGlobal))
    {
        CoreAudioEndpoint endpoint;
        endpoint.id = id;
        endpoint.channels = channelCount (id, scope);
        if (endpoint.channels == 0) continue;
        CFStringRef name = nullptr;
        if (! readProperty (id, kAudioDevicePropertyDeviceNameCFString, kAudioObjectPropertyScopeGlobal,
                            &name, sizeof (name)) || name == nullptr) continue;
        names.add (juce::String::fromCFString (name));
        CFRelease (name);
        endpoint.refreshFormat (input);
        endpoints.add (endpoint);
    }
    names.appendNumbersToDuplicates (false, true);
    for (int i = 0; i < names.size(); ++i) endpoints.getReference (i).name = names[i];
    return endpoints;
}

CoreAudioEndpoint coreAudioEndpoint (const juce::String& name, bool input)
{
    if (name.isNotEmpty())
        for (const auto& endpoint : coreAudioEndpoints (input))
            if (endpoint.name == name) return endpoint;
    return {};
}

bool microphoneAllowed()
{
    return [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio] == AVAuthorizationStatusAuthorized;
}

bool requestMicrophoneIfNeeded (std::function<void()> continuation)
{
    if ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio] != AVAuthorizationStatusNotDetermined)
        return false;
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL)
    {
        juce::MessageManager::callAsync (continuation);
    }];
    return true;
}
}
