#pragma once
#include "LiveMixCollabPlatform.h"
#include "lm_obs_protocol.h"
#if JUCE_MAC
 #include "lm_obs_mac.h"
#endif

namespace gocue::tests::collabtest
{
class ReadOnlyMapping
{
public:
    ReadOnlyMapping() = default;
    ReadOnlyMapping (const ReadOnlyMapping&) = delete;
    ReadOnlyMapping& operator= (const ReadOnlyMapping&) = delete;
    ~ReadOnlyMapping()
    {
       #if JUCE_WINDOWS
        if (data) UnmapViewOfFile (data);
       #else
        lm_obs_mac_close (view);
       #endif
    }
    const void* open (const juce::String& name, size_t bytes)
    {
       #if JUCE_WINDOWS
        const auto handle = OpenFileMappingW (FILE_MAP_READ, FALSE, name.toWideCharPointer());
        if (handle == nullptr) return nullptr;
        data = MapViewOfFile (handle, FILE_MAP_READ, 0, 0, bytes);
        CloseHandle (handle);
        return data;
       #else
        view = lm_obs_mac_open (name.toWideCharPointer(), bytes, LM_OBS_READ);
        return view != nullptr ? view->data : nullptr;
       #endif
    }
    const lm_obs_ring_header* openRing (const juce::String& name)
    {
        constexpr auto bytes = sizeof (lm_obs_ring_header) + LM_OBS_CAPACITY_FRAMES * LM_OBS_CHANNELS * sizeof (float);
        return static_cast<const lm_obs_ring_header*> (open (name, bytes));
    }
private:
   #if JUCE_WINDOWS
    void* data = nullptr;
   #else
    lm_obs_mac_mapping* view = nullptr;
   #endif
};
}
