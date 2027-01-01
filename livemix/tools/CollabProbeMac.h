#pragma once

#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>
#include <pthread/qos.h>

namespace gocue::livemix::collab
{
// The device simulator runs on an absolute schedule. Neither time spent
// rendering nor a rounded sleep interval should accumulate as clock drift.
template <typename Render, typename Late>
void runProbeClock (juce::Thread& thread, int frames, double rate, Render render, Late late)
{
    pthread_set_qos_class_self_np (QOS_CLASS_USER_INTERACTIVE, 0);
    mach_timebase_info_data_t scale {};
    mach_timebase_info (&scale);
    const double ticks = 1.0e9 * scale.denom / scale.numer;
    const double period = frames * ticks / rate;
    double next = (double) mach_absolute_time();
    while (! thread.threadShouldExit())
    {
        next += period;
        mach_wait_until ((uint64_t) next);
        const auto now = (double) mach_absolute_time();
        if (now - next > period)
        {
            late();
            if (now - next > 0.25 * ticks) next = now;
        }
        render();
    }
}
}
