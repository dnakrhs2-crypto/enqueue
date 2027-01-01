#pragma once

#include <juce_core/juce_core.h>
#include "lm_obs_protocol.h"
#if JUCE_MAC
 #include "lm_obs_mac.h"
#endif

namespace gocue::tests
{
// The same read-only view as OBS. Keep the name alive until the fixture closes.
struct ObsTestMapping
{
    static constexpr size_t audioBytes = sizeof (lm_obs_ring_header) + LM_OBS_CAPACITY_FRAMES * LM_OBS_CHANNELS * sizeof (float);

    explicit ObsTestMapping (const juce::String& name, size_t bytes = audioBytes)
    {
       #if JUCE_MAC
        if (auto* mapping = lm_obs_mac_open (name.toWideCharPointer(), bytes, LM_OBS_READ))
        {
            handle = mapping;
            data = mapping->data;
        }
       #else
        handle = OpenFileMappingW (FILE_MAP_READ, FALSE, name.toWideCharPointer());
        if (handle != nullptr) data = MapViewOfFile (handle, FILE_MAP_READ, 0, 0, bytes);
       #endif
    }

    ~ObsTestMapping()
    {
       #if JUCE_MAC
        lm_obs_mac_close (handle);
       #else
        if (data != nullptr) UnmapViewOfFile (data);
        if (handle != nullptr) CloseHandle (handle);
       #endif
    }
    void* handle = nullptr;
    const void* data = nullptr;
    JUCE_DECLARE_NON_COPYABLE (ObsTestMapping)
};
}
