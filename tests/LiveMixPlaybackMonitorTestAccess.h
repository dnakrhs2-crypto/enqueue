#pragma once

#include "MixEngine.h"
#include "MonitorOutput.h"

namespace gocue::livemix
{
struct PlaybackMonitorTestAccess
{
    static MonitorOutput& prepare (MixEngine& engine, double rate, int period)
    {
        auto output = std::make_unique<MonitorOutput>();
        output->prepareForTest (rate, period, rate, period);
        engine.replacePlaybackMonitor (std::move (output));
        return *engine.playbackMonitor;
    }
    static const MonitorOutput* output (const MixEngine& engine) { return engine.playbackMonitor.get(); }
    static void service (MixEngine& engine) { engine.servicePlaybackMonitor(); }
    static double& retryDue (MixEngine& engine) { return engine.playbackRetryDueMs; }
    static juce::CriticalSection& graphLock (MixEngine& engine) { return engine.lock; }
};
}
